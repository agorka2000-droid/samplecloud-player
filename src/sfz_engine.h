#pragma once
// SfzEngine: the sfizz synth plus a loader thread.
//
// sfizz forbids loading (and changing the sample rate / block size) while the audio thread renders.
// Every such call takes RenderMutex() in full; the audio thread only try-locks it and outputs
// silence for blocks in which the loader holds it.
//
// Sample edits (sample_edit.h): after an instrument loads, or when its edits change, the edited
// zones are planned; edits not in the cache are rendered on the pool's threads, then the loader
// loads the instrument once more, as a text in which those zones play the rendered files. Info
// (the program, the key map) stays that of the file as written; the regions keep their order.

#include "key_map.h"
#include "sample_edit.h"

#include <sfizz.hpp>

#include <atomic>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace scp
{

class SfzEngine
{
public:
    enum class Status { Empty, Loading, Ready, Failed };

    /// What the UI shows about the loaded instrument (a copy, safe to keep).
    struct Info
    {
        Status status = Status::Empty;
        std::string path;   ///< UTF-8 path of the requested .sfz
        std::string error;  ///< set when status == Failed
        int regions = 0;
        int groups = 0;
        int masters = 0;
        int curves = 0;
        size_t preloadedSamples = 0;
        int sampleFiles = 0;         ///< different sample files the regions play
        int missingSampleFiles = 0;  ///< of them, not found on disk
        int64_t sampleBytes = 0;     ///< what the found ones take on disk
        std::string sampleFormats;   ///< "WAV", "FLAC, WAV", ...
        std::vector<std::string> unknownOpcodes;
        std::vector<sfz::Sfizz::ParseMessage> parseMessages; ///< errors and warnings with file and line
        std::vector<std::pair<int, std::string>> keyLabels;
        std::shared_ptr<const KeyMap> keyMap; ///< set when status == Ready
        /// Every region and every block of the file (with its includes); set when status == Ready.
        std::shared_ptr<const ProgramMap> program;

        /// Sample edits: the renders of the edits as they are now (null before the first plan).
        std::shared_ptr<const EditPlan> edits;
        bool editsPlaying = false; ///< the synth plays the edited samples of that plan now
        std::string editsError;    ///< why some could not be put in
    };

    SfzEngine();
    ~SfzEngine();
    SfzEngine(const SfzEngine&) = delete;
    SfzEngine& operator=(const SfzEngine&) = delete;

    // ---- control thread (main / UI / state) ----

    /// The zone edits of the instrument at path, and whether they are heard (off: the file as it is,
    /// for A/B). Edits of another instrument are dropped when one loads. A change renders what is
    /// new and puts it in.
    void SetEdits(const std::string& path, const std::vector<SampleEdit>& edits, bool on);
    std::vector<SampleEdit> GetEdits() const;
    bool EditsOn() const;
    /// Edits wait to be rendered or to be put in.
    bool EditsBusy() const { return m_pool.Busy() || m_busy.load(std::memory_order_acquire); }

    /// Sets rate and maximum block size; blocks until the loader is out of the synth.
    void Configure(double sampleRate, uint32_t maxFrames);

    /// Queues an asynchronous load. A newer request replaces one that has not started yet.
    /// An empty path unloads the instrument.
    void RequestLoad(const std::string& utf8Path);

    /// Blocks until no load is pending or running.
    void WaitIdle();

    bool Busy() const { return m_busy.load(std::memory_order_acquire); }
    Info GetInfo() const;
    /// The path of the last request (what the state saves), even if loading failed.
    std::string RequestedPath() const;

    // ---- audio thread ----

    std::mutex& RenderMutex() { return m_renderMutex; }
    /// Only while holding RenderMutex().
    sfz::Sfizz& Synth() { return m_synth; }
    /// Counts the loads into the synth; only while holding RenderMutex().
    uint32_t SynthSerial() const { return m_synthSerial; }

    /// Which regions play an edited sample now, by RegionSummary::id (1 = edited); null when none
    /// do. serial: the SynthSerial() it belongs to.
    std::shared_ptr<const std::vector<uint8_t>> EditedRegions(uint32_t& serial) const;

    std::atomic<int> activeVoices{0};

private:
    void LoaderThread();
    void DoLoad(const std::string& path);
    /// Plans the edits of the loaded instrument; puts them in at once when the cache has them all,
    /// else starts the pool (loader thread).
    void PlanEditsNow();
    /// Loads the instrument with its edited samples (loader thread).
    void DoEdits(uint64_t generation);
    void EditsRendered(uint64_t generation);

    sfz::Sfizz m_synth;
    std::mutex m_renderMutex;
    uint32_t m_synthSerial = 0;

    std::string m_editsPath;                      ///< m_infoMutex: the instrument the edits are of
    std::vector<SampleEdit> m_edits;              ///< m_infoMutex
    bool m_editsOn = true;                        ///< m_infoMutex
    std::string m_content;                        ///< loader thread: the main file as last loaded
    bool m_editsLoaded = false;                   ///< loader thread: the synth plays a text with edits
    std::shared_ptr<EditPlan> m_plan;             ///< m_infoMutex: the renders of the edits as they are
    uint64_t m_generation = 0;                    ///< m_infoMutex
    std::shared_ptr<const std::vector<uint8_t>> m_edited; ///< m_infoMutex
    uint32_t m_editedSerial = 0;                  ///< m_infoMutex

    mutable std::mutex m_infoMutex;
    Info m_info;
    std::string m_requestedPath;

    std::mutex m_queueMutex;
    std::condition_variable m_queueCv;
    std::condition_variable m_idleCv;
    bool m_hasRequest = false;
    std::string m_pendingPath;
    bool m_hasRendered = false;   ///< rendered edits wait to be put in
    uint64_t m_renderedGeneration = 0;
    bool m_hasReplan = false;     ///< the edits changed
    bool m_quit = false;
    std::atomic<bool> m_busy{false};
    EditRenderPool m_pool; ///< before m_thread: the loader starts it
    std::thread m_thread;
};

} // namespace scp
