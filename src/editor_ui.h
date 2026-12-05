#pragma once
// EditorUi: the Dear ImGui content of the plugin window, shared by all platforms.
// The platform EditorWindow owns the ImGui context and makes it current before calling in.

#include <functional>
#include <string>
#include <vector>

struct ImFont;

namespace scp
{

class PlayerPlugin;

class EditorUi
{
public:
    EditorUi(PlayerPlugin& plugin, void* nativeWindow);

    /// (Re)builds fonts and style for a DPI scale. Call with the context current, before a frame.
    void SetupFontsAndStyle(float scale);
    /// One ImGui frame (between NewFrame and Render).
    void Frame();
    /// Actions that run a native modal loop (file dialog). Call after the frame was rendered, never
    /// inside it; the window must not render re-entrantly while this runs.
    void RunDeferredActions();
    /// A file dropped onto the window (UTF-8).
    void OnFileDropped(const std::string& utf8Path);

private:
    enum class Tab
    {
        Instrument,
        Cloud,
    };
    enum class CloudMode
    {
        Catalog,
        Library,
    };

    void DrawHeader();
    void DrawInstrument();
    void DrawVolume();
    void DrawAbout();
    void DrawCloud();
    void DrawInstallStatus();

    PlayerPlugin& m_plugin;
    void* m_nativeWindow;
    float m_scale = 1.0f;
    ImFont* m_fontRegular = nullptr;
    ImFont* m_fontSmall = nullptr;
    ImFont* m_fontTitle = nullptr;
    bool m_volumeActive = false;
    bool m_openAbout = false;
    bool m_pickRequested = false;

    Tab m_tab = Tab::Instrument;
    bool m_selectTab = false; ///< select m_tab in the tab bar on the next frame
    CloudMode m_cloudMode = CloudMode::Catalog;
    char m_search[256] = {};
    bool m_initialSearch = false;
    std::string m_openedVerificationUrl;
    /// UI actions collected while the cloud view is locked, run after it is released.
    std::vector<std::function<void()>> m_actions;
};

} // namespace scp
