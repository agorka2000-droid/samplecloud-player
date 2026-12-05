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
    return map;
}

} // namespace scp
