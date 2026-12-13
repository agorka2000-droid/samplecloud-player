#include "startup_args.h"

#include "local_scan.h"

#include <samplecloud/paths.h>

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <shellapi.h>
#elif defined(__APPLE__)
#include <crt_externs.h>
#endif

namespace fs = std::filesystem;
namespace sc = samplecloud;

namespace scp
{

std::vector<std::string> ProcessArguments()
{
    std::vector<std::string> args;
#if defined(_WIN32)
    int argc = 0;
    if (wchar_t** argv = ::CommandLineToArgvW(::GetCommandLineW(), &argc))
    {
        for (int i = 0; i < argc; ++i) args.push_back(sc::PathToUtf8(fs::path(argv[i])));
        ::LocalFree(argv);
    }
#elif defined(__APPLE__)
    const int argc = *_NSGetArgc();
    char** argv = *_NSGetArgv();
    for (int i = 0; i < argc && argv[i]; ++i) args.emplace_back(argv[i]);
#else
    // NUL-separated
    std::ifstream in("/proc/self/cmdline", std::ios::binary);
    std::string arg;
    while (std::getline(in, arg, '\0')) args.push_back(arg);
#endif
    return args;
}

namespace
{
std::string Lower(std::string s)
{
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    return s;
}

bool EndsWithSfz(const std::string& s) { return s.size() > 4 && Lower(s.substr(s.size() - 4)) == ".sfz"; }

/// The .sfz under the roots whose name is the wanted one, or failing that contains it (the shortest).
std::string FindByName(const std::string& wanted, const std::vector<std::string>& roots)
{
    const std::string want = Lower(wanted);
    std::string partial, partialName;
    size_t seen = 0;
    for (const std::string& rootUtf8 : roots)
    {
        std::error_code ec;
        fs::recursive_directory_iterator it(sc::PathFromUtf8(rootUtf8), fs::directory_options::skip_permission_denied, ec), end;
        for (; !ec && it != end && seen < LocalScan::kMaxEntries; it.increment(ec))
        {
            ++seen;
            std::error_code fec;
            if (!it->is_regular_file(fec) || Lower(it->path().extension().string()) != ".sfz") continue;
            const std::string name = Lower(sc::PathToUtf8(it->path().stem()));
            if (name == want) return sc::PathToUtf8(it->path());
            if (name.find(want) != std::string::npos && (partial.empty() || name.size() < partialName.size()))
            {
                partial = sc::PathToUtf8(it->path());
                partialName = name;
            }
        }
    }
    return partial;
}
} // namespace

StartupPatch FindStartupPatch(const std::vector<std::string>& args, const std::vector<std::string>& roots)
{
    StartupPatch out;
    for (size_t i = 1; i < args.size(); ++i)
    {
        const std::string& arg = args[i];
        if (arg.empty() || arg[0] == '-' || arg.find("://") != std::string::npos) continue;

        // a file
        std::error_code ec;
        const fs::path asPath = fs::absolute(sc::PathFromUtf8(arg), ec);
        if (!ec && fs::is_regular_file(asPath, ec))
        {
            if (EndsWithSfz(arg))
                out.path = sc::PathToUtf8(asPath.lexically_normal());
            else
                out.note = "Not an .sfz file: " + arg;
            return out;
        }
        if (arg.find('/') != std::string::npos || arg.find('\\') != std::string::npos)
        {
            out.note = "No such file: " + arg;
            return out;
        }

        // a name
        const std::string name = EndsWithSfz(arg) ? arg.substr(0, arg.size() - 4) : arg;
        out.path = FindByName(name, roots);
        if (out.path.empty())
            out.note = "No instrument named \"" + name + "\" in the downloads folder or the folders with instruments";
        return out;
    }
    return out;
}

} // namespace scp
