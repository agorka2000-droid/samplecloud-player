#include "player_plugin.h"

#include "cloud_session.h"
#include "editor_window.h"
#include "plugin_info.h"
#include "plugin_state.h"
#include "settings.h"
#include "startup_args.h"

#include <clapwrapper/standalone_features.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <chrono>
#include <cstring>
#include <thread>

namespace scp
{

namespace
{
const char* const kFeatures[] = {CLAP_PLUGIN_FEATURE_INSTRUMENT, CLAP_PLUGIN_FEATURE_SAMPLER, CLAP_PLUGIN_FEATURE_STEREO, nullptr};

const clap_plugin_descriptor kDescriptor = {
    CLAP_VERSION_INIT,
    SCP_ID,
    SCP_NAME,
    SCP_VENDOR,
    SCP_URL,
    "", // manual_url
    "", // support_url
    SCP_VERSION,
    "Plays SFZ instruments from sample.cloud and from disk. Based on sfizz.",
    kFeatures,
};

double DbToGain(double db) { return db <= kVolumeMinDb + 1e-6 ? 0.0 : std::pow(10.0, db / 20.0); }
} // namespace

// =====================================================================================
// C callbacks -> PlayerPlugin methods
// =====================================================================================

struct PluginCallbacks
{
    // clap_plugin
    static bool init(const clap_plugin* p) { return PlayerPlugin::From(p)->Init(); }
    static void destroy(const clap_plugin* p) { delete PlayerPlugin::From(p); }
    static bool activate(const clap_plugin* p, double sr, uint32_t minFrames, uint32_t maxFrames)
    {
        return PlayerPlugin::From(p)->Activate(sr, minFrames, maxFrames);
    }
    static void deactivate(const clap_plugin* p) { PlayerPlugin::From(p)->Deactivate(); }
    static bool start_processing(const clap_plugin*) { return true; }
    static void stop_processing(const clap_plugin*) {}
    static void reset(const clap_plugin* p)
    {
        PlayerPlugin* self = PlayerPlugin::From(p);
        self->m_fx.Reset();
        std::unique_lock<std::mutex> lk(self->m_engine.RenderMutex(), std::try_to_lock);
        if (lk.owns_lock()) self->m_engine.Synth().allSoundOff();
    }
    static clap_process_status process(const clap_plugin* p, const clap_process* pr) { return PlayerPlugin::From(p)->Process(pr); }
    static const void* get_extension(const clap_plugin* p, const char* id) { return PlayerPlugin::From(p)->GetExtension(id); }
    static void on_main_thread(const clap_plugin* p) { PlayerPlugin::From(p)->OnMainThread(); }

    // audio ports: one stereo output
    static uint32_t audio_ports_count(const clap_plugin*, bool isInput) { return isInput ? 0 : 1; }
    static bool audio_ports_get(const clap_plugin*, uint32_t index, bool isInput, clap_audio_port_info* info)
    {
        if (isInput || index != 0) return false;
        info->id = 0;
        std::snprintf(info->name, sizeof(info->name), "%s", "Main Out");
        info->flags = CLAP_AUDIO_PORT_IS_MAIN;
        info->channel_count = 2;
        info->port_type = CLAP_PORT_STEREO;
        info->in_place_pair = CLAP_INVALID_ID;
        return true;
    }

    // note ports: one input, CLAP notes or raw MIDI
    static uint32_t note_ports_count(const clap_plugin*, bool isInput) { return isInput ? 1 : 0; }
    static bool note_ports_get(const clap_plugin*, uint32_t index, bool isInput, clap_note_port_info* info)
    {
        if (!isInput || index != 0) return false;
        info->id = 0;
        info->supported_dialects = CLAP_NOTE_DIALECT_CLAP | CLAP_NOTE_DIALECT_MIDI;
        info->preferred_dialect = CLAP_NOTE_DIALECT_CLAP;
        std::snprintf(info->name, sizeof(info->name), "%s", "Notes In");
        return true;
    }

    // params
    static uint32_t params_count(const clap_plugin* p) { return PlayerPlugin::From(p)->ParamsCount(); }
    static bool params_get_info(const clap_plugin* p, uint32_t index, clap_param_info* info)
    {
        return PlayerPlugin::From(p)->ParamsGetInfo(index, info);
    }
    static bool params_get_value(const clap_plugin* p, clap_id id, double* value) { return PlayerPlugin::From(p)->ParamsGetValue(id, value); }
    static bool params_value_to_text(const clap_plugin* p, clap_id id, double value, char* out, uint32_t size)
    {
        return PlayerPlugin::From(p)->ParamsValueToText(id, value, out, size);
    }
    static bool params_text_to_value(const clap_plugin* p, clap_id id, const char* text, double* value)
    {
        return PlayerPlugin::From(p)->ParamsTextToValue(id, text, value);
    }
    static void params_flush(const clap_plugin* p, const clap_input_events* in, const clap_output_events* out)
    {
        PlayerPlugin::From(p)->ParamsFlush(in, out);
    }

    // state
    static bool state_save(const clap_plugin* p, const clap_ostream* s) { return PlayerPlugin::From(p)->StateSave(s); }
    static bool state_load(const clap_plugin* p, const clap_istream* s) { return PlayerPlugin::From(p)->StateLoad(s); }

    // render
    static bool render_has_hard_realtime_requirement(const clap_plugin*) { return false; }
    static bool render_set(const clap_plugin* p, clap_plugin_render_mode mode)
    {
        PlayerPlugin::From(p)->m_offline.store(mode == CLAP_RENDER_OFFLINE);
        return true;
    }

    // gui
    static bool gui_is_api_supported(const clap_plugin*, const char* api, bool isFloating)
    {
        const char* own = EditorWindow::PlatformApi();
        return !isFloating && own && api && std::strcmp(api, own) == 0;
    }
    static bool gui_get_preferred_api(const clap_plugin*, const char** api, bool* isFloating)
    {
        *api = EditorWindow::PlatformApi();
        *isFloating = false;
        return *api != nullptr;
    }
    static bool gui_create(const clap_plugin* p, const char* api, bool isFloating) { return PlayerPlugin::From(p)->GuiCreate(api, isFloating); }
    static void gui_destroy(const clap_plugin* p) { PlayerPlugin::From(p)->GuiDestroy(); }
    static bool gui_set_scale(const clap_plugin* p, double scale) { return PlayerPlugin::From(p)->GuiSetScale(scale); }
    static bool gui_get_size(const clap_plugin* p, uint32_t* w, uint32_t* h) { return PlayerPlugin::From(p)->GuiGetSize(w, h); }
    static bool gui_can_resize(const clap_plugin*) { return true; }
    static bool gui_get_resize_hints(const clap_plugin*, clap_gui_resize_hints* hints)
    {
        hints->can_resize_horizontally = true;
        hints->can_resize_vertically = true;
        hints->preserve_aspect_ratio = false;
        hints->aspect_ratio_width = 0;
        hints->aspect_ratio_height = 0;
        return true;
    }
    static bool gui_adjust_size(const clap_plugin* p, uint32_t* w, uint32_t* h) { return PlayerPlugin::From(p)->GuiAdjustSize(w, h); }
    static bool gui_set_size(const clap_plugin* p, uint32_t w, uint32_t h) { return PlayerPlugin::From(p)->GuiSetSize(w, h); }
    static bool gui_set_parent(const clap_plugin* p, const clap_window* window) { return PlayerPlugin::From(p)->GuiSetParent(window); }
    static bool gui_set_transient(const clap_plugin*, const clap_window*) { return false; }
    static void gui_suggest_title(const clap_plugin*, const char*) {}
    static bool gui_show(const clap_plugin* p) { return PlayerPlugin::From(p)->GuiShow(); }
    static bool gui_hide(const clap_plugin* p) { return PlayerPlugin::From(p)->GuiHide(); }

    // timer-support, posix-fd-support: the host's run loop drives the X11 editor
    static void timer_on_timer(const clap_plugin* p, clap_id timerId)
    {
        if (auto& editor = PlayerPlugin::From(p)->m_editor) editor->OnTimer(timerId);
    }
    static void posix_fd_on_fd(const clap_plugin* p, int fd, clap_posix_fd_flags_t flags)
    {
        if (auto& editor = PlayerPlugin::From(p)->m_editor) editor->OnPosixFd(fd, flags);
    }
};

namespace
{
const clap_plugin_audio_ports kAudioPorts = {PluginCallbacks::audio_ports_count, PluginCallbacks::audio_ports_get};
const clap_plugin_note_ports kNotePorts = {PluginCallbacks::note_ports_count, PluginCallbacks::note_ports_get};
const clap_plugin_params kParams = {PluginCallbacks::params_count,         PluginCallbacks::params_get_info,
                                    PluginCallbacks::params_get_value,     PluginCallbacks::params_value_to_text,
                                    PluginCallbacks::params_text_to_value, PluginCallbacks::params_flush};
const clap_plugin_state kState = {PluginCallbacks::state_save, PluginCallbacks::state_load};
const clap_plugin_render kRender = {PluginCallbacks::render_has_hard_realtime_requirement, PluginCallbacks::render_set};
const clap_plugin_gui kGui = {PluginCallbacks::gui_is_api_supported,
                              PluginCallbacks::gui_get_preferred_api,
                              PluginCallbacks::gui_create,
                              PluginCallbacks::gui_destroy,
                              PluginCallbacks::gui_set_scale,
                              PluginCallbacks::gui_get_size,
                              PluginCallbacks::gui_can_resize,
                              PluginCallbacks::gui_get_resize_hints,
                              PluginCallbacks::gui_adjust_size,
                              PluginCallbacks::gui_set_size,
                              PluginCallbacks::gui_set_parent,
                              PluginCallbacks::gui_set_transient,
                              PluginCallbacks::gui_suggest_title,
                              PluginCallbacks::gui_show,
                              PluginCallbacks::gui_hide};
const clap_plugin_timer_support kTimerSupport = {PluginCallbacks::timer_on_timer};
const clap_plugin_posix_fd_support kPosixFdSupport = {PluginCallbacks::posix_fd_on_fd};
} // namespace

// =====================================================================================
// Lifetime
// =====================================================================================

const clap_plugin_descriptor* PlayerPlugin::Descriptor() { return &kDescriptor; }

const clap_plugin* PlayerPlugin::Create(const clap_host* host)
{
    auto* self = new PlayerPlugin(host);
    return &self->m_plugin;
}

PlayerPlugin::PlayerPlugin(const clap_host* host) : m_host(host)
{
    m_plugin.desc = &kDescriptor;
    m_plugin.plugin_data = this;
    m_plugin.init = PluginCallbacks::init;
    m_plugin.destroy = PluginCallbacks::destroy;
    m_plugin.activate = PluginCallbacks::activate;
    m_plugin.deactivate = PluginCallbacks::deactivate;
    m_plugin.start_processing = PluginCallbacks::start_processing;
    m_plugin.stop_processing = PluginCallbacks::stop_processing;
    m_plugin.reset = PluginCallbacks::reset;
    m_plugin.process = PluginCallbacks::process;
    m_plugin.get_extension = PluginCallbacks::get_extension;
    m_plugin.on_main_thread = PluginCallbacks::on_main_thread;
    for (uint32_t i = 0; i < kParamCount; ++i) m_params[i].store(Param(i).def, std::memory_order_relaxed);
    for (auto& p : m_ccParam) p.store(-1, std::memory_order_relaxed);
    for (auto& m : m_ccMode) m.store(uint8_t(CcMode::Absolute), std::memory_order_relaxed);
}

PlayerPlugin::~PlayerPlugin()
{
    m_editor.reset();
    m_cloud.reset(); // stops its threads before the engine goes away
}

CloudSession& PlayerPlugin::Cloud()
{
    if (!m_cloud)
        m_cloud = std::make_unique<CloudSession>([host = m_host] {
            if (host && host->request_callback) host->request_callback(host);
        });
    return *m_cloud;
}

void PlayerPlugin::OnMainThread()
{
    if (m_ccMapChanged.exchange(false, std::memory_order_acquire)) MarkDirty();
    if (!m_cloud) return;
    if (auto load = m_cloud->TakeLoad()) LoadSfz(load->first, load->second);
}

bool PlayerPlugin::Init()
{
    if (m_host && m_host->get_extension)
    {
        m_hostParams = static_cast<const clap_host_params*>(m_host->get_extension(m_host, CLAP_EXT_PARAMS));
        m_hostState = static_cast<const clap_host_state*>(m_host->get_extension(m_host, CLAP_EXT_STATE));
        m_standalone = static_cast<const clap_wrapper_standalone_features*>(m_host->get_extension(m_host, CLAP_WRAPPER_STANDALONE_FEATURES));
    }
    // the standalone app opened with an instrument: a file or a name (a host's own arguments are its own)
    if (m_standalone)
    {
        std::vector<std::string> roots{EffectiveLibraryRoot()};
        for (const auto& f : GetSettings().sampleFolders)
            if (std::find(roots.begin(), roots.end(), f) == roots.end()) roots.push_back(f);
        const StartupPatch patch = FindStartupPatch(ProcessArguments(), roots);
        m_startupNote = patch.note;
        if (!patch.path.empty())
        {
            m_startupPatch = patch.path;
            m_engine.RequestLoad(patch.path);
        }
    }
    return true;
}

bool PlayerPlugin::ShowAudioSettings()
{
    return m_standalone && m_standalone->supports_audio_midi_configuration_screen(m_host) && m_standalone->show_audio_midi_configuration_screen(m_host);
}

bool PlayerPlugin::StandaloneAudio(AudioStatus& out) const
{
    clap_wrapper_standalone_audio_status s{};
    if (!m_standalone || !m_standalone->get_audio_status(m_host, &s)) return false;
    out.running = s.running;
    out.sampleRate = s.sample_rate;
    out.bufferSize = s.buffer_size;
    out.error = s.last_error;
    return true;
}

bool PlayerPlugin::Activate(double sampleRate, uint32_t /*minFrames*/, uint32_t maxFrames)
{
    m_engine.Configure(sampleRate, maxFrames);
    {
        // The volume is applied after the effects, by FxChain; sfizz plays at 0 dB.
        std::lock_guard<std::mutex> lk(m_engine.RenderMutex());
        m_engine.Synth().setVolume(0.0f);
    }
    m_fx.Prepare(sampleRate);
    m_appliedEnvelope.fill(-1.0f);
    m_active = true;
    return true;
}

void PlayerPlugin::Deactivate()
{
    m_active = false;
    std::lock_guard<std::mutex> lk(m_voicesMutex);
    m_voicesShownCount = 0;
}

const void* PlayerPlugin::GetExtension(const char* id)
{
    if (!std::strcmp(id, CLAP_EXT_AUDIO_PORTS)) return &kAudioPorts;
    if (!std::strcmp(id, CLAP_EXT_NOTE_PORTS)) return &kNotePorts;
    if (!std::strcmp(id, CLAP_EXT_PARAMS)) return &kParams;
    if (!std::strcmp(id, CLAP_EXT_STATE)) return &kState;
    if (!std::strcmp(id, CLAP_EXT_RENDER)) return &kRender;
    if (!std::strcmp(id, CLAP_EXT_GUI) && EditorWindow::PlatformApi()) return &kGui;
#if defined(__linux__) || defined(__FreeBSD__)
    if (!std::strcmp(id, CLAP_EXT_TIMER_SUPPORT)) return &kTimerSupport;
    if (!std::strcmp(id, CLAP_EXT_POSIX_FD_SUPPORT)) return &kPosixFdSupport;
#endif
    return nullptr;
}

// =====================================================================================
// Audio
// =====================================================================================

clap_process_status PlayerPlugin::Process(const clap_process* pr)
{
    FlushUiEvents(pr->out_events);

    const uint32_t frames = pr->frames_count;
    if (pr->audio_outputs_count < 1 || pr->audio_outputs[0].channel_count < 2 || !pr->audio_outputs[0].data32) return CLAP_PROCESS_ERROR;
    float* outs[2] = {pr->audio_outputs[0].data32[0], pr->audio_outputs[0].data32[1]};

    // Offline bounce: wait for a pending load rather than render silence.
    const bool offline = m_offline.load(std::memory_order_relaxed);
    if (offline && m_engine.Busy()) m_engine.WaitIdle();
    // and for the notes between zones, so that a bounce has them from the start
    while (offline && m_engine.NotesBusy())
    {
        if (m_engine.Busy())
            m_engine.WaitIdle();
        else
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }

    std::unique_lock<std::mutex> lk(m_engine.RenderMutex(), std::try_to_lock);
    const uint32_t nEvents = pr->in_events ? pr->in_events->size(pr->in_events) : 0;
    if (!lk.owns_lock())
    {
        // The loader owns the synth: keep parameter values, drop notes, let the effects ring out.
        for (uint32_t i = 0; i < nEvents; ++i) HandleEvent(pr->in_events->get(pr->in_events, i), false);
        PushCcMoves(pr->out_events);
        m_noteRead.store(m_noteWrite.load(std::memory_order_acquire), std::memory_order_release);
        m_keysDown[0].store(0, std::memory_order_relaxed);
        m_keysDown[1].store(0, std::memory_order_relaxed);
        {
            std::unique_lock<std::mutex> vl(m_voicesMutex, std::try_to_lock);
            if (vl.owns_lock()) m_voicesShownCount = 0;
        }
        std::memset(outs[0], 0, frames * sizeof(float));
        std::memset(outs[1], 0, frames * sizeof(float));
        m_fx.Process(outs[0], outs[1], frames, CurrentFx());
        pr->audio_outputs[0].constant_mask = 0;
        return CLAP_PROCESS_CONTINUE;
    }

    sfz::Sfizz& synth = m_engine.Synth();
    if (offline != m_freewheeling)
    {
        m_freewheeling = offline;
        if (offline)
            synth.enableFreeWheeling();
        else
            synth.disableFreeWheeling();
    }

    // sfizz sets a voice's envelope up when the note starts: the envelope is applied before each
    // note-on (an automation event just before a note counts)
    ApplyEnvelope();
    for (uint32_t i = 0; i < nEvents; ++i) HandleEvent(pr->in_events->get(pr->in_events, i), true);
    PushCcMoves(pr->out_events);
    DrainUiNotes();

    synth.renderBlock(outs, frames, 1);
    m_fx.Process(outs[0], outs[1], frames, CurrentFx());
    pr->audio_outputs[0].constant_mask = 0;
    m_engine.activeVoices.store(synth.getNumActiveVoices(), std::memory_order_relaxed);
    m_renderedFrames += frames;
    {
        const int n = synth.getPlayingVoices(m_voicesRt.data(), kShownVoices);
        std::unique_lock<std::mutex> vl(m_voicesMutex, std::try_to_lock);
        if (vl.owns_lock())
        {
            for (int i = 0; i < n; ++i)
            {
                const auto& v = m_voicesRt[size_t(i)];
                m_voicesShown[size_t(i)] = {v, m_renderedFrames - uint64_t(std::max(v.age, 0)), -1};
            }
            m_voicesShownCount = n;
            m_voicesSerial = m_engine.SynthSerial();
        }
    }
    for (int c = 0; c < 2; ++c)
    {
        const float p = c ? m_fx.PeakRight() : m_fx.PeakLeft();
        if (p > m_peak[c].load(std::memory_order_relaxed)) m_peak[c].store(p, std::memory_order_relaxed);
    }
    return CLAP_PROCESS_CONTINUE;
}

FxSettings PlayerPlugin::CurrentFx() const
{
    auto v = [this](clap_id id) { return float(ParamValue(id)); };
    auto u = [this](clap_id id) { return float(ToUnits(id, ParamValue(id))); };
    FxSettings s;
    s.gain = float(DbToGain(ParamValue(kParamVolume)));
    s.pan = v(kParamPan);
    s.filterType = int(ParamValue(kParamFilterType) + 0.5);
    s.cutoffHz = u(kParamCutoff);
    s.resonance = v(kParamResonance);
    s.chorusHz = u(kParamChorusRate);
    s.chorusDepth = v(kParamChorusDepth);
    s.chorusMix = v(kParamChorusMix);
    s.delaySec = u(kParamDelayTime);
    s.delayFeedback = 0.9f * v(kParamDelayFeedback);
    s.delayMix = v(kParamDelayMix);
    s.reverbSize = v(kParamReverbSize);
    s.reverbTone = v(kParamReverbTone);
    s.reverbMix = v(kParamReverbMix);
    return s;
}

void PlayerPlugin::ApplyEnvelope()
{
    const std::array<float, 5> env = {float(ParamValue(kParamEnvMode) >= 0.5 ? 1 : 0), float(ToUnits(kParamAttack, ParamValue(kParamAttack))),
                                      float(ToUnits(kParamDecay, ParamValue(kParamDecay))), float(ParamValue(kParamSustain)),
                                      float(ToUnits(kParamRelease, ParamValue(kParamRelease)))};
    if (env == m_appliedEnvelope) return;
    m_appliedEnvelope = env;
    m_engine.Synth().setAmpEnvelopeOverride(env[0] > 0, env[1], env[2], env[3], env[4]);
}

void PlayerPlugin::SetKeyDown(int key, bool down)
{
    if (key < 0 || key > 127) return;
    auto& word = m_keysDown[key >> 6];
    const uint64_t bit = uint64_t(1) << (key & 63);
    const uint64_t old = word.load(std::memory_order_relaxed);
    word.store(down ? (old | bit) : (old & ~bit), std::memory_order_relaxed);
}

bool PlayerPlugin::KeyDown(int key) const
{
    if (key < 0 || key > 127) return false;
    return (m_keysDown[key >> 6].load(std::memory_order_relaxed) >> (key & 63)) & 1;
}

void PlayerPlugin::TakePeaks(float& left, float& right)
{
    left = m_peak[0].exchange(0.0f, std::memory_order_relaxed);
    right = m_peak[1].exchange(0.0f, std::memory_order_relaxed);
}

void PlayerPlugin::PlayingVoices(std::vector<ShownVoice>& out) const
{
    uint32_t serial = 0;
    const auto origins = m_engine.NoteOrigins(serial);
    std::lock_guard<std::mutex> lk(m_voicesMutex);
    out.clear();
    if (!origins)
    {
        out.assign(m_voicesShown.begin(), m_voicesShown.begin() + m_voicesShownCount);
        return;
    }
    if (serial != m_voicesSerial) return; // voices of a synth loaded before: gone with the next block
    // the synth plays the instrument with rendered notes: its regions by those of the file
    for (int i = 0; i < m_voicesShownCount; ++i)
    {
        ShownVoice v = m_voicesShown[size_t(i)];
        const int id = v.voice.regionId;
        if (id < 0 || size_t(id) >= origins->size() || (*origins)[size_t(id)].id < 0) continue;
        v.voice.regionId = (*origins)[size_t(id)].id;
        v.renderedKey = (*origins)[size_t(id)].key;
        out.push_back(v);
    }
}

void PlayerPlugin::SetNoteSettings(const NoteSettings& s)
{
    if (s == m_engine.GetNoteSettings()) return;
    m_engine.SetNoteSettings(s);
    MarkDirty();
}

void PlayerPlugin::PlayNoteFromUi(int key, float velocity)
{
    if (key < 0 || key > 127) return;
    const uint32_t w = m_noteWrite.load(std::memory_order_relaxed);
    if (w - m_noteRead.load(std::memory_order_acquire) >= kNoteQueueSize) return;
    m_noteQueue[w % kNoteQueueSize] = UiNote{uint8_t(key), std::clamp(velocity, 0.01f, 1.0f)};
    m_noteWrite.store(w + 1, std::memory_order_release);
}

void PlayerPlugin::StopNoteFromUi(int key)
{
    if (key < 0 || key > 127) return;
    const uint32_t w = m_noteWrite.load(std::memory_order_relaxed);
    if (w - m_noteRead.load(std::memory_order_acquire) >= kNoteQueueSize) return;
    m_noteQueue[w % kNoteQueueSize] = UiNote{uint8_t(key), 0.0f};
    m_noteWrite.store(w + 1, std::memory_order_release);
}

void PlayerPlugin::DrainUiNotes()
{
    uint32_t r = m_noteRead.load(std::memory_order_relaxed);
    const uint32_t w = m_noteWrite.load(std::memory_order_acquire);
    for (; r != w; ++r)
    {
        const UiNote n = m_noteQueue[r % kNoteQueueSize];
        if (n.velocity > 0)
            NoteOn(0, n.key, n.velocity);
        else
            NoteOff(0, n.key, 0.0f);
    }
    m_noteRead.store(r, std::memory_order_release);
}

void PlayerPlugin::ResetMono()
{
    m_heldCount = 0;
    m_monoKey = -1;
}

void PlayerPlugin::NoteOn(int time, int key, float velocity)
{
    sfz::Sfizz& synth = m_engine.Synth();
    const float v = CurveVelocity(velocity, ParamValue(kParamVelCurve));
    const bool mono = ParamValue(kParamPlayMode) >= 0.5;
    if (mono != m_monoWas)
    {
        ResetMono();
        m_monoWas = mono;
    }
    ApplyEnvelope();
    if (mono)
    {
        // the note sounding gives way, and comes back if this one is let go while it is still held
        if (m_monoKey >= 0 && m_monoKey != key) synth.hdNoteOff(time, m_monoKey, 0.0f);
        int n = 0;
        for (int i = 0; i < m_heldCount; ++i)
            if (m_held[size_t(i)].key != key) m_held[size_t(n++)] = m_held[size_t(i)];
        m_heldCount = n;
        if (m_heldCount == kMaxHeld)
        {
            for (int i = 1; i < kMaxHeld; ++i) m_held[size_t(i - 1)] = m_held[size_t(i)];
            --m_heldCount;
        }
        m_held[size_t(m_heldCount++)] = HeldKey{key, v};
        m_monoKey = key;
    }
    synth.hdNoteOn(time, key, v);
    SetKeyDown(key, true);
    if (key >= 0 && key < 128)
    {
        m_keyVelocity[size_t(key)].store(velocity, std::memory_order_relaxed);
        m_keyHits[size_t(key)].fetch_add(1, std::memory_order_release);
    }
}

void PlayerPlugin::NoteOff(int time, int key, float velocity)
{
    sfz::Sfizz& synth = m_engine.Synth();
    SetKeyDown(key, false);
    const bool mono = ParamValue(kParamPlayMode) >= 0.5;
    if (!mono || mono != m_monoWas)
    {
        synth.hdNoteOff(time, key, velocity);
        return;
    }
    bool held = false;
    int n = 0;
    for (int i = 0; i < m_heldCount; ++i)
    {
        if (m_held[size_t(i)].key == key)
            held = true;
        else
            m_held[size_t(n++)] = m_held[size_t(i)];
    }
    m_heldCount = n;
    if (!held || key == m_monoKey) synth.hdNoteOff(time, key, velocity); // a held key that was not sounding has nothing to release
    if (key == m_monoKey)
    {
        // back to the last key still held
        m_monoKey = -1;
        if (m_heldCount > 0)
        {
            const HeldKey back = m_held[size_t(m_heldCount - 1)];
            ApplyEnvelope();
            synth.hdNoteOn(time, back.key, back.velocity);
            m_monoKey = back.key;
        }
    }
}

void PlayerPlugin::HandleEvent(const clap_event_header* hdr, bool synthLocked)
{
    if (hdr->space_id != CLAP_CORE_EVENT_SPACE_ID) return;

    if (hdr->type == CLAP_EVENT_PARAM_VALUE)
    {
        const auto* ev = reinterpret_cast<const clap_event_param_value*>(hdr);
        if (ev->param_id < kParamCount) m_params[ev->param_id].store(ClampParam(ev->param_id, ev->value), std::memory_order_relaxed);
        return;
    }
    if (hdr->type == CLAP_EVENT_MIDI)
    {
        // learnt controllers move their parameters even while an instrument loads
        const auto* ev = reinterpret_cast<const clap_event_midi*>(hdr);
        if ((ev->data[0] & 0xF0) == 0xB0 && HandleMappedCc(ev->data[1] & 0x7F, ev->data[2] & 0x7F)) return;
    }
    if (!synthLocked) return;

    sfz::Sfizz& synth = m_engine.Synth();
    const int time = int(hdr->time);
    switch (hdr->type)
    {
    case CLAP_EVENT_NOTE_ON:
    {
        const auto* ev = reinterpret_cast<const clap_event_note*>(hdr);
        if (ev->key < 0 || ev->key > 127) break;
        if (ev->velocity <= 0.0)
            NoteOff(time, ev->key, 0.0f);
        else
            NoteOn(time, ev->key, float(std::min(ev->velocity, 1.0)));
        break;
    }
    case CLAP_EVENT_NOTE_OFF:
    {
        const auto* ev = reinterpret_cast<const clap_event_note*>(hdr);
        if (ev->key >= 0 && ev->key <= 127)
            NoteOff(time, ev->key, float(std::clamp(ev->velocity, 0.0, 1.0)));
        else
        {
            ResetMono();
            for (int k = 0; k < 128; ++k)
            {
                synth.hdNoteOff(time, k, 0.0f); // wildcard: release all
                SetKeyDown(k, false);
            }
        }
        break;
    }
    case CLAP_EVENT_NOTE_CHOKE:
    {
        const auto* ev = reinterpret_cast<const clap_event_note*>(hdr);
        if (ev->key >= 0 && ev->key <= 127)
        {
            synth.hdNoteOff(time, ev->key, 0.0f);
            SetKeyDown(ev->key, false);
            int n = 0; // a choked key is gone from mono mode's held keys, with no hand-back
            for (int i = 0; i < m_heldCount; ++i)
                if (m_held[size_t(i)].key != ev->key) m_held[size_t(n++)] = m_held[size_t(i)];
            m_heldCount = n;
            if (m_monoKey == ev->key) m_monoKey = -1;
        }
        else
        {
            ResetMono();
            synth.allSoundOff();
            m_keysDown[0].store(0, std::memory_order_relaxed);
            m_keysDown[1].store(0, std::memory_order_relaxed);
        }
        break;
    }
    case CLAP_EVENT_MIDI:
    {
        const auto* ev = reinterpret_cast<const clap_event_midi*>(hdr);
        HandleMidi(hdr->time, ev->data);
        break;
    }
    default: break;
    }
}

void PlayerPlugin::HandleMidi(uint32_t time, const uint8_t d[3])
{
    sfz::Sfizz& synth = m_engine.Synth();
    const int t = int(time);
    switch (d[0] & 0xF0)
    {
    case 0x80: NoteOff(t, d[1] & 0x7F, float(d[2] & 0x7F) / 127.0f); break;
    case 0x90:
        if ((d[2] & 0x7F) == 0)
            NoteOff(t, d[1] & 0x7F, 0.0f);
        else
            NoteOn(t, d[1] & 0x7F, float(d[2] & 0x7F) / 127.0f);
        break;
    case 0xA0: synth.polyAftertouch(t, d[1] & 0x7F, d[2] & 0x7F); break;
    case 0xB0:
        if (d[1] == 120 || d[1] == 123) // all sound off / all notes off
        {
            ResetMono();
            synth.allSoundOff();
            m_keysDown[0].store(0, std::memory_order_relaxed);
            m_keysDown[1].store(0, std::memory_order_relaxed);
        }
        else
            synth.cc(t, d[1] & 0x7F, d[2] & 0x7F);
        break;
    case 0xC0: synth.programChange(t, d[1] & 0x7F); break;
    case 0xD0: synth.channelAftertouch(t, d[1] & 0x7F); break;
    case 0xE0: synth.pitchWheel(t, int((d[2] & 0x7F) << 7 | (d[1] & 0x7F)) - 8192); break;
    default: break;
    }
}

// =====================================================================================
// MIDI learn
// =====================================================================================

bool PlayerPlugin::HandleMappedCc(int cc, int value)
{
    if (cc < 0 || cc >= 120) return false; // channel mode messages (all notes off, ...) stay what they are
    int learn = m_learnParam.load(std::memory_order_acquire);
    if (learn >= 0 && learn < int(kParamCount) && m_learnParam.compare_exchange_strong(learn, -1, std::memory_order_acq_rel))
    {
        for (size_t i = 0; i < m_ccParam.size(); ++i)
        {
            int was = learn; // the parameter leaves the controller it followed
            m_ccParam[i].compare_exchange_strong(was, -1, std::memory_order_relaxed);
        }
        m_ccSteps[size_t(cc)] = 0;
        m_ccMode[size_t(cc)].store(m_learnMode.load(std::memory_order_relaxed), std::memory_order_relaxed);
        m_ccParam[size_t(cc)].store(learn, std::memory_order_release);
        m_ccMapChanged.store(true, std::memory_order_release);
        if (m_host && m_host->request_callback) m_host->request_callback(m_host);
    }
    const int id = m_ccParam[size_t(cc)].load(std::memory_order_acquire);
    if (id < 0 || id >= int(kParamCount)) return false;
    const CcMode mode = CcMode(m_ccMode[size_t(cc)].load(std::memory_order_relaxed));
    if (mode == CcMode::Absolute)
        m_params[size_t(id)].store(ClampParam(clap_id(id), ParamFromCc(clap_id(id), value)), std::memory_order_relaxed);
    else
        NudgeParam(cc, clap_id(id), CcSteps(mode, value));
    m_ccMoved |= 1u << id;
    return true;
}

void PlayerPlugin::NudgeParam(int cc, clap_id id, int steps)
{
    if (steps == 0) return;
    const ParamSpec& p = Param(id);
    double v = ParamValue(id);
    if (p.unit == Unit::Choice)
    {
        // a few steps of the encoder per choice
        constexpr int kStepsPerChoice = 6;
        int& acc = m_ccSteps[size_t(cc)];
        acc += steps;
        const int choices = acc / kStepsPerChoice;
        acc -= choices * kStepsPerChoice;
        v = std::round(v) + choices;
    }
    else
        v = ParamAtPos(id, ParamPos(id, v) + float(steps) / 200.0f); // as fine as dragging the knob
    m_params[size_t(id)].store(ClampParam(id, v), std::memory_order_relaxed);
}

void PlayerPlugin::PushCcMoves(const clap_output_events* out)
{
    if (!m_ccMoved) return;
    for (uint32_t id = 0; id < kParamCount; ++id)
    {
        if (!(m_ccMoved & (1u << id)) || !out) continue;
        clap_event_param_value pv{};
        pv.header.size = sizeof(pv);
        pv.header.time = 0;
        pv.header.space_id = CLAP_CORE_EVENT_SPACE_ID;
        pv.header.type = CLAP_EVENT_PARAM_VALUE;
        pv.param_id = id;
        pv.note_id = -1;
        pv.port_index = -1;
        pv.channel = -1;
        pv.key = -1;
        pv.value = ParamValue(id);
        out->try_push(out, &pv.header);
    }
    m_ccMoved = 0;
}

void PlayerPlugin::StartMidiLearn(clap_id id, CcMode mode)
{
    if (id >= kParamCount) return;
    m_learnMode.store(uint8_t(mode), std::memory_order_relaxed);
    m_learnParam.store(int(id), std::memory_order_release);
}

CcMode PlayerPlugin::CcModeOf(clap_id id) const
{
    const int cc = CcOfParam(id);
    return cc >= 0 ? CcMode(m_ccMode[size_t(cc)].load(std::memory_order_relaxed)) : CcMode::Absolute;
}

void PlayerPlugin::SetCcMode(clap_id id, CcMode mode)
{
    const int cc = CcOfParam(id);
    if (cc < 0 || CcModeOf(id) == mode) return;
    m_ccMode[size_t(cc)].store(uint8_t(mode), std::memory_order_relaxed);
    MarkDirty();
}

clap_id PlayerPlugin::MidiLearnParam() const
{
    const int id = m_learnParam.load(std::memory_order_acquire);
    return id >= 0 ? clap_id(id) : CLAP_INVALID_ID;
}

int PlayerPlugin::CcOfParam(clap_id id) const
{
    for (size_t cc = 0; cc < m_ccParam.size(); ++cc)
        if (m_ccParam[cc].load(std::memory_order_relaxed) == int(id)) return int(cc);
    return -1;
}

void PlayerPlugin::ForgetCc(clap_id id)
{
    bool forgot = false;
    for (auto& p : m_ccParam)
    {
        int was = int(id);
        forgot |= p.compare_exchange_strong(was, -1, std::memory_order_acq_rel);
    }
    if (forgot) MarkDirty();
}

void PlayerPlugin::ForgetAllCc()
{
    for (auto& p : m_ccParam) p.store(-1, std::memory_order_release);
    MarkDirty();
}

// =====================================================================================
// Parameters
// =====================================================================================

bool PlayerPlugin::ParamsGetInfo(uint32_t index, clap_param_info* info) const
{
    if (index >= kParamCount) return false;
    const ParamSpec& p = Param(index);
    std::memset(info, 0, sizeof(*info));
    info->id = p.id;
    info->flags = CLAP_PARAM_IS_AUTOMATABLE;
    if (p.unit == Unit::Choice) info->flags |= CLAP_PARAM_IS_STEPPED | CLAP_PARAM_IS_ENUM;
    std::snprintf(info->name, sizeof(info->name), "%s", p.name);
    std::snprintf(info->module, sizeof(info->module), "%s", p.module);
    info->min_value = p.min;
    info->max_value = p.max;
    info->default_value = p.def;
    return true;
}

bool PlayerPlugin::ParamsGetValue(clap_id id, double* value) const
{
    if (id >= kParamCount) return false;
    *value = ParamValue(id);
    return true;
}

bool PlayerPlugin::ParamsValueToText(clap_id id, double value, char* out, uint32_t size) const
{
    if (id >= kParamCount || size == 0) return false;
    std::snprintf(out, size, "%s", FormatParam(id, value).c_str());
    return true;
}

bool PlayerPlugin::ParamsTextToValue(clap_id id, const char* text, double* value) const
{
    if (id >= kParamCount || !text) return false;
    double v = 0;
    if (!ParseParam(id, text, v)) return false;
    *value = ClampParam(id, v);
    return true;
}

void PlayerPlugin::ParamsFlush(const clap_input_events* in, const clap_output_events* out)
{
    const uint32_t n = in ? in->size(in) : 0;
    for (uint32_t i = 0; i < n; ++i) HandleEvent(in->get(in, i), false);
    PushCcMoves(out);
    FlushUiEvents(out);
}

void PlayerPlugin::PushUiEvent(UiEvent::Type type, clap_id param, double value)
{
    const uint32_t w = m_uiWrite.load(std::memory_order_relaxed);
    const uint32_t r = m_uiRead.load(std::memory_order_acquire);
    if (w - r >= kUiQueueSize) return; // full: the host is not processing; drop
    m_uiQueue[w % kUiQueueSize] = UiEvent{type, param, value};
    m_uiWrite.store(w + 1, std::memory_order_release);
}

void PlayerPlugin::FlushUiEvents(const clap_output_events* out)
{
    uint32_t r = m_uiRead.load(std::memory_order_relaxed);
    const uint32_t w = m_uiWrite.load(std::memory_order_acquire);
    for (; r != w; ++r)
    {
        const UiEvent ev = m_uiQueue[r % kUiQueueSize];
        if (!out) continue;
        if (ev.type == UiEvent::Value)
        {
            clap_event_param_value pv{};
            pv.header.size = sizeof(pv);
            pv.header.time = 0;
            pv.header.space_id = CLAP_CORE_EVENT_SPACE_ID;
            pv.header.type = CLAP_EVENT_PARAM_VALUE;
            pv.header.flags = 0;
            pv.param_id = ev.param;
            pv.cookie = nullptr;
            pv.note_id = -1;
            pv.port_index = -1;
            pv.channel = -1;
            pv.key = -1;
            pv.value = ev.value;
            out->try_push(out, &pv.header);
        }
        else
        {
            clap_event_param_gesture g{};
            g.header.size = sizeof(g);
            g.header.time = 0;
            g.header.space_id = CLAP_CORE_EVENT_SPACE_ID;
            g.header.type = uint16_t(ev.type == UiEvent::GestureBegin ? CLAP_EVENT_PARAM_GESTURE_BEGIN : CLAP_EVENT_PARAM_GESTURE_END);
            g.header.flags = 0;
            g.param_id = ev.param;
            out->try_push(out, &g.header);
        }
    }
    m_uiRead.store(r, std::memory_order_release);
}

void PlayerPlugin::BeginGesture(clap_id id)
{
    if (id >= kParamCount) return;
    PushUiEvent(UiEvent::GestureBegin, id, 0.0);
    if (m_hostParams) m_hostParams->request_flush(m_host);
}

void PlayerPlugin::SetParamFromUi(clap_id id, double value)
{
    if (id >= kParamCount) return;
    value = ClampParam(id, value);
    m_params[id].store(value, std::memory_order_relaxed);
    PushUiEvent(UiEvent::Value, id, value);
    if (m_hostParams) m_hostParams->request_flush(m_host);
}

void PlayerPlugin::EndGesture(clap_id id)
{
    if (id >= kParamCount) return;
    PushUiEvent(UiEvent::GestureEnd, id, 0.0);
    if (m_hostParams) m_hostParams->request_flush(m_host);
    MarkDirty();
}

void PlayerPlugin::ChangeParamFromUi(clap_id id, double value)
{
    BeginGesture(id);
    SetParamFromUi(id, value);
    EndGesture(id);
}

// =====================================================================================
// State
// =====================================================================================

void PlayerPlugin::MarkDirty()
{
    if (m_hostState) m_hostState->mark_dirty(m_host);
}

void PlayerPlugin::LoadSfz(const std::string& utf8Path, const std::string& assetId)
{
    m_startupNote.clear();
    m_assetId = utf8Path.empty() ? std::string() : assetId;
    m_engine.RequestLoad(utf8Path);
    MarkDirty();
}

bool PlayerPlugin::StateSave(const clap_ostream* stream)
{
    PluginState s;
    s.sfzPath = m_engine.RequestedPath();
    s.assetId = m_assetId;
    for (uint32_t i = 0; i < kParamCount; ++i) s.params.emplace_back(Param(i).key, ParamValue(i));
    const NoteSettings notes = m_engine.GetNoteSettings();
    s.params.emplace_back("notes_between_zones", notes.on ? 1.0 : 0.0);
    s.params.emplace_back("notes_formant_share", double(notes.formantShare));
    for (size_t cc = 0; cc < m_ccParam.size(); ++cc)
        if (const int id = m_ccParam[cc].load(std::memory_order_acquire); id >= 0 && id < int(kParamCount))
        {
            const CcMode mode = CcMode(m_ccMode[cc].load(std::memory_order_relaxed));
            s.midiCc.emplace_back(int(cc), mode == CcMode::Absolute ? std::string(Param(clap_id(id)).key)
                                                                    : std::string(Param(clap_id(id)).key) + " " + CcModeKey(mode));
        }
    const std::string text = SerializeState(s);
    size_t done = 0;
    while (done < text.size())
    {
        const int64_t n = stream->write(stream, text.data() + done, text.size() - done);
        if (n <= 0) return false;
        done += size_t(n);
    }
    return true;
}

bool PlayerPlugin::StateLoad(const clap_istream* stream)
{
    std::string text;
    char buf[4096];
    for (;;)
    {
        const int64_t n = stream->read(stream, buf, sizeof(buf));
        if (n < 0) return false;
        if (n == 0) break;
        text.append(buf, size_t(n));
        if (text.size() > (1u << 20)) return false; // not our state
    }
    PluginState s;
    if (!ParseState(text, s)) return false;
    // Parameters the state does not mention (older versions) go back to their defaults.
    for (uint32_t i = 0; i < kParamCount; ++i) m_params[i].store(Param(i).def, std::memory_order_relaxed);
    NoteSettings notes; // a state from before them: on, as new instances have them
    for (const auto& [key, value] : s.params)
    {
        if (key == "notes_between_zones")
            notes.on = value != 0.0;
        else if (key == "notes_formant_share")
            notes.formantShare = float(std::clamp(value, 0.0, 1.0));
        else if (const ParamSpec* p = FindParam(key))
            m_params[p->id].store(ClampParam(p->id, value), std::memory_order_relaxed);
    }
    m_engine.SetNoteSettings(notes); // before the load below, which then renders with them
    // the project's MIDI learn replaces this instance's
    for (auto& p : m_ccParam) p.store(-1, std::memory_order_relaxed);
    for (const auto& [cc, value] : s.midiCc)
    {
        // "filter_cutoff" or "filter_cutoff relative": the parameter, then how the controller sends
        const size_t space = value.find(' ');
        const ParamSpec* p = FindParam(value.substr(0, space));
        if (!p || cc < 0 || cc >= 120 || CcOfParam(p->id) >= 0) continue;
        m_ccMode[size_t(cc)].store(uint8_t(space == std::string::npos ? CcMode::Absolute : CcModeFromKey(value.substr(space + 1))),
                                   std::memory_order_relaxed);
        m_ccSteps[size_t(cc)] = 0;
        m_ccParam[size_t(cc)].store(int(p->id), std::memory_order_release);
    }
    m_assetId = s.assetId;
    // the standalone restores its last session after init(): the instrument from the command line
    // stays, the rest of the session (volume, effects, MIDI learn) comes back
    if (!m_startupPatch.empty())
    {
        s.sfzPath = std::move(m_startupPatch);
        m_startupPatch.clear();
        m_assetId.clear();
    }
    if (s.sfzPath != m_engine.RequestedPath()) m_engine.RequestLoad(s.sfzPath);
    if (m_hostParams) m_hostParams->rescan(m_host, CLAP_PARAM_RESCAN_VALUES);
    return true;
}

// =====================================================================================
// GUI
// =====================================================================================

namespace
{
double ToPhysical(double scale) { return EditorWindow::UsesPhysicalPixels() ? scale : 1.0; }
} // namespace

bool PlayerPlugin::GuiCreate(const char* api, bool isFloating)
{
    if (isFloating || !api || !EditorWindow::PlatformApi() || std::strcmp(api, EditorWindow::PlatformApi()) != 0) return false;
    if (m_editor) return true;
    m_startupPatch.clear(); // the session is restored by now; a state opened later is all its own
    uint32_t w = 0, h = 0;
    GuiGetSize(&w, &h);
    m_editor = EditorWindow::Create(*this, w, h, m_guiScale);
    return m_editor != nullptr;
}

void PlayerPlugin::GuiDestroy() { m_editor.reset(); }

bool PlayerPlugin::GuiSetScale(double scale)
{
    if (!EditorWindow::UsesPhysicalPixels()) return false; // cocoa: the OS scales for us
    if (scale <= 0.0) return false;
    m_guiScale = scale;
    if (m_editor) m_editor->SetScale(scale);
    return true;
}

bool PlayerPlugin::GuiGetSize(uint32_t* width, uint32_t* height)
{
    const double k = ToPhysical(m_guiScale);
    *width = m_guiWidth ? m_guiWidth : uint32_t(EditorWindow::kDefaultWidth * k);
    *height = m_guiHeight ? m_guiHeight : uint32_t(EditorWindow::kDefaultHeight * k);
    return true;
}

bool PlayerPlugin::GuiAdjustSize(uint32_t* width, uint32_t* height)
{
    const double k = ToPhysical(m_guiScale);
    *width = std::max(*width, uint32_t(EditorWindow::kMinWidth * k));
    *height = std::max(*height, uint32_t(EditorWindow::kMinHeight * k));
    return true;
}

bool PlayerPlugin::GuiSetSize(uint32_t width, uint32_t height)
{
    GuiAdjustSize(&width, &height);
    m_guiWidth = width;
    m_guiHeight = height;
    if (m_editor) m_editor->SetSize(width, height);
    return true;
}

bool PlayerPlugin::GuiSetParent(const clap_window* window) { return m_editor && m_editor->SetParent(window); }

bool PlayerPlugin::GuiShow()
{
    if (!m_editor) return false;
    m_editor->Show(true);
    return true;
}

bool PlayerPlugin::GuiHide()
{
    if (!m_editor) return false;
    m_editor->Show(false);
    return true;
}

} // namespace scp
