// Linux editor: an X11 child window inside the host's parent window, an OpenGL (GLX) context drawn
// by imgui_impl_opengl3 and one Dear ImGui context per plugin instance.
//
// The window has its own Xlib connection, so its events never mix with the host's. The host's run
// loop drives it through the CLAP extensions the plugin offers on Linux: timer-support for frames
// and posix-fd-support for the connection's socket (input arrives without waiting for a frame).
// clap-wrapper maps both onto the VST3 host's Steinberg::Linux::IRunLoop.
//
// Sizes from CLAP are physical pixels on X11, as on Windows: the layout is in pixels and the host's
// gui scale (set_scale) sizes the fonts and the style.

#include "../editor_ui.h"
#include "../editor_window.h"
#include "../player_plugin.h"

#include <imgui.h>
#include <imgui_impl_opengl3.h>

#include <algorithm>
#include <cfloat>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

// Xlib last: it defines macros such as None, Bool, Status and Success.
#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/cursorfont.h>
#include <X11/keysym.h>
#include <GL/gl.h>
#include <GL/glx.h>

#include <clap/ext/posix-fd-support.h>
#include <clap/ext/timer-support.h>

namespace scp
{

namespace
{

constexpr uint32_t kFrameIntervalMs = 16;

/// Makes a context current for a scope and restores the previous one (other plugins may use ImGui too).
struct ContextScope
{
    ImGuiContext* prev;
    explicit ContextScope(ImGuiContext* ctx) : prev(ImGui::GetCurrentContext()) { ImGui::SetCurrentContext(ctx); }
    ~ContextScope() { ImGui::SetCurrentContext(prev); }
};

/// Makes a GL context current for a scope and restores whatever the host (or another plugin) had.
struct GlScope
{
    Display* prevDisplay = glXGetCurrentDisplay();
    GLXDrawable prevDraw = glXGetCurrentDrawable();
    GLXDrawable prevRead = glXGetCurrentReadDrawable();
    GLXContext prevCtx = glXGetCurrentContext();
    Display* display;
    bool ok;

    GlScope(Display* d, Window w, GLXContext ctx) : display(d) { ok = glXMakeCurrent(d, w, ctx) == True; }
    ~GlScope()
    {
        if (prevCtx && prevDisplay)
            glXMakeContextCurrent(prevDisplay, prevDraw, prevRead, prevCtx);
        else
            glXMakeCurrent(display, 0, nullptr);
    }
};

/// Catches X errors of the calls in its scope instead of letting the process-wide handler (which
/// may be Xlib's default: print and exit) see them.
struct ErrorTrap
{
    static int& Code()
    {
        static int code = 0; // UI thread only
        return code;
    }
    static int Handler(Display*, XErrorEvent* e)
    {
        Code() = e->error_code;
        return 0;
    }
    Display* display;
    int (*prev)(Display*, XErrorEvent*);
    explicit ErrorTrap(Display* d) : display(d)
    {
        XSync(d, False);
        Code() = 0;
        prev = XSetErrorHandler(&ErrorTrap::Handler);
    }
    /// Waits for the server's answer; true if no request in the scope failed.
    bool Ok()
    {
        XSync(display, False);
        return Code() == 0;
    }
    ~ErrorTrap()
    {
        XSync(display, False);
        XSetErrorHandler(prev);
    }
};

ImGuiKey KeySymToImGuiKey(KeySym k)
{
    if (k >= XK_a && k <= XK_z) return ImGuiKey(ImGuiKey_A + int(k - XK_a));
    if (k >= XK_A && k <= XK_Z) return ImGuiKey(ImGuiKey_A + int(k - XK_A));
    if (k >= XK_0 && k <= XK_9) return ImGuiKey(ImGuiKey_0 + int(k - XK_0));
    if (k >= XK_F1 && k <= XK_F12) return ImGuiKey(ImGuiKey_F1 + int(k - XK_F1));
    if (k >= XK_KP_0 && k <= XK_KP_9) return ImGuiKey(ImGuiKey_Keypad0 + int(k - XK_KP_0));
    switch (k)
    {
    case XK_Tab:
    case XK_ISO_Left_Tab: return ImGuiKey_Tab;
    case XK_Left: return ImGuiKey_LeftArrow;
    case XK_Right: return ImGuiKey_RightArrow;
    case XK_Up: return ImGuiKey_UpArrow;
    case XK_Down: return ImGuiKey_DownArrow;
    case XK_Prior: return ImGuiKey_PageUp;
    case XK_Next: return ImGuiKey_PageDown;
    case XK_Home: return ImGuiKey_Home;
    case XK_End: return ImGuiKey_End;
    case XK_Insert: return ImGuiKey_Insert;
    case XK_Delete: return ImGuiKey_Delete;
    case XK_BackSpace: return ImGuiKey_Backspace;
    case XK_space: return ImGuiKey_Space;
    case XK_Return: return ImGuiKey_Enter;
    case XK_Escape: return ImGuiKey_Escape;
    case XK_apostrophe: return ImGuiKey_Apostrophe;
    case XK_comma: return ImGuiKey_Comma;
    case XK_minus: return ImGuiKey_Minus;
    case XK_period: return ImGuiKey_Period;
    case XK_slash: return ImGuiKey_Slash;
    case XK_semicolon: return ImGuiKey_Semicolon;
    case XK_equal: return ImGuiKey_Equal;
    case XK_bracketleft: return ImGuiKey_LeftBracket;
    case XK_backslash: return ImGuiKey_Backslash;
    case XK_bracketright: return ImGuiKey_RightBracket;
    case XK_grave: return ImGuiKey_GraveAccent;
    case XK_Caps_Lock: return ImGuiKey_CapsLock;
    case XK_Scroll_Lock: return ImGuiKey_ScrollLock;
    case XK_Num_Lock: return ImGuiKey_NumLock;
    case XK_Print: return ImGuiKey_PrintScreen;
    case XK_Pause: return ImGuiKey_Pause;
    case XK_KP_Decimal: return ImGuiKey_KeypadDecimal;
    case XK_KP_Divide: return ImGuiKey_KeypadDivide;
    case XK_KP_Multiply: return ImGuiKey_KeypadMultiply;
    case XK_KP_Subtract: return ImGuiKey_KeypadSubtract;
    case XK_KP_Add: return ImGuiKey_KeypadAdd;
    case XK_KP_Enter: return ImGuiKey_KeypadEnter;
    case XK_KP_Equal: return ImGuiKey_KeypadEqual;
    case XK_Shift_L: return ImGuiKey_LeftShift;
    case XK_Control_L: return ImGuiKey_LeftCtrl;
    case XK_Alt_L: return ImGuiKey_LeftAlt;
    case XK_Super_L: return ImGuiKey_LeftSuper;
    case XK_Shift_R: return ImGuiKey_RightShift;
    case XK_Control_R: return ImGuiKey_RightCtrl;
    case XK_Alt_R:
    case XK_ISO_Level3_Shift: return ImGuiKey_RightAlt;
    case XK_Super_R: return ImGuiKey_RightSuper;
    case XK_Menu: return ImGuiKey_Menu;
    default: return ImGuiKey_None;
    }
}

void AddModifiers(ImGuiIO& io, unsigned int state)
{
    io.AddKeyEvent(ImGuiMod_Shift, (state & ShiftMask) != 0);
    io.AddKeyEvent(ImGuiMod_Ctrl, (state & ControlMask) != 0);
    io.AddKeyEvent(ImGuiMod_Alt, (state & Mod1Mask) != 0);
    io.AddKeyEvent(ImGuiMod_Super, (state & Mod4Mask) != 0);
}

void AppendUtf8(std::string& out, uint32_t c)
{
    if (c < 0x80)
        out += char(c);
    else if (c < 0x800)
    {
        out += char(0xC0 | (c >> 6));
        out += char(0x80 | (c & 0x3F));
    }
    else if (c < 0x10000)
    {
        out += char(0xE0 | (c >> 12));
        out += char(0x80 | ((c >> 6) & 0x3F));
        out += char(0x80 | (c & 0x3F));
    }
    else if (c < 0x110000)
    {
        out += char(0xF0 | (c >> 18));
        out += char(0x80 | ((c >> 12) & 0x3F));
        out += char(0x80 | ((c >> 6) & 0x3F));
        out += char(0x80 | (c & 0x3F));
    }
}

/// file:///path%20with%20spaces -> /path with spaces; empty for anything else.
std::string FileUriToPath(const std::string& uri)
{
    std::string s = uri;
    while (!s.empty() && (s.back() == '\r' || s.back() == '\n' || s.back() == '\0')) s.pop_back();
    if (s.rfind("file://", 0) != 0) return {};
    s.erase(0, 7);
    const size_t slash = s.find('/'); // skip a host name (file://host/path)
    if (slash == std::string::npos) return {};
    s.erase(0, slash);
    std::string out;
    for (size_t i = 0; i < s.size(); ++i)
    {
        if (s[i] == '%' && i + 2 < s.size())
        {
            const std::string hex = s.substr(i + 1, 2);
            char* end = nullptr;
            const long v = std::strtol(hex.c_str(), &end, 16);
            if (end && *end == '\0')
            {
                out += char(v);
                i += 2;
                continue;
            }
        }
        out += s[i];
    }
    return out;
}

using ClockT = std::chrono::steady_clock;

class EditorWindowX11 final : public EditorWindow
{
public:
    EditorWindowX11(PlayerPlugin& plugin, uint32_t width, uint32_t height, double scale)
        : m_plugin(plugin), m_width(width), m_height(height), m_scale(float(scale))
    {
    }

    ~EditorWindowX11() override { Destroy(); }

    bool SetParent(const clap_window* window) override
    {
        if (!window || !window->x11) return false;
        const Window parent = Window(window->x11);
        if (m_window)
        {
            XReparentWindow(m_display, m_window, parent, 0, 0);
            XFlush(m_display);
            return true;
        }
        m_mainThread = std::this_thread::get_id();
        m_display = XOpenDisplay(nullptr);
        if (!m_display) return false;
        if (!CreateWindowAndContext(parent))
        {
            Destroy();
            return false;
        }
        InternAtoms();
        SetupInputMethod();

        m_ctx = ImGui::CreateContext();
        {
            ContextScope scope(m_ctx);
            ImGuiIO& io = ImGui::GetIO();
            io.IniFilename = nullptr; // never write imgui.ini into the host's working directory
            io.LogFilename = nullptr;
            io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
            io.BackendPlatformName = "scp_editor_x11";
            io.BackendPlatformUserData = this;
            io.BackendFlags |= ImGuiBackendFlags_HasMouseCursors;
            InstallPlatformCallbacks();
            GlScope gl(m_display, m_window, m_glContext);
            if (!gl.ok || !ImGui_ImplOpenGL3_Init(m_glslVersion))
            {
                m_rendererReady = false;
            }
            else
            {
                m_rendererReady = true;
                SetSwapIntervalZero();
            }
            m_ui = std::make_unique<EditorUi>(m_plugin, reinterpret_cast<void*>(uintptr_t(m_window)));
            m_ui->SetupFontsAndStyle(m_scale);
        }
        if (!m_rendererReady)
        {
            Destroy();
            return false;
        }

        RegisterWithHost();
        XMapWindow(m_display, m_window);
        XFlush(m_display);
        return true;
    }

    void SetSize(uint32_t width, uint32_t height) override
    {
        m_width = width;
        m_height = height;
        if (m_window)
        {
            XResizeWindow(m_display, m_window, std::max(width, 1u), std::max(height, 1u));
            XFlush(m_display);
        }
    }

    void SetScale(double scale) override
    {
        if (float(scale) == m_scale) return;
        m_scale = float(scale);
        m_fontsDirty = true;
    }

    void Show(bool visible) override
    {
        m_visible = visible;
        if (!m_window) return;
        if (visible)
            XMapWindow(m_display, m_window);
        else
            XUnmapWindow(m_display, m_window);
        XFlush(m_display);
    }

    void OnTimer(clap_id timerId) override
    {
        if (timerId != m_timerId || !OnUiThread()) return;
        PumpEvents();
        RenderFrame();
    }

    void OnPosixFd(int fd, clap_posix_fd_flags_t) override
    {
        if (!m_display || fd != ConnectionNumber(m_display) || !OnUiThread()) return;
        PumpEvents();
    }

private:
    // --- setup ---

    bool CreateWindowAndContext(Window parent)
    {
        int glxMajor = 0, glxMinor = 0;
        if (!glXQueryVersion(m_display, &glxMajor, &glxMinor) || (glxMajor == 1 && glxMinor < 3)) return false;
        const int screen = DefaultScreen(m_display);
        const int attribs[] = {GLX_X_RENDERABLE, True, GLX_DRAWABLE_TYPE, GLX_WINDOW_BIT, GLX_RENDER_TYPE, GLX_RGBA_BIT, GLX_X_VISUAL_TYPE,
                               GLX_TRUE_COLOR, GLX_RED_SIZE, 8, GLX_GREEN_SIZE, 8, GLX_BLUE_SIZE, 8, GLX_DOUBLEBUFFER, True, 0};
        int count = 0;
        GLXFBConfig* configs = glXChooseFBConfig(m_display, screen, attribs, &count);
        if (!configs || count == 0) return false;
        // Prefer a plain 24-bit visual: a 32-bit (ARGB) one would make the window translucent under a compositor.
        GLXFBConfig config = configs[0];
        for (int i = 0; i < count; ++i)
        {
            XVisualInfo* vi = glXGetVisualFromFBConfig(m_display, configs[i]);
            const bool depth24 = vi && vi->depth == 24;
            if (vi) XFree(vi);
            if (depth24)
            {
                config = configs[i];
                break;
            }
        }
        XFree(configs);

        XVisualInfo* vi = glXGetVisualFromFBConfig(m_display, config);
        if (!vi) return false;
        m_colormap = XCreateColormap(m_display, RootWindow(m_display, vi->screen), vi->visual, AllocNone);
        XSetWindowAttributes swa{};
        swa.colormap = m_colormap;
        swa.border_pixel = 0;
        swa.background_pixmap = 0; // None: no flicker of a background color on resize
        swa.event_mask = ExposureMask | StructureNotifyMask | ButtonPressMask | ButtonReleaseMask | PointerMotionMask | EnterWindowMask |
                         LeaveWindowMask | KeyPressMask | KeyReleaseMask | FocusChangeMask | PropertyChangeMask;
        m_window = XCreateWindow(m_display, parent, 0, 0, std::max(m_width, 1u), std::max(m_height, 1u), 0, vi->depth, InputOutput, vi->visual,
                                 CWColormap | CWBorderPixel | CWBackPixmap | CWEventMask, &swa);
        XFree(vi);
        if (!m_window) return false;
        XStoreName(m_display, m_window, "SampleCloud Player");

        // A 3.2 core context if the driver has glXCreateContextAttribsARB, the legacy call otherwise.
        using CreateContextAttribs = GLXContext (*)(Display*, GLXFBConfig, GLXContext, Bool, const int*);
        auto createAttribs =
            reinterpret_cast<CreateContextAttribs>(glXGetProcAddressARB(reinterpret_cast<const GLubyte*>("glXCreateContextAttribsARB")));
        if (createAttribs)
        {
            const int ctxAttribs[] = {GLX_CONTEXT_MAJOR_VERSION_ARB, 3, GLX_CONTEXT_MINOR_VERSION_ARB, 2, GLX_CONTEXT_PROFILE_MASK_ARB,
                                      GLX_CONTEXT_CORE_PROFILE_BIT_ARB, 0};
            ErrorTrap trap(m_display);
            m_glContext = createAttribs(m_display, config, nullptr, True, ctxAttribs);
            if (!trap.Ok() && m_glContext)
            {
                glXDestroyContext(m_display, m_glContext);
                m_glContext = nullptr;
            }
            if (m_glContext) m_glslVersion = "#version 150";
        }
        if (!m_glContext)
        {
            ErrorTrap trap(m_display);
            m_glContext = glXCreateNewContext(m_display, config, GLX_RGBA_TYPE, nullptr, True);
            if (!trap.Ok()) m_glContext = nullptr;
            m_glslVersion = nullptr; // the backend's default (#version 130)
        }
        return m_glContext != nullptr;
    }

    void SetSwapIntervalZero()
    {
        // Never block the host's UI thread waiting for vsync.
        using SwapExt = void (*)(Display*, GLXDrawable, int);
        using SwapMesa = int (*)(unsigned int);
        if (auto ext = reinterpret_cast<SwapExt>(glXGetProcAddressARB(reinterpret_cast<const GLubyte*>("glXSwapIntervalEXT"))))
        {
            ErrorTrap trap(m_display);
            ext(m_display, m_window, 0);
        }
        else if (auto mesa = reinterpret_cast<SwapMesa>(glXGetProcAddressARB(reinterpret_cast<const GLubyte*>("glXSwapIntervalMESA"))))
            mesa(0);
    }

    void InternAtoms()
    {
        auto atom = [&](const char* name) { return XInternAtom(m_display, name, False); };
        m_atomClipboard = atom("CLIPBOARD");
        m_atomUtf8 = atom("UTF8_STRING");
        m_atomTargets = atom("TARGETS");
        m_atomClipProp = atom("SCP_CLIPBOARD");
        m_atomXdndAware = atom("XdndAware");
        m_atomXdndEnter = atom("XdndEnter");
        m_atomXdndPosition = atom("XdndPosition");
        m_atomXdndStatus = atom("XdndStatus");
        m_atomXdndLeave = atom("XdndLeave");
        m_atomXdndDrop = atom("XdndDrop");
        m_atomXdndFinished = atom("XdndFinished");
        m_atomXdndSelection = atom("XdndSelection");
        m_atomXdndTypeList = atom("XdndTypeList");
        m_atomXdndActionCopy = atom("XdndActionCopy");
        m_atomUriList = atom("text/uri-list");
        m_atomDropProp = atom("SCP_DROP");

        // Files can be dropped onto the editor (XDND version 5).
        const Atom version = 5;
        XChangeProperty(m_display, m_window, m_atomXdndAware, XA_ATOM, 32, PropModeReplace, reinterpret_cast<const unsigned char*>(&version), 1);
        // XEmbed info (version 0, mapped) for hosts that embed with XEmbed.
        const long xembed[2] = {0, 1};
        const Atom xembedInfo = atom("_XEMBED_INFO");
        XChangeProperty(m_display, m_window, xembedInfo, xembedInfo, 32, PropModeReplace, reinterpret_cast<const unsigned char*>(xembed), 2);
    }

    void SetupInputMethod()
    {
        // Text through the input method (dead keys, compose, non-Latin layouts); plain XLookupString without one.
        m_xim = XOpenIM(m_display, nullptr, nullptr, nullptr);
        if (m_xim)
            m_xic = XCreateIC(m_xim, XNInputStyle, XIMPreeditNothing | XIMStatusNothing, XNClientWindow, m_window, XNFocusWindow, m_window, nullptr);
    }

    void RegisterWithHost()
    {
        const clap_host* host = m_plugin.Host();
        if (!host || !host->get_extension) return;
        m_hostTimer = static_cast<const clap_host_timer_support*>(host->get_extension(host, CLAP_EXT_TIMER_SUPPORT));
        m_hostFd = static_cast<const clap_host_posix_fd_support*>(host->get_extension(host, CLAP_EXT_POSIX_FD_SUPPORT));
        if (m_hostTimer && m_hostTimer->register_timer && !m_hostTimer->register_timer(host, kFrameIntervalMs, &m_timerId))
            m_timerId = CLAP_INVALID_ID;
        if (m_hostFd && m_hostFd->register_fd) m_fdRegistered = m_hostFd->register_fd(host, ConnectionNumber(m_display), CLAP_POSIX_FD_READ);
        if (m_timerId == CLAP_INVALID_ID)
            std::fprintf(stderr, "SampleCloud Player: the host has no CLAP timer-support; the editor cannot draw.\n");
    }

    void UnregisterFromHost()
    {
        const clap_host* host = m_plugin.Host();
        if (m_hostTimer && m_timerId != CLAP_INVALID_ID && m_hostTimer->unregister_timer) m_hostTimer->unregister_timer(host, m_timerId);
        m_timerId = CLAP_INVALID_ID;
        if (m_hostFd && m_fdRegistered && m_hostFd->unregister_fd) m_hostFd->unregister_fd(host, ConnectionNumber(m_display));
        m_fdRegistered = false;
    }

    void InstallPlatformCallbacks()
    {
        ImGuiPlatformIO& pio = ImGui::GetPlatformIO();
        pio.Platform_SetClipboardTextFn = [](ImGuiContext* ctx, const char* text) {
            ContextScope scope(ctx);
            if (auto* win = static_cast<EditorWindowX11*>(ImGui::GetIO().BackendPlatformUserData)) win->SetClipboard(text ? text : "");
        };
        pio.Platform_GetClipboardTextFn = [](ImGuiContext* ctx) -> const char* {
            ContextScope scope(ctx);
            auto* win = static_cast<EditorWindowX11*>(ImGui::GetIO().BackendPlatformUserData);
            return win ? win->GetClipboard() : nullptr;
        };
    }

    bool OnUiThread() const { return std::this_thread::get_id() == m_mainThread; }

    void Destroy()
    {
        if (m_display) UnregisterFromHost();
        if (m_ctx)
        {
            ContextScope scope(m_ctx);
            m_ui.reset();
            if (m_rendererReady && m_window && m_glContext)
            {
                GlScope gl(m_display, m_window, m_glContext);
                ImGui_ImplOpenGL3_Shutdown();
            }
            ImGui::GetIO().BackendPlatformUserData = nullptr;
            ImGui::DestroyContext(m_ctx);
            scope.prev = (scope.prev == m_ctx) ? nullptr : scope.prev;
            m_ctx = nullptr;
        }
        if (m_xic) XDestroyIC(m_xic);
        if (m_xim) XCloseIM(m_xim);
        m_xic = nullptr;
        m_xim = nullptr;
        if (m_display)
        {
            for (Cursor& c : m_cursors)
                if (c) XFreeCursor(m_display, c);
            if (m_glContext) glXDestroyContext(m_display, m_glContext);
            if (m_window) XDestroyWindow(m_display, m_window);
            if (m_colormap) XFreeColormap(m_display, m_colormap);
            XCloseDisplay(m_display);
        }
        m_glContext = nullptr;
        m_window = 0;
        m_colormap = 0;
        m_display = nullptr;
    }

    // --- events ---

    void PumpEvents()
    {
        if (!m_display || !m_ctx) return;
        ContextScope scope(m_ctx);
        while (XPending(m_display))
        {
            XEvent e;
            XNextEvent(m_display, &e);
            if (XFilterEvent(&e, 0)) continue; // taken by the input method
            HandleEvent(e);
        }
    }

    void HandleEvent(XEvent& e)
    {
        ImGuiIO& io = ImGui::GetIO();
        switch (e.type)
        {
        case ConfigureNotify:
            if (e.xconfigure.window == m_window)
            {
                m_width = uint32_t(std::max(e.xconfigure.width, 1));
                m_height = uint32_t(std::max(e.xconfigure.height, 1));
            }
            break;
        case MapNotify: m_mapped = true; break;
        case UnmapNotify: m_mapped = false; break;
        case MotionNotify:
            AddModifiers(io, e.xmotion.state);
            io.AddMousePosEvent(float(e.xmotion.x), float(e.xmotion.y));
            break;
        case EnterNotify: io.AddMousePosEvent(float(e.xcrossing.x), float(e.xcrossing.y)); break;
        case LeaveNotify:
            if (!(e.xcrossing.state & (Button1Mask | Button2Mask | Button3Mask))) io.AddMousePosEvent(-FLT_MAX, -FLT_MAX); // a drag keeps it
            break;
        case ButtonPress:
        case ButtonRelease: HandleButton(e.xbutton, e.type == ButtonPress); break;
        case KeyPress:
        case KeyRelease: HandleKey(e.xkey, e.type == KeyPress); break;
        case FocusIn:
            if (m_xic) XSetICFocus(m_xic);
            io.AddFocusEvent(true);
            break;
        case FocusOut:
            if (m_xic) XUnsetICFocus(m_xic);
            io.AddFocusEvent(false); // releases held keys
            m_ownFocus = false;
            break;
        case SelectionRequest: AnswerSelectionRequest(e.xselectionrequest); break;
        case SelectionClear:
            if (e.xselectionclear.selection == m_atomClipboard) m_clipboardOwned.clear();
            break;
        case SelectionNotify:
            if (e.xselection.property == m_atomDropProp) FinishDrop(e.xselection);
            break;
        case ClientMessage: HandleClientMessage(e.xclient); break;
        default: break;
        }
    }

    void HandleButton(const XButtonEvent& b, bool down)
    {
        ImGuiIO& io = ImGui::GetIO();
        AddModifiers(io, b.state);
        io.AddMousePosEvent(float(b.x), float(b.y));
        switch (b.button)
        {
        case Button4:
            if (down) io.AddMouseWheelEvent(0.0f, 1.0f);
            return;
        case Button5:
            if (down) io.AddMouseWheelEvent(0.0f, -1.0f);
            return;
        case 6:
            if (down) io.AddMouseWheelEvent(1.0f, 0.0f);
            return;
        case 7:
            if (down) io.AddMouseWheelEvent(-1.0f, 0.0f);
            return;
        default: break;
        }
        int button = -1;
        switch (b.button)
        {
        case Button1: button = ImGuiMouseButton_Left; break;
        case Button3: button = ImGuiMouseButton_Right; break;
        case Button2: button = ImGuiMouseButton_Middle; break;
        case 8: button = 3; break;
        case 9: button = 4; break;
        default: break;
        }
        if (button >= 0) io.AddMouseButtonEvent(button, down);
        if (down) m_lastClick = ClockT::now();
    }

    void HandleKey(XKeyEvent& k, bool down)
    {
        ImGuiIO& io = ImGui::GetIO();
        // X repeats a held key as release + press with the same time; ImGui repeats keys itself.
        if (!down && XEventsQueued(m_display, QueuedAfterReading))
        {
            XEvent next;
            XPeekEvent(m_display, &next);
            if (next.type == KeyPress && next.xkey.time == k.time && next.xkey.keycode == k.keycode)
            {
                XNextEvent(m_display, &next);
                if (io.WantTextInput && !XFilterEvent(&next, 0)) InsertText(next.xkey);
                return;
            }
        }
        AddModifiers(io, k.state);
        const KeySym sym = XLookupKeysym(&k, 0);
        const ImGuiKey key = KeySymToImGuiKey(sym);
        if (key != ImGuiKey_None)
        {
            io.AddKeyEvent(key, down);
            io.SetKeyEventNativeData(key, int(sym), int(k.keycode));
        }
        if (down && io.WantTextInput) InsertText(k);
    }

    void InsertText(XKeyEvent& k)
    {
        if (k.state & ControlMask) return; // shortcuts, not text
        char buf[64];
        KeySym sym = 0;
        std::string text;
        if (m_xic)
        {
            Status status = 0;
            const int n = Xutf8LookupString(m_xic, &k, buf, int(sizeof(buf)) - 1, &sym, &status);
            if ((status == XLookupChars || status == XLookupBoth) && n > 0) text.assign(buf, size_t(n));
        }
        else
        {
            const int n = XLookupString(&k, buf, int(sizeof(buf)) - 1, &sym, nullptr);
            for (int i = 0; i < n; ++i) AppendUtf8(text, uint8_t(buf[i])); // Latin-1
            if (n == 0 && (sym & 0xFF000000) == 0x01000000) AppendUtf8(text, uint32_t(sym & 0x00FFFFFF)); // Unicode keysyms
        }
        std::string printable;
        for (unsigned char c : text)
            if (c >= 0x20 && c != 0x7F) printable += char(c);
        if (!printable.empty()) ImGui::GetIO().AddInputCharactersUTF8(printable.c_str());
    }

    /// Keyboard focus: taken when a click starts text input, handed back to whoever had it when the
    /// text input ends, so the host's own shortcuts keep working the rest of the time.
    void UpdateKeyboardFocus()
    {
        ImGuiIO& io = ImGui::GetIO();
        if (io.WantTextInput && !m_ownFocus && ClockT::now() - m_lastClick < std::chrono::milliseconds(500))
        {
            Window prev = 0;
            int revert = 0;
            XGetInputFocus(m_display, &prev, &revert);
            ErrorTrap trap(m_display);
            XSetInputFocus(m_display, m_window, RevertToParent, CurrentTime);
            if (trap.Ok())
            {
                m_ownFocus = true;
                m_prevFocus = prev != m_window ? prev : 0;
            }
        }
        else if (!io.WantTextInput && m_ownFocus)
        {
            m_ownFocus = false;
            if (m_prevFocus)
            {
                ErrorTrap trap(m_display); // the window may be gone
                XSetInputFocus(m_display, m_prevFocus, RevertToParent, CurrentTime);
            }
            m_prevFocus = 0;
        }
    }

    // --- clipboard ---

    void SetClipboard(const char* text)
    {
        m_clipboardOwned = text;
        XSetSelectionOwner(m_display, m_atomClipboard, m_window, CurrentTime);
        XFlush(m_display);
    }

    const char* GetClipboard()
    {
        if (XGetSelectionOwner(m_display, m_atomClipboard) == m_window) return m_clipboardOwned.c_str();
        m_clipboardRead.clear();
        XConvertSelection(m_display, m_atomClipboard, m_atomUtf8, m_atomClipProp, m_window, CurrentTime);
        XFlush(m_display);
        // Wait briefly for the owner's answer; other events stay queued.
        const auto until = ClockT::now() + std::chrono::milliseconds(300);
        XEvent e;
        while (ClockT::now() < until)
        {
            if (XCheckTypedWindowEvent(m_display, m_window, SelectionNotify, &e))
            {
                if (e.xselection.selection != m_atomClipboard) continue;
                if (e.xselection.property) m_clipboardRead = ReadProperty(m_window, e.xselection.property);
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        return m_clipboardRead.c_str();
    }

    std::string ReadProperty(Window w, Atom prop)
    {
        std::string out;
        Atom type = 0;
        int format = 0;
        unsigned long items = 0, remaining = 0;
        unsigned char* data = nullptr;
        if (XGetWindowProperty(m_display, w, prop, 0, 1 << 22, True, AnyPropertyType, &type, &format, &items, &remaining, &data) == Success && data)
        {
            if (format == 8) out.assign(reinterpret_cast<const char*>(data), items);
            XFree(data);
        }
        return out;
    }

    void AnswerSelectionRequest(const XSelectionRequestEvent& r)
    {
        XSelectionEvent reply{};
        reply.type = SelectionNotify;
        reply.display = r.display;
        reply.requestor = r.requestor;
        reply.selection = r.selection;
        reply.target = r.target;
        reply.time = r.time;
        reply.property = 0;
        const Atom prop = r.property ? r.property : r.target;
        if (r.selection == m_atomClipboard)
        {
            if (r.target == m_atomTargets)
            {
                const Atom targets[] = {m_atomTargets, m_atomUtf8, XA_STRING};
                XChangeProperty(m_display, r.requestor, prop, XA_ATOM, 32, PropModeReplace, reinterpret_cast<const unsigned char*>(targets), 3);
                reply.property = prop;
            }
            else if (r.target == m_atomUtf8 || r.target == XA_STRING)
            {
                XChangeProperty(m_display, r.requestor, prop, r.target, 8, PropModeReplace,
                                reinterpret_cast<const unsigned char*>(m_clipboardOwned.data()), int(m_clipboardOwned.size()));
                reply.property = prop;
            }
        }
        XSendEvent(m_display, r.requestor, False, 0, reinterpret_cast<XEvent*>(&reply));
        XFlush(m_display);
    }

    // --- file drop (XDND) ---

    void HandleClientMessage(const XClientMessageEvent& c)
    {
        if (c.message_type == m_atomXdndEnter)
        {
            m_dndSource = Window(c.data.l[0]);
            m_dndVersion = int((unsigned long)(c.data.l[1]) >> 24);
            m_dndAccept = false;
            if (c.data.l[1] & 1)
            {
                // More than three types: they are in the source's XdndTypeList.
                Atom type = 0;
                int format = 0;
                unsigned long items = 0, remaining = 0;
                unsigned char* data = nullptr;
                if (XGetWindowProperty(m_display, m_dndSource, m_atomXdndTypeList, 0, 1024, False, XA_ATOM, &type, &format, &items, &remaining,
                                       &data) == Success &&
                    data)
                {
                    const Atom* atoms = reinterpret_cast<const Atom*>(data);
                    for (unsigned long i = 0; i < items; ++i) m_dndAccept = m_dndAccept || atoms[i] == m_atomUriList;
                    XFree(data);
                }
            }
            else
                for (int i = 2; i < 5; ++i) m_dndAccept = m_dndAccept || Atom(c.data.l[i]) == m_atomUriList;
        }
        else if (c.message_type == m_atomXdndPosition)
        {
            XClientMessageEvent s{};
            s.type = ClientMessage;
            s.display = m_display;
            s.window = Window(c.data.l[0]);
            s.message_type = m_atomXdndStatus;
            s.format = 32;
            s.data.l[0] = long(m_window);
            s.data.l[1] = m_dndAccept ? 1 : 0;
            s.data.l[4] = m_dndAccept ? long(m_atomXdndActionCopy) : 0;
            XSendEvent(m_display, s.window, False, NoEventMask, reinterpret_cast<XEvent*>(&s));
            XFlush(m_display);
        }
        else if (c.message_type == m_atomXdndLeave)
        {
            m_dndSource = 0;
            m_dndAccept = false;
        }
        else if (c.message_type == m_atomXdndDrop)
        {
            m_dndSource = Window(c.data.l[0]);
            if (m_dndAccept)
                XConvertSelection(m_display, m_atomXdndSelection, m_atomUriList, m_atomDropProp, m_window,
                                  m_dndVersion >= 1 ? Time(c.data.l[2]) : CurrentTime);
            else
                SendDndFinished(false);
            XFlush(m_display);
        }
    }

    void FinishDrop(const XSelectionEvent& s)
    {
        const std::string list = ReadProperty(m_window, s.property);
        std::vector<std::string> paths;
        size_t start = 0;
        while (start < list.size())
        {
            size_t end = list.find('\n', start);
            if (end == std::string::npos) end = list.size();
            std::string line = list.substr(start, end - start);
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (!line.empty() && line[0] != '#')
            {
                std::string path = FileUriToPath(line);
                if (!path.empty()) paths.push_back(std::move(path));
            }
            start = end + 1;
        }
        SendDndFinished(!paths.empty());
        if (!paths.empty() && m_ui) m_ui->OnFilesDropped(paths);
    }

    void SendDndFinished(bool accepted)
    {
        if (!m_dndSource) return;
        XClientMessageEvent f{};
        f.type = ClientMessage;
        f.display = m_display;
        f.window = m_dndSource;
        f.message_type = m_atomXdndFinished;
        f.format = 32;
        f.data.l[0] = long(m_window);
        f.data.l[1] = accepted ? 1 : 0;
        f.data.l[2] = accepted ? long(m_atomXdndActionCopy) : 0;
        XSendEvent(m_display, m_dndSource, False, NoEventMask, reinterpret_cast<XEvent*>(&f));
        XFlush(m_display);
        m_dndSource = 0;
        m_dndAccept = false;
    }

    // --- frames ---

    void UpdateCursor()
    {
        ImGuiIO& io = ImGui::GetIO();
        if (io.ConfigFlags & ImGuiConfigFlags_NoMouseCursorChange) return;
        const ImGuiMouseCursor c = ImGui::GetMouseCursor();
        if (c == m_cursorShown) return;
        m_cursorShown = c;
        if (c < 0 || c >= ImGuiMouseCursor_COUNT)
        {
            XUndefineCursor(m_display, m_window);
            return;
        }
        if (!m_cursors[c])
        {
            unsigned int shape = XC_left_ptr;
            switch (c)
            {
            case ImGuiMouseCursor_TextInput: shape = XC_xterm; break;
            case ImGuiMouseCursor_ResizeAll: shape = XC_fleur; break;
            case ImGuiMouseCursor_ResizeNS: shape = XC_sb_v_double_arrow; break;
            case ImGuiMouseCursor_ResizeEW: shape = XC_sb_h_double_arrow; break;
            case ImGuiMouseCursor_ResizeNESW: shape = XC_bottom_left_corner; break;
            case ImGuiMouseCursor_ResizeNWSE: shape = XC_bottom_right_corner; break;
            case ImGuiMouseCursor_Hand: shape = XC_hand2; break;
            case ImGuiMouseCursor_NotAllowed: shape = XC_X_cursor; break;
            default: break;
            }
            m_cursors[c] = XCreateFontCursor(m_display, shape);
        }
        XDefineCursor(m_display, m_window, m_cursors[c]);
    }

    void RenderFrame()
    {
        if (m_inFrame || !m_ctx || !m_window || !m_visible || !m_mapped) return; // no re-entrancy from modal loops (file dialog)
        m_inFrame = true;
        {
            ContextScope scope(m_ctx);
            GlScope gl(m_display, m_window, m_glContext);
            if (gl.ok)
            {
                if (m_fontsDirty)
                {
                    m_fontsDirty = false;
                    m_ui->SetupFontsAndStyle(m_scale);
                    ImGui_ImplOpenGL3_DestroyFontsTexture();
                    ImGui_ImplOpenGL3_CreateFontsTexture();
                }
                else if (m_ui->TakeTextureDirty())
                {
                    // the atlas got new pixels (a cover): upload it again
                    ImGui_ImplOpenGL3_DestroyFontsTexture();
                    ImGui_ImplOpenGL3_CreateFontsTexture();
                }
                ImGuiIO& io = ImGui::GetIO();
                io.DisplaySize = ImVec2(float(m_width), float(m_height));
                io.DisplayFramebufferScale = ImVec2(1.0f, 1.0f);
                const auto now = ClockT::now();
                io.DeltaTime = m_lastFrame.time_since_epoch().count() != 0
                                   ? std::max(std::chrono::duration<float>(now - m_lastFrame).count(), 1e-4f)
                                   : float(kFrameIntervalMs) / 1000.0f;
                m_lastFrame = now;

                ImGui_ImplOpenGL3_NewFrame();
                ImGui::NewFrame();
                m_ui->Frame();
                ImGui::Render();
                UpdateCursor();
                UpdateKeyboardFocus();

                glViewport(0, 0, GLsizei(m_width), GLsizei(m_height));
                glClearColor(0.051f, 0.063f, 0.082f, 1.0f);
                glClear(GL_COLOR_BUFFER_BIT);
                ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
                MaybeSaveScreenshot();
                glXSwapBuffers(m_display, m_window);
            }
        }
        if (m_ui)
        {
            ContextScope scope(m_ctx);
            m_ui->RunDeferredActions();
        }
        m_inFrame = false;
    }

    /// Development aid: SCP_EDITOR_SCREENSHOT=file.bmp saves a frame from the back buffer (the 90th,
    /// or SCP_EDITOR_SCREENSHOT_FRAME), the same as on Windows and macOS.
    void MaybeSaveScreenshot()
    {
        const char* at = std::getenv("SCP_EDITOR_SCREENSHOT_FRAME");
        if (++m_frames != (at && *at ? std::atoi(at) : 90)) return;
        const char* path = std::getenv("SCP_EDITOR_SCREENSHOT");
        if (!path || !*path) return;
        const int w = int(m_width), h = int(m_height);
        std::vector<unsigned char> rgba(size_t(w) * size_t(h) * 4);
        glPixelStorei(GL_PACK_ALIGNMENT, 1);
        glReadBuffer(GL_BACK);
        glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());
        const int stride = (w * 3 + 3) & ~3;
        std::vector<char> pixels(size_t(stride) * size_t(h));
        for (int y = 0; y < h; ++y) // GL rows are bottom-up already, as BMP stores them
        {
            const unsigned char* src = rgba.data() + size_t(y) * size_t(w) * 4;
            char* dst = pixels.data() + size_t(y) * size_t(stride);
            for (int x = 0; x < w; ++x)
            {
                dst[x * 3 + 0] = char(src[x * 4 + 2]);
                dst[x * 3 + 1] = char(src[x * 4 + 1]);
                dst[x * 3 + 2] = char(src[x * 4 + 0]);
            }
        }
        auto put16 = [](std::ofstream& f, uint16_t v) { f.put(char(v & 0xFF)).put(char(v >> 8)); };
        auto put32 = [](std::ofstream& f, uint32_t v) {
            for (int i = 0; i < 4; ++i) f.put(char((v >> (8 * i)) & 0xFF));
        };
        std::ofstream f(path, std::ios::binary);
        const uint32_t offBits = 14 + 40;
        put16(f, 0x4D42); // BITMAPFILEHEADER
        put32(f, uint32_t(offBits + pixels.size()));
        put32(f, 0);
        put32(f, offBits);
        put32(f, 40); // BITMAPINFOHEADER
        put32(f, uint32_t(w));
        put32(f, uint32_t(h));
        put16(f, 1);
        put16(f, 24);
        put32(f, 0);
        put32(f, uint32_t(pixels.size()));
        put32(f, 2835);
        put32(f, 2835);
        put32(f, 0);
        put32(f, 0);
        f.write(pixels.data(), std::streamsize(pixels.size()));
    }

    PlayerPlugin& m_plugin;
    uint32_t m_width, m_height;
    float m_scale;
    bool m_fontsDirty = false;
    bool m_inFrame = false;
    bool m_visible = true;
    bool m_mapped = false;
    bool m_rendererReady = false;
    int m_frames = 0;
    ClockT::time_point m_lastFrame{};
    ClockT::time_point m_lastClick{};
    std::thread::id m_mainThread;

    Display* m_display = nullptr;
    Window m_window = 0;
    Colormap m_colormap = 0;
    GLXContext m_glContext = nullptr;
    const char* m_glslVersion = nullptr;
    XIM m_xim = nullptr;
    XIC m_xic = nullptr;
    Cursor m_cursors[ImGuiMouseCursor_COUNT] = {};
    ImGuiMouseCursor m_cursorShown = ImGuiMouseCursor_COUNT + 1;
    bool m_ownFocus = false;
    Window m_prevFocus = 0;

    const clap_host_timer_support* m_hostTimer = nullptr;
    const clap_host_posix_fd_support* m_hostFd = nullptr;
    clap_id m_timerId = CLAP_INVALID_ID;
    bool m_fdRegistered = false;

    Atom m_atomClipboard = 0, m_atomUtf8 = 0, m_atomTargets = 0, m_atomClipProp = 0;
    Atom m_atomXdndAware = 0, m_atomXdndEnter = 0, m_atomXdndPosition = 0, m_atomXdndStatus = 0, m_atomXdndLeave = 0, m_atomXdndDrop = 0;
    Atom m_atomXdndFinished = 0, m_atomXdndSelection = 0, m_atomXdndTypeList = 0, m_atomXdndActionCopy = 0, m_atomUriList = 0, m_atomDropProp = 0;
    std::string m_clipboardOwned; ///< what we offer while we own CLIPBOARD
    std::string m_clipboardRead;  ///< the last text read from another owner
    Window m_dndSource = 0;
    int m_dndVersion = 0;
    bool m_dndAccept = false;

    ImGuiContext* m_ctx = nullptr;
    std::unique_ptr<EditorUi> m_ui;
};

} // namespace

const char* EditorWindow::PlatformApi() { return CLAP_WINDOW_API_X11; }
bool EditorWindow::UsesPhysicalPixels() { return true; }

std::unique_ptr<EditorWindow> EditorWindow::Create(PlayerPlugin& plugin, uint32_t width, uint32_t height, double scale)
{
    return std::make_unique<EditorWindowX11>(plugin, width, height, scale);
}

} // namespace scp
