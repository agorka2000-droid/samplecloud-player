#pragma once
// Sample edits: a zone's sample changed for that zone alone, without touching the file or the .sfz
// until "Apply". An edit is a short chain, each step left out at its neutral value:
//   1. time stretch (Signalsmith Stretch: the length changes, the pitch does not);
//   2. resampling (the pitch and the formants move together, as sfizz's retuning moves them; the
//      length changes with it);
//   3. pitch shift with the formants kept (Signalsmith Stretch), and a formant shift of its own.
// Edited zones are rendered in the background into a cache folder; the player then loads a copy of
// the .sfz text in which those zones play the rendered files (their offset, end and loop scaled
// with the length). "Apply" writes the files next to the samples and points the zones at them.
//
// Only zones in the main file can be edited (not ones in an #include).

#include "key_map.h"
#include "sfz_sound.h"

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace scp
{

/// One zone's edit.
struct SampleEdit
{
    int region = -1;     ///< index into ProgramMap::regions
    std::string sample;  ///< the zone's sample as sfizz names it: an edit of a zone that now plays another is dropped
    float stretch = 1;   ///< time factor: 2 = twice as long
    float resample = 0;  ///< semitones, formants move along
    float pitch = 0;     ///< semitones, formants kept
    float formant = 0;   ///< semitones the formants move on top of that
    bool bypass = false; ///< A/B: the zone plays its sample as it is
    bool inTune = true;  ///< the zone's root moves with the pitch shift, so its keys play the notes they did

    bool Identity() const { return stretch == 1.0f && resample == 0.0f && pitch == 0.0f && formant == 0.0f; }
    bool SameSound(const SampleEdit& o) const
    {
        return stretch == o.stretch && resample == o.resample && pitch == o.pitch && formant == o.formant;
    }
    bool operator==(const SampleEdit& o) const { return region == o.region && sample == o.sample && SameSound(o) && bypass == o.bypass && inTune == o.inTune; }
    bool operator!=(const SampleEdit& o) const { return !(*this == o); }
    /// How much longer the rendered sample is than its source.
    double LengthRatio() const;

    /// "region|stretch|resample|pitch|formant|bypass|inTune|sample", for the saved state.
    std::string Serialize() const;
    static bool Parse(const std::string& s, SampleEdit& out);
};

/// One edited zone to render.
struct EditJob
{
    int region = -1;
    SampleEdit edit;
    std::string source;    ///< the zone's sample file (UTF-8)
    float baseHz = 0;      ///< the recorded note's pitch, for the formant envelope
    std::string cacheFile; ///< where the result goes (UTF-8)
};

/// Where rendered edits are kept: SCP_RENDER_CACHE if set, else the cache folder next to the library.
std::string EditCacheDir();

/// Keeps the cache under maxBytes: the files used longest ago go first, never those of keep (which
/// are touched so that they count as used now). At most once every few minutes per process.
void PruneEditCache(const std::string& cacheDir, uint64_t maxBytes, const std::vector<std::string>& keep);

/// Whether a zone can be edited (a sample, in the main file); why not otherwise.
bool CanEditZone(const ProgramMap& prog, const std::string& sfzPath, int region, std::string* why = nullptr);

/// The edits to render: those that still fit their zones, are not bypassed and change something.
std::vector<EditJob> PlanEdits(const ProgramMap& prog, const std::string& sfzPath, const std::vector<SampleEdit>& edits, const std::string& cacheDir);

/// Renders one edit into its cache file (any thread). False, with a reason, if it can't.
bool RenderEdit(const EditJob& job, std::string& error);

/// The edits to the main file that point the edited zones at their rendered files: values[i] is
/// what jobs[i]'s zone writes as sample= (empty: that zone stays as it is). Offsets, ends and loops
/// are scaled with the length; with inTune, the zone's root moves by the pitch shift (the cents left
/// over go to its tune), so its keys play the notes they did. For the copy the player loads and for "Apply" alike; no region
/// is added or taken out, so the regions keep their order. False, with a reason, if the file can't
/// take them.
bool EditZoneEdits(const ProgramMap& prog, const std::string& sfzPath, const std::string& content, const std::vector<EditJob>& jobs,
                   const std::vector<std::string>& values, std::vector<TextEdit>& edits, std::string& error);

/// What a cached file is called from where the zone reads its samples (the .sfz's folder and the
/// default_path in force there): a relative path when it can be one, else absolute. Empty when the
/// zone can't name it (another drive, under a default_path).
std::string LiveSampleValue(const ProgramMap& prog, const std::string& sfzPath, int region, const std::string& cacheFile);

/// Copies of a zone, right after it in the file: perKey false, one copy as it is (a layer to drag
/// elsewhere on the map); true, the zone split into one zone per key, each keeping the root (so it
/// sounds as before until it is edited). added: how many regions follow it now.
bool ZoneCopyEdits(const ProgramMap& prog, const std::string& sfzPath, const std::string& content, int region, bool perKey, std::vector<TextEdit>& edits,
                   int& added, std::string& error);

/// The file name an applied edit gets: the sample's name and the steps, "piano_C5_rs-6_p-6.wav".
std::string AppliedEditName(const EditJob& job);
/// What the applied zone writes as sample= for a file of that name next to the zone's sample: the
/// folder part of the zone's own sample= (default_path still applies), then the name.
std::string AppliedEditValue(const ProgramMap& prog, int region, const std::string& fileName);

/// The renders of one load of an instrument.
struct EditPlan
{
    uint64_t generation = 0;
    std::string path;    ///< the .sfz
    std::string content; ///< the main file as it was loaded
    std::vector<EditJob> jobs;
    /// Per job: 0 waiting, 1 rendered (or in the cache), 2 failed.
    std::unique_ptr<std::atomic<uint8_t>[]> state;
    std::atomic<int> done{0}, failed{0};
    std::atomic<int> tried{0}; ///< done + failed, counted apart so that one thread sees the last one
    std::string firstError;
    std::mutex errorMutex;
};

/// Renders the jobs of a plan on a few threads of their own; tells when they are all done.
class EditRenderPool
{
public:
    /// onDone(generation) runs on a worker thread when every job of that plan was tried.
    explicit EditRenderPool(std::function<void(uint64_t)> onDone);
    ~EditRenderPool();
    EditRenderPool(const EditRenderPool&) = delete;
    EditRenderPool& operator=(const EditRenderPool&) = delete;

    /// Renders the plan's waiting jobs; the plan before it is dropped.
    void Start(std::shared_ptr<EditPlan> plan);
    void Cancel();
    bool Busy() const { return m_busy.load(std::memory_order_acquire); }

private:
    void Worker();

    std::function<void(uint64_t)> m_onDone;
    std::mutex m_mutex;
    std::condition_variable m_cv;
    std::shared_ptr<EditPlan> m_plan;
    size_t m_next = 0;
    bool m_quit = false;
    std::atomic<bool> m_busy{false};
    std::vector<std::thread> m_threads;
};

} // namespace scp
