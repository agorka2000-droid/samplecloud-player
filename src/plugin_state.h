#pragma once
// Plugin state as saved by the host (CLAP state extension): a small UTF-8 text block
//
//   SampleCloudPlayer 1
//   path=C:\Samples\Piano\piano.sfz
//   asset=ast_01...          (sample.cloud asset the program came from; absent for local files)
//   volume=-3.5              (parameters by their ParamSpec key: volume, pan, env_attack, ...)
//   reverb_mix=0.180000
//   midi_cc_74=filter_cutoff (MIDI learn: controller 74 moves the cutoff)
//   midi_cc_71=reverb_mix relative (an endless encoder: relative or relative64, see CcMode)
//
// Unknown keys are ignored so newer versions can add fields.

#include <string>
#include <utility>
#include <vector>

namespace scp
{

struct PluginState
{
    std::string sfzPath; ///< UTF-8
    std::string assetId; ///< sample.cloud asset id, empty for local files
    /// Every other key with a number: the parameters, by key.
    std::vector<std::pair<std::string, double>> params;
    /// MIDI learn: controller number -> parameter key, then a space and the CcMode key if not absolute.
    std::vector<std::pair<int, std::string>> midiCc;
    /// Zone edits of the instrument (SampleEdit::Serialize), one "edit=" line each.
    std::vector<std::string> edits;
};

std::string SerializeState(const PluginState& s);
/// Returns false when the text is not a SampleCloud Player state.
bool ParseState(const std::string& text, PluginState& out);

} // namespace scp
