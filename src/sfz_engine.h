#pragma once
// SfzEngine: the sfizz synth plus a loader thread.
//
// sfizz forbids loading (and changing the sample rate / block size) while the audio thread renders.
// Every such call takes RenderMutex() in full; the audio thread only try-locks it and outputs
// silence for blocks in which the loader holds it.
//
// Notes between zones (note_render.h): after an instrument loads, its stretched zones are planned;
// notes not in the cache are rendered on the pool's threads, then the loader loads the instrument
// once more, as a text in which those keys play the rendered notes. Info (the program, the key
// map) stays that of the file as written.

#include "key_map.h"
#include "note_render.h"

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

        /// Notes between zones: the renders of this load (null when off or when nothing stretches).
        std::shared_ptr<const NotePlan> notes;
        bool notesPlaying = false; ///< the synth plays the rendered notes now
        std::string notesError;    ///< why they could not be put in
    };

    SfzEngine();
    ~SfzEngine();
    SfzEngine(const SfzEngine&) = delete;
    SfzEngine& operator=(const SfzEngine&) = delete;

    // ---- control thread (main / UI / state) ----

    /// Notes between zones: on or off, how far the formants move. A change loads the instrument again.
    void SetNoteSettings(const NoteSettings& s);
    NoteSettings GetNoteSettings() const;
    /// Notes wait to be rendered or to be put in.
    bool NotesBusy() const { return m_pool.Busy() || m_busy.load(std::memory_order_acquire); }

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

    /// What the regions the synth plays now come from, when it plays rendered notes (by
    /// RegionSummary::id of the loaded text); null when it plays the file as written. serial: the
    /// SynthSerial() it belongs to.
    std::shared_ptr<const std::vector<NoteOrigin>> NoteOrigins(uint32_t& serial) const;

    std::atomic<int> activeVoices{0};

private:
    void LoaderThread();
    void DoLoad(const std::string& path);
    /// Loads the instrument with its rendered notes (loader thread).
    void DoNotes(uint64_t generation);
    void NotesRendered(uint64_t generation);

    sfz::Sfizz m_synth;
    std::mutex m_renderMutex;
    uint32_t m_synthSerial = 0;

    NoteSettings m_noteSettings;                  ///< m_infoMutex
    std::shared_ptr<NotePlan> m_plan;             ///< m_infoMutex: the renders of the last load
    uint64_t m_generation = 0;                    ///< m_infoMutex
    std::shared_ptr<const std::vector<NoteOrigin>> m_origins; ///< m_infoMutex
    uint32_t m_originsSerial = 0;                 ///< m_infoMutex

    mutable std::mutex m_infoMutex;
    Info m_info;
    std::string m_requestedPath;

    std::mutex m_queueMutex;
    std::condition_variable m_queueCv;
    std::condition_variable m_idleCv;
    bool m_hasRequest = false;
    std::string m_pendingPath;
    bool m_hasNotes = false;      ///< rendered notes wait to be put in
    uint64_t m_notesGeneration = 0;
    bool m_quit = false;
    std::atomic<bool> m_busy{false};
    NoteRenderPool m_pool; ///< before m_thread: the loader starts it
    std::thread m_thread;
};

} // namespace scp
