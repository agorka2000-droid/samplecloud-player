#include "player_plugin.h"

#include "cloud_session.h"
#include "editor_window.h"
#include "plugin_info.h"
#include "plugin_state.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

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

constexpr double kMuteDb = -144.0;

double ClampVolume(double db) { return std::clamp(db, kVolumeMinDb, kVolumeMaxDb); }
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
    if (!m_cloud) return;
    if (auto load = m_cloud->TakeLoad()) LoadSfz(load->first, load->second);
}

bool PlayerPlugin::Init()
{
    if (m_host && m_host->get_extension)
    {
        m_hostParams = static_cast<const clap_host_params*>(m_host->get_extension(m_host, CLAP_EXT_PARAMS));
        m_hostState = static_cast<const clap_host_state*>(m_host->get_extension(m_host, CLAP_EXT_STATE));
    }
    return true;
}

bool PlayerPlugin::Activate(double sampleRate, uint32_t /*minFrames*/, uint32_t maxFrames)
{
    m_engine.Configure(sampleRate, maxFrames);
    m_appliedVolumeDb = 1e9;
    m_active = true;
    return true;
}

void PlayerPlugin::Deactivate() { m_active = false; }

const void* PlayerPlugin::GetExtension(const char* id)
{
    if (!std::strcmp(id, CLAP_EXT_AUDIO_PORTS)) return &kAudioPorts;
    if (!std::strcmp(id, CLAP_EXT_NOTE_PORTS)) return &kNotePorts;
    if (!std::strcmp(id, CLAP_EXT_PARAMS)) return &kParams;
    if (!std::strcmp(id, CLAP_EXT_STATE)) return &kState;
    if (!std::strcmp(id, CLAP_EXT_RENDER)) return &kRender;
    if (!std::strcmp(id, CLAP_EXT_GUI) && EditorWindow::PlatformApi()) return &kGui;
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

    std::unique_lock<std::mutex> lk(m_engine.RenderMutex(), std::try_to_lock);
    const uint32_t nEvents = pr->in_events ? pr->in_events->size(pr->in_events) : 0;
    if (!lk.owns_lock())
    {
        // The loader owns the synth: keep parameter values, drop notes, output silence.
        for (uint32_t i = 0; i < nEvents; ++i) HandleEvent(pr->in_events->get(pr->in_events, i), false);
        std::memset(outs[0], 0, frames * sizeof(float));
        std::memset(outs[1], 0, frames * sizeof(float));
        pr->audio_outputs[0].constant_mask = 3;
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

    for (uint32_t i = 0; i < nEvents; ++i) HandleEvent(pr->in_events->get(pr->in_events, i), true);
    ApplyVolume(m_volumeDb.load(std::memory_order_relaxed));

    synth.renderBlock(outs, frames, 1);
    pr->audio_outputs[0].constant_mask = 0;
    m_engine.activeVoices.store(synth.getNumActiveVoices(), std::memory_order_relaxed);
    return CLAP_PROCESS_CONTINUE;
}

void PlayerPlugin::ApplyVolume(double db)
{
    if (db == m_appliedVolumeDb) return;
    m_appliedVolumeDb = db;
    m_engine.Synth().setVolume(float(db <= kVolumeMinDb + 1e-6 ? kMuteDb : db));
}

void PlayerPlugin::HandleEvent(const clap_event_header* hdr, bool synthLocked)
{
    if (hdr->space_id != CLAP_CORE_EVENT_SPACE_ID) return;

    if (hdr->type == CLAP_EVENT_PARAM_VALUE)
    {
        const auto* ev = reinterpret_cast<const clap_event_param_value*>(hdr);
        if (ev->param_id == kParamVolume) m_volumeDb.store(ClampVolume(ev->value), std::memory_order_relaxed);
        return;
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
            synth.hdNoteOff(time, ev->key, 0.0f);
        else
            synth.hdNoteOn(time, ev->key, float(std::min(ev->velocity, 1.0)));
        break;
    }
    case CLAP_EVENT_NOTE_OFF:
    {
        const auto* ev = reinterpret_cast<const clap_event_note*>(hdr);
        if (ev->key >= 0 && ev->key <= 127)
            synth.hdNoteOff(time, ev->key, float(std::clamp(ev->velocity, 0.0, 1.0)));
        else
            for (int k = 0; k < 128; ++k) synth.hdNoteOff(time, k, 0.0f); // wildcard: release all
        break;
    }
    case CLAP_EVENT_NOTE_CHOKE:
    {
        const auto* ev = reinterpret_cast<const clap_event_note*>(hdr);
        if (ev->key >= 0 && ev->key <= 127)
            synth.hdNoteOff(time, ev->key, 0.0f);
        else
            synth.allSoundOff();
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
    case 0x80: synth.noteOff(t, d[1] & 0x7F, d[2] & 0x7F); break;
    case 0x90:
        if ((d[2] & 0x7F) == 0)
            synth.noteOff(t, d[1] & 0x7F, 0);
        else
            synth.noteOn(t, d[1] & 0x7F, d[2] & 0x7F);
        break;
    case 0xA0: synth.polyAftertouch(t, d[1] & 0x7F, d[2] & 0x7F); break;
    case 0xB0:
        if (d[1] == 120 || d[1] == 123) // all sound off / all notes off
            synth.allSoundOff();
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
// Parameters
// =====================================================================================

bool PlayerPlugin::ParamsGetInfo(uint32_t index, clap_param_info* info) const
{
    if (index != 0) return false;
    std::memset(info, 0, sizeof(*info));
    info->id = kParamVolume;
    info->flags = CLAP_PARAM_IS_AUTOMATABLE;
    std::snprintf(info->name, sizeof(info->name), "%s", "Volume");
    info->module[0] = 0;
    info->min_value = kVolumeMinDb;
    info->max_value = kVolumeMaxDb;
    info->default_value = kVolumeDefaultDb;
    return true;
}

bool PlayerPlugin::ParamsGetValue(clap_id id, double* value) const
{
    if (id != kParamVolume) return false;
    *value = m_volumeDb.load(std::memory_order_relaxed);
    return true;
}

bool PlayerPlugin::ParamsValueToText(clap_id id, double value, char* out, uint32_t size) const
{
    if (id != kParamVolume || size == 0) return false;
    if (value <= kVolumeMinDb + 1e-6)
        std::snprintf(out, size, "-inf dB");
    else
        std::snprintf(out, size, "%.1f dB", value);
    return true;
}

bool PlayerPlugin::ParamsTextToValue(clap_id id, const char* text, double* value) const
{
    if (id != kParamVolume || !text) return false;
    if (std::strstr(text, "inf"))
    {
        *value = kVolumeMinDb;
        return true;
    }
    char* end = nullptr;
    const double v = std::strtod(text, &end);
    if (end == text) return false;
    *value = ClampVolume(v);
    return true;
}

void PlayerPlugin::ParamsFlush(const clap_input_events* in, const clap_output_events* out)
{
    const uint32_t n = in ? in->size(in) : 0;
    for (uint32_t i = 0; i < n; ++i) HandleEvent(in->get(in, i), false);
    FlushUiEvents(out);
}

void PlayerPlugin::PushUiEvent(UiEvent::Type type, double value)
{
    const uint32_t w = m_uiWrite.load(std::memory_order_relaxed);
    const uint32_t r = m_uiRead.load(std::memory_order_acquire);
    if (w - r >= kUiQueueSize) return; // full: the host is not processing; drop
    m_uiQueue[w % kUiQueueSize] = UiEvent{type, value};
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
            pv.param_id = kParamVolume;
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
            g.param_id = kParamVolume;
            out->try_push(out, &g.header);
        }
    }
    m_uiRead.store(r, std::memory_order_release);
}

void PlayerPlugin::BeginVolumeGesture()
{
    PushUiEvent(UiEvent::GestureBegin, 0.0);
    if (m_hostParams) m_hostParams->request_flush(m_host);
}

void PlayerPlugin::SetVolumeFromUi(double db)
{
    db = ClampVolume(db);
    m_volumeDb.store(db, std::memory_order_relaxed);
    PushUiEvent(UiEvent::Value, db);
    if (m_hostParams) m_hostParams->request_flush(m_host);
}

void PlayerPlugin::EndVolumeGesture()
{
    PushUiEvent(UiEvent::GestureEnd, 0.0);
    if (m_hostParams) m_hostParams->request_flush(m_host);
    MarkDirty();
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
    m_assetId = utf8Path.empty() ? std::string() : assetId;
    m_engine.RequestLoad(utf8Path);
    MarkDirty();
}

bool PlayerPlugin::StateSave(const clap_ostream* stream)
{
    PluginState s;
    s.sfzPath = m_engine.RequestedPath();
    s.assetId = m_assetId;
    s.volumeDb = m_volumeDb.load(std::memory_order_relaxed);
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
    m_volumeDb.store(ClampVolume(s.volumeDb), std::memory_order_relaxed);
    m_assetId = s.assetId;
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
