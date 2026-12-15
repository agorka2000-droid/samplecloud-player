#pragma once
// Notes between zones. sfizz plays a zone on the keys around the one it was recorded on by
// resampling it, so its formants move with the pitch: a C5 sample played on C4 sounds small and
// thin. Here those notes are rendered once instead, with Signalsmith Stretch: the pitch moves the
// whole interval, the formants only a share of it, and the length stays the same, so offsets and
// loop points still hold. The .sfz is not touched: the player loads a copy of its text in which
// each stretched zone is cut down to its own key and every other key of it gets a zone of its own
// that plays the rendered note (from a cache folder). "Apply" writes the same zones into the .sfz,
// with the notes as WAV files next to the samples.
//
// Only zones in the main file are rendered (not ones in an #include).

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

struct NoteSettings
{
    bool on = true;
    /// How far the formants move, as a share of the interval: 0 = they stay where the recorded
    /// note has them, 1 = they move with the pitch (as resampling does).
    float formantShare = 0.4f;
    bool operator==(const NoteSettings& o) const { return on == o.on && formantShare == o.formantShare; }
    bool operator!=(const NoteSettings& o) const { return !(*this == o); }
};

/// One note to render: a zone's sample moved to one of its keys.
struct NoteJob
{
    int region = -1;       ///< index into ProgramMap::regions
    int key = -1;          ///< the key it is rendered for
    std::string source;    ///< the zone's sample file (UTF-8)
    float semitones = 0;   ///< how far the pitch moves
    float formant = 0;     ///< how far the formants move, semitones
    float baseHz = 0;      ///< the recorded note's pitch, for the formant envelope
    std::string cacheFile; ///< where the rendered note goes (UTF-8)
};

/// Where rendered notes are kept: SCP_RENDER_CACHE if set, else the cache folder next to the library.
std::string NoteCacheDir();

/// Keeps the cache under maxBytes: the notes used longest ago go first, never those of keep (a
/// plan's notes in the cache, which are touched so that they count as used now). At most once
/// every few minutes per process; quick otherwise.
void PruneNoteCache(const std::string& cacheDir, uint64_t maxBytes, const std::vector<std::string>& keep);

/// The notes the zones of the main file stretch to: every key a zone covers but was not recorded
/// on, for note zones that play a sample and follow the keyboard.
std::vector<NoteJob> PlanNotes(const ProgramMap& prog, const std::string& sfzPath, const NoteSettings& settings, const std::string& cacheDir);

/// Renders one note into its cache file (any thread). False, with a reason, if it can't.
bool RenderNote(const NoteJob& job, std::string& error);

/// The edits to the main file that give each rendered note a zone of its own. values[i] is what
/// jobs[i]'s zone writes as sample=. live: the copy the player loads (values are absolute paths in
/// the cache; every region is tagged with where it came from, see ReadNoteOrigins); otherwise the
/// change "Apply" writes. False, with a reason, if the file can't take them.
bool NoteZoneEdits(const ProgramMap& prog, const std::string& sfzPath, const std::string& content, const std::vector<NoteJob>& jobs,
                   const std::vector<std::string>& values, bool live, std::vector<TextEdit>& edits, std::string& error);

/// What a region of the live copy plays, by its RegionSummary::id: the original region's id and
/// the key it was rendered for (-1: the original sample, as sfizz plays it).
struct NoteOrigin
{
    int id = -1;
    int key = -1;
};
std::vector<NoteOrigin> ReadNoteOrigins(const ProgramMap& original, const std::vector<sfz::Sfizz::RegionSummary>& regions,
                                        const std::vector<sfz::Sfizz::SourceBlock>& blocks);

/// The file name a rendered note gets when it is applied: the sample's name and the key, "piano_C5_D4.wav".
std::string AppliedNoteName(const NoteJob& job);
/// What the applied zone writes as sample= for a file of that name next to the zone's sample: the
/// folder part of the zone's own sample= (default_path still applies), then the name.
std::string AppliedNoteValue(const ProgramMap& prog, const NoteJob& job, const std::string& fileName);

/// The renders of one load of an instrument.
struct NotePlan
{
    uint64_t generation = 0;
    std::string path;    ///< the .sfz
    std::string content; ///< the main file as it was loaded
    NoteSettings settings;
    std::vector<NoteJob> jobs;
    /// Per job: 0 waiting, 1 rendered (or in the cache), 2 failed.
    std::unique_ptr<std::atomic<uint8_t>[]> state;
    std::atomic<int> done{0}, failed{0};
    std::atomic<int> tried{0}; ///< done + failed, counted apart so that one thread sees the last one
    std::string firstError;
    std::mutex errorMutex;
};

/// Renders the notes of a plan on a few threads of their own; tells when they are all done.
class NoteRenderPool
{
public:
    /// onDone(generation) runs on a worker thread when every job of that plan was tried.
    explicit NoteRenderPool(std::function<void(uint64_t)> onDone);
    ~NoteRenderPool();
    NoteRenderPool(const NoteRenderPool&) = delete;
    NoteRenderPool& operator=(const NoteRenderPool&) = delete;

    /// Renders the plan's waiting jobs; the plan before it is dropped.
    void Start(std::shared_ptr<NotePlan> plan);
    void Cancel();
    /// Jobs are being rendered or wait for it.
    bool Busy() const { return m_busy.load(std::memory_order_acquire); }

private:
    void Worker();

    std::function<void(uint64_t)> m_onDone;
    std::mutex m_mutex;
    std::condition_variable m_cv;
    std::shared_ptr<NotePlan> m_plan;
    size_t m_next = 0;   ///< the next job to take
    int m_running = 0;   ///< jobs being rendered
    bool m_quit = false;
    std::atomic<bool> m_busy{false};
    std::vector<std::thread> m_threads;
};

} // namespace scp
