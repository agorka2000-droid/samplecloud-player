#pragma once
// EditorWindow: the platform part of the plugin GUI - a child window inside the host's window,
// a GPU swap chain and one Dear ImGui context per plugin instance. The ImGui content itself is
// EditorUi (editor_ui.h), shared by all platforms.
//
// Implementations: win32/editor_window_win32.cpp (Win32 + D3D11), mac/editor_window_mac.mm (NSView + Metal),
// linux/editor_window_x11.cpp (X11 + OpenGL/GLX).

#include <clap/clap.h>

#include <cstdint>
#include <memory>

namespace scp
{

class PlayerPlugin;

class EditorWindow
{
public:
    /// Default and minimum size in logical pixels (multiplied by the GUI scale).
    static constexpr uint32_t kDefaultWidth = 1120;
    static constexpr uint32_t kDefaultHeight = 640;
    static constexpr uint32_t kMinWidth = 960;
    static constexpr uint32_t kMinHeight = 540;

    /// The CLAP window API of this platform (CLAP_WINDOW_API_WIN32, ...), or nullptr if none.
    static const char* PlatformApi();
    /// True if CLAP sizes are physical pixels on this platform (win32, x11) rather than logical (cocoa).
    static bool UsesPhysicalPixels();

    /// Returns nullptr if this platform has no editor yet.
    static std::unique_ptr<EditorWindow> Create(PlayerPlugin& plugin, uint32_t width, uint32_t height, double scale);

    virtual ~EditorWindow() = default;
    virtual bool SetParent(const clap_window* window) = 0;
    virtual void SetSize(uint32_t width, uint32_t height) = 0;
    virtual void SetScale(double scale) = 0;
    virtual void Show(bool visible) = 0;
    /// The host's run loop (CLAP timer-support / posix-fd-support), used where the window has no
    /// event loop of its own (X11). Main thread.
    virtual void OnTimer(clap_id /*timerId*/) {}
    virtual void OnPosixFd(int /*fd*/, clap_posix_fd_flags_t /*flags*/) {}
};

} // namespace scp
