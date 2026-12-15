#pragma once
// SampleCloud Player: a CLAP instrument that plays SFZ programs with sfizz.
//
// Threads (CLAP terms): main thread = host UI thread (gui, state, params info, activate);
// audio thread = process(); the SfzEngine loader thread loads instruments in the background.

#include "fx_chain.h"
#include "params.h"
#include "sfz_engine.h"

#include <clap/clap.h>

#include <array>
#include <atomic>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

struct clap_wrapper_standalone_features; // clapwrapper/standalone_features.h

namespace scp
{

class CloudSession;
class EditorWindow;

class PlayerPlugin
{
public:
    static const clap_plugin_descriptor* Descriptor();
    static const clap_plugin* Create(const clap_host* host);

    // ---- used by the editor (main thread) ----
    SfzEngine& Engine() { return m_engine; }
    /// Async; also marks the state dirty. assetId: the sample.cloud asset the file came from, if any.
    void LoadSfz(const std::string& utf8Path, const std::string& assetId = {});
    /// sample.cloud asset id of the loaded program, empty for local files.
    const std::string& AssetId() const { return m_assetId; }
    /// The sample.cloud side of this instance, created on first use.
    CloudSession& Cloud();
    CloudSession* CloudIfStarted() { return m_cloud.get(); }
    /// Main-thread work the plugin asked for (a finished download to load). clap on_main_thread;
    /// the editor also calls it every frame, since some wrappers serve on_main_thread late.
    void OnMainThread();
    /// Current value of a parameter (ParamSpec units: dB, -1..1, knob position, choice index).
    double ParamValue(clap_id id) const { return m_params[id < kParamCount ? id : 0].load(std::memory_order_relaxed); }
    /// A knob drag: BeginGesture, any number of SetParamFromUi, EndGesture (marks the state dirty).
    void BeginGesture(clap_id id);
    void SetParamFromUi(clap_id id, double value);
    void EndGesture(clap_id id);
    /// A single change (a switch, a reset): a whole gesture at once.
    void ChangeParamFromUi(clap_id id, double value);

    /// MIDI learn: the next controller moved (any but the channel mode ones, 120..127) takes over the
    /// parameter. A controller moves one parameter and a parameter follows one controller; a mapped
    /// controller no longer reaches the instrument. The mapping is saved with the project.
    void StartMidiLearn(clap_id id, CcMode mode);
    void CancelMidiLearn() { m_learnParam.store(-1, std::memory_order_release); }
    /// The parameter waiting for a controller, CLAP_INVALID_ID when not learning.
    clap_id MidiLearnParam() const;
    /// The controller a parameter follows, -1 for none.
    int CcOfParam(clap_id id) const;
    void ForgetCc(clap_id id);
    void ForgetAllCc();
    /// How the controller of a parameter sends its moves.
    CcMode CcModeOf(clap_id id) const;
    void SetCcMode(clap_id id, CcMode mode);

    /// The on-screen keyboard. velocity 0..1; the notes reach the synth with the next block.
    void PlayNoteFromUi(int key, float velocity);
    void StopNoteFromUi(int key);
    /// Keys held down right now, from the host and from the editor.
    bool KeyDown(int key) const;
    /// Note-ons of a key so far (it wraps), and the velocity of the last one as played, before the
    /// curve: the editor lights a dot on the curve for each, even for a note shorter than a frame.
    uint32_t KeyHits(int key) const { return key >= 0 && key < 128 ? m_keyHits[size_t(key)].load(std::memory_order_acquire) : 0; }
    float KeyVelocity(int key) const { return key >= 0 && key < 128 ? m_keyVelocity[size_t(key)].load(std::memory_order_relaxed) : 0.0f; }
    /// Peak output levels since the last call (linear), for the meter.
    void TakePeaks(float& left, float& right);

    /// A voice that sounds, as of the last block the synth rendered.
    struct ShownVoice
    {
        sfz::Sfizz::PlayingVoice voice;
        uint64_t started = 0; ///< frame it started on, counted from the start: with the region and
                              ///< the note it tells one voice from another across blocks
        bool edited = false; ///< its zone plays an edited sample (sample_edit.h)
    };
    /// The voices sounding now (none while an instrument loads). regionId is that of the program as
    /// the editor sees it (Info::program), also while the synth plays edited samples.
    void PlayingVoices(std::vector<ShownVoice>& out) const;

    /// The zone edits of the loaded instrument and whether they are heard (saved with the project).
    void SetEdits(const std::vector<SampleEdit>& edits, bool on);

    /// Running as the standalone app (clap-wrapper's), not inside a host.
    bool IsStandalone() const { return m_standalone != nullptr; }
    /// The standalone's audio and MIDI settings window; false if there is none.
    bool ShowAudioSettings();
    /// What the standalone's audio runs at, for the settings page.
    struct AudioStatus
    {
        bool running = false;
        uint32_t sampleRate = 0, bufferSize = 0;
        std::string error;
    };
    bool StandaloneAudio(AudioStatus& out) const;
    /// Why the instrument named on the standalone's command line is not loaded; cleared by the next load.
    const std::string& StartupNote() const { return m_startupNote; }

    double GuiScale() const { return m_guiScale; }
    /// The host, for the editor's run-loop hooks (timer-support, posix-fd-support).
    const clap_host* Host() const { return m_host; }

private:
    explicit PlayerPlugin(const clap_host* host);
    ~PlayerPlugin();

    // clap_plugin
    bool Init();
    bool Activate(double sampleRate, uint32_t minFrames, uint32_t maxFrames);
    void Deactivate();
    clap_process_status Process(const clap_process* process);
    const void* GetExtension(const char* id);

    // events
    void HandleEvent(const clap_event_header* hdr, bool synthLocked);
    void HandleMidi(uint32_t time, const uint8_t data[3]);
    void FlushUiEvents(const clap_output_events* out);
    void DrainUiNotes();
    /// Every note goes through these (audio thread): the velocity curve, mono mode.
    void NoteOn(int time, int key, float velocity);
    void NoteOff(int time, int key, float velocity);
    /// Forgets the keys mono mode holds (all notes off).
    void ResetMono();
    void SetKeyDown(int key, bool down);
    /// A controller that moves a parameter (or is being learnt): true when it was taken.
    bool HandleMappedCc(int cc, int value);
    /// A relative controller's steps on a parameter (audio thread).
    void NudgeParam(int cc, clap_id id, int steps);
    /// Tells the host about the parameters controllers moved.
    void PushCcMoves(const clap_output_events* out);
    void ApplyEnvelope();
    FxSettings CurrentFx() const;

    // params
    uint32_t ParamsCount() const { return kParamCount; }
    bool ParamsGetInfo(uint32_t index, clap_param_info* info) const;
    bool ParamsGetValue(clap_id id, double* value) const;
    bool ParamsValueToText(clap_id id, double value, char* out, uint32_t size) const;
    bool ParamsTextToValue(clap_id id, const char* text, double* value) const;
    void ParamsFlush(const clap_input_events* in, const clap_output_events* out);

    // state
    bool StateSave(const clap_ostream* stream);
    bool StateLoad(const clap_istream* stream);
    void MarkDirty();

    // gui
    bool GuiCreate(const char* api, bool isFloating);
    void GuiDestroy();
    bool GuiSetScale(double scale);
    bool GuiGetSize(uint32_t* width, uint32_t* height);
    bool GuiAdjustSize(uint32_t* width, uint32_t* height);
    bool GuiSetSize(uint32_t width, uint32_t height);
    bool GuiSetParent(const clap_window* window);
    bool GuiShow();
    bool GuiHide();

    static PlayerPlugin* From(const clap_plugin* p) { return static_cast<PlayerPlugin*>(p->plugin_data); }
    friend struct PluginCallbacks;

    clap_plugin m_plugin{};
    const clap_host* m_host = nullptr;
    const clap_host_params* m_hostParams = nullptr;
    const clap_host_state* m_hostState = nullptr;
    std::string m_startupPatch; ///< from the command line, until the saved session is restored over it
    std::string m_startupNote;
    const ::clap_wrapper_standalone_features* m_standalone = nullptr; ///< set in the standalone app

    SfzEngine m_engine;
    std::array<std::atomic<double>, kParamCount> m_params;
    FxChain m_fx;                       ///< audio thread (Prepare: activate)
    std::array<float, 5> m_appliedEnvelope{{-1, -1, -1, -1, -1}}; ///< audio thread: last given to sfizz
    std::atomic<uint64_t> m_keysDown[2] = {{0}, {0}}; ///< written by the audio thread
    std::array<std::atomic<uint32_t>, 128> m_keyHits{};  ///< written by the audio thread
    std::array<std::atomic<float>, 128> m_keyVelocity{}; ///< written by the audio thread
    std::atomic<float> m_peak[2] = {{0.0f}, {0.0f}};
    std::atomic<bool> m_offline{false};
    // the voices for the editor: the audio thread try-locks and copies, the editor locks and reads
    static constexpr int kShownVoices = 64;
    std::array<sfz::Sfizz::PlayingVoice, kShownVoices> m_voicesRt{}; ///< audio thread
    uint64_t m_renderedFrames = 0;                                    ///< audio thread
    mutable std::mutex m_voicesMutex;
    std::array<ShownVoice, kShownVoices> m_voicesShown{};
    int m_voicesShownCount = 0;
    uint32_t m_voicesSerial = 0; ///< SfzEngine::SynthSerial() of the synth they came from
    bool m_freewheeling = false;     ///< audio thread
    // mono mode (audio thread): the keys held, oldest first, with their velocities; the one sounding
    struct HeldKey
    {
        int key;
        float velocity;
    };
    static constexpr int kMaxHeld = 16;
    std::array<HeldKey, kMaxHeld> m_held{};
    int m_heldCount = 0;
    int m_monoKey = -1;
    bool m_monoWas = false;
    bool m_active = false;

    // MIDI learn. m_ccParam: the parameter of each controller, -1 for none (audio thread learns,
    // main thread forgets and loads states).
    std::array<std::atomic<int>, 128> m_ccParam;
    std::atomic<int> m_learnParam{-1};
    std::array<std::atomic<uint8_t>, 128> m_ccMode; ///< CcMode of each controller
    std::atomic<uint8_t> m_learnMode{0};     ///< CcMode the controller being learnt gets
    std::atomic<bool> m_ccMapChanged{false}; ///< the audio thread learnt one: the state is dirty
    std::array<int, 128> m_ccSteps{}; ///< audio thread: relative steps not yet a whole choice
    uint32_t m_ccMoved = 0;                  ///< audio thread: a bit per parameter a controller moved
    static_assert(kParamCount <= 32, "m_ccMoved has a bit per parameter");

    // UI -> audio/host parameter events (single producer: main thread, single consumer: audio
    // thread or params.flush, which CLAP never runs at the same time).
    struct UiEvent
    {
        enum Type : uint8_t { GestureBegin, Value, GestureEnd } type;
        clap_id param;
        double value;
    };
    static constexpr uint32_t kUiQueueSize = 512;
    std::array<UiEvent, kUiQueueSize> m_uiQueue{};
    std::atomic<uint32_t> m_uiWrite{0}, m_uiRead{0};
    void PushUiEvent(UiEvent::Type type, clap_id param, double value);

    // Notes from the on-screen keyboard (single producer: main thread; consumer: audio thread).
    struct UiNote
    {
        uint8_t key;
        float velocity; ///< 0 = note off
    };
    static constexpr uint32_t kNoteQueueSize = 256;
    std::array<UiNote, kNoteQueueSize> m_noteQueue{};
    std::atomic<uint32_t> m_noteWrite{0}, m_noteRead{0};

    std::string m_assetId; ///< main thread
    std::unique_ptr<CloudSession> m_cloud;

    // gui
    std::unique_ptr<EditorWindow> m_editor;
    double m_guiScale = 1.0;
    uint32_t m_guiWidth = 0, m_guiHeight = 0; ///< 0 = default size; kept while the editor is closed
};

} // namespace scp
