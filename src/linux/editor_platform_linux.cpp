// Linux OS services for the editor: xdg-open for URLs and folders, the desktop's own file dialogs
// through zenity / qarma (GTK, Qt) or kdialog (KDE), run as child processes, and stb_image for the
// covers.

#include "../editor_platform.h"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>

#include <ctime>

#include <fcntl.h>
#include <spawn.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

// stb_image with internal linkage: nothing of it leaves this file (another plugin may have its own copy).
#define STB_IMAGE_IMPLEMENTATION
#define STB_IMAGE_STATIC
#define STBI_ONLY_JPEG
#define STBI_ONLY_PNG
#define STBI_NO_STDIO
#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wsign-compare"
#endif
#include <stb_image.h>
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

extern char** environ;

namespace fs = std::filesystem;

namespace scp::platform
{

namespace
{

/// Starts a program found on PATH with stdout to a pipe (if outFd) and stdin/stderr to /dev/null.
/// Returns the child's pid, or -1 if it could not be started (not installed).
pid_t Spawn(const std::vector<std::string>& args, int* outFd)
{
    std::vector<char*> argv;
    for (const std::string& a : args) argv.push_back(const_cast<char*>(a.c_str()));
    argv.push_back(nullptr);

    int pipeFds[2] = {-1, -1};
    if (outFd && pipe2(pipeFds, O_CLOEXEC) != 0) return -1;

    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_addopen(&actions, 0, "/dev/null", O_RDONLY, 0);
    posix_spawn_file_actions_addopen(&actions, 2, "/dev/null", O_WRONLY, 0);
    if (outFd)
        posix_spawn_file_actions_adddup2(&actions, pipeFds[1], 1);
    else
        posix_spawn_file_actions_addopen(&actions, 1, "/dev/null", O_WRONLY, 0);

    pid_t pid = -1;
    const int err = posix_spawnp(&pid, argv[0], &actions, nullptr, argv.data(), environ);
    posix_spawn_file_actions_destroy(&actions);
    if (outFd)
    {
        close(pipeFds[1]);
        if (err != 0)
            close(pipeFds[0]);
        else
            *outFd = pipeFds[0];
    }
    return err == 0 ? pid : -1;
}

/// Waits for a child; true if it exited with 0. A host that ignores SIGCHLD reaps children itself
/// (ECHILD): then the output decides.
bool WaitSuccess(pid_t pid, bool gotOutput)
{
    int status = 0;
    pid_t r;
    do
        r = waitpid(pid, &status, 0);
    while (r < 0 && errno == EINTR);
    if (r < 0) return gotOutput;
    return WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

/// Runs a program to its end and returns its output; nullopt if it is not installed.
/// ok: it exited with 0 (a dialog: the user chose something).
std::optional<std::string> Run(const std::vector<std::string>& args, bool& ok)
{
    int fd = -1;
    const pid_t pid = Spawn(args, &fd);
    if (pid < 0) return std::nullopt;
    std::string out;
    char buf[4096];
    for (;;)
    {
        const ssize_t n = read(fd, buf, sizeof(buf));
        if (n > 0)
            out.append(buf, size_t(n));
        else if (n == 0 || errno != EINTR)
            break;
    }
    close(fd);
    ok = WaitSuccess(pid, !out.empty());
    return out;
}

/// Opens a URL or a path with xdg-open without waiting for it: a shell starts it in the background
/// and exits at once (no zombie, no thread left behind if the plugin is unloaded). False if
/// xdg-open is not installed.
bool XdgOpen(const std::string& target)
{
    const pid_t pid = Spawn({"/bin/sh", "-c", "command -v xdg-open >/dev/null || exit 127; xdg-open \"$1\" &", "sh", target}, nullptr);
    return pid >= 0 && WaitSuccess(pid, true);
}

bool IsKde()
{
    const char* desktop = std::getenv("XDG_CURRENT_DESKTOP");
    return desktop && std::strstr(desktop, "KDE");
}

enum class DialogKind
{
    OpenSfz,
    Folder,
    AudioFiles, ///< several; the paths one per line
};

/// The first dialog tool that is installed asks; nullopt if it was cancelled or there is none.
std::optional<std::string> RunDialog(DialogKind kind, void* nativeParent, const std::string& title, const std::string& folder)
{
    const std::string dir = folder.empty() ? std::string() : (folder.back() == '/' ? folder : folder + "/");
    const std::string parentId = std::to_string(static_cast<unsigned long>(reinterpret_cast<uintptr_t>(nativeParent)));

    auto zenity = [&](const char* program) {
        std::vector<std::string> a = {program, "--file-selection", "--title=" + title};
        if (kind == DialogKind::Folder)
            a.push_back("--directory");
        else if (kind == DialogKind::AudioFiles)
        {
            a.push_back("--multiple");
            a.push_back("--separator=\n");
            a.push_back("--file-filter=Audio files | *.wav *.WAV *.aif *.aiff *.AIF *.AIFF *.flac *.FLAC *.ogg *.OGG");
            a.push_back("--file-filter=All files | *");
        }
        else
        {
            a.push_back("--file-filter=SFZ instruments | *.sfz *.SFZ");
            a.push_back("--file-filter=All files | *");
        }
        if (!dir.empty()) a.push_back("--filename=" + dir);
        return a;
    };
    auto kdialog = [&]() {
        std::vector<std::string> a = {"kdialog", "--title", title};
        if (nativeParent)
        {
            a.push_back("--attach");
            a.push_back(parentId);
        }
        if (kind == DialogKind::Folder)
        {
            a.push_back("--getexistingdirectory");
            a.push_back(dir.empty() ? "." : dir);
        }
        else if (kind == DialogKind::AudioFiles)
        {
            a.push_back("--getopenfilename");
            a.push_back(dir.empty() ? "." : dir);
            a.push_back("Audio files (*.wav *.WAV *.aif *.aiff *.flac *.FLAC *.ogg *.OGG)");
            a.push_back("--multiple");
            a.push_back("--separate-output");
        }
        else
        {
            a.push_back("--getopenfilename");
            a.push_back(dir.empty() ? "." : dir);
            a.push_back("SFZ instruments (*.sfz *.SFZ)");
        }
        return a;
    };

    std::vector<std::vector<std::string>> tools = {zenity("zenity"), zenity("qarma"), kdialog()};
    if (IsKde()) std::rotate(tools.begin(), tools.begin() + 2, tools.end());

    for (const auto& args : tools)
    {
        bool ok = false;
        const std::optional<std::string> out = Run(args, ok);
        if (!out) continue; // not installed: try the next one
        if (!ok) return std::nullopt; // cancelled
        std::string path = *out;
        if (kind == DialogKind::AudioFiles)
        {
            while (!path.empty() && (path.back() == '\n' || path.back() == '\r')) path.pop_back();
            if (path.empty()) return std::nullopt;
            return path; // one per line
        }
        const size_t nl = path.find('\n');
        if (nl != std::string::npos) path.resize(nl);
        if (path.empty()) return std::nullopt;
        return path;
    }
    std::fprintf(stderr, "SampleCloud Player: no file dialog found; install zenity or kdialog.\n");
    return std::nullopt;
}

} // namespace

std::optional<std::string> PickSfzFile(void* nativeParent, const std::string& initialUtf8Path)
{
    std::string folder;
    if (!initialUtf8Path.empty())
    {
        std::error_code ec;
        const fs::path p = fs::u8path(initialUtf8Path);
        folder = (fs::is_directory(p, ec) ? p : p.parent_path()).u8string();
    }
    return RunDialog(DialogKind::OpenSfz, nativeParent, "Open SFZ instrument", folder);
}

std::optional<std::string> PickFolder(void* nativeParent, const std::string& title, const std::string& initialUtf8Path)
{
    return RunDialog(DialogKind::Folder, nativeParent, title, initialUtf8Path);
}

std::vector<std::string> PickAudioFiles(void* nativeParent, const std::string& title)
{
    std::vector<std::string> result;
    const std::optional<std::string> out = RunDialog(DialogKind::AudioFiles, nativeParent, title, {});
    if (!out) return result;
    size_t start = 0;
    while (start <= out->size())
    {
        size_t end = out->find('\n', start);
        if (end == std::string::npos) end = out->size();
        if (end > start) result.push_back(out->substr(start, end - start));
        start = end + 1;
    }
    return result;
}

bool OpenFolder(const std::string& utf8Path)
{
    std::error_code ec;
    if (utf8Path.empty() || !fs::is_directory(fs::u8path(utf8Path), ec)) return false;
    return XdgOpen(utf8Path);
}

bool OpenInTextEditor(const std::string& utf8Path)
{
    std::error_code ec;
    if (utf8Path.empty() || !fs::is_regular_file(fs::u8path(utf8Path), ec)) return false;
    return XdgOpen(utf8Path);
}

std::vector<fs::path> UIFontFiles()
{
    // A sans font with Cyrillic and other scripts the built-in IBM Plex lacks. Common paths of
    // Debian/Ubuntu, Fedora and Arch first; fontconfig's choice otherwise (asked once).
    static const std::vector<fs::path> files = [] {
        const char* const candidates[][2] = {
            {"/usr/share/fonts/truetype/noto/NotoSans-Regular.ttf", "/usr/share/fonts/truetype/noto/NotoSans-SemiBold.ttf"},
            {"/usr/share/fonts/noto/NotoSans-Regular.ttf", "/usr/share/fonts/noto/NotoSans-SemiBold.ttf"},
            {"/usr/share/fonts/google-noto/NotoSans-Regular.ttf", "/usr/share/fonts/google-noto/NotoSans-SemiBold.ttf"},
            {"/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf", "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf"},
            {"/usr/share/fonts/dejavu-sans-fonts/DejaVuSans.ttf", "/usr/share/fonts/dejavu-sans-fonts/DejaVuSans-Bold.ttf"},
            {"/usr/share/fonts/TTF/DejaVuSans.ttf", "/usr/share/fonts/TTF/DejaVuSans-Bold.ttf"},
            {"/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf", "/usr/share/fonts/truetype/liberation/LiberationSans-Bold.ttf"},
        };
        std::error_code ec;
        for (const auto& c : candidates)
            if (fs::exists(c[0], ec)) return std::vector<fs::path>{c[0], c[1]};
        bool ok = false;
        if (auto out = Run({"fc-match", "--format=%{file}", "sans:lang=ru"}, ok); ok && out)
        {
            const fs::path p = *out;
            const std::string ext = p.extension().string();
            if ((ext == ".ttf" || ext == ".otf" || ext == ".TTF" || ext == ".OTF") && fs::exists(p, ec)) return std::vector<fs::path>{p};
        }
        return std::vector<fs::path>{};
    }();
    return files;
}

void OpenUrl(const char* url)
{
    if (url && *url) XdgOpen(url);
}

bool DecodeImage(const std::string& utf8Path, int& width, int& height, std::vector<unsigned char>& rgba)
{
    std::ifstream f(fs::u8path(utf8Path), std::ios::binary);
    if (!f) return false;
    const std::vector<unsigned char> data((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    if (data.empty() || data.size() > (64u << 20)) return false;
    int w = 0, h = 0, channels = 0;
    unsigned char* pixels = stbi_load_from_memory(data.data(), int(data.size()), &w, &h, &channels, 4);
    if (!pixels) return false;
    const bool ok = w > 0 && h > 0 && w <= 8192 && h <= 8192;
    if (ok)
    {
        rgba.assign(pixels, pixels + size_t(w) * size_t(h) * 4);
        width = w;
        height = h;
    }
    stbi_image_free(pixels);
    return ok;
}

namespace
{
/// A path as a trashinfo Path= wants it: bytes other than unreserved ones and '/' as %XX.
std::string PercentEncode(const std::string& s)
{
    static const char* hex = "0123456789ABCDEF";
    std::string out;
    for (unsigned char c : s)
        if (std::isalnum(c) || c == '/' || c == '-' || c == '_' || c == '.' || c == '~')
            out += char(c);
        else
        {
            out += '%';
            out += hex[c >> 4];
            out += hex[c & 15];
        }
    return out;
}

/// Moves one file into a trash folder (files/ and info/ under it), as the freedesktop.org trash
/// specification has it: the .trashinfo first, made so that no other file has its name, then the file.
bool TrashInto(const fs::path& trash, const fs::path& file, int& err)
{
    std::error_code ec;
    fs::create_directories(trash / "files", ec);
    fs::create_directories(trash / "info", ec);
    ::chmod(trash.c_str(), 0700);
    const std::string stem = file.stem().string(), ext = file.extension().string();
    for (int n = 1; n < 10000; ++n)
    {
        const std::string name = n == 1 ? file.filename().string() : stem + "." + std::to_string(n) + ext;
        const fs::path info = trash / "info" / (name + ".trashinfo");
        const int fd = ::open(info.c_str(), O_WRONLY | O_CREAT | O_EXCL, 0600);
        if (fd < 0)
        {
            if (errno == EEXIST) continue;
            err = errno;
            return false;
        }
        char date[32];
        const std::time_t now = std::time(nullptr);
        std::tm tm{};
        localtime_r(&now, &tm);
        std::strftime(date, sizeof date, "%Y-%m-%dT%H:%M:%S", &tm);
        const std::string text = "[Trash Info]\nPath=" + PercentEncode(fs::absolute(file).string()) + "\nDeletionDate=" + date + "\n";
        const bool wrote = ::write(fd, text.data(), text.size()) == ssize_t(text.size());
        ::close(fd);
        const fs::path target = trash / "files" / name;
        if (wrote && !fs::exists(target, ec) && ::rename(file.c_str(), target.c_str()) == 0) return true;
        err = wrote ? errno : EIO;
        ::unlink(info.c_str());
        if (wrote && fs::exists(target, ec)) continue; // a file of that name, without its info
        return false;
    }
    err = EEXIST;
    return false;
}
} // namespace

bool MoveToTrash(void* nativeParent, const std::vector<std::string>& utf8Paths, int& moved, std::string& error)
{
    (void)nativeParent;
    moved = 0;
    const char* dataHome = std::getenv("XDG_DATA_HOME");
    const char* home = std::getenv("HOME");
    const fs::path homeTrash = dataHome && *dataHome ? fs::path(dataHome) / "Trash" : fs::path(home ? home : "") / ".local/share/Trash";
    for (const std::string& p : utf8Paths)
    {
        const fs::path file = fs::absolute(fs::u8path(p));
        int err = 0;
        bool ok = TrashInto(homeTrash, file, err);
        if (!ok && err == EXDEV)
        {
            // another file system: the trash at the top of it, $topdir/.Trash-$uid
            struct stat st{};
            fs::path top = file.parent_path();
            if (::stat(top.c_str(), &st) == 0)
            {
                const dev_t dev = st.st_dev;
                while (top.has_parent_path() && top.parent_path() != top)
                {
                    struct stat up{};
                    if (::stat(top.parent_path().c_str(), &up) != 0 || up.st_dev != dev) break;
                    top = top.parent_path();
                }
                ok = TrashInto(top / (".Trash-" + std::to_string(::getuid())), file, err);
            }
        }
        if (!ok)
        {
            error = "Could not move " + file.filename().string() + " to the Trash (" + std::strerror(err) + ")";
            return false;
        }
        ++moved;
    }
    return true;
}

const char* TrashName() { return "Trash"; }

} // namespace scp::platform
