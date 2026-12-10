// scp_test_host: loads the built SampleCloud Player .clap like a DAW would, without a DAW.
//
//   scp_test_host <plugin.clap> [--sfz file.sfz] [--out render.wav] [--gui seconds [--screenshot gui.bmp] [--gui-size WxH]]
//
// Without --sfz it writes a small test instrument (a decaying sine, one region) next to the WAV.
// It loads the SFZ through the plugin's CLAP state (like a saved project), renders a few notes
// offline, writes a 24-bit WAV, checks that the notes are audible and that the Volume parameter
// mutes the output, and checks that saving the state returns the SFZ path. With --gui it also opens
// the editor in a window for the given number of seconds (Windows; Linux with an X display, where
// --screenshot also checks that the editor drew something).
//
// Exit code 0 = all checks passed.

#define _USE_MATH_DEFINES // M_PI on MSVC
#include "params.h"

#include <clap/clap.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>
#else
#include <dlfcn.h>
#endif
#if defined(SCP_TEST_HOST_X11)
#include <poll.h>
#include <unordered_set>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#endif

namespace fs = std::filesystem;
using SizeInt = std::ptrdiff_t;

/// Planar stereo buffer.
struct StereoBuffer
{
    std::vector<float> left, right;
    explicit StereoBuffer(SizeInt frames) : left(size_t(frames), 0.0f), right(size_t(frames), 0.0f) {}
};

/// Writes PCM WAV (16 or 24 bit) from planar float channels.
bool WriteWav(const fs::path& file, const std::vector<const std::vector<float>*>& chans, int sampleRate, int bits)
{
    const uint16_t nch = uint16_t(chans.size());
    const uint32_t frames = uint32_t(chans.empty() ? 0 : chans[0]->size());
    const uint16_t bytes = uint16_t(bits / 8);
    const uint32_t dataSize = frames * nch * bytes;
    std::ofstream f(file, std::ios::binary);
    auto put = [&](uint32_t v, int n) {
        for (int i = 0; i < n; ++i) f.put(char((v >> (8 * i)) & 0xFF));
    };
    f.write("RIFF", 4);
    put(36 + dataSize, 4);
    f.write("WAVEfmt ", 8);
    put(16, 4);
    put(1, 2); // PCM
    put(nch, 2);
    put(uint32_t(sampleRate), 4);
    put(uint32_t(sampleRate) * nch * bytes, 4);
    put(uint32_t(nch * bytes), 2);
    put(uint32_t(bits), 2);
    f.write("data", 4);
    put(dataSize, 4);
    const double scale = bits == 16 ? 32767.0 : 8388607.0;
    for (uint32_t i = 0; i < frames; ++i)
        for (uint16_t c = 0; c < nch; ++c)
        {
            const double v = std::clamp(double((*chans[c])[i]), -1.0, 1.0);
            put(uint32_t(int32_t(std::lrint(v * scale))), bytes);
        }
    return f.good();
}

namespace
{

constexpr double kSampleRate = 48000.0;
constexpr uint32_t kBlock = 512;

int g_failures = 0;
void Check(bool ok, const char* what)
{
    std::printf("[%s] %s\n", ok ? " OK " : "FAIL", what);
    if (!ok) ++g_failures;
}

// ---------------------------------------------------------------------------------------------
// Minimal host
// ---------------------------------------------------------------------------------------------

int g_flushRequests = 0, g_dirtyMarks = 0, g_rescans = 0;
std::atomic<bool> g_callbackRequested{false}; // clap_host::request_callback, served in the GUI loop
uint32_t g_guiWidth = 0, g_guiHeight = 0;     // --gui-size WxH; 0 = the editor's own

const clap_host_params kHostParams = {
    [](const clap_host_t*, clap_param_rescan_flags) { ++g_rescans; },
    [](const clap_host_t*, clap_id, clap_param_clear_flags) {},
    [](const clap_host_t*) { ++g_flushRequests; },
};
const clap_host_state kHostState = {[](const clap_host_t*) { ++g_dirtyMarks; }};

// timer-support and posix-fd-support: the run loop of the Linux GUI test (RunGui fires them).
struct HostTimer
{
    clap_id id;
    uint32_t periodMs;
    std::chrono::steady_clock::time_point next;
};
std::vector<HostTimer> g_timers;
std::vector<int> g_fds;
clap_id g_nextTimerId = 1;
const clap_host_timer_support kHostTimer = {
    [](const clap_host_t*, uint32_t periodMs, clap_id* id) {
        *id = g_nextTimerId++;
        g_timers.push_back({*id, std::max<uint32_t>(periodMs, 1), std::chrono::steady_clock::now()});
        return true;
    },
    [](const clap_host_t*, clap_id id) {
        const auto n = g_timers.size();
        g_timers.erase(std::remove_if(g_timers.begin(), g_timers.end(), [id](const HostTimer& t) { return t.id == id; }), g_timers.end());
        return g_timers.size() != n;
    },
};
const clap_host_posix_fd_support kHostFd = {
    [](const clap_host_t*, int fd, clap_posix_fd_flags_t) {
        g_fds.push_back(fd);
        return true;
    },
    [](const clap_host_t*, int, clap_posix_fd_flags_t) { return true; },
    [](const clap_host_t*, int fd) {
        const auto n = g_fds.size();
        g_fds.erase(std::remove(g_fds.begin(), g_fds.end(), fd), g_fds.end());
        return g_fds.size() != n;
    },
};

const clap_host kHost = {
    CLAP_VERSION_INIT,
    nullptr,
    "scp_test_host",
    "sample.cloud",
    "",
    "1.0",
    [](const clap_host_t*, const char* id) -> const void* {
        if (!std::strcmp(id, CLAP_EXT_PARAMS)) return &kHostParams;
        if (!std::strcmp(id, CLAP_EXT_STATE)) return &kHostState;
        if (!std::strcmp(id, CLAP_EXT_TIMER_SUPPORT)) return &kHostTimer;
        if (!std::strcmp(id, CLAP_EXT_POSIX_FD_SUPPORT)) return &kHostFd;
        return nullptr;
    },
    [](const clap_host_t*) {},
    [](const clap_host_t*) {},
    [](const clap_host_t*) { g_callbackRequested = true; },
};

struct EventList
{
    std::vector<std::vector<uint8_t>> storage;
    clap_input_events in{this, &EventList::Size, &EventList::Get};

    void Add(const clap_event_header* e)
    {
        const auto* p = reinterpret_cast<const uint8_t*>(e);
        storage.emplace_back(p, p + e->size);
    }
    void Clear() { storage.clear(); }
    static uint32_t Size(const clap_input_events* l) { return uint32_t(static_cast<EventList*>(l->ctx)->storage.size()); }
    static const clap_event_header* Get(const clap_input_events* l, uint32_t i)
    {
        return reinterpret_cast<const clap_event_header*>(static_cast<EventList*>(l->ctx)->storage[i].data());
    }
};

int g_outEvents = 0;
const clap_output_events kOutEvents = {nullptr, [](const clap_output_events*, const clap_event_header*) {
                                           ++g_outEvents;
                                           return true;
                                       }};

clap_event_note MakeNote(uint16_t type, uint32_t time, int16_t key, double velocity)
{
    clap_event_note n{};
    n.header.size = sizeof(n);
    n.header.time = time;
    n.header.space_id = CLAP_CORE_EVENT_SPACE_ID;
    n.header.type = type;
    n.note_id = -1;
    n.port_index = 0;
    n.channel = 0;
    n.key = key;
    n.velocity = velocity;
    return n;
}

clap_event_param_value MakeParam(clap_id id, double value)
{
    clap_event_param_value p{};
    p.header.size = sizeof(p);
    p.header.space_id = CLAP_CORE_EVENT_SPACE_ID;
    p.header.type = CLAP_EVENT_PARAM_VALUE;
    p.param_id = id;
    p.note_id = -1;
    p.port_index = -1;
    p.channel = -1;
    p.key = -1;
    p.value = value;
    return p;
}

struct MemStream
{
    std::string data;
    size_t pos = 0;
    clap_ostream out{this, [](const clap_ostream* s, const void* buf, uint64_t size) -> int64_t {
                         static_cast<MemStream*>(s->ctx)->data.append(static_cast<const char*>(buf), size_t(size));
                         return int64_t(size);
                     }};
    clap_istream in{this, [](const clap_istream* s, void* buf, uint64_t size) -> int64_t {
                        auto* m = static_cast<MemStream*>(s->ctx);
                        const size_t n = std::min<size_t>(size_t(size), m->data.size() - m->pos);
                        std::memcpy(buf, m->data.data() + m->pos, n);
                        m->pos += n;
                        return int64_t(n);
                    }};
};

// ---------------------------------------------------------------------------------------------
// Module loading
// ---------------------------------------------------------------------------------------------

struct Module
{
    void* handle = nullptr;
    const clap_plugin_entry* entry = nullptr;

    bool Load(const fs::path& path)
    {
#if defined(_WIN32)
        HMODULE h = LoadLibraryW(path.c_str());
        handle = h;
        if (h) entry = reinterpret_cast<const clap_plugin_entry*>(GetProcAddress(h, "clap_entry"));
#elif defined(__APPLE__)
        // A .clap is a bundle on macOS: Contents/MacOS/<name>
        const fs::path bin = path / "Contents" / "MacOS" / path.stem();
        handle = dlopen(bin.c_str(), RTLD_LOCAL | RTLD_NOW);
        if (handle) entry = static_cast<const clap_plugin_entry*>(dlsym(handle, "clap_entry"));
#else
        handle = dlopen(path.c_str(), RTLD_LOCAL | RTLD_NOW);
        if (handle) entry = static_cast<const clap_plugin_entry*>(dlsym(handle, "clap_entry"));
#endif
        return entry != nullptr;
    }

    void Unload()
    {
#if defined(_WIN32)
        if (handle) FreeLibrary(static_cast<HMODULE>(handle));
#else
        if (handle) dlclose(handle);
#endif
        handle = nullptr;
    }
};

// ---------------------------------------------------------------------------------------------
// Test instrument
// ---------------------------------------------------------------------------------------------

fs::path WriteTestInstrument(const fs::path& dir)
{
    fs::create_directories(dir / "samples");
    std::vector<float> s(size_t(kSampleRate * 2));
    for (size_t i = 0; i < s.size(); ++i)
    {
        const double t = double(i) / kSampleRate;
        s[i] = float(0.6 * std::exp(-1.5 * t) * (std::sin(2 * M_PI * 440.0 * t) + 0.3 * std::sin(2 * M_PI * 880.0 * t)));
    }
    // A non-ASCII sample name: sfizz must treat paths as UTF-8 on every platform.
    WriteWav(dir / "samples" / fs::u8path(u8"синус_a4.wav"), {&s}, int(kSampleRate), 16);
    const fs::path sfz = dir / "test_sine.sfz";
    std::ofstream f(sfz);
    f << "// SampleCloud Player test instrument\n"
         "<control> default_path=samples/\n"
         "<group> ampeg_release=0.25\n"
         "<region> sample=" u8"синус_a4.wav" " pitch_keycenter=69 lokey=0 hikey=127\n";
    return sfz;
}

#if defined(_WIN32)
// Saves the window's client area as a 24-bit BMP, copied from the screen (the window is topmost;
// PrintWindow returns black for the D3D child).
bool SaveWindowBmp(HWND hwnd, const fs::path& file)
{
    RECT rc{};
    GetClientRect(hwnd, &rc);
    const int w = rc.right, h = rc.bottom;
    if (w <= 0 || h <= 0) return false;
    POINT origin{0, 0};
    ClientToScreen(hwnd, &origin);
    HDC wdc = GetDC(nullptr);
    HDC mdc = CreateCompatibleDC(wdc);
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = h; // bottom-up, as BMP files store it
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 24;
    bi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HBITMAP bmp = CreateDIBSection(wdc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    HGDIOBJ old = SelectObject(mdc, bmp);
    const bool ok = BitBlt(mdc, 0, 0, w, h, wdc, origin.x, origin.y, SRCCOPY) != 0;
    GdiFlush();
    const DWORD stride = DWORD((w * 3 + 3) & ~3), imageSize = stride * DWORD(h);
    BITMAPFILEHEADER fh{};
    fh.bfType = 0x4D42;
    fh.bfOffBits = sizeof(fh) + sizeof(bi.bmiHeader);
    fh.bfSize = fh.bfOffBits + imageSize;
    std::ofstream f(file, std::ios::binary);
    f.write(reinterpret_cast<const char*>(&fh), sizeof(fh));
    f.write(reinterpret_cast<const char*>(&bi.bmiHeader), sizeof(bi.bmiHeader));
    f.write(static_cast<const char*>(bits), imageSize);
    SelectObject(mdc, old);
    DeleteObject(bmp);
    DeleteDC(mdc);
    ReleaseDC(nullptr, wdc);
    return ok && f.good();
}

void RunGui(const clap_plugin* plugin, double seconds, const fs::path& screenshot)
{
    const auto* gui = static_cast<const clap_plugin_gui*>(plugin->get_extension(plugin, CLAP_EXT_GUI));
    Check(gui != nullptr, "plugin has a gui extension");
    if (!gui) return;
    Check(gui->is_api_supported(plugin, CLAP_WINDOW_API_WIN32, false), "gui supports win32 embedding");
    Check(gui->create(plugin, CLAP_WINDOW_API_WIN32, false), "gui.create");
    gui->set_scale(plugin, 1.0);
    uint32_t w = 0, h = 0;
    gui->get_size(plugin, &w, &h);
    Check(w > 0 && h > 0, "gui.get_size");
    // --gui-size: another size, for screenshots of what the default one cuts off
    if (g_guiWidth > 0 && g_guiHeight > 0 && gui->set_size(plugin, g_guiWidth, g_guiHeight))
    {
        w = g_guiWidth;
        h = g_guiHeight;
    }

    WNDCLASSW wc{};
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"scp_test_host_window";
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    RegisterClassW(&wc);
    RECT rc{0, 0, LONG(w), LONG(h)};
    AdjustWindowRect(&rc, WS_OVERLAPPEDWINDOW, FALSE);
    HWND parent = CreateWindowExW(WS_EX_TOPMOST, wc.lpszClassName, L"scp_test_host - SampleCloud Player", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 80, 80,
                                rc.right - rc.left, rc.bottom - rc.top, nullptr, nullptr, wc.hInstance, nullptr);
    clap_window win{CLAP_WINDOW_API_WIN32, {nullptr}};
    win.win32 = parent;
    Check(gui->set_parent(plugin, &win), "gui.set_parent");
    gui->show(plugin);

    const auto start = std::chrono::steady_clock::now();
    const auto end = start + std::chrono::milliseconds(int(seconds * 1000));
    bool shot = screenshot.empty();
    while (std::chrono::steady_clock::now() < end && IsWindow(parent))
    {
        if (!shot && std::chrono::steady_clock::now() > start + std::chrono::milliseconds(int(seconds * 500)))
        {
            shot = true;
            Check(SaveWindowBmp(parent, screenshot), "gui screenshot saved");
        }
        if (g_callbackRequested.exchange(false)) plugin->on_main_thread(plugin);
        MSG msg;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE))
        {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    gui->hide(plugin);
    gui->destroy(plugin);
    if (IsWindow(parent)) DestroyWindow(parent);
    Check(true, "gui opened and closed");
}
#endif

#if defined(SCP_TEST_HOST_X11)
/// Copies the window's area of the screen (the editor is a child of it) into a 24-bit BMP and
/// returns the number of distinct colors in it (0 if nothing could be read).
size_t SaveX11WindowBmp(Display* d, Window w, int width, int height, const fs::path& file)
{
    int x = 0, y = 0;
    Window child = 0;
    XTranslateCoordinates(d, w, DefaultRootWindow(d), 0, 0, &x, &y, &child);
    XImage* img = XGetImage(d, DefaultRootWindow(d), x, y, unsigned(width), unsigned(height), AllPlanes, ZPixmap);
    if (!img) return 0;
    const int stride = (width * 3 + 3) & ~3;
    std::vector<char> pixels(size_t(stride) * size_t(height));
    std::unordered_set<unsigned long> colors;
    for (int row = 0; row < height; ++row)
    {
        char* dst = pixels.data() + size_t(height - 1 - row) * size_t(stride); // bottom-up
        for (int col = 0; col < width; ++col)
        {
            const unsigned long p = XGetPixel(img, col, row);
            colors.insert(p & 0xFFFFFF);
            dst[col * 3 + 0] = char(p & 0xFF);
            dst[col * 3 + 1] = char((p >> 8) & 0xFF);
            dst[col * 3 + 2] = char((p >> 16) & 0xFF);
        }
    }
    XDestroyImage(img);
    std::ofstream f(file, std::ios::binary);
    auto put = [&](uint32_t v, int n) {
        for (int i = 0; i < n; ++i) f.put(char((v >> (8 * i)) & 0xFF));
    };
    f.write("BM", 2);
    put(uint32_t(54 + pixels.size()), 4);
    put(0, 4);
    put(54, 4);
    put(40, 4);
    put(uint32_t(width), 4);
    put(uint32_t(height), 4);
    put(1, 2);
    put(24, 2);
    put(0, 4);
    put(uint32_t(pixels.size()), 4);
    put(2835, 4);
    put(2835, 4);
    put(0, 4);
    put(0, 4);
    f.write(pixels.data(), std::streamsize(pixels.size()));
    return f.good() ? colors.size() : 0;
}

void RunGui(const clap_plugin* plugin, double seconds, const fs::path& screenshot)
{
    const auto* gui = static_cast<const clap_plugin_gui*>(plugin->get_extension(plugin, CLAP_EXT_GUI));
    Check(gui != nullptr, "plugin has a gui extension");
    if (!gui) return;
    const auto* timer = static_cast<const clap_plugin_timer_support*>(plugin->get_extension(plugin, CLAP_EXT_TIMER_SUPPORT));
    const auto* posixFd = static_cast<const clap_plugin_posix_fd_support*>(plugin->get_extension(plugin, CLAP_EXT_POSIX_FD_SUPPORT));
    Check(timer && posixFd, "plugin has timer-support and posix-fd-support");
    Check(gui->is_api_supported(plugin, CLAP_WINDOW_API_X11, false), "gui supports x11 embedding");
    Check(gui->create(plugin, CLAP_WINDOW_API_X11, false), "gui.create");
    gui->set_scale(plugin, 1.0);
    uint32_t w = 0, h = 0;
    gui->get_size(plugin, &w, &h);
    Check(w > 0 && h > 0, "gui.get_size");
    if (g_guiWidth > 0 && g_guiHeight > 0 && gui->set_size(plugin, g_guiWidth, g_guiHeight))
    {
        w = g_guiWidth;
        h = g_guiHeight;
    }

    Display* d = XOpenDisplay(nullptr);
    Check(d != nullptr, "X display for --gui (DISPLAY; xvfb-run on a headless machine)");
    if (!d)
    {
        gui->destroy(plugin);
        return;
    }
    const Window parent = XCreateSimpleWindow(d, DefaultRootWindow(d), 0, 0, w, h, 0, 0, 0);
    XStoreName(d, parent, "scp_test_host - SampleCloud Player");
    XMapWindow(d, parent);
    XSync(d, False);
    clap_window win{CLAP_WINDOW_API_X11, {nullptr}};
    win.x11 = parent;
    Check(gui->set_parent(plugin, &win), "gui.set_parent");
    gui->show(plugin);
    Check(!g_timers.empty(), "the editor registered a timer");
    Check(!g_fds.empty(), "the editor registered its X connection");

    const auto start = std::chrono::steady_clock::now();
    const auto end = start + std::chrono::milliseconds(int(seconds * 1000));
    bool shot = screenshot.empty();
    while (std::chrono::steady_clock::now() < end)
    {
        const auto now = std::chrono::steady_clock::now();
        if (!shot && now > start + std::chrono::milliseconds(int(seconds * 500)))
        {
            shot = true;
            const size_t colors = SaveX11WindowBmp(d, parent, int(w), int(h), screenshot);
            std::printf("gui screenshot: %ux%u, %zu distinct colors\n", w, h, colors);
            Check(colors > 0, "gui screenshot saved");
            Check(colors > 32, "the editor drew its interface (more than 32 colors)");
        }
        if (g_callbackRequested.exchange(false)) plugin->on_main_thread(plugin);
        std::vector<pollfd> pfds;
        for (int fd : g_fds) pfds.push_back({fd, POLLIN, 0});
        if (poll(pfds.data(), nfds_t(pfds.size()), 5) > 0)
            for (const pollfd& p : pfds)
                if (p.revents & POLLIN) posixFd->on_fd(plugin, p.fd, CLAP_POSIX_FD_READ);
        const std::vector<HostTimer> due = g_timers; // a timer may unregister itself
        for (const HostTimer& t : due)
            if (std::chrono::steady_clock::now() >= t.next)
            {
                for (HostTimer& live : g_timers)
                    if (live.id == t.id) live.next = std::chrono::steady_clock::now() + std::chrono::milliseconds(t.periodMs);
                timer->on_timer(plugin, t.id);
            }
        while (XPending(d))
        {
            XEvent e;
            XNextEvent(d, &e);
        }
    }
    gui->hide(plugin);
    gui->destroy(plugin);
    Check(g_timers.empty() && g_fds.empty(), "the editor unregistered its timer and fd");
    XDestroyWindow(d, parent);
    XCloseDisplay(d);
    Check(true, "gui opened and closed");
}
#endif

struct Stats
{
    float peak = 0;
    double rms = 0;
};

Stats Measure(const StereoBuffer& buf, SizeInt from, SizeInt to)
{
    Stats st;
    double sum = 0;
    for (SizeInt i = from; i < to; ++i)
    {
        const float l = buf.left[size_t(i)], r = buf.right[size_t(i)];
        st.peak = std::max({st.peak, std::fabs(l), std::fabs(r)});
        sum += double(l) * l + double(r) * r;
    }
    st.rms = to > from ? std::sqrt(sum / double(2 * (to - from))) : 0.0;
    return st;
}

} // namespace

/// Command-line arguments as UTF-8 (on Windows argv is in the ANSI code page, which breaks paths
/// with characters outside it).
std::vector<std::string> Utf8Args(int argc, char** argv)
{
    std::vector<std::string> out;
#if defined(_WIN32)
    (void)argv;
    int n = 0;
    LPWSTR* wargs = CommandLineToArgvW(GetCommandLineW(), &n);
    for (int i = 0; i < n; ++i)
    {
        const int len = WideCharToMultiByte(CP_UTF8, 0, wargs[i], -1, nullptr, 0, nullptr, nullptr);
        std::string a(size_t(len > 0 ? len - 1 : 0), '\0');
        if (len > 1) WideCharToMultiByte(CP_UTF8, 0, wargs[i], -1, a.data(), len, nullptr, nullptr);
        out.push_back(std::move(a));
    }
    LocalFree(wargs);
#else
    for (int i = 0; i < argc; ++i) out.emplace_back(argv[i]);
#endif
    return out;
}

int main(int argcRaw, char** argvRaw)
{
    const std::vector<std::string> args = Utf8Args(argcRaw, argvRaw);
    const int argc = int(args.size());
    auto argv = [&](int i) { return args[size_t(i)].c_str(); };
    if (argc < 2)
    {
        std::printf("usage: scp_test_host <plugin.clap> [--sfz file.sfz] [--out render.wav] [--gui seconds [--screenshot gui.bmp] [--gui-size WxH]]\n");
        return 2;
    }
    const fs::path clapPath = fs::u8path(argv(1));
    fs::path sfzPath, outPath = fs::current_path() / "scp_test_render.wav";
    double guiSeconds = -1;
    fs::path screenshot;
    for (int i = 2; i < argc; ++i)
    {
        const std::string a = argv(i);
        if (a == "--sfz" && i + 1 < argc) sfzPath = fs::u8path(argv(++i));
        else if (a == "--out" && i + 1 < argc) outPath = fs::u8path(argv(++i));
        else if (a == "--gui" && i + 1 < argc) guiSeconds = std::atof(argv(++i));
        else if (a == "--screenshot" && i + 1 < argc) screenshot = fs::u8path(argv(++i));
        else if (a == "--gui-size" && i + 1 < argc)
        {
            // WxH
            char* end = nullptr;
            const char* s = argv(++i);
            g_guiWidth = uint32_t(std::strtoul(s, &end, 10));
            g_guiHeight = end && *end == 'x' ? uint32_t(std::strtoul(end + 1, nullptr, 10)) : 0;
        }
    }
    outPath = fs::absolute(outPath);
    if (sfzPath.empty()) sfzPath = WriteTestInstrument(outPath.parent_path() / "scp_test_instrument");
    sfzPath = fs::absolute(sfzPath);
    std::printf("plugin: %s\nsfz:    %s\nout:    %s\n", clapPath.u8string().c_str(), sfzPath.u8string().c_str(), outPath.u8string().c_str());

    Module mod;
    Check(mod.Load(clapPath), "load module and find clap_entry");
    if (!mod.entry) return 1;
    Check(mod.entry->init(clapPath.u8string().c_str()), "clap_entry.init");
    const auto* factory = static_cast<const clap_plugin_factory*>(mod.entry->get_factory(CLAP_PLUGIN_FACTORY_ID));
    Check(factory && factory->get_plugin_count(factory) == 1, "factory has one plugin");
    if (!factory) return 1;
    const clap_plugin_descriptor* desc = factory->get_plugin_descriptor(factory, 0);
    std::printf("descriptor: %s / %s %s by %s\n", desc->id, desc->name, desc->version, desc->vendor);

    const clap_plugin* plugin = factory->create_plugin(factory, &kHost, desc->id);
    Check(plugin && plugin->init(plugin), "create_plugin + init");
    if (!plugin) return 1;

    const auto* ports = static_cast<const clap_plugin_audio_ports*>(plugin->get_extension(plugin, CLAP_EXT_AUDIO_PORTS));
    const auto* notePorts = static_cast<const clap_plugin_note_ports*>(plugin->get_extension(plugin, CLAP_EXT_NOTE_PORTS));
    const auto* state = static_cast<const clap_plugin_state*>(plugin->get_extension(plugin, CLAP_EXT_STATE));
    const auto* params = static_cast<const clap_plugin_params*>(plugin->get_extension(plugin, CLAP_EXT_PARAMS));
    const auto* render = static_cast<const clap_plugin_render*>(plugin->get_extension(plugin, CLAP_EXT_RENDER));
    Check(ports && ports->count(plugin, false) == 1 && ports->count(plugin, true) == 0, "one audio output port");
    Check(notePorts && notePorts->count(plugin, true) == 1, "one note input port");
    Check(state && params && render, "state, params and render extensions");
    if (!state || !params || !render) return 1;

    clap_param_info pinfo{};
    const uint32_t nParams = params->count(plugin);
    Check(nParams >= 19 && params->get_info(plugin, 0, &pinfo) && std::strcmp(pinfo.name, "Volume") == 0, "Volume is the first parameter");
    char text[64] = {};
    params->value_to_text(plugin, pinfo.id, -6.0, text, sizeof(text));
    std::printf("param %u '%s' [%g..%g] default %g, -6 -> '%s'\n", pinfo.id, pinfo.name, pinfo.min_value, pinfo.max_value, pinfo.default_value, text);
    for (uint32_t i = 1; i < nParams; ++i)
    {
        clap_param_info info{};
        if (!params->get_info(plugin, i, &info)) continue;
        char t[64] = {};
        params->value_to_text(plugin, info.id, info.default_value, t, sizeof(t));
        double back = -1;
        const bool parsed = params->text_to_value(plugin, info.id, t, &back);
        std::printf("param %u '%s' (%s) default '%s'\n", info.id, info.name, info.module, t);
        // the text shown for a value reads back as (nearly) the same value
        Check(parsed && std::fabs(back - info.default_value) <= 0.01 * (info.max_value - info.min_value), "parameter text round trip");
    }

    // Load the instrument the way a saved project does.
    render->set(plugin, CLAP_RENDER_OFFLINE);
    MemStream st;
    // SCP_TEST_ASSET: a real sample.cloud id, to see the editor's display with its catalog entry
#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(disable : 4996) // getenv: read once, not kept
#endif
    const char* envAsset = std::getenv("SCP_TEST_ASSET");
#ifdef _MSC_VER
#pragma warning(pop)
#endif
    const std::string testAsset = envAsset && *envAsset ? envAsset : "ast_test_round_trip";
    st.data = "SampleCloudPlayer 1\npath=" + sfzPath.u8string() + "\nvolume=0\nasset=" + testAsset + "\n";
    Check(state->load(plugin, &st.in), "state.load with the SFZ path");

    Check(plugin->activate(plugin, kSampleRate, 1, kBlock), "activate");
    Check(plugin->start_processing(plugin), "start_processing");

    // Score: C4, E4, G4 one after another, then a C major chord; then mute via the parameter.
    struct NoteEv
    {
        double t;
        bool on;
        int key;
    };
    const std::vector<NoteEv> score = {{0.00, true, 60}, {0.45, false, 60}, {0.50, true, 64}, {0.95, false, 64}, {1.00, true, 67},
                                       {1.45, false, 67}, {1.60, true, 60}, {1.60, true, 64}, {1.60, true, 67}, {2.60, false, 60},
                                       {2.60, false, 64}, {2.60, false, 67}, {3.20, true, 69}};
    const double muteAt = 3.60; // Volume -> minimum (silence) while A4 still sounds
    const double total = 4.4;
    const SizeInt frames = SizeInt(total * kSampleRate);

    StereoBuffer out(frames);
    std::vector<float> l(kBlock), r(kBlock);
    float* chans[2] = {l.data(), r.data()};
    clap_audio_buffer outBuf{};
    outBuf.data32 = chans;
    outBuf.channel_count = 2;

    EventList events;
    size_t nextNote = 0;
    bool muted = false;
    for (SizeInt pos = 0; pos < frames; pos += kBlock)
    {
        const uint32_t n = uint32_t(std::min<SizeInt>(kBlock, frames - pos));
        events.Clear();
        for (; nextNote < score.size() && SizeInt(score[nextNote].t * kSampleRate) < pos + n; ++nextNote)
        {
            const auto& e = score[nextNote];
            const uint32_t at = uint32_t(std::max<SizeInt>(0, SizeInt(e.t * kSampleRate) - pos));
            const clap_event_note note = MakeNote(uint16_t(e.on ? CLAP_EVENT_NOTE_ON : CLAP_EVENT_NOTE_OFF), at, int16_t(e.key), e.on ? 0.8 : 0.0);
            events.Add(&note.header);
        }
        if (!muted && SizeInt(muteAt * kSampleRate) < pos + n)
        {
            muted = true;
            const clap_event_param_value pv = MakeParam(pinfo.id, pinfo.min_value);
            events.Add(&pv.header);
        }

        clap_process pr{};
        pr.steady_time = pos;
        pr.frames_count = n;
        pr.audio_outputs = &outBuf;
        pr.audio_outputs_count = 1;
        pr.in_events = &events.in;
        pr.out_events = &kOutEvents;
        if (plugin->process(plugin, &pr) != CLAP_PROCESS_CONTINUE)
        {
            Check(false, "process returned an error");
            break;
        }
        std::memcpy(out.left.data() + pos, l.data(), n * sizeof(float));
        std::memcpy(out.right.data() + pos, r.data(), n * sizeof(float));
    }

    const Stats all = Measure(out, 0, SizeInt(muteAt * kSampleRate));
    const Stats firstNote = Measure(out, 0, SizeInt(0.4 * kSampleRate));
    const Stats chord = Measure(out, SizeInt(1.7 * kSampleRate), SizeInt(2.5 * kSampleRate));
    const Stats afterMute = Measure(out, SizeInt((muteAt + 0.05) * kSampleRate), frames);
    std::printf("peak %.3f, rms %.4f | first note rms %.4f | chord rms %.4f | after mute peak %.6f\n", all.peak, all.rms, firstNote.rms,
                chord.rms, afterMute.peak);
    Check(all.peak > 0.01f, "rendered notes are not silent");
    Check(firstNote.rms > 0.005, "the first note sounds from sample 0 (state loaded before rendering)");
    Check(chord.rms > firstNote.rms * 0.9, "the chord is at least as loud as one note");
    Check(all.peak < 4.0f, "no blow-up");
    Check(afterMute.peak < 1e-4f, "Volume at minimum mutes the output");

    Check(WriteWav(outPath, {&out.left, &out.right}, int(kSampleRate), 24), "WAV written");

    // State round trip.
    MemStream saved;
    Check(state->save(plugin, &saved.out), "state.save");
    Check(saved.data.find(sfzPath.u8string()) != std::string::npos, "saved state contains the SFZ path");
    Check(saved.data.find("asset=" + testAsset) != std::string::npos, "saved state keeps the sample.cloud asset id");
    Check(saved.data.find("\nreverb_mix=") != std::string::npos && saved.data.find("\nenv_attack=") != std::string::npos,
          "saved state has the effect and envelope parameters");
    double vol = 0;
    params->get_value(plugin, pinfo.id, &vol);
    Check(std::fabs(vol - pinfo.min_value) < 1e-9, "Volume parameter follows the automation event");

    using namespace scp; // parameter ids
    // More passes: one note (A4, 0 .. 0.4 s) with parameter changes sent before it; `also` keys go
    // down after it, and up at the times given (0.4 s if none).
    struct Extra
    {
        int16_t key;
        double off;
    };
    auto renderNote = [&](const std::vector<std::pair<clap_id, double>>& changes, double seconds, double velocity = 0.8,
                          const std::vector<Extra>& also = {}) {
        const SizeInt len = SizeInt(seconds * kSampleRate);
        StereoBuffer buf(len);
        bool sent = false, off = false;
        std::vector<bool> extraOff(also.size(), false);
        for (SizeInt pos = 0; pos < len; pos += kBlock)
        {
            const uint32_t n = uint32_t(std::min<SizeInt>(kBlock, len - pos));
            events.Clear();
            std::vector<clap_event_param_value> pvs;
            if (!sent)
            {
                const clap_event_note choke = MakeNote(CLAP_EVENT_NOTE_CHOKE, 0, -1, 0.0); // the A4 left held above
                events.Add(&choke.header);
                for (const auto& [id, value] : changes) pvs.push_back(MakeParam(id, value));
                for (const auto& pv : pvs) events.Add(&pv.header);
                const clap_event_note on = MakeNote(CLAP_EVENT_NOTE_ON, 0, 69, velocity);
                events.Add(&on.header);
                for (const Extra& e : also)
                {
                    const clap_event_note more = MakeNote(CLAP_EVENT_NOTE_ON, 0, e.key, velocity);
                    events.Add(&more.header);
                }
                sent = true;
            }
            for (size_t i = 0; i < also.size(); ++i)
                if (!extraOff[i] && SizeInt((also[i].off > 0 ? also[i].off : 0.4) * kSampleRate) < pos + n)
                {
                    const SizeInt t = SizeInt((also[i].off > 0 ? also[i].off : 0.4) * kSampleRate);
                    const clap_event_note up = MakeNote(CLAP_EVENT_NOTE_OFF, uint32_t(t - pos), also[i].key, 0.0);
                    events.Add(&up.header);
                    extraOff[i] = true;
                }
            if (!off && SizeInt(0.4 * kSampleRate) < pos + n)
            {
                const clap_event_note note = MakeNote(CLAP_EVENT_NOTE_OFF, uint32_t(SizeInt(0.4 * kSampleRate) - pos), 69, 0.0);
                events.Add(&note.header);
                off = true;
            }
            clap_process pr{};
            pr.steady_time = pos;
            pr.frames_count = n;
            pr.audio_outputs = &outBuf;
            pr.audio_outputs_count = 1;
            pr.in_events = &events.in;
            pr.out_events = &kOutEvents;
            plugin->process(plugin, &pr);
            std::memcpy(buf.left.data() + pos, l.data(), n * sizeof(float));
            std::memcpy(buf.right.data() + pos, r.data(), n * sizeof(float));
        }
        return buf;
    };
    auto finite = [](const StereoBuffer& b) {
        for (size_t i = 0; i < b.left.size(); ++i)
            if (!std::isfinite(b.left[i]) || !std::isfinite(b.right[i])) return false;
        return true;
    };
    auto at = [](double t) { return SizeInt(t * kSampleRate); };

    // The custom envelope replaces the instrument's: no sustain, a 5 ms decay -> silent while held.
    const StereoBuffer env = renderNote({{kParamVolume, 0.0}, {kParamEnvMode, 1}, {kParamAttack, 0.0}, {kParamDecay, 0.0}, {kParamSustain, 0.0}}, 0.6);
    const Stats envHeld = Measure(env, at(0.15), at(0.38));
    std::printf("custom envelope, sustain 0: held note peak %.6f\n", envHeld.peak);
    Check(envHeld.peak < 1e-3f, "a custom envelope with no sustain silences a held note");

    // Effects: filter, chorus, delay and reverb on, panned hard left. The instrument's own release
    // (0.25 s) is over by 1.2 s; what sounds then is the delay and the reverb.
    const StereoBuffer fx = renderNote({{kParamEnvMode, 0},
                                        {kParamFilterType, 1},
                                        {kParamCutoff, 0.6},
                                        {kParamResonance, 0.5},
                                        {kParamChorusMix, 0.5},
                                        {kParamDelayMix, 0.4},
                                        {kParamReverbMix, 0.5},
                                        {kParamPan, -1.0}},
                                       2.5);
    const Stats fxNote = Measure(fx, at(0.05), at(0.4));
    const Stats fxTail = Measure(fx, at(1.2), at(2.5));
    float rightPeak = 0;
    for (size_t i = size_t(at(0.05)); i < fx.right.size(); ++i) rightPeak = std::max(rightPeak, std::fabs(fx.right[i])); // after the pan's ramp
    std::printf("effects: note rms %.4f peak %.3f, tail rms %.5f, right channel peak %.6f\n", fxNote.rms, fxNote.peak, fxTail.rms, rightPeak);
    Check(finite(env) && finite(fx), "effects output is finite");
    Check(fxNote.rms > 0.005 && fxNote.peak < 4.0f, "effects: the note sounds, no blow-up");
    Check(fxTail.rms > 1e-4, "delay and reverb ring on after the note");
    Check(rightPeak < 1e-6f, "pan hard left silences the right channel");

    // The reverb alone (mix 1) at its largest size: a held sine builds up in the 10 s tail, but stays
    // under twice the dry level (it was 6.6x before the wet gain came down to a quarter).
    const StereoBuffer dryNote = renderNote({{kParamFilterType, 0}, {kParamChorusMix, 0}, {kParamDelayMix, 0}, {kParamReverbMix, 0}, {kParamPan, 0}}, 1.5);
    const StereoBuffer wetNote = renderNote({{kParamReverbMix, 1.0}, {kParamReverbSize, 1.0}}, 1.5);
    const float dryPeak = Measure(dryNote, at(0.05), at(1.5)).peak, wetPeak = Measure(wetNote, at(0.05), at(1.5)).peak;
    std::printf("reverb alone, size 1: peak %.3f, dry %.3f (x%.2f)\n", wetPeak, dryPeak, dryPeak > 0 ? wetPeak / dryPeak : 0.0f);
    Check(dryPeak > 0.005f && wetPeak < dryPeak * 2.0f, "the reverb alone stays near the dry level");

    // The velocity curve: a soft hit (0.3) comes out louder on the soft curve, quieter on the hard one.
    const auto noteRms = [&](const StereoBuffer& b) { return Measure(b, at(0.05), at(0.38)).rms; };
    const double softLinear = noteRms(renderNote({{kParamReverbMix, 0}, {kParamVelCurve, 0}}, 0.5, 0.3));
    const double softSoft = noteRms(renderNote({{kParamVelCurve, -1}}, 0.5, 0.3));
    const double softHard = noteRms(renderNote({{kParamVelCurve, 1}}, 0.5, 0.3));
    std::printf("velocity 0.3: rms linear %.4f, soft curve %.4f, hard curve %.4f\n", softLinear, softSoft, softHard);
    Check(softSoft > softLinear * 1.3 && softHard < softLinear * 0.7, "the velocity curve lifts or lowers soft hits");

    // Mono: a chord plays one note; letting go of the last key brings back the one still held.
    const double one = noteRms(renderNote({{kParamVelCurve, 0}, {kParamPlayMode, 0}}, 0.5));
    const double polyChord = noteRms(renderNote({}, 0.5, 0.8, {{73, 0}, {76, 0}}));
    const double monoChord = noteRms(renderNote({{kParamPlayMode, 1}}, 0.5, 0.8, {{73, 0}, {76, 0}}));
    const StereoBuffer back = renderNote({}, 0.6, 0.8, {{76, 0.15}});
    const double backRms = Measure(back, at(0.25), at(0.38)).rms;
    std::printf("one note rms %.4f, chord poly %.4f, mono %.4f, after letting go of the top key %.4f\n", one, polyChord, monoChord, backRms);
    Check(polyChord > one * 1.3 && monoChord < one * 1.15, "mono plays one note of a chord");
    Check(backRms > one * 0.3, "mono brings back the key still held");
    renderNote({{kParamPlayMode, 0}}, 0.1);

    // MIDI learn, as a project saves it: CC 20 moves the reverb mix, CC 21 the pan (64 = centre).
    {
        MemStream learnt;
        Check(state->save(plugin, &learnt.out), "state.save before MIDI learn");
        learnt.data += "midi_cc_20=reverb_mix\nmidi_cc_21=pan\nmidi_cc_123=volume\n"
                       "midi_cc_73=filter_resonance relative\nmidi_cc_74=delay_mix relative64\nmidi_cc_75=play_mode relative\n";
        Check(state->load(plugin, &learnt.in), "state.load with MIDI learn");
        auto sendCc = [&](std::initializer_list<std::array<uint8_t, 2>> ccs) {
            events.Clear();
            std::vector<clap_event_midi> ms;
            for (const auto& cc : ccs)
            {
                clap_event_midi m{};
                m.header = {sizeof(m), 0, CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_MIDI, 0};
                m.data[0] = 0xB0;
                m.data[1] = cc[0];
                m.data[2] = cc[1];
                ms.push_back(m);
            }
            for (const auto& m : ms) events.Add(&m.header);
            clap_process pr{};
            pr.frames_count = kBlock;
            pr.audio_outputs = &outBuf;
            pr.audio_outputs_count = 1;
            pr.in_events = &events.in;
            pr.out_events = &kOutEvents;
            const int before = g_outEvents;
            plugin->process(plugin, &pr);
            return g_outEvents - before;
        };
        const int told = sendCc({{20, 127}, {21, 64}});
        double mix = 0, pan = 1, volume = 0;
        params->get_value(plugin, kParamReverbMix, &mix);
        params->get_value(plugin, kParamPan, &pan);
        std::printf("MIDI learn: CC 20 = 127 -> reverb mix %.3f, CC 21 = 64 -> pan %.3f, %d events to the host\n", mix, pan, told);
        Check(std::fabs(mix - 1.0) < 1e-9 && std::fabs(pan) < 1e-9, "learnt controllers move their parameters");
        Check(told >= 2, "the host hears about parameters a controller moved");
        sendCc({{21, 0}});
        params->get_value(plugin, kParamPan, &pan);
        Check(std::fabs(pan + 1.0) < 1e-9, "CC 0 turns a two-sided parameter fully down");
        params->get_value(plugin, kParamVolume, &volume);
        sendCc({{123, 127}});
        double volumeAfter = 0;
        params->get_value(plugin, kParamVolume, &volumeAfter);
        Check(volume == volumeAfter, "channel mode messages (all notes off) cannot be learnt");
        // Endless encoders send steps: 1 up and 127 down (two's complement, Ableton Push in User
        // mode), or around 64. A step is 1/200 of the travel, like a pixel of a knob drag.
        double res0 = 0, res1 = 0, res2 = 0, delay0 = 0, delay1 = 0, mode = 0;
        params->get_value(plugin, kParamResonance, &res0);
        sendCc({{73, 1}, {73, 1}, {73, 1}, {73, 1}, {73, 1}, {73, 1}, {73, 1}, {73, 1}, {73, 1}, {73, 1}});
        params->get_value(plugin, kParamResonance, &res1);
        sendCc({{73, 127}, {73, 127}, {73, 126}});
        params->get_value(plugin, kParamResonance, &res2);
        params->get_value(plugin, kParamDelayMix, &delay0);
        sendCc({{74, 66}, {74, 63}});
        params->get_value(plugin, kParamDelayMix, &delay1);
        std::printf("relative: resonance %.3f -> +10 steps %.3f -> -4 steps %.3f; delay mix %.3f -> +2 -1 steps %.3f\n", res0, res1, res2, delay0, delay1);
        Check(std::fabs(res1 - (res0 + 0.05)) < 1e-6 && std::fabs(res2 - (res1 - 0.02)) < 1e-6, "a relative controller steps its parameter up and down");
        Check(std::fabs(delay1 - (delay0 + 0.005)) < 1e-6, "a relative controller around 64 steps its parameter");
        sendCc({{75, 1}, {75, 2}, {75, 2}});
        params->get_value(plugin, kParamPlayMode, &mode);
        Check(mode == 0.0, "a switch does not move on fewer steps than a choice takes");
        sendCc({{75, 1}});
        params->get_value(plugin, kParamPlayMode, &mode);
        Check(mode == 1.0, "six steps of an encoder move a switch to the next choice");
        sendCc({{75, 127}, {75, 127}, {75, 127}, {75, 127}, {75, 127}, {75, 127}});
        params->get_value(plugin, kParamPlayMode, &mode);
        Check(mode == 0.0, "and back");
        MemStream again;
        Check(state->save(plugin, &again.out), "state.save with MIDI learn");
        Check(again.data.find("\nmidi_cc_20=reverb_mix\n") != std::string::npos && again.data.find("\nmidi_cc_21=pan\n") != std::string::npos &&
                  again.data.find("midi_cc_123") == std::string::npos && again.data.find("\nmidi_cc_73=filter_resonance relative\n") != std::string::npos &&
                  again.data.find("\nmidi_cc_74=delay_mix relative64\n") != std::string::npos,
              "the project keeps what was learnt, and how each controller sends");
        renderNote({{kParamReverbMix, 0}, {kParamPan, 0}}, 0.1);
    }

    // SCP_TEST_PARAMS="8=0.6;12=0.4": parameters (CLAP ids, plain values) set before the editor
    // opens, for screenshots with the sections in use
#pragma warning(suppress : 4996) // getenv: read once, not kept
    if (const char* envParams = std::getenv("SCP_TEST_PARAMS"))
    {
        std::vector<std::pair<clap_id, double>> changes;
        std::string list = envParams;
        for (size_t start = 0; start < list.size();)
        {
            size_t end = list.find(';', start);
            if (end == std::string::npos) end = list.size();
            const std::string item = list.substr(start, end - start);
            const size_t eq = item.find('=');
            if (eq != std::string::npos) changes.push_back({clap_id(std::atoi(item.c_str())), std::atof(item.c_str() + eq + 1)});
            start = end + 1;
        }
        renderNote(changes, 0.1);
    }

    plugin->stop_processing(plugin);
    plugin->deactivate(plugin);

#if defined(_WIN32)
    if (guiSeconds >= 0) RunGui(plugin, guiSeconds, screenshot);
#elif defined(SCP_TEST_HOST_X11)
    if (guiSeconds >= 0)
        RunGui(plugin, guiSeconds, screenshot);
    else if (const auto* gui = static_cast<const clap_plugin_gui*>(plugin->get_extension(plugin, CLAP_EXT_GUI)))
    {
        // No window without --gui (it needs an X display): check that the editor is built in.
        Check(gui->is_api_supported(plugin, CLAP_WINDOW_API_X11, false), "gui supports x11 embedding");
        Check(gui->create(plugin, CLAP_WINDOW_API_X11, false), "gui.create");
        uint32_t w = 0, h = 0;
        Check(gui->get_size(plugin, &w, &h) && w > 0 && h > 0, "gui.get_size");
        gui->destroy(plugin);
    }
    else
        Check(false, "plugin has a gui extension");
#elif defined(__APPLE__)
    // No window here: check that the editor is built in (cocoa) and that create/destroy work.
    if (const auto* gui = static_cast<const clap_plugin_gui*>(plugin->get_extension(plugin, CLAP_EXT_GUI)))
    {
        Check(gui->is_api_supported(plugin, CLAP_WINDOW_API_COCOA, false), "gui supports cocoa embedding");
        Check(gui->create(plugin, CLAP_WINDOW_API_COCOA, false), "gui.create");
        uint32_t w = 0, h = 0;
        Check(gui->get_size(plugin, &w, &h) && w > 0 && h > 0, "gui.get_size");
        gui->destroy(plugin);
    }
    else
        Check(false, "plugin has a gui extension");
#endif

    plugin->destroy(plugin);
    mod.entry->deinit();
    mod.Unload();

    std::printf("%s (%d failure%s)\n", g_failures ? "FAILED" : "PASSED", g_failures, g_failures == 1 ? "" : "s");
    return g_failures ? 1 : 0;
}
