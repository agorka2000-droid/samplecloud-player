#pragma once
// KeyMap: what each MIDI key does in the loaded program, for the editor's keyboard: whether it
// sounds, whether a sample was recorded on it or a neighbour's sample is stretched to it, how many
// velocity layers and round robins it has, and which keys are keyswitches.

#include <sfizz.hpp>

#include <array>
#include <string>
#include <vector>

namespace scp
{

struct KeyInfo
{
    int regions = 0;        ///< note regions that cover the key (release triggers left out)
    int samples = 0;        ///< different samples among them
    int velocityLayers = 0; ///< different velocity ranges
    int roundRobins = 0;    ///< the most alternatives one velocity has (seq_length, lorand/hirand)
    bool ownSample = false; ///< a sample was recorded on this key (its pitch_keycenter), or the
                            ///< key is mapped on its own (a drum kit)
    bool releaseSamples = false;
    bool keyswitch = false;
    std::string keyswitchLabel;
    std::string label;                    ///< label_key
    std::vector<std::string> sampleNames; ///< a few, for the tooltip
};

struct KeyMap
{
    std::array<KeyInfo, 128> keys;
    int lowest = -1, highest = -1; ///< the keys that sound or switch; -1 if none
    int maxLayers = 0;
    bool Empty() const { return lowest < 0; }
};

KeyMap BuildKeyMap(const std::vector<sfz::Sfizz::RegionSummary>& regions,
                   const std::vector<std::pair<int, std::string>>& keyLabels);

} // namespace scp
