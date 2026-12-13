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

/// Keys one sample is stretched over (the note regions with that key range), for the lines over
/// the keyboard.
struct KeySpan
{
    int lo = 0, hi = 0;
    int root = -1; ///< the key it was recorded on (pitch_keycenter), -1 if none in the range
    int row = 0;   ///< spans that overlap go on rows of their own
};

struct KeyMap
{
    std::array<KeyInfo, 128> keys;
    std::vector<KeySpan> spans; ///< sorted by key
    int spanRows = 0;           ///< at most kMaxSpanRows
    static constexpr int kMaxSpanRows = 3;
    int lowest = -1, highest = -1; ///< the keys that sound or switch; -1 if none
    int maxLayers = 0;
    bool Empty() const { return lowest < 0; }
};

/// The loaded program as the Mapping page shows it.
struct ProgramMap
{
    std::vector<sfz::Sfizz::RegionSummary> regions;
    std::vector<sfz::Sfizz::SourceBlock> blocks;
    std::vector<std::string> files; ///< the files the blocks come from (UTF-8), in reading order
    std::vector<std::string> missingSamples; ///< samples (as RegionSummary::sample) not found on disk, sorted
};

/// What regions on the same keys and velocities take turns by, or are switched by: the Mapping
/// page shows one choice of each at a time.
struct LayerAxes
{
    struct Articulation
    {
        int lo = -1, hi = -1; ///< sw_last key (range)
        std::string label;    ///< sw_label; empty if none
    };
    std::vector<Articulation> articulations;      ///< sorted by key
    int roundRobins = 0;                          ///< the longest seq_length (0: none)
    std::vector<std::pair<float, float>> randoms; ///< lorand..hirand slices, sorted (empty: none)
    bool releases = false;                        ///< there are release-trigger regions
};
LayerAxes AnalyzeLayers(const std::vector<sfz::Sfizz::RegionSummary>& regions);

/// The choice the Mapping page shows: -1 = every one.
struct LayerChoice
{
    int articulation = -1; ///< index into LayerAxes::articulations
    int round = -1;        ///< 0-based round of the round robin
    int random = -1;       ///< index into LayerAxes::randoms
    bool releases = false; ///< release-trigger regions instead of the note ones
};
/// Whether a region sounds in that choice.
bool RegionInChoice(const sfz::Sfizz::RegionSummary& r, const LayerAxes& axes, const LayerChoice& c);

KeyMap BuildKeyMap(const std::vector<sfz::Sfizz::RegionSummary>& regions,
                   const std::vector<std::pair<int, std::string>>& keyLabels);

} // namespace scp
