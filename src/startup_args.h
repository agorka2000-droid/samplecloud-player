#pragma once
// The instrument named on the standalone app's command line:
//   "SampleCloud Player" path/to/piano.sfz   a file (relative to the current folder or absolute)
//   "SampleCloud Player" "Grand Piano"       a name, looked up in the downloads folder and the
//                                            folders with instruments

#include <string>
#include <vector>

namespace scp
{

/// The arguments the process was started with, UTF-8, the program itself first.
std::vector<std::string> ProcessArguments();

struct StartupPatch
{
    std::string path; ///< the .sfz to load, UTF-8; empty when none was asked for or found
    std::string note; ///< why an instrument that was asked for is not loaded
};

/// The first argument that is not an option (-x) or a link (scheme://), as a file or a name.
/// A name matches a .sfz file name without the extension: exactly (case aside) before a part of it.
StartupPatch FindStartupPatch(const std::vector<std::string>& args, const std::vector<std::string>& roots);

} // namespace scp
