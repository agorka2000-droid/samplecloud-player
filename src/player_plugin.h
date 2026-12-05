#pragma once
// SampleCloud Player: a CLAP instrument that plays SFZ programs with sfizz.
//
// Threads (CLAP terms): main thread = host UI thread (gui, state, params info, activate);
// audio thread = process(); the SfzEngine loader thread loads instruments in the background.

#include "sfz_engine.h"

#include <clap/clap.h>

#include <array>
#include <atomic>
#include <memory>
#include <string>

namespace scp
{

class CloudSession;
class EditorWindow;

enum ParamId : clap_id
{
    kParamVolume = 0,
};

constexpr double kVolumeMinDb = -60.0;
constexpr double kVolumeMaxDb = 12.0;
constexpr double kVolumeDefaultDb = 0.0;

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
    double VolumeDb() const { return m_volumeDb.load(std::memory_order_relaxed); }
    void BeginVolumeGesture();
    void SetVolumeFromUi(double db);
    void EndVolumeGesture();
    double GuiScale() const { return m_guiScale; }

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
    void ApplyVolume(double db);

    // params
    uint32_t ParamsCount() const { return 1; }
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

    SfzEngine m_engine;
    std::atomic<double> m_volumeDb{kVolumeDefaultDb};
    double m_appliedVolumeDb = 1e9; ///< audio thread: last value given to sfizz
    std::atomic<bool> m_offline{false};
    bool m_freewheeling = false;     ///< audio thread
    bool m_active = false;

    // UI -> audio/host parameter events (single producer: main thread, single consumer: audio
    // thread or params.flush, which CLAP never runs at the same time).
    struct UiEvent
    {
        enum Type : uint8_t { GestureBegin, Value, GestureEnd } type;
        double value;
    };
    static constexpr uint32_t kUiQueueSize = 256;
    std::array<UiEvent, kUiQueueSize> m_uiQueue{};
    std::atomic<uint32_t> m_uiWrite{0}, m_uiRead{0};
    void PushUiEvent(UiEvent::Type type, double value);

    std::string m_assetId; ///< main thread
    std::unique_ptr<CloudSession> m_cloud;

    // gui
    std::unique_ptr<EditorWindow> m_editor;
    double m_guiScale = 1.0;
    uint32_t m_guiWidth = 0, m_guiHeight = 0; ///< 0 = default size; kept while the editor is closed
};

} // namespace scp
