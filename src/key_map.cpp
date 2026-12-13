#include "key_map.h"

#include <algorithm>
#include <map>
#include <set>
#include <utility>

namespace scp
{

namespace
{
std::string BaseName(const std::string& path)
{
    const size_t slash = path.find_last_of("/\\");
    return slash == std::string::npos ? path : path.substr(slash + 1);
}

/// Velocity ranges as integer MIDI velocities, so 0.4999 and 0.5 do not count as two layers.
std::pair<int, int> VelRange(const sfz::Sfizz::RegionSummary& r)
{
    return {int(r.loVel * 127.0f + 0.5f), int(r.hiVel * 127.0f + 0.5f)};
}
} // namespace

KeyMap BuildKeyMap(const std::vector<sfz::Sfizz::RegionSummary>& regions, const std::vector<std::pair<int, std::string>>& keyLabels)
{
    KeyMap map;
    struct Acc
    {
        std::set<std::string> samples;
        std::set<std::pair<int, int>> velocities;
        std::map<std::pair<int, int>, std::set<std::pair<int, int>>> alternativesPerVelocity;
        std::map<std::pair<int, int>, int> seqPerVelocity;
    };
    std::vector<Acc> acc(128);

    for (const auto& r : regions)
    {
        if (r.swLastLo >= 0)
            for (int k = std::max<int>(0, r.swLastLo); k <= std::min<int>(127, r.swLastHi); ++k)
            {
                KeyInfo& ki = map.keys[size_t(k)];
                ki.keyswitch = true;
                if (ki.keyswitchLabel.empty() && !r.keyswitchLabel.empty()) ki.keyswitchLabel = r.keyswitchLabel;
            }
        if (!r.onNote) continue;
        for (int k = r.loKey; k <= r.hiKey && k < 128; ++k)
        {
            KeyInfo& ki = map.keys[size_t(k)];
            if (r.releaseTrigger)
            {
                ki.releaseSamples = true;
                continue;
            }
            ki.regions++;
            Acc& a = acc[size_t(k)];
            const auto vel = VelRange(r);
            a.velocities.insert(vel);
            if (!r.generator) a.samples.insert(r.sample);
            a.alternativesPerVelocity[vel].insert({int(r.loRand * 1000.0f), int(r.hiRand * 1000.0f)});
            int& seq = a.seqPerVelocity[vel];
            seq = std::max(seq, int(r.sequenceLength));
            if (!r.generator && (r.keyCenter == k || r.loKey == r.hiKey)) ki.ownSample = true;
            if (ki.sampleNames.size() < 4 && !r.generator)
            {
                const std::string name = BaseName(r.sample);
                if (std::find(ki.sampleNames.begin(), ki.sampleNames.end(), name) == ki.sampleNames.end()) ki.sampleNames.push_back(name);
            }
        }
    }

    for (int k = 0; k < 128; ++k)
    {
        KeyInfo& ki = map.keys[size_t(k)];
        const Acc& a = acc[size_t(k)];
        ki.samples = int(a.samples.size());
        ki.velocityLayers = int(a.velocities.size());
        for (const auto& [vel, alts] : a.alternativesPerVelocity)
        {
            const auto seq = a.seqPerVelocity.find(vel);
            ki.roundRobins = std::max({ki.roundRobins, int(alts.size()), seq == a.seqPerVelocity.end() ? 1 : seq->second});
        }
        map.maxLayers = std::max(map.maxLayers, ki.velocityLayers);
        if (ki.regions > 0 || ki.keyswitch || ki.releaseSamples)
        {
            if (map.lowest < 0) map.lowest = k;
            map.highest = k;
        }
    }
    for (const auto& [key, label] : keyLabels)
        if (key >= 0 && key < 128) map.keys[size_t(key)].label = label;

    // the key ranges of the note regions (velocity layers and round robins share one), packed in
    // rows: a range goes on the first row it doesn't overlap
    std::map<std::pair<int, int>, int> ranges; // (lo, hi) -> root
    for (const auto& r : regions)
    {
        if (!r.onNote || r.releaseTrigger || r.loKey > r.hiKey || r.loKey > 127) continue;
        const int hi = std::min<int>(r.hiKey, 127);
        const int root = r.keyCenter >= r.loKey && r.keyCenter <= hi ? int(r.keyCenter) : -1;
        auto it = ranges.find({int(r.loKey), hi});
        if (it == ranges.end())
            ranges.emplace(std::make_pair(int(r.loKey), hi), root);
        else if (it->second < 0)
            it->second = root;
    }
    std::vector<int> rowEnd; // last key of each row
    for (const auto& [range, root] : ranges)
    {
        KeySpan s;
        s.lo = range.first;
        s.hi = range.second;
        s.root = root;
        size_t row = 0;
        while (row < rowEnd.size() && rowEnd[row] >= s.lo) ++row;
        if (row >= size_t(KeyMap::kMaxSpanRows)) row = size_t(KeyMap::kMaxSpanRows) - 1;
        if (row >= rowEnd.size()) rowEnd.push_back(s.hi);
        rowEnd[row] = std::max(rowEnd[row], s.hi);
        s.row = int(row);
        map.spans.push_back(s);
    }
    map.spanRows = int(rowEnd.size());
    return map;
}

} // namespace scp

namespace scp
{

LayerAxes AnalyzeLayers(const std::vector<sfz::Sfizz::RegionSummary>& regions)
{
    LayerAxes a;
    for (const auto& r : regions)
    {
        if (r.releaseTrigger) a.releases = true;
        if (r.sequenceLength > 1) a.roundRobins = std::max(a.roundRobins, int(r.sequenceLength));
        if (r.loRand > 0.0f || r.hiRand < 1.0f)
        {
            const std::pair<float, float> slice(r.loRand, r.hiRand);
            if (std::find(a.randoms.begin(), a.randoms.end(), slice) == a.randoms.end()) a.randoms.push_back(slice);
        }
        if (r.swLastLo >= 0)
        {
            auto it = std::find_if(a.articulations.begin(), a.articulations.end(),
                                   [&](const LayerAxes::Articulation& x) { return x.lo == r.swLastLo && x.hi == r.swLastHi; });
            if (it == a.articulations.end())
                a.articulations.push_back({r.swLastLo, r.swLastHi, r.keyswitchLabel});
            else if (it->label.empty())
                it->label = r.keyswitchLabel;
        }
    }
    std::sort(a.randoms.begin(), a.randoms.end());
    std::sort(a.articulations.begin(), a.articulations.end(), [](const auto& x, const auto& y) { return x.lo < y.lo; });
    return a;
}

bool RegionInChoice(const sfz::Sfizz::RegionSummary& r, const LayerAxes& axes, const LayerChoice& c)
{
    if (r.releaseTrigger != c.releases) return false;
    if (c.articulation >= 0 && c.articulation < int(axes.articulations.size()) && r.swLastLo >= 0)
    {
        const auto& art = axes.articulations[size_t(c.articulation)];
        if (r.swLastLo > art.hi || r.swLastHi < art.lo) return false;
    }
    // the n-th note on a key plays the regions whose seq_position matches it in their own cycle
    if (c.round >= 0 && r.sequenceLength > 1 && c.round % int(r.sequenceLength) != int(r.sequencePosition) - 1) return false;
    if (c.random >= 0 && c.random < int(axes.randoms.size()))
    {
        // a random value in the middle of the chosen slice
        const auto& s = axes.randoms[size_t(c.random)];
        const float v = (s.first + s.second) * 0.5f;
        if (v < r.loRand || v >= r.hiRand) return false;
    }
    return true;
}

} // namespace scp
