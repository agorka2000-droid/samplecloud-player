#pragma once
// Plugin state as saved by the host (CLAP state extension): a small UTF-8 text block
//
//   SampleCloudPlayer 1
//   path=C:\Samples\Piano\piano.sfz
//   volume=-3.5
//   asset=ast_01...          (sample.cloud asset the program came from; absent for local files)
//
// Unknown keys are ignored so newer versions can add fields.

#include <string>

namespace scp
{

struct PluginState
{
    std::string sfzPath; ///< UTF-8
    double volumeDb = 0.0;
    std::string assetId; ///< sample.cloud asset id, empty for local files
};

std::string SerializeState(const PluginState& s);
/// Returns false when the text is not a SampleCloud Player state.
bool ParseState(const std::string& text, PluginState& out);

} // namespace scp
