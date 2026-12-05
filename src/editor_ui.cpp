#include "editor_ui.h"

#include "cloud_session.h"
#include "editor_platform.h"
#include "key_map.h"
#include "params.h"
#include "player_plugin.h"
#include "plugin_info.h"
#include "third_party_notices.h"

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <initializer_list>
#include <string>
#include <utility>
#include <vector>

namespace fs = std::filesystem;

namespace scp
{

namespace
{
constexpr uint32_t kBg = 0x0D1015;
constexpr uint32_t kPanel = 0x141820;
constexpr uint32_t kPanel2 = 0x1B202A;
constexpr uint32_t kBorder = 0x262C38;
constexpr uint32_t kText = 0xE6E9EF;
constexpr uint32_t kTextDim = 0x8A93A6;
constexpr uint32_t kAccent = 0x38BDF8;
constexpr uint32_t kAccentLight = 0xBAE6FD;
constexpr uint32_t kAccentDark = 0x0C4A6E;
constexpr uint32_t kOk = 0x22C55E;
constexpr uint32_t kWarn = 0xEAB308;
constexpr uint32_t kError = 0xEF4444;

ImVec4 ColV(uint32_t rgb, float a = 1.0f) { return ImVec4(((rgb >> 16) & 255) / 255.f, ((rgb >> 8) & 255) / 255.f, (rgb & 255) / 255.f, a); }

std::string FileNameOf(const std::string& utf8Path)
{
    const size_t slash = utf8Path.find_last_of("/\\");
    return slash == std::string::npos ? utf8Path : utf8Path.substr(slash + 1);
}

bool HasSfzExtension(const std::string& p)
{
    if (p.size() < 4) return false;
    std::string ext = p.substr(p.size() - 4);
    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    return ext == ".sfz";
}

/// A button in the accent color (the main action of a row or dialog).
bool AccentButton(const char* label, const ImVec2& size = ImVec2(0, 0))
{
    ImGui::PushStyleColor(ImGuiCol_Button, ColV(kAccentDark));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ColV(0x075985));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, ColV(0x0369A1));
    const bool r = ImGui::Button(label, size);
    ImGui::PopStyleColor(3);
    return r;
}

std::string FormatSize(int64_t bytes)
{
    char buf[32];
    if (bytes >= (int64_t(1) << 30))
        std::snprintf(buf, sizeof buf, "%.1f GB", double(bytes) / double(int64_t(1) << 30));
    else if (bytes >= 10 * (int64_t(1) << 20))
        std::snprintf(buf, sizeof buf, "%.0f MB", double(bytes) / double(1 << 20));
    else if (bytes >= (int64_t(1) << 20))
        std::snprintf(buf, sizeof buf, "%.1f MB", double(bytes) / double(1 << 20));
    else
        std::snprintf(buf, sizeof buf, "%.0f KB", std::max(1.0, double(bytes) / 1024.0));
    return buf;
}

/// The text cut to fit maxW in the current font, with "..." at the end.
std::string Ellipsize(const std::string& s, float maxW)
{
    if (ImGui::CalcTextSize(s.c_str()).x <= maxW) return s;
    std::string t = s;
    while (!t.empty())
    {
        t.pop_back();
        while (!t.empty() && (static_cast<unsigned char>(t.back()) & 0xC0) == 0x80) t.pop_back(); // whole UTF-8 characters
        if (ImGui::CalcTextSize((t + "...").c_str()).x <= maxW) break;
    }
    return t.empty() ? std::string() : t + "...";
}

ImU32 Col(uint32_t rgb, float a = 1.0f) { return ImGui::GetColorU32(ColV(rgb, a)); }

float RightAlignedX(const char* label)
{
    return ImGui::GetContentRegionMax().x - ImGui::CalcTextSize(label).x - ImGui::GetStyle().FramePadding.x * 2;
}
} // namespace

EditorUi::EditorUi(PlayerPlugin& plugin, void* nativeWindow) : m_plugin(plugin), m_nativeWindow(nativeWindow)
{
    // Development aid: open on the sample.cloud tab (screenshots from the test host).
    if (const char* tab = std::getenv("SCP_EDITOR_TAB"); tab && std::strcmp(tab, "cloud") == 0)
    {
        m_tab = Tab::Cloud;
    }
}

void EditorUi::SetupFontsAndStyle(float scale)
{
    m_scale = scale;
    ImGuiIO& io = ImGui::GetIO();
    io.Fonts->Clear();

    const std::vector<fs::path> files = platform::UIFontFiles();
    auto addFont = [&](size_t fileIndex, float px) -> ImFont* {
        std::error_code ec;
        for (size_t i = fileIndex; i < files.size(); i++)
            if (fs::exists(files[i], ec))
                if (ImFont* f = io.Fonts->AddFontFromFileTTF(files[i].u8string().c_str(), px * scale, nullptr,
                                                             io.Fonts->GetGlyphRangesCyrillic()))
                    return f;
        if (fileIndex > 0 && !files.empty() && fs::exists(files[0], ec))
            if (ImFont* f = io.Fonts->AddFontFromFileTTF(files[0].u8string().c_str(), px * scale, nullptr, io.Fonts->GetGlyphRangesCyrillic()))
                return f;
        ImFontConfig def;
        def.SizePixels = px * scale;
        return io.Fonts->AddFontDefault(&def);
    };
    m_fontRegular = addFont(0, 16.0f);
    m_fontSmall = addFont(0, 13.5f);
    m_fontTitle = addFont(1, 19.0f);
    io.FontDefault = m_fontRegular;

    ImGuiStyle& st = ImGui::GetStyle();
    st = ImGuiStyle();
    st.WindowPadding = ImVec2(18, 14);
    st.FramePadding = ImVec2(10, 6);
    st.ItemSpacing = ImVec2(10, 8);
    st.ItemInnerSpacing = ImVec2(8, 6);
    st.CellPadding = ImVec2(8, 5);
    st.WindowRounding = 0;
    st.ChildRounding = 8;
    st.FrameRounding = 6;
    st.PopupRounding = 8;
    st.GrabRounding = 6;
    st.ScrollbarRounding = 6;
    st.TabRounding = 6;
    st.WindowBorderSize = 0;
    st.PopupBorderSize = 1;
    st.GrabMinSize = 12;

    ImVec4* c = st.Colors;
    c[ImGuiCol_Text] = ColV(kText);
    c[ImGuiCol_TextDisabled] = ColV(kTextDim);
    c[ImGuiCol_WindowBg] = ColV(kBg);
    c[ImGuiCol_ChildBg] = ColV(kPanel);
    c[ImGuiCol_PopupBg] = ColV(kPanel);
    c[ImGuiCol_Border] = ColV(kBorder);
    c[ImGuiCol_FrameBg] = ColV(kPanel2);
    c[ImGuiCol_FrameBgHovered] = ColV(0x232A36);
    c[ImGuiCol_FrameBgActive] = ColV(0x2A3342);
    c[ImGuiCol_TitleBg] = ColV(kPanel);
    c[ImGuiCol_TitleBgActive] = ColV(kPanel);
    c[ImGuiCol_Button] = ColV(kPanel2);
    c[ImGuiCol_ButtonHovered] = ColV(0x252C3A);
    c[ImGuiCol_ButtonActive] = ColV(0x2E384A);
    c[ImGuiCol_Header] = ColV(0x1F2733);
    c[ImGuiCol_HeaderHovered] = ColV(0x263041);
    c[ImGuiCol_HeaderActive] = ColV(0x2C3850);
    c[ImGuiCol_SliderGrab] = ColV(kAccent);
    c[ImGuiCol_SliderGrabActive] = ColV(kAccentLight);
    c[ImGuiCol_CheckMark] = ColV(kAccent);
    c[ImGuiCol_Separator] = ColV(kBorder);
    c[ImGuiCol_TextSelectedBg] = ColV(kAccent, 0.35f);
    c[ImGuiCol_ModalWindowDimBg] = ColV(0x000000, 0.55f);
    c[ImGuiCol_Tab] = ColV(kPanel);
    c[ImGuiCol_TabHovered] = ColV(0x263041);
    c[ImGuiCol_TabSelected] = ColV(0x1F2733);
    c[ImGuiCol_TabSelectedOverline] = ColV(kAccent);
    c[ImGuiCol_TableHeaderBg] = ColV(kPanel2);
    c[ImGuiCol_TableRowBg] = ColV(kPanel, 0.0f);
    c[ImGuiCol_TableRowBgAlt] = ColV(0xFFFFFF, 0.025f);
    c[ImGuiCol_TableBorderLight] = ColV(kBorder);
    c[ImGuiCol_PlotHistogram] = ColV(kAccent);
    st.ScaleAllSizes(scale);
}

void EditorUi::RunDeferredActions()
{
    if (m_pickRequested)
    {
        m_pickRequested = false;
        if (auto picked = platform::PickSfzFile(m_nativeWindow, m_plugin.Engine().RequestedPath())) m_plugin.LoadSfz(*picked);
    }
}

void EditorUi::OnFileDropped(const std::string& utf8Path)
{
    if (HasSfzExtension(utf8Path)) m_plugin.LoadSfz(utf8Path);
}

void EditorUi::Frame()
{
    // A finished download is normally handed over by the host's main-thread callback, but some
    // wrappers only serve it while the plugin is active (clap-wrapper's VST3 idle timer). The
    // editor runs on the main thread too, so it takes the program as soon as it is ready.
    m_plugin.OnMainThread();
    UpdateMeter();

    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->WorkPos);
    ImGui::SetNextWindowSize(vp->WorkSize);
    ImGui::Begin("##main", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus);
    DrawHeader();

    // the tab's page, and the output column (pan, volume, meter) beside it on every tab
    const float columnW = 112 * m_scale;
    ImGui::BeginChild("##page", ImVec2(-(columnW + ImGui::GetStyle().ItemSpacing.x), 0), ImGuiChildFlags_None, ImGuiWindowFlags_NoBackground);
    if (m_tab == Tab::Instrument)
        DrawInstrument();
    else
        DrawCloud();
    ImGui::EndChild();
    ImGui::SameLine();
    DrawOutputColumn();
    DrawAbout();
    ImGui::End();

    // Actions collected while the cloud state was locked.
    auto actions = std::move(m_actions);
    m_actions.clear();
    for (auto& a : actions) a();
}

void EditorUi::DrawHeader()
{
    // one line: name and version, the two pages, About at the right end; a rule under it
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float h = ImGui::GetFrameHeight();
    const float y0 = ImGui::GetCursorScreenPos().y;
    auto centeredText = [&](ImFont* font, uint32_t rgb, const char* text) {
        ImGui::PushFont(font);
        const ImVec2 p = ImGui::GetCursorScreenPos();
        const ImVec2 ts = ImGui::CalcTextSize(text);
        ImGui::Dummy(ImVec2(ts.x, h));
        dl->AddText(ImVec2(p.x, y0 + (h - ts.y) * 0.5f), ImGui::GetColorU32(ColV(rgb)), text);
        ImGui::PopFont();
    };
    centeredText(m_fontTitle, kText, SCP_NAME);
    ImGui::SameLine(0, 6 * m_scale);
    centeredText(m_fontSmall, kTextDim, "v" SCP_VERSION);
    ImGui::SameLine(0, 28 * m_scale);

    // the pages: plain labels, the open one bright and underlined
    auto page = [&](const char* label, Tab t) {
        const ImVec2 ts = ImGui::CalcTextSize(label);
        const ImVec2 p = ImGui::GetCursorScreenPos();
        const float padX = 12 * m_scale;
        ImGui::InvisibleButton(label, ImVec2(ts.x + padX * 2, h));
        const bool on = m_tab == t;
        if (ImGui::IsItemClicked()) m_tab = t;
        const bool hovered = ImGui::IsItemHovered();
        dl->AddText(ImVec2(p.x + padX, y0 + (h - ts.y) * 0.5f),
                    ImGui::GetColorU32(ColV(on ? kText : kTextDim, on || hovered ? 1.0f : 0.85f)), label);
        if (on)
            dl->AddRectFilled(ImVec2(p.x + padX * 0.5f, y0 + h + 2 * m_scale), ImVec2(p.x + ts.x + padX * 1.5f, y0 + h + 4 * m_scale),
                              ImGui::GetColorU32(ColV(kAccent)), 1 * m_scale);
        else if (hovered)
            dl->AddRectFilled(ImVec2(p.x + padX * 0.5f, y0 + h + 2 * m_scale), ImVec2(p.x + ts.x + padX * 1.5f, y0 + h + 4 * m_scale),
                              ImGui::GetColorU32(ColV(kBorder)), 1 * m_scale);
        ImGui::SameLine(0, 0);
    };
    page("Instrument", Tab::Instrument);
    page("sample.cloud", Tab::Cloud);

    // About: a quiet text button, it opens a dialog
    ImGui::SameLine(RightAlignedX("About"));
    ImGui::PushStyleColor(ImGuiCol_Button, ColV(kBg, 0.0f));
    ImGui::PushStyleColor(ImGuiCol_Text, ColV(kTextDim));
    if (ImGui::Button("About")) m_openAbout = true;
    ImGui::PopStyleColor(2);

    const float ruleY = y0 + h + 4 * m_scale;
    const ImVec2 wp = ImGui::GetWindowPos();
    dl->AddLine(ImVec2(wp.x, ruleY), ImVec2(wp.x + ImGui::GetWindowWidth(), ruleY), ImGui::GetColorU32(ColV(kBorder)));
    ImGui::SetCursorScreenPos(ImVec2(ImGui::GetCursorScreenPos().x, ruleY + ImGui::GetStyle().ItemSpacing.y + 2 * m_scale));
}

void EditorUi::DrawInstrument()
{
    const SfzEngine::Info info = m_plugin.Engine().GetInfo();
    const std::string assetId = m_plugin.AssetId();
    const ImGuiStyle& st = ImGui::GetStyle();

    // --- what is loaded, in one bar: Open, the name and its state, the actions on the right ---
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(8 * m_scale, 7 * m_scale));
    ImGui::BeginChild("##instrument", ImVec2(0, ImGui::GetFrameHeight() + 14 * m_scale), ImGuiChildFlags_Borders,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleVar();
    if (ImGui::Button("Open SFZ...")) m_pickRequested = true; // the modal dialog runs outside the frame
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) ImGui::SetTooltip("Open an .sfz file. You can also drop one on the window.");
    ImGui::SameLine();

    const bool loaded = !info.path.empty();
    const bool offerDownload = info.status == SfzEngine::Status::Failed && !assetId.empty();
    auto buttonW = [&](const char* label) { return ImGui::CalcTextSize(label).x + st.FramePadding.x * 2; };
    float rightW = 0;
    if (loaded) rightW += buttonW("Reload") + buttonW("Unload") + st.ItemSpacing.x * 2;
    if (!assetId.empty()) rightW += buttonW("On sample.cloud") + st.ItemSpacing.x;
    if (offerDownload) rightW += buttonW("Download again") + st.ItemSpacing.x;
    const float areaW = ImGui::GetContentRegionAvail().x - rightW;
    const float h = ImGui::GetFrameHeight();
    const float y0 = ImGui::GetCursorScreenPos().y;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    auto text = [&](ImFont* font, uint32_t rgb, const std::string& s, float maxW) {
        ImGui::PushFont(font);
        const std::string shown = Ellipsize(s, maxW);
        const ImVec2 ts = ImGui::CalcTextSize(shown.c_str());
        const ImVec2 p = ImGui::GetCursorScreenPos();
        ImGui::Dummy(ImVec2(ts.x, h));
        dl->AddText(ImVec2(p.x, y0 + (h - ts.y) * 0.5f), Col(rgb), shown.c_str());
        ImGui::PopFont();
        return ImGui::IsItemHovered();
    };

    if (!loaded)
        text(m_fontSmall, kTextDim, "No instrument loaded. Open an .sfz file, drop one here, or pick one on the sample.cloud page.", areaW);
    else
    {
        std::string status;
        uint32_t statusColor = kTextDim;
        switch (info.status)
        {
        case SfzEngine::Status::Loading: status = "Loading..."; statusColor = kWarn; break;
        case SfzEngine::Status::Ready:
            status = std::to_string(info.regions) + " regions, " + std::to_string(info.preloadedSamples) + " samples";
            statusColor = kOk;
            break;
        case SfzEngine::Status::Failed: status = "Failed: " + info.error; statusColor = kError; break;
        case SfzEngine::Status::Empty: break;
        }
        std::string opcodes;
        for (size_t i = 0; i < info.unknownOpcodes.size(); ++i) opcodes += (i ? ", " : "") + info.unknownOpcodes[i];
        const std::string warn = info.unknownOpcodes.empty() ? std::string() : std::to_string(info.unknownOpcodes.size()) + " unsupported opcodes";

        ImGui::PushFont(m_fontSmall);
        const float statusW = ImGui::CalcTextSize(status.c_str()).x, warnW = ImGui::CalcTextSize(warn.c_str()).x;
        ImGui::PopFont();
        const float gap = 10 * m_scale;
        const float nameW = std::max(60 * m_scale, areaW - std::min(statusW, areaW * 0.45f) - (warn.empty() ? 0 : warnW + gap) - gap * 2);
        const std::string name = FileNameOf(info.path);
        if (text(m_fontTitle, kText, name, nameW))
            ImGui::SetTooltip("%s%s", assetId.empty() ? "" : "From sample.cloud: ", info.path.c_str());
        ImGui::SameLine(0, gap);
        const float statusMax = std::max(0.0f, ImGui::GetContentRegionAvail().x - rightW - (warn.empty() ? 0 : warnW + gap) - gap);
        if (text(m_fontSmall, statusColor, status, statusMax) && info.status == SfzEngine::Status::Failed)
            ImGui::SetTooltip("%s", info.error.c_str());
        if (!warn.empty())
        {
            ImGui::SameLine(0, gap);
            if (text(m_fontSmall, kWarn, warn, warnW + 1))
            {
                ImGui::PushTextWrapPos(ImGui::GetFontSize() * 30);
                ImGui::SetTooltip("Opcodes this player ignores:\n%s", opcodes.c_str());
                ImGui::PopTextWrapPos();
            }
        }
    }

    if (rightW > 0)
    {
        ImGui::SameLine(ImGui::GetContentRegionMax().x - rightW + st.ItemSpacing.x);
        if (offerDownload)
        {
            // a project from another machine: the program is not in this library yet
            if (AccentButton("Download again"))
            {
                const std::string title = FileNameOf(info.path);
                m_actions.push_back([this, assetId, title] { m_plugin.Cloud().Get(samplecloud::Target::Asset(assetId), title); });
            }
            ImGui::SameLine();
        }
        if (!assetId.empty())
        {
            if (ImGui::Button("On sample.cloud")) platform::OpenUrl(CloudSession::AssetPageUrl(assetId).c_str());
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) ImGui::SetTooltip("Open this program's page in the browser");
            ImGui::SameLine();
        }
        if (loaded)
        {
            if (ImGui::Button("Reload")) m_plugin.LoadSfz(info.path, assetId);
            ImGui::SameLine();
            if (ImGui::Button("Unload")) m_plugin.LoadSfz(std::string());
        }
    }
    ImGui::EndChild();
    if (m_plugin.CloudIfStarted()) DrawInstallStatus();

    // --- sound shaping, then the keyboard below: the modules take what the keyboard leaves ---
    const float avail = ImGui::GetContentRegionAvail().y;
    const float keyboardH = std::max(150.0f * m_scale, std::min(avail * 0.48f, 300.0f * m_scale));
    const float modulesH = std::clamp(avail - keyboardH - st.ItemSpacing.y, 170.0f * m_scale, 280.0f * m_scale);
    DrawModules(modulesH);
    const KeyMap* map = info.status == SfzEngine::Status::Ready ? info.keyMap.get() : nullptr;
    DrawKeyboard(map, ImGui::GetContentRegionAvail().y);
}

// ---- knobs and switches -------------------------------------------------------------------------

namespace
{
/// Knob position 0..1 of a parameter value.
float ToPos(clap_id id, double value)
{
    const ParamSpec& p = Param(id);
    return float(std::clamp((value - p.min) / (p.max - p.min), 0.0, 1.0));
}
double FromPos(clap_id id, float pos)
{
    const ParamSpec& p = Param(id);
    return p.min + double(std::clamp(pos, 0.0f, 1.0f)) * (p.max - p.min);
}
} // namespace

float EditorUi::KnobWidth(float diameter) const
{
    // room for the value text under the dial ("12.5 kHz" in the small font)
    return std::max(diameter, m_fontSmall->FontSize * 4.2f);
}

void EditorUi::Knob(clap_id param, const char* label, float diameter, bool enabled, float cellWidth)
{
    ImGui::PushID(int(param));
    ImGui::BeginGroup();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const float smallH = m_fontSmall->FontSize;
    const float cellW = cellWidth > 0 ? std::max(cellWidth, diameter) : KnobWidth(diameter);
    const ImVec2 size(cellW, diameter + smallH * 2 + 6 * m_scale);

    ImGui::BeginDisabled(!enabled);
    ImGui::InvisibleButton("##knob", size);
    const bool hovered = ImGui::IsItemHovered();
    const bool active = ImGui::IsItemActive();
    const double value = m_plugin.ParamValue(param);
    float pos = ToPos(param, value);
    if (ImGui::IsItemActivated())
    {
        m_dragParam = param;
        m_plugin.BeginGesture(param);
    }
    if (active && ImGui::GetIO().MouseDelta.y != 0.0f)
    {
        const float speed = (ImGui::GetIO().KeyShift ? 1500.0f : 200.0f) * m_scale;
        pos = std::clamp(pos - ImGui::GetIO().MouseDelta.y / speed, 0.0f, 1.0f);
        m_plugin.SetParamFromUi(param, FromPos(param, pos));
    }
    if (ImGui::IsItemDeactivated() && m_dragParam == param)
    {
        m_dragParam = CLAP_INVALID_ID;
        m_plugin.EndGesture(param);
    }
    if (hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) m_plugin.ChangeParamFromUi(param, Param(param).def);
    if (hovered && !active && ImGui::GetIO().MouseWheel != 0.0f)
        m_plugin.ChangeParamFromUi(param, FromPos(param, pos + ImGui::GetIO().MouseWheel * (ImGui::GetIO().KeyShift ? 0.005f : 0.03f)));
    if (hovered && !active) ImGui::SetTooltip("%s: %s\nDrag up or down (Shift: finer), double-click: default", Param(param).name, FormatParam(param, value).c_str());
    ImGui::EndDisabled();

    // label, dial, value
    const float alpha = enabled ? 1.0f : 0.4f;
    ImGui::PushFont(m_fontSmall);
    const ImVec2 lsz = ImGui::CalcTextSize(label);
    dl->AddText(ImVec2(origin.x + (cellW - lsz.x) * 0.5f, origin.y), Col(kTextDim, alpha), label);
    const ImVec2 c(origin.x + cellW * 0.5f, origin.y + smallH + 3 * m_scale + diameter * 0.5f);
    const float r = diameter * 0.5f;
    constexpr float a0 = 3.14159265f * 0.75f, a1 = 3.14159265f * 2.25f;
    dl->AddCircleFilled(c, r - 3 * m_scale, Col(hovered || active ? 0x252C3A : kPanel2, alpha), 32);
    dl->PathArcTo(c, r - 1.5f * m_scale, a0, a1, 40);
    dl->PathStroke(Col(kBorder, alpha), ImDrawFlags_None, 3 * m_scale);
    const bool bipolar = Param(param).min < 0 && Param(param).max > 0;
    const float from = bipolar ? (a0 + a1) * 0.5f : a0;
    const float to = a0 + (a1 - a0) * pos;
    if (std::fabs(to - from) > 0.01f)
    {
        dl->PathArcTo(c, r - 1.5f * m_scale, std::min(from, to), std::max(from, to), 40);
        dl->PathStroke(Col(kAccent, alpha), ImDrawFlags_None, 3 * m_scale);
    }
    const ImVec2 tip(c.x + std::cos(to) * (r - 6 * m_scale), c.y + std::sin(to) * (r - 6 * m_scale));
    dl->AddLine(ImVec2(c.x + std::cos(to) * r * 0.25f, c.y + std::sin(to) * r * 0.25f), tip, Col(kText, alpha), 2 * m_scale);
    const std::string text = FormatParam(param, value);
    const ImVec2 vsz = ImGui::CalcTextSize(text.c_str());
    dl->AddText(ImVec2(origin.x + (cellW - vsz.x) * 0.5f, c.y + r + 3 * m_scale), Col(active ? kAccentLight : kText, alpha), text.c_str());
    ImGui::PopFont();
    ImGui::EndGroup();
    ImGui::PopID();
}

void EditorUi::Switch(clap_id param, const char* const* labels, int count, float buttonWidth, const char* tooltip)
{
    ImGui::PushID(int(param) + 1000);
    const int current = int(m_plugin.ParamValue(param) + 0.5);
    // Centered on the regular frame line it shares with a module title. Each button is placed at an
    // explicit position (SameLine would put the later ones back at the line's top), and the line is
    // closed below at the title's height.
    const ImVec2 start = ImGui::GetCursorPos();
    const float lineH = ImGui::GetFrameHeight();
    ImGui::PushFont(m_fontSmall);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(7 * m_scale, 2 * m_scale));
    const float y = start.y + (lineH - ImGui::GetFrameHeight()) * 0.5f;
    float x = start.x;
    for (int i = 0; i < count; ++i)
    {
        ImGui::SetCursorPos(ImVec2(x, y));
        ImGui::PushID(i);
        const bool on = i == current;
        if (on)
        {
            ImGui::PushStyleColor(ImGuiCol_Button, ColV(kAccentDark));
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ColV(0x075985));
            ImGui::PushStyleColor(ImGuiCol_Text, ColV(kAccentLight));
        }
        if (ImGui::Button(labels[i], ImVec2(buttonWidth, 0)) && !on) m_plugin.ChangeParamFromUi(param, i);
        if (on) ImGui::PopStyleColor(3);
        if (tooltip && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) ImGui::SetTooltip("%s", tooltip);
        x += ImGui::GetItemRectSize().x + 2 * m_scale;
        ImGui::PopID();
    }
    ImGui::SetCursorPos(ImVec2(start.x, start.y + lineH));
    ImGui::PopStyleVar();
    ImGui::PopFont();
    ImGui::Dummy(ImVec2(0, 0)); // ends the line with the usual spacing below
    ImGui::PopID();
}

// ---- envelope, filter, effects ---------------------------------------------------------------------

void EditorUi::DrawModules(float height)
{
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(10 * m_scale, 10 * m_scale)); // more room for the knobs
    const ImGuiStyle& st = ImGui::GetStyle();
    const float total = ImGui::GetContentRegionAvail().x;
    const float gap = st.ItemSpacing.x;
    const float weights[5] = {1.5f, 1.2f, 1.15f, 1.15f, 1.15f};
    float sum = 0;
    for (float w : weights) sum += w;
    const float unit = (total - gap * 4) / sum;

    const float graphH = std::max(28.0f * m_scale, height - (m_fontSmall->FontSize * 2 + 60 * m_scale) - ImGui::GetFrameHeight() -
                                                       st.WindowPadding.y * 2 - st.ItemSpacing.y * 2);
    const float knobD = std::clamp(height * 0.27f, 30.0f * m_scale, 46.0f * m_scale);

    // a module: a framed panel with an LED (lit when it changes the sound) and a title
    auto begin = [&](const char* id, const char* title, float weight, bool lit) {
        ImGui::BeginChild(id, ImVec2(unit * weight, height), ImGuiChildFlags_Borders, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const ImVec2 p = ImGui::GetCursorScreenPos();
        const float h = ImGui::GetFrameHeight();
        const float r = 3.5f * m_scale;
        if (lit) dl->AddCircleFilled(ImVec2(p.x + r, p.y + h * 0.5f), r * 2.2f, Col(kAccent, 0.18f));
        dl->AddCircleFilled(ImVec2(p.x + r, p.y + h * 0.5f), r, lit ? Col(kAccent) : Col(kBorder));
        ImGui::SetCursorScreenPos(ImVec2(p.x + r * 2 + 6 * m_scale, p.y));
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(title);
    };
    auto knobRow = [&](std::initializer_list<std::pair<clap_id, const char*>> knobs, bool enabled, float diameter) {
        const float w = ImGui::GetContentRegionAvail().x;
        const float cell = w / float(knobs.size());
        const float d = std::min(diameter, cell - 6 * m_scale);
        const float knobW = std::min(KnobWidth(d), cell);
        const float x0 = ImGui::GetCursorPosX();
        const float y = ImGui::GetCursorPosY();
        int i = 0;
        for (const auto& [id, label] : knobs)
        {
            ImGui::SetCursorPos(ImVec2(x0 + cell * float(i) + (cell - knobW) * 0.5f, y));
            Knob(id, label, d, enabled, knobW);
            ++i;
        }
    };
    // the knob rows of all modules share one baseline at the bottom of the panels
    const float knobTextH = m_fontSmall->FontSize * 2 + 6 * m_scale;
    auto toBottom = [&](int count, float diameter) {
        const float d = std::min(diameter, ImGui::GetContentRegionAvail().x / float(count) - 6 * m_scale);
        ImGui::SetCursorPosY(std::max(ImGui::GetCursorPosY(), ImGui::GetContentRegionMax().y - knobTextH - d));
    };
    auto screen = [&](float h) {
        const ImVec2 p = ImGui::GetCursorScreenPos();
        const ImVec2 size(ImGui::GetContentRegionAvail().x, h);
        ImGui::Dummy(size);
        ImGui::GetWindowDrawList()->AddRectFilled(p, ImVec2(p.x + size.x, p.y + size.y), Col(0x0A0D12), 4 * m_scale);
        return std::make_pair(p, size);
    };

    // amp envelope
    const bool custom = m_plugin.ParamValue(kParamEnvMode) >= 0.5;
    begin("##env", "Amp envelope", weights[0], custom);
    {
        static const char* const modes[] = {"Own", "Custom"};
        const float sw = ImGui::CalcTextSize("Custom").x * 0.85f + 14 * m_scale;
        ImGui::SameLine(ImGui::GetContentRegionMax().x - sw * 2 - 2 * m_scale);
        Switch(kParamEnvMode, modes, 2, sw, "Own: the envelope the instrument was made with.\nCustom: yours, for every key and layer.");
        auto [p, size] = screen(graphH);
        // segment widths follow the knob positions, so every setting stays visible
        const float a = float(m_plugin.ParamValue(kParamAttack)), d = float(m_plugin.ParamValue(kParamDecay));
        const float s = float(m_plugin.ParamValue(kParamSustain)), r = float(m_plugin.ParamValue(kParamRelease));
        const float pad = 4 * m_scale;
        const float w = size.x - pad * 2, h = size.y - pad * 2;
        const float wa = 0.04f + 0.26f * a, wd = 0.04f + 0.26f * d, wr = 0.04f + 0.26f * r;
        const float ws = std::max(0.08f, 1.0f - wa - wd - wr);
        const float k = 1.0f / (wa + wd + ws + wr);
        const float x0 = p.x + pad, yb = p.y + pad + h, yt = p.y + pad;
        const ImVec2 pts[5] = {{x0, yb},
                               {x0 + w * wa * k, yt},
                               {x0 + w * (wa + wd) * k, yt + h * (1 - s)},
                               {x0 + w * (wa + wd + ws) * k, yt + h * (1 - s)},
                               {x0 + w, yb}};
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const float alpha = custom ? 1.0f : 0.35f;
        for (int i = 0; i < 4; ++i)
            dl->AddQuadFilled(pts[i], pts[i + 1], ImVec2(pts[i + 1].x, yb), ImVec2(pts[i].x, yb), Col(kAccent, 0.15f * alpha));
        dl->AddPolyline(pts, 5, Col(kAccent, alpha), ImDrawFlags_None, 2 * m_scale);
        if (!custom)
        {
            ImGui::PushFont(m_fontSmall);
            const char* t = "The instrument's own envelope";
            const ImVec2 ts = ImGui::CalcTextSize(t);
            dl->AddText(ImVec2(p.x + (size.x - ts.x) * 0.5f, p.y + (size.y - ts.y) * 0.5f), Col(kTextDim), t);
            ImGui::PopFont();
        }
        toBottom(4, knobD);
        knobRow({{kParamAttack, "Attack"}, {kParamDecay, "Decay"}, {kParamSustain, "Sustain"}, {kParamRelease, "Release"}}, custom, knobD);
    }
    ImGui::EndChild();

    // filter
    ImGui::SameLine();
    const int ftype = int(m_plugin.ParamValue(kParamFilterType) + 0.5);
    begin("##filter", "Filter", weights[1], ftype != kFilterOff);
    {
        static const char* const types[] = {"Off", "LP", "HP", "BP"};
        float sw = 0;
        for (const char* t : types) sw += ImGui::CalcTextSize(t).x * 0.85f + 14 * m_scale + 2 * m_scale;
        ImGui::SameLine(ImGui::GetContentRegionMax().x - sw);
        Switch(kParamFilterType, types, 4);
        auto [p, size] = screen(graphH);
        // response of the 2-pole filter, 20 Hz .. 20 kHz, -24 .. +24 dB
        const double fc = ToUnits(kParamCutoff, m_plugin.ParamValue(kParamCutoff));
        const double res = m_plugin.ParamValue(kParamResonance);
        const double q = ftype == kFilterBandpass ? 0.4 + 14.0 * res : 0.707 * std::pow(10.0, res * 1.2);
        constexpr int kPoints = 72;
        ImVec2 pts[kPoints];
        const float pad = 4 * m_scale;
        const float h = size.y - pad * 2;
        for (int i = 0; i < kPoints; ++i)
        {
            const double t = double(i) / (kPoints - 1);
            const double f = 20.0 * std::pow(1000.0, t);
            const double x = f / fc;
            const double den = std::sqrt((1 - x * x) * (1 - x * x) + (x / q) * (x / q));
            double mag = 1.0;
            switch (ftype)
            {
            case kFilterLowpass: mag = 1.0 / den; break;
            case kFilterHighpass: mag = x * x / den; break;
            case kFilterBandpass: mag = (x / q) / den; break;
            default: break;
            }
            const double db = std::clamp(20.0 * std::log10(std::max(mag, 1e-6)), -24.0, 24.0);
            pts[i] = ImVec2(p.x + pad + float(t) * (size.x - pad * 2), p.y + pad + float((24.0 - db) / 48.0) * h);
        }
        ImDrawList* dl = ImGui::GetWindowDrawList();
        dl->AddLine(ImVec2(p.x + pad, p.y + pad + h * 0.5f), ImVec2(p.x + size.x - pad, p.y + pad + h * 0.5f), Col(kBorder));
        dl->AddPolyline(pts, kPoints, Col(kAccent, ftype == kFilterOff ? 0.35f : 1.0f), ImDrawFlags_None, 2 * m_scale);
        toBottom(2, knobD);
        knobRow({{kParamCutoff, "Cutoff"}, {kParamResonance, "Resonance"}}, ftype != kFilterOff, knobD);
    }
    ImGui::EndChild();

    // effects: each one is on while its mix is up
    struct Fx
    {
        const char* id;
        const char* title;
        clap_id a, b, mix;
        const char *la, *lb;
    };
    const Fx fx[3] = {
        {"##chorus", "Chorus", kParamChorusRate, kParamChorusDepth, kParamChorusMix, "Rate", "Depth"},
        {"##delay", "Delay", kParamDelayTime, kParamDelayFeedback, kParamDelayMix, "Time", "Feedback"},
        {"##reverb", "Reverb", kParamReverbSize, kParamReverbTone, kParamReverbMix, "Size", "Tone"},
    };
    for (int i = 0; i < 3; ++i)
    {
        ImGui::SameLine();
        const Fx& f = fx[i];
        const float mix = float(m_plugin.ParamValue(f.mix));
        const bool on = mix > 0.0005f;
        begin(f.id, f.title, weights[2 + i], on);

        // a picture of what it does, like the envelope and filter screens; dim while the mix is 0
        auto [p, size] = screen(graphH);
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const float pad = 5 * m_scale;
        const float x0 = p.x + pad, w = size.x - pad * 2, yt = p.y + pad, h = size.y - pad * 2, yb = yt + h;
        const float alpha = on ? 1.0f : 0.35f;
        dl->PushClipRect(p, ImVec2(p.x + size.x, p.y + size.y), true);
        if (f.mix == kParamChorusMix)
        {
            // the two delay sweeps, a quarter turn apart, over two seconds
            const float rate = float(ToUnits(kParamChorusRate, m_plugin.ParamValue(kParamChorusRate)));
            const float depth = float(m_plugin.ParamValue(kParamChorusDepth));
            const float amp = h * 0.45f * std::max(0.04f, depth);
            constexpr int kPoints = 120;
            for (int c = 1; c >= 0; --c)
            {
                ImVec2 pts[kPoints];
                for (int k = 0; k < kPoints; ++k)
                {
                    const float t = float(k) / (kPoints - 1);
                    pts[k] = ImVec2(x0 + t * w, yt + h * 0.5f - amp * std::sin(6.2831853f * (rate * 2.0f * t + 0.25f * float(c))));
                }
                dl->AddPolyline(pts, kPoints, Col(c ? kAccentLight : kAccent, alpha * (c ? 0.5f : 1.0f)), ImDrawFlags_None, 1.6f * m_scale);
            }
        }
        else if (f.mix == kParamDelayMix)
        {
            // the note, then its repeats fading by the feedback, on a fixed 3 s scale; heights follow
            // the mix like the chain does (0: dry only, 0.5: both full, 1: repeats only)
            const float time = float(ToUnits(kParamDelayTime, m_plugin.ParamValue(kParamDelayTime)));
            const float fb = 0.9f * float(m_plugin.ParamValue(kParamDelayFeedback));
            const float dry = std::min(1.0f, 2.0f * (1.0f - mix)), wet = std::min(1.0f, 2.0f * mix);
            constexpr float kWindow = 3.0f;
            const float barW = std::max(2.0f * m_scale, w * 0.012f);
            dl->AddRectFilled(ImVec2(x0, yb - h * std::max(dry, 0.02f)), ImVec2(x0 + barW, yb), Col(kTextDim, 0.8f), 1);
            float level = 0.85f;
            for (int n = 1; n < 160 && level > 0.02f; ++n)
            {
                const float x = x0 + w * (time * float(n) / kWindow);
                if (x > x0 + w) break;
                dl->AddRectFilled(ImVec2(x, yb - h * std::max(level * wet, 0.02f)), ImVec2(x + barW, yb), Col(kAccent, alpha), 1);
                level *= fb;
            }
        }
        else
        {
            // the tail in dB over three seconds: its length follows the size, its color the tone
            const float size01 = float(m_plugin.ParamValue(kParamReverbSize));
            const float tone = float(m_plugin.ParamValue(kParamReverbTone));
            const float g = 0.7f + 0.28f * size01;
            const float rt60 = -3.0f * 0.0306f / std::log10(g); // Freeverb's combs average ~30 ms
            const ImVec4 dark = ColV(0x075985), bright = ColV(kAccentLight);
            const ImVec4 cv(dark.x + (bright.x - dark.x) * tone, dark.y + (bright.y - dark.y) * tone, dark.z + (bright.z - dark.z) * tone, alpha);
            const ImU32 color = ImGui::GetColorU32(cv);
            const float step = std::max(2.0f, 2.5f * m_scale);
            uint32_t seed = 0x9E3779B9u;
            for (float x = 0; x < w; x += step)
            {
                const float t = 3.0f * x / w;
                const float db = -60.0f * t / rt60;
                if (db < -60.0f) break;
                seed = seed * 1664525u + 1013904223u;
                const float jitter = 0.65f + 0.35f * float(seed >> 8) / float(1u << 24);
                const float level = std::max(0.02f, (1.0f + db / 60.0f) * jitter * std::min(1.0f, 2.0f * mix));
                dl->AddLine(ImVec2(x0 + x, yb), ImVec2(x0 + x, yb - h * level), color, 1.0f * m_scale);
            }
        }
        dl->PopClipRect();
        if (!on)
        {
            ImGui::PushFont(m_fontSmall);
            const char* t = "Off: turn Mix up";
            const ImVec2 ts = ImGui::CalcTextSize(t);
            if (ts.x < size.x - 8 * m_scale) dl->AddText(ImVec2(p.x + (size.x - ts.x) * 0.5f, p.y + (size.y - ts.y) * 0.5f), Col(kTextDim), t);
            ImGui::PopFont();
        }

        toBottom(3, knobD);
        knobRow({{f.a, f.la}, {f.b, f.lb}, {f.mix, "Mix"}}, true, knobD);
        ImGui::EndChild();
    }
    ImGui::PopStyleVar();
}

// ---- keyboard --------------------------------------------------------------------------------------

namespace
{
bool IsBlack(int key)
{
    const int n = key % 12;
    return n == 1 || n == 3 || n == 6 || n == 8 || n == 10;
}

std::string NoteName(int key)
{
    static const char* const names[] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
    return std::string(names[key % 12]) + std::to_string(key / 12 - 1); // 60 = C4
}
} // namespace

void EditorUi::DrawKeyboard(const KeyMap* map, float height)
{
    const float legendH = ImGui::GetFrameHeight();
    const float namesH = m_fontSmall->FontSize + 2 * m_scale; // octave names under the keys
    const float kbH = std::max(48.0f * m_scale, height - legendH - namesH - ImGui::GetStyle().ItemSpacing.y);
    const float width = ImGui::GetContentRegionAvail().x;

    // the range: what the program uses, whole octaves, at least five of them
    int lo = 36, hi = 96;
    if (map && !map->Empty())
    {
        lo = map->lowest - map->lowest % 12;
        hi = map->highest + (11 - map->highest % 12);
        while (hi - lo + 1 < 60)
        {
            if (lo >= 12 && (hi >= 127 - 12 || (lo + hi) / 2 > 60)) lo -= 12;
            else if (hi <= 127 - 12) hi += 12;
            else break;
        }
        lo = std::max(lo, 0);
        hi = std::min(hi, 127);
    }
    int whites = 0;
    for (int k = lo; k <= hi; ++k) whites += IsBlack(k) ? 0 : 1;
    const float ww = width / float(std::max(whites, 1));
    const float bw = ww * 0.62f, bh = kbH * 0.62f;

    const ImVec2 p = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton("##keyboard", ImVec2(width, kbH));
    // the button's state, read before the names strip below becomes the last item
    const bool hovered = ImGui::IsItemHovered();
    const bool activated = ImGui::IsItemActivated();
    const bool active = ImGui::IsItemActive();
    ImGui::Dummy(ImVec2(width, namesH - ImGui::GetStyle().ItemSpacing.y));
    ImDrawList* dl = ImGui::GetWindowDrawList();

    // geometry
    std::vector<float> keyX(128, 0.0f);
    {
        int w = 0;
        for (int k = lo; k <= hi; ++k)
        {
            if (IsBlack(k))
                keyX[size_t(k)] = p.x + float(w) * ww - bw * 0.5f;
            else
                keyX[size_t(k)] = p.x + float(w++) * ww;
        }
    }
    auto keyAt = [&](ImVec2 m) -> int {
        if (m.x < p.x || m.x >= p.x + width || m.y < p.y || m.y >= p.y + kbH) return -1;
        if (m.y < p.y + bh)
            for (int k = lo; k <= hi; ++k)
                if (IsBlack(k) && m.x >= keyX[size_t(k)] && m.x < keyX[size_t(k)] + bw) return k;
        for (int k = lo; k <= hi; ++k)
            if (!IsBlack(k) && m.x >= keyX[size_t(k)] && m.x < keyX[size_t(k)] + ww) return k;
        return -1;
    };

    // playing with the mouse: lower on the key = louder
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    const int under = keyAt(mouse);
    auto velocityAt = [&](int key) {
        const float h = IsBlack(key) ? bh : kbH;
        return std::clamp(0.25f + 0.75f * (mouse.y - p.y) / h, 0.05f, 1.0f);
    };
    if (activated && under >= 0)
    {
        m_mouseKey = under;
        m_plugin.PlayNoteFromUi(under, velocityAt(under));
    }
    else if (active && under != m_mouseKey && under >= 0)
    {
        if (m_mouseKey >= 0) m_plugin.StopNoteFromUi(m_mouseKey);
        m_mouseKey = under;
        m_plugin.PlayNoteFromUi(under, velocityAt(under));
    }
    if (!active && m_mouseKey >= 0)
    {
        m_plugin.StopNoteFromUi(m_mouseKey);
        m_mouseKey = -1;
    }

    // colors: a normal key plays, a dark one is silent; amber = keyswitch; green = down
    auto fill = [&](int k) -> ImU32 {
        const bool black = IsBlack(k);
        if (m_plugin.KeyDown(k) || k == m_mouseKey) return Col(black ? 0x16A34A : kOk);
        const KeyInfo* ki = map ? &map->keys[size_t(k)] : nullptr;
        if (ki && ki->keyswitch) return Col(black ? 0xB45309 : kWarn);
        // every key that plays looks like a key; the ones recorded on get marks below
        if (!map || (ki && ki->regions > 0)) return Col(black ? 0x2E3542 : 0xDDE1E8);
        return Col(black ? 0x0B0D11 : 0x3A404C); // silent
    };
    const float round = 3 * m_scale;
    for (int k = lo; k <= hi; ++k)
    {
        if (IsBlack(k)) continue;
        const ImVec2 a(keyX[size_t(k)] + 0.5f, p.y), b(keyX[size_t(k)] + ww - 0.5f, p.y + kbH);
        dl->AddRectFilled(a, b, fill(k), round, ImDrawFlags_RoundCornersBottom);
        if (hovered && under == k) dl->AddRectFilled(a, b, Col(0xFFFFFF, 0.12f), round, ImDrawFlags_RoundCornersBottom);
    }
    for (int k = lo; k <= hi; ++k)
    {
        if (!IsBlack(k)) continue;
        const ImVec2 a(keyX[size_t(k)], p.y), b(keyX[size_t(k)] + bw, p.y + bh);
        dl->AddRectFilled(ImVec2(a.x - 1, a.y), ImVec2(b.x + 1, b.y + 1), Col(kBg), round, ImDrawFlags_RoundCornersBottom);
        dl->AddRectFilled(a, b, fill(k), round, ImDrawFlags_RoundCornersBottom);
        if (hovered && under == k) dl->AddRectFilled(a, b, Col(0xFFFFFF, 0.15f), round, ImDrawFlags_RoundCornersBottom);
    }

    // marks on the keys a sample was recorded on; octave names under the C keys
    ImGui::PushFont(m_fontSmall);
    for (int k = lo; k <= hi; ++k)
    {
        const bool black = IsBlack(k);
        const float x = keyX[size_t(k)], w = black ? bw : ww, bottom = black ? p.y + bh : p.y + kbH;
        const KeyInfo* ki = map ? &map->keys[size_t(k)] : nullptr;
        if (ki && ki->regions > 0 && ki->ownSample && w >= 5 * m_scale)
        {
            // recorded on this key: blue bars at its bottom, one per velocity layer (up to 8)
            const int n = std::clamp(ki->velocityLayers, 1, 8);
            const float bar = std::max(2.0f, 2.5f * m_scale), step = bar + std::max(1.0f, 1.5f * m_scale);
            for (int i = 0; i < n; ++i)
            {
                const float y = bottom - 4 * m_scale - float(i) * step;
                dl->AddRectFilled(ImVec2(x + w * 0.22f, y - bar), ImVec2(x + w * 0.78f, y), Col(black ? 0x7DD3FC : 0x0284C7), 1);
            }
        }
        if (!black && k % 12 == 0)
        {
            const std::string name = NoteName(k);
            const ImVec2 ts = ImGui::CalcTextSize(name.c_str());
            dl->AddText(ImVec2(x + std::max(0.0f, (ww - ts.x) * 0.5f), p.y + kbH + 1 * m_scale), Col(kTextDim), name.c_str());
        }
    }
    ImGui::PopFont();

    if (hovered && under >= 0)
    {
        const KeyInfo* ki = map ? &map->keys[size_t(under)] : nullptr;
        ImGui::BeginTooltip();
        ImGui::Text("%s  (key %d)", NoteName(under).c_str(), under);
        if (ki)
        {
            if (!ki->label.empty()) ImGui::TextColored(ColV(kAccentLight), "%s", ki->label.c_str());
            if (ki->keyswitch)
                ImGui::TextColored(ColV(kWarn), "Keyswitch%s%s", ki->keyswitchLabel.empty() ? "" : ": ", ki->keyswitchLabel.c_str());
            if (ki->regions > 0)
            {
                ImGui::TextUnformatted(ki->ownSample ? "Plays a sample recorded on this key" : "Plays a neighbouring key's sample, retuned");
                if (ki->velocityLayers > 1) ImGui::Text("%d velocity layers", ki->velocityLayers);
                if (ki->roundRobins > 1) ImGui::Text("%d round robins", ki->roundRobins);
                if (ki->samples > 1) ImGui::Text("%d samples", ki->samples);
                ImGui::PushFont(m_fontSmall);
                for (const auto& s : ki->sampleNames) ImGui::TextDisabled("%s", s.c_str());
                if (ki->samples > int(ki->sampleNames.size())) ImGui::TextDisabled("...");
                ImGui::PopFont();
            }
            else if (!ki->keyswitch)
                ImGui::TextDisabled(ki->releaseSamples ? "Only release samples" : "Silent");
        }
        ImGui::TextDisabled("Click to play; lower on the key plays louder.");
        ImGui::EndTooltip();
    }

    // legend
    ImGui::PushFont(m_fontSmall);
    auto swatch = [&](uint32_t rgb, const char* text) {
        const ImVec2 sp = ImGui::GetCursorScreenPos();
        const float s = ImGui::GetFontSize() * 0.8f;
        const float y = sp.y + (ImGui::GetFrameHeight() - s) * 0.5f;
        dl->AddRectFilled(ImVec2(sp.x, y), ImVec2(sp.x + s, y + s), Col(rgb), 2 * m_scale);
        ImGui::Dummy(ImVec2(s, ImGui::GetFrameHeight()));
        ImGui::SameLine(0, 5 * m_scale);
        ImGui::AlignTextToFramePadding();
        ImGui::TextDisabled("%s", text);
        ImGui::SameLine(0, 16 * m_scale);
    };
    {
        // the mark itself: bars as on a key
        const ImVec2 sp = ImGui::GetCursorScreenPos();
        const float s = ImGui::GetFontSize() * 0.9f, bar = std::max(2.0f, 2.5f * m_scale), step = bar + 1.5f * m_scale;
        const float y = sp.y + (ImGui::GetFrameHeight() + 3 * step) * 0.5f;
        for (int i = 0; i < 3; ++i)
            dl->AddRectFilled(ImVec2(sp.x, y - float(i) * step - bar), ImVec2(sp.x + s, y - float(i) * step), Col(0x38BDF8), 1);
        ImGui::Dummy(ImVec2(s, ImGui::GetFrameHeight()));
        ImGui::SameLine(0, 5 * m_scale);
        ImGui::AlignTextToFramePadding();
        ImGui::TextDisabled("Sample recorded on this key, a bar per velocity layer");
        ImGui::SameLine(0, 16 * m_scale);
    }
    swatch(0x3A404C, "Silent");
    swatch(kWarn, "Keyswitch");
    swatch(kOk, "Playing");
    ImGui::AlignTextToFramePadding();
    if (map && !map->Empty())
    {
        int sounding = 0, own = 0;
        for (const auto& k : map->keys)
        {
            sounding += k.regions > 0 ? 1 : 0;
            own += k.regions > 0 && k.ownSample ? 1 : 0;
        }
        ImGui::TextDisabled("%d keys play, %d recorded%s", sounding, own,
                            map->maxLayers > 1 ? (", up to " + std::to_string(map->maxLayers) + " layers").c_str() : "");
    }
    else
        ImGui::TextDisabled("Load an instrument to see its keys");
    ImGui::PopFont();
}

// ---- output: pan, volume fader, meter ------------------------------------------------------------

namespace
{
// Fader taper shared by the fader and the meter: more travel near 0 dB, the bottom is silence.
struct TaperPoint
{
    float db, pos;
};
constexpr TaperPoint kTaper[] = {{-60, 0.0f}, {-40, 0.12f}, {-24, 0.3f}, {-12, 0.5f}, {-6, 0.62f}, {0, 0.78f}, {6, 0.9f}, {12, 1.0f}};
constexpr int kTaperN = int(sizeof(kTaper) / sizeof(kTaper[0]));

float PosOfDb(float db)
{
    if (db <= kTaper[0].db) return 0.0f;
    for (int i = 1; i < kTaperN; ++i)
        if (db <= kTaper[i].db)
            return kTaper[i - 1].pos + (kTaper[i].pos - kTaper[i - 1].pos) * (db - kTaper[i - 1].db) / (kTaper[i].db - kTaper[i - 1].db);
    return 1.0f;
}

float DbOfPos(float pos)
{
    if (pos <= 0.0f) return kTaper[0].db;
    for (int i = 1; i < kTaperN; ++i)
        if (pos <= kTaper[i].pos)
            return kTaper[i - 1].db + (kTaper[i].db - kTaper[i - 1].db) * (pos - kTaper[i - 1].pos) / (kTaper[i].pos - kTaper[i - 1].pos);
    return kTaper[kTaperN - 1].db;
}
} // namespace

void EditorUi::UpdateMeter()
{
    // peak levels with a fall-off and a held peak; the lamp lights once anything went over 0 dBFS
    float peak[2];
    m_plugin.TakePeaks(peak[0], peak[1]);
    const double now = ImGui::GetTime();
    const float dt = std::min(ImGui::GetIO().DeltaTime, 0.1f);
    for (int c = 0; c < 2; ++c)
    {
        const float db = peak[c] > 1e-5f ? 20.0f * std::log10(peak[c]) : -90.0f;
        m_meterDb[c] = std::max(db, m_meterDb[c] - 30.0f * dt);
        if (db >= m_holdDb[c] || now - m_holdTime[c] > 1.5)
        {
            m_holdDb[c] = std::max(db, m_meterDb[c]);
            m_holdTime[c] = now;
        }
        if (peak[c] > 1.0f) m_clipped = true;
    }
}

void EditorUi::DrawOutputColumn()
{
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(8 * m_scale, 10 * m_scale));
    ImGui::BeginChild("##output", ImVec2(0, 0), ImGuiChildFlags_Borders, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    const float w = ImGui::GetContentRegionAvail().x;

    // pan on top
    const float panD = 34 * m_scale;
    const float panW = std::min(KnobWidth(panD), w);
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + (w - panW) * 0.5f);
    Knob(kParamPan, "Pan", panD, true, panW);

    // the fader with the meter beside it, then the value and the voices under it
    ImGui::PushFont(m_fontSmall);
    const float valueH = ImGui::GetFrameHeight();
    const float voicesH = ImGui::GetTextLineHeight();
    ImGui::PopFont();
    const float faderH = ImGui::GetContentRegionAvail().y - valueH - voicesH - ImGui::GetStyle().ItemSpacing.y * 2;
    DrawVolumeFader(w, std::max(faderH, 80.0f * m_scale));

    // the value: drag sideways, or Ctrl+click / double-click to type it
    ImGui::PushFont(m_fontSmall);
    const ParamSpec& spec = Param(kParamVolume);
    float v = float(m_plugin.ParamValue(kParamVolume));
    ImGui::SetNextItemWidth(w);
    const bool muted = v <= float(spec.min) + 1e-3f;
    const bool changed = ImGui::DragFloat("##volumeValue", &v, 0.1f, float(spec.min), float(spec.max), muted ? "-inf dB" : "%.1f dB",
                                          ImGuiSliderFlags_AlwaysClamp);
    if (ImGui::IsItemActivated())
    {
        m_dragParam = kParamVolume;
        m_plugin.BeginGesture(kParamVolume);
    }
    if (changed) m_plugin.SetParamFromUi(kParamVolume, v);
    if (ImGui::IsItemDeactivated() && m_dragParam == kParamVolume)
    {
        m_dragParam = CLAP_INVALID_ID;
        m_plugin.EndGesture(kParamVolume);
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) ImGui::SetTooltip("Volume. Ctrl+click or double-click to type a value.");

    const std::string voices = std::to_string(m_plugin.Engine().activeVoices.load(std::memory_order_relaxed)) + " voices";
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + (w - ImGui::CalcTextSize(voices.c_str()).x) * 0.5f);
    ImGui::TextDisabled("%s", voices.c_str());
    ImGui::PopFont();

    ImGui::EndChild();
    ImGui::PopStyleVar();
}

void EditorUi::DrawVolumeFader(float width, float height)
{
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 p = ImGui::GetCursorScreenPos();
    ImGui::PushFont(m_fontSmall);
    const float fontH = ImGui::GetFontSize();

    // columns: scale labels | fader | meter L, R
    const float labelW = ImGui::CalcTextSize("-24").x;
    const float faderW = 18 * m_scale;
    const float barW = 7 * m_scale, barGap = 2 * m_scale;
    const float meterW = barW * 2 + barGap;
    const float gap = 5 * m_scale;
    const float total = labelW + gap + faderW + gap + meterW;
    const float x0 = p.x + std::max(0.0f, (width - total) * 0.5f);
    const float xLabel = x0, xFader = x0 + labelW + gap, xMeter = xFader + faderW + gap;

    // vertical travel: room for the cap at both ends, the clip lamp above the meter
    const float lampH = 5 * m_scale;
    const float capH = 12 * m_scale;
    const float top = p.y + lampH + 4 * m_scale + capH * 0.5f;
    const float bottom = p.y + height - capH * 0.5f;
    const float travel = bottom - top;
    auto yOf = [&](float db) { return bottom - travel * PosOfDb(db); };

    // fader
    ImGui::SetCursorScreenPos(ImVec2(xLabel, p.y));
    ImGui::InvisibleButton("##volumeFader", ImVec2(labelW + gap + faderW, height));
    const bool hovered = ImGui::IsItemHovered();
    const bool active = ImGui::IsItemActive();
    const double value = m_plugin.ParamValue(kParamVolume);
    float pos = PosOfDb(float(value));
    const ImGuiIO& io = ImGui::GetIO();
    if (ImGui::IsItemActivated())
    {
        m_dragParam = kParamVolume;
        m_plugin.BeginGesture(kParamVolume);
        // a click beside the cap moves it there; a click on the cap only grabs it
        const float capY = bottom - travel * pos;
        if (std::fabs(io.MousePos.y - capY) > capH * 0.6f)
        {
            pos = std::clamp((bottom - io.MousePos.y) / travel, 0.0f, 1.0f);
            m_plugin.SetParamFromUi(kParamVolume, DbOfPos(pos));
        }
    }
    else if (active && io.MouseDelta.y != 0.0f)
    {
        pos = std::clamp(pos - io.MouseDelta.y / (travel * (io.KeyShift ? 8.0f : 1.0f)), 0.0f, 1.0f);
        m_plugin.SetParamFromUi(kParamVolume, DbOfPos(pos));
    }
    if (ImGui::IsItemDeactivated() && m_dragParam == kParamVolume)
    {
        m_dragParam = CLAP_INVALID_ID;
        m_plugin.EndGesture(kParamVolume);
    }
    if (hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) m_plugin.ChangeParamFromUi(kParamVolume, Param(kParamVolume).def);
    if (hovered && !active && io.MouseWheel != 0.0f)
        m_plugin.ChangeParamFromUi(kParamVolume, DbOfPos(std::clamp(pos + io.MouseWheel * (io.KeyShift ? 0.005f : 0.025f), 0.0f, 1.0f)));
    if (hovered && !active)
        ImGui::SetTooltip("Volume: %s\nDrag (Shift: finer), wheel, double-click: 0 dB", FormatParam(kParamVolume, value).c_str());

    // scale: ticks across fader and meter, labels on the left
    for (float db : {12.0f, 6.0f, 0.0f, -6.0f, -12.0f, -24.0f, -40.0f, -60.0f})
    {
        const float y = std::round(yOf(db));
        dl->AddLine(ImVec2(xFader, y), ImVec2(xFader + faderW, y), Col(kTextDim, db == 0.0f ? 0.6f : 0.25f));
        const std::string t = db <= -60.0f ? "inf" : (db > 0 ? "+" : "") + std::to_string(int(db));
        const ImVec2 ts = ImGui::CalcTextSize(t.c_str());
        dl->AddText(ImVec2(xLabel + labelW - ts.x, y - fontH * 0.5f), Col(kTextDim, db == 0.0f ? 1.0f : 0.7f), t.c_str());
    }
    // track, the level below the cap, the cap
    const float cx = xFader + faderW * 0.5f;
    const float capY = bottom - travel * pos;
    dl->AddRectFilled(ImVec2(cx - 2 * m_scale, top), ImVec2(cx + 2 * m_scale, bottom), Col(0x0A0D12), 2 * m_scale);
    dl->AddRectFilled(ImVec2(cx - 2 * m_scale, capY), ImVec2(cx + 2 * m_scale, bottom), Col(kAccent, 0.55f), 2 * m_scale);
    const ImVec2 c0(xFader, capY - capH * 0.5f), c1(xFader + faderW, capY + capH * 0.5f);
    dl->AddRectFilled(c0, c1, Col(hovered || active ? 0x3A4558 : 0x2E3646), 3 * m_scale);
    dl->AddRect(c0, c1, Col(kBorder), 3 * m_scale);
    dl->AddLine(ImVec2(c0.x + 3 * m_scale, capY), ImVec2(c1.x - 3 * m_scale, capY), Col(active ? kAccentLight : kText), 2 * m_scale);

    // meter: two bars on the same scale, green to -12 dB, amber to 0 dB, red above; a held peak
    ImGui::SetCursorScreenPos(ImVec2(xMeter, p.y));
    ImGui::InvisibleButton("##meter", ImVec2(meterW, height));
    if (ImGui::IsItemClicked()) m_clipped = false;
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Output level: L %s, R %s (peak)%s", m_holdDb[0] > -89 ? (std::to_string(int(std::round(m_holdDb[0]))) + " dB").c_str() : "-inf",
                          m_holdDb[1] > -89 ? (std::to_string(int(std::round(m_holdDb[1]))) + " dB").c_str() : "-inf",
                          m_clipped ? "\nIt went over 0 dB: turn the volume down. Click to clear." : "");
    dl->AddRectFilled(ImVec2(xMeter, p.y), ImVec2(xMeter + meterW, p.y + lampH), m_clipped ? Col(kError) : Col(kPanel2), 2 * m_scale);
    const float mTop = yOf(12.0f) - 1, mBottom = bottom + 1;
    for (int c = 0; c < 2; ++c)
    {
        const float bx = xMeter + float(c) * (barW + barGap);
        dl->AddRectFilled(ImVec2(bx, mTop), ImVec2(bx + barW, mBottom), Col(0x0A0D12), 2 * m_scale);
        if (m_meterDb[c] > -60.0f)
        {
            const float y = yOf(m_meterDb[c]);
            const float yg = std::max(y, yOf(-12.0f)), ya = std::max(y, yOf(0.0f));
            dl->AddRectFilled(ImVec2(bx, yg), ImVec2(bx + barW, mBottom), Col(kOk));
            if (ya < yg) dl->AddRectFilled(ImVec2(bx, ya), ImVec2(bx + barW, yg), Col(kWarn));
            if (y < ya) dl->AddRectFilled(ImVec2(bx, y), ImVec2(bx + barW, ya), Col(kError));
        }
        if (m_holdDb[c] > -60.0f)
        {
            const float hy = yOf(m_holdDb[c]);
            dl->AddRectFilled(ImVec2(bx, hy), ImVec2(bx + barW, hy + 1.5f * m_scale), Col(m_holdDb[c] > 0 ? kError : kText, 0.9f));
        }
    }
    ImGui::PopFont();
    ImGui::SetCursorScreenPos(ImVec2(p.x, p.y + height));
    ImGui::Dummy(ImVec2(width, 0));
}

void EditorUi::StartSearch(bool more)
{
    m_filters.q = m_search;
    const CloudSession::SearchFilters f = m_filters;
    CloudSession* cp = &m_plugin.Cloud();
    m_actions.push_back([cp, f, more] { cp->Search(f, more); });
}

void EditorUi::DrawCategoryTree(const CloudSession::View& v, CloudSession* /*cloud*/)
{
    // The instrument categories with how many programs each has for the other filters; a category
    // opens to show its subcategories.
    const std::string& cat = m_filters.instrument;
    auto parentOf = [](const std::string& path) {
        const size_t slash = path.find_last_of('/');
        return slash == std::string::npos ? std::string() : path.substr(0, slash);
    };
    auto isOpen = [&](const std::string& path) { return cat == path || cat.rfind(path + "/", 0) == 0; };
    auto count = [&](const std::string& path) -> int64_t {
        const auto it = v.instrumentCounts.find(path);
        return it == v.instrumentCounts.end() ? 0 : it->second;
    };
    const bool counted = v.allCount >= 0;

    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(ImGui::GetStyle().ItemSpacing.x, 2 * m_scale));
    auto node = [&](const std::string& value, const std::string& label, int depth, bool hasKids, int64_t n) {
        const bool selected = value == cat;
        const std::string caret = hasKids ? (isOpen(value) ? "v " : "> ") : "  ";
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + float(depth) * 12.0f * m_scale);
        const float rightW = ImGui::CalcTextSize("00000").x;
        ImGui::PushID(value.c_str());
        if (selected) ImGui::PushStyleColor(ImGuiCol_Text, ColV(kAccentLight));
        const bool clicked = ImGui::Selectable((caret + label).c_str(), selected, ImGuiSelectableFlags_None,
                                               ImVec2(ImGui::GetContentRegionAvail().x - rightW, 0));
        if (selected) ImGui::PopStyleColor();
        if (n >= 0)
        {
            ImGui::SameLine(ImGui::GetContentRegionMax().x - ImGui::CalcTextSize(std::to_string(n).c_str()).x);
            ImGui::TextDisabled("%lld", static_cast<long long>(n));
        }
        ImGui::PopID();
        if (clicked && !selected)
        {
            m_filters.instrument = value;
            StartSearch();
        }
    };

    node(std::string(), "All instruments", 0, false, counted ? v.allCount : -1);
    if (v.instrumentTerms.empty())
    {
        ImGui::TextDisabled(v.searching ? "Loading categories..." : "No categories");
        ImGui::PopStyleVar();
        return;
    }
    // which terms have subterms with programs
    std::vector<std::string> withKids;
    for (const auto& t : v.instrumentTerms)
        if (t.depth > 0 && (!counted || count(t.value) > 0)) withKids.push_back(parentOf(t.value));
    auto hasKids = [&](const std::string& p) { return std::find(withKids.begin(), withKids.end(), p) != withKids.end(); };
    for (const auto& t : v.instrumentTerms)
    {
        const int64_t n = counted ? count(t.value) : -1;
        if (counted && n <= 0 && t.value != cat) continue;
        if (t.depth > 0 && !isOpen(parentOf(t.value))) continue;
        node(t.value, t.label, t.depth, hasKids(t.value), n);
    }
    ImGui::PopStyleVar();
}

void EditorUi::DrawInstallStatus()
{
    CloudSession* cloud = m_plugin.CloudIfStarted();
    if (!cloud) return;
    cloud->Read([&](const CloudSession::View& v) {
        if (v.installing)
        {
            const auto& p = v.progress;
            const float frac = p.totalBytes > 0 ? float(double(p.finishedBytes) / double(p.totalBytes)) : 0.0f;
            char overlay[256];
            if (p.totalFiles > 0)
                std::snprintf(overlay, sizeof overlay, "%s  %d/%d files, %s of %s", v.installTitle.c_str(), p.finishedFiles, p.totalFiles,
                              FormatSize(p.finishedBytes).c_str(), FormatSize(p.totalBytes).c_str());
            else
                std::snprintf(overlay, sizeof overlay, "%s", v.installMessage.c_str());
            const float cancelW = ImGui::CalcTextSize("Cancel").x + ImGui::GetStyle().FramePadding.x * 2;
            ImGui::ProgressBar(p.totalFiles > 0 ? frac : -1.0f * float(ImGui::GetTime()),
                               ImVec2(ImGui::GetContentRegionAvail().x - cancelW - ImGui::GetStyle().ItemSpacing.x, 0), overlay);
            ImGui::SameLine();
            if (ImGui::Button("Cancel")) m_actions.push_back([cloud] { cloud->CancelInstall(); });
        }
        else if (!v.installMessage.empty())
        {
            ImGui::AlignTextToFramePadding();
            ImGui::PushStyleColor(ImGuiCol_Text, ColV(v.installFailed ? kError : kTextDim));
            ImGui::TextWrapped("%s", v.installMessage.c_str());
            ImGui::PopStyleColor();
            ImGui::SameLine();
            if (ImGui::SmallButton("OK##clearInstall")) m_actions.push_back([cloud] { cloud->ClearInstallMessage(); });
        }
    });
}

void EditorUi::DrawCloud()
{
    CloudSession& cloud = m_plugin.Cloud();
    const std::string loadedAsset = m_plugin.AssetId();
    CloudSession* cp = &cloud;

    cloud.Read([&](const CloudSession::View& v) {
        const bool signedIn = v.account == CloudSession::Account::SignedIn;

        // --- one toolbar: Catalog / My library, the search, the account at the right end ---
        const ImGuiStyle& st = ImGui::GetStyle();
        auto buttonW = [&](const char* label) { return ImGui::CalcTextSize(label).x + st.FramePadding.x * 2; };
        const std::string userLabel = (v.userName.empty() ? std::string("Account") : v.userName) + "     "; // room for the menu arrow
        float accountW = 0;
        switch (v.account)
        {
        case CloudSession::Account::Checking: accountW = ImGui::CalcTextSize("Checking account...").x; break;
        case CloudSession::Account::SignedOut: accountW = buttonW("Sign in"); break;
        case CloudSession::Account::SigningIn: accountW = buttonW("Cancel sign-in"); break;
        case CloudSession::Account::SignedIn: accountW = buttonW(userLabel.c_str()); break;
        }

        // the mode: two joined buttons, the current one lit
        {
            static const char* const modes[] = {"Catalog", "My library"};
            ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(2 * m_scale, st.ItemSpacing.y));
            for (int i = 0; i < 2; ++i)
            {
                if (i) ImGui::SameLine();
                const bool on = int(m_cloudMode) == i;
                if (on)
                {
                    ImGui::PushStyleColor(ImGuiCol_Button, ColV(kAccentDark));
                    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ColV(0x075985));
                    ImGui::PushStyleColor(ImGuiCol_Text, ColV(kAccentLight));
                }
                if (ImGui::Button(modes[i])) m_cloudMode = CloudMode(i);
                if (on) ImGui::PopStyleColor(3);
            }
            ImGui::PopStyleVar();
        }
        ImGui::SameLine();
        if (m_cloudMode == CloudMode::Catalog)
        {
            const float searchBtnW = buttonW("Search");
            ImGui::SetNextItemWidth(std::max(80.0f * m_scale, ImGui::GetContentRegionAvail().x - searchBtnW - accountW - st.ItemSpacing.x * 3));
            const bool enter = ImGui::InputTextWithHint("##search", "Search instruments: piano, strings, 808...", m_search, sizeof m_search,
                                                        ImGuiInputTextFlags_EnterReturnsTrue);
            ImGui::SameLine();
            if (ImGui::Button("Search") || enter) StartSearch();
            if (!m_initialSearch && !v.searched && !v.searching)
            {
                m_initialSearch = true;
                StartSearch();
            }
        }
        else if (signedIn && !v.libraryLoaded && !v.libraryLoading && v.libraryError.empty())
            m_actions.push_back([cp] { cp->LoadLibrary(); });

        ImGui::SameLine(ImGui::GetContentRegionMax().x - accountW);
        switch (v.account)
        {
        case CloudSession::Account::Checking:
            ImGui::AlignTextToFramePadding();
            ImGui::TextDisabled("Checking account...");
            break;
        case CloudSession::Account::SignedOut:
            if (AccentButton("Sign in")) m_actions.push_back([cp] { cp->SignIn(); });
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) ImGui::SetTooltip("Search is open to everyone. Sign in to download.");
            break;
        case CloudSession::Account::SigningIn:
            if (ImGui::Button("Cancel sign-in")) m_actions.push_back([cp] { cp->CancelSignIn(); });
            break;
        case CloudSession::Account::SignedIn:
            if (ImGui::Button(userLabel.c_str())) ImGui::OpenPopup("##account");
            {
                // a small down arrow in the button's right padding: it opens a menu
                const ImVec2 r = ImGui::GetItemRectMax();
                const float a = 4 * m_scale, cx = r.x - st.FramePadding.x - a, cy = (ImGui::GetItemRectMin().y + r.y) * 0.5f;
                ImGui::GetWindowDrawList()->AddTriangleFilled(ImVec2(cx - a, cy - a * 0.5f), ImVec2(cx + a, cy - a * 0.5f), ImVec2(cx, cy + a * 0.6f),
                                                              Col(kTextDim));
            }
            if (ImGui::BeginPopup("##account"))
            {
                ImGui::TextDisabled("Signed in to sample.cloud as");
                ImGui::TextUnformatted(v.userName.empty() ? "you" : v.userName.c_str());
                ImGui::Separator();
                if (ImGui::Selectable("Sign out")) m_actions.push_back([cp] { cp->SignOut(); });
                ImGui::EndPopup();
            }
            break;
        }

        // signing in: the code to confirm, on its own line while it lasts
        if (v.account == CloudSession::Account::SigningIn)
        {
            if (v.userCode.empty())
            {
                ImGui::AlignTextToFramePadding();
                ImGui::TextDisabled("Starting sign-in...");
            }
            else
            {
                if (v.verificationUrl != m_openedVerificationUrl) // open the browser once per code
                {
                    m_openedVerificationUrl = v.verificationUrl;
                    const std::string url = v.verificationUrl;
                    m_actions.push_back([url] { platform::OpenUrl(url.c_str()); });
                }
                ImGui::AlignTextToFramePadding();
                ImGui::TextUnformatted("Confirm this code in your browser:");
                ImGui::SameLine();
                ImGui::PushFont(m_fontTitle);
                ImGui::TextColored(ColV(kAccentLight), "%s", v.userCode.c_str());
                ImGui::PopFont();
                ImGui::SameLine();
                if (ImGui::Button("Open page"))
                {
                    const std::string url = v.verificationUrl;
                    m_actions.push_back([url] { platform::OpenUrl(url.c_str()); });
                }
                ImGui::SameLine();
                if (ImGui::Button("Copy code")) ImGui::SetClipboardText(v.userCode.c_str());
            }
        }
        if (!v.accountMessage.empty())
        {
            ImGui::PushFont(m_fontSmall);
            ImGui::TextColored(ColV(kWarn), "%s", v.accountMessage.c_str());
            ImGui::PopFont();
        }

        // --- list ---
        const float statusH = (v.installing || !v.installMessage.empty()) ? ImGui::GetFrameHeightWithSpacing() + ImGui::GetStyle().ItemSpacing.y : 0.0f;
        const ImGuiTableFlags tableFlags = ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_BordersOuter |
                                           ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_SizingStretchProp;
        const float actionW = ImGui::CalcTextSize("Download").x + ImGui::GetStyle().FramePadding.x * 2 + 4;
        auto actionButton = [&](const char* label, bool enabled) {
            ImGui::BeginDisabled(!enabled);
            const bool r = AccentButton(label, ImVec2(actionW, 0));
            ImGui::EndDisabled();
            return r;
        };

        if (m_cloudMode == CloudMode::Catalog)
        {
            // categories on the left, like the web keyboard's browser
            const float treeW = std::min(230.0f * m_scale, ImGui::GetContentRegionAvail().x * 0.3f);
            ImGui::BeginChild("##tree", ImVec2(treeW, -statusH), ImGuiChildFlags_Borders);
            DrawCategoryTree(v, cp);
            ImGui::EndChild();
            ImGui::SameLine();
            ImGui::BeginGroup();
            // other filters
            auto combo = [&](const char* id, const char* any, const std::vector<CloudSession::Term>& terms, std::string& value, float w) {
                std::string preview = any;
                for (const auto& t : terms)
                    if (t.value == value) preview = t.label;
                ImGui::SetNextItemWidth(w);
                if (ImGui::BeginCombo(id, preview.c_str(), ImGuiComboFlags_HeightLarge))
                {
                    if (ImGui::Selectable(any, value.empty()) && !value.empty())
                    {
                        value.clear();
                        StartSearch();
                    }
                    for (const auto& t : terms)
                    {
                        const std::string label = std::string(size_t(t.depth) * 3, ' ') + t.label;
                        if (ImGui::Selectable((label + "##" + t.value).c_str(), t.value == value) && t.value != value)
                        {
                            value = t.value;
                            StartSearch();
                        }
                    }
                    ImGui::EndCombo();
                }
            };
            const float comboW = std::min(180.0f * m_scale, ImGui::GetContentRegionAvail().x * 0.33f);
            combo("##character", "Any character", v.characterTerms, m_filters.character, comboW);
            ImGui::SameLine();
            combo("##genre", "Any genre", v.genreTerms, m_filters.genre, comboW);
            ImGui::SameLine();
            ImGui::AlignTextToFramePadding();
            if (v.total >= 0) ImGui::TextDisabled("%lld programs", static_cast<long long>(v.total));
            if (!m_filters.character.empty() || !m_filters.genre.empty() || !m_filters.instrument.empty())
            {
                ImGui::SameLine();
                if (ImGui::SmallButton("Clear filters"))
                {
                    m_filters.character.clear();
                    m_filters.genre.clear();
                    m_filters.instrument.clear();
                    StartSearch();
                }
            }
            if (ImGui::BeginTable("##results", 5, tableFlags, ImVec2(0, -statusH)))
            {
                ImGui::TableSetupScrollFreeze(0, 1);
                ImGui::TableSetupColumn("Program", ImGuiTableColumnFlags_WidthStretch, 3.0f);
                ImGui::TableSetupColumn("Pack", ImGuiTableColumnFlags_WidthStretch, 2.0f);
                ImGui::TableSetupColumn("License", ImGuiTableColumnFlags_WidthFixed, ImGui::CalcTextSize("CC BY-SA 4.0").x);
                ImGui::TableSetupColumn("Size", ImGuiTableColumnFlags_WidthFixed, ImGui::CalcTextSize("1000 MB").x);
                ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed, actionW);
                ImGui::TableHeadersRow();
                for (size_t i = 0; i < v.results.size(); ++i)
                {
                    const samplecloud::Asset& a = v.results[i];
                    ImGui::PushID(int(i));
                    ImGui::TableNextRow();
                    ImGui::TableNextColumn();
                    ImGui::AlignTextToFramePadding();
                    ImGui::TextUnformatted(a.title.c_str());
                    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort) && ImGui::BeginTooltip())
                    {
                        ImGui::PushTextWrapPos(ImGui::GetFontSize() * 28);
                        ImGui::TextUnformatted(a.title.c_str());
                        if (!a.description.empty()) ImGui::TextDisabled("%s", a.description.c_str());
                        if (a.zoneCount) ImGui::Text("%d zones", a.zoneCount);
                        if (!a.instruments.empty())
                        {
                            std::string s;
                            for (const auto& x : a.instruments) s += (s.empty() ? "" : ", ") + x;
                            ImGui::Text("Instruments: %s", s.c_str());
                        }
                        if (!a.attribution.empty()) ImGui::TextColored(ColV(kWarn), "Credit: %s", a.attribution.c_str());
                        ImGui::PopTextWrapPos();
                        ImGui::EndTooltip();
                    }
                    ImGui::TableNextColumn();
                    ImGui::AlignTextToFramePadding();
                    ImGui::TextDisabled("%s", a.pack ? a.pack->title.c_str() : "");
                    ImGui::TableNextColumn();
                    ImGui::AlignTextToFramePadding();
                    ImGui::PushFont(m_fontSmall);
                    ImGui::TextUnformatted(a.license ? a.license->title.c_str() : "");
                    ImGui::PopFont();
                    ImGui::TableNextColumn();
                    // what Load downloads: a program with all its samples
                    ImGui::AlignTextToFramePadding();
                    if (a.downloadSizeBytes > 0)
                    {
                        ImGui::TextDisabled("%s", FormatSize(a.downloadSizeBytes).c_str());
                        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) ImGui::SetTooltip("Download size, with every sample it plays");
                    }
                    ImGui::TableNextColumn();
                    if (a.id == loadedAsset)
                    {
                        ImGui::AlignTextToFramePadding();
                        ImGui::TextColored(ColV(kOk), "Loaded");
                    }
                    else if (actionButton("Load", !v.installing && v.account != CloudSession::Account::SigningIn))
                    {
                        if (signedIn)
                        {
                            const auto target = samplecloud::Target::Asset(a.id);
                            const std::string title = a.title;
                            m_actions.push_back([cp, target, title] { cp->Get(target, title); });
                        }
                        else
                            m_actions.push_back([cp] { cp->SignIn(); });
                    }
                    if (!signedIn && a.id != loadedAsset && ImGui::IsItemHovered()) ImGui::SetTooltip("Sign in to download");
                    ImGui::PopID();
                }
                if (v.hasMore)
                {
                    ImGui::TableNextRow();
                    ImGui::TableNextColumn();
                    ImGui::BeginDisabled(v.searching);
                    if (ImGui::Button("More results"))
                    {
                        const CloudSession::SearchFilters f = v.filters;
                        m_actions.push_back([cp, f] { cp->Search(f, true); });
                    }
                    ImGui::EndDisabled();
                }
                ImGui::EndTable();
            }
            if (v.searching && v.results.empty()) ImGui::TextDisabled("Searching...");
            ImGui::EndGroup();
        }
        else if (!signedIn)
        {
            ImGui::TextDisabled("Sign in to see the packs and sounds you have.");
        }
        else if (ImGui::BeginTable("##library", 4, tableFlags, ImVec2(0, -statusH)))
        {
            ImGui::TableSetupScrollFreeze(0, 1);
            ImGui::TableSetupColumn("Name", ImGuiTableColumnFlags_WidthStretch, 3.0f);
            ImGui::TableSetupColumn("Type", ImGuiTableColumnFlags_WidthStretch, 2.0f);
            ImGui::TableSetupColumn("License", ImGuiTableColumnFlags_WidthFixed, ImGui::CalcTextSize("CC BY-SA 4.0").x);
            ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed, actionW);
            ImGui::TableHeadersRow();
            for (size_t i = 0; i < v.library.size(); ++i)
            {
                const samplecloud::LibraryItem& item = v.library[i];
                if (item.entitlement.status == "revoked") continue;
                ImGui::PushID(int(i));
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::AlignTextToFramePadding();
                std::string title, type;
                samplecloud::Target target = item.entitlement.target;
                bool playable = true;
                if (item.pack)
                {
                    title = item.pack->title;
                    type = "Pack, " + std::to_string(item.pack->assetCount) + " sounds";
                }
                else if (item.asset)
                {
                    title = item.asset->title;
                    type = item.asset->kind + (item.asset->packTitle.empty() ? "" : ", " + item.asset->packTitle);
                    playable = item.asset->kind == "program";
                }
                ImGui::TextUnformatted(title.c_str());
                ImGui::TableNextColumn();
                ImGui::AlignTextToFramePadding();
                ImGui::TextDisabled("%s", type.c_str());
                ImGui::TableNextColumn();
                ImGui::AlignTextToFramePadding();
                ImGui::PushFont(m_fontSmall);
                ImGui::TextUnformatted(item.entitlement.licenseTitle.c_str());
                ImGui::PopFont();
                ImGui::TableNextColumn();
                if (target.type == samplecloud::Target::Type::Asset && target.id == loadedAsset)
                {
                    ImGui::AlignTextToFramePadding();
                    ImGui::TextColored(ColV(kOk), "Loaded");
                }
                else if (actionButton(item.pack ? "Download" : "Load", playable && !v.installing))
                    m_actions.push_back([cp, target, title] { cp->Get(target, title); });
                if (!playable && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                    ImGui::SetTooltip("Only SFZ programs can be played here");
                ImGui::PopID();
            }
            ImGui::EndTable();
        }
        if (m_cloudMode == CloudMode::Library && signedIn)
        {
            if (v.libraryLoading && v.library.empty()) ImGui::TextDisabled("Loading your library...");
            if (!v.libraryError.empty()) ImGui::TextColored(ColV(kError), "%s", v.libraryError.c_str());
            if (v.libraryLoaded && v.library.empty()) ImGui::TextDisabled("Nothing here yet: load a program from the catalog.");
        }
        if (m_cloudMode == CloudMode::Catalog)
        {
            if (!v.searchError.empty()) ImGui::TextColored(ColV(kError), "%s", v.searchError.c_str());
            else if (v.searched && !v.searching && v.results.empty()) ImGui::TextDisabled("Nothing found.");
        }

        // --- terms ---
        if (v.termsNeeded && !ImGui::IsPopupOpen("Terms of use")) ImGui::OpenPopup("Terms of use");
        const ImGuiViewport* vp = ImGui::GetMainViewport();
        ImGui::SetNextWindowPos(vp->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
        ImGui::SetNextWindowSize(ImVec2(vp->WorkSize.x * 0.7f, 0), ImGuiCond_Appearing);
        if (ImGui::BeginPopupModal("Terms of use", nullptr, ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_AlwaysAutoResize))
        {
            ImGui::PushTextWrapPos(vp->WorkSize.x * 0.65f);
            ImGui::TextUnformatted("Before your first download, please read and accept the sample.cloud terms of use and privacy policy.");
            ImGui::PopTextWrapPos();
            ImGui::Spacing();
            if (ImGui::Button("Read the terms"))
            {
                const std::string url = v.termsUrl;
                m_actions.push_back([url] { platform::OpenUrl(url.c_str()); });
            }
            ImGui::SameLine();
            if (AccentButton("I accept"))
            {
                m_actions.push_back([cp] { cp->AcceptTerms(); });
                ImGui::CloseCurrentPopup();
            }
            ImGui::SameLine();
            if (ImGui::Button("Cancel##terms") || ImGui::IsKeyPressed(ImGuiKey_Escape))
            {
                m_actions.push_back([cp] { cp->DeclineTerms(); });
                ImGui::CloseCurrentPopup();
            }
            if (!v.termsNeeded) ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
        }

        // --- program picker for a pack with several programs ---
        if (!v.packPrograms.empty() && !ImGui::IsPopupOpen("Choose a program")) ImGui::OpenPopup("Choose a program");
        ImGui::SetNextWindowPos(vp->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
        ImGui::SetNextWindowSize(ImVec2(vp->WorkSize.x * 0.7f, vp->WorkSize.y * 0.7f), ImGuiCond_Appearing);
        if (ImGui::BeginPopupModal("Choose a program", nullptr, ImGuiWindowFlags_NoSavedSettings))
        {
            ImGui::Text("%s has %zu programs:", v.packTitle.c_str(), v.packPrograms.size());
            const float closeH = ImGui::GetFrameHeightWithSpacing() + ImGui::GetStyle().ItemSpacing.y;
            ImGui::BeginChild("##programs", ImVec2(0, -closeH), ImGuiChildFlags_Borders);
            for (size_t i = 0; i < v.packPrograms.size(); ++i)
            {
                const auto& p = v.packPrograms[i];
                ImGui::PushID(int(i));
                if (ImGui::Selectable(p.name.c_str()))
                {
                    const std::string path = p.path, asset = p.assetId;
                    m_actions.push_back([this, cp, path, asset] {
                        m_plugin.LoadSfz(path, asset);
                        cp->ClearPackPrograms();
                    });
                    ImGui::CloseCurrentPopup();
                }
                ImGui::PopID();
            }
            ImGui::EndChild();
            if (ImGui::Button("Close##programs") || ImGui::IsKeyPressed(ImGuiKey_Escape))
            {
                m_actions.push_back([cp] { cp->ClearPackPrograms(); });
                ImGui::CloseCurrentPopup();
            }
            ImGui::EndPopup();
        }
    });
    DrawInstallStatus();
}

void EditorUi::DrawAbout()
{
    if (m_openAbout)
    {
        ImGui::OpenPopup("About " SCP_NAME);
        m_openAbout = false;
    }
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(vp->WorkSize.x * 0.9f, vp->WorkSize.y * 0.86f), ImGuiCond_Appearing);
    if (ImGui::BeginPopupModal("About " SCP_NAME, nullptr, ImGuiWindowFlags_NoSavedSettings))
    {
        ImGui::Text("%s %s", SCP_NAME, SCP_VERSION);
        ImGui::TextDisabled("(c) %s %s, %s", SCP_YEAR, SCP_AUTHOR, SCP_VENDOR);
        if (ImGui::SmallButton(SCP_URL)) platform::OpenUrl(SCP_URL);
        ImGui::Spacing();
        ImGui::TextWrapped("Based on sfizz, the SFZ library by the sfizz contributors (github.com/sfztools/sfizz), "
                           "used under the BSD 2-Clause license. Downloads from sample.cloud are kept in %s.",
                           CloudSession::LibraryRoot().c_str());
        const float closeH = ImGui::GetFrameHeightWithSpacing() + ImGui::GetStyle().ItemSpacing.y;
        ImGui::BeginChild("##license", ImVec2(0, -closeH), ImGuiChildFlags_Borders);
        ImGui::PushFont(m_fontSmall);
        ImGui::TextUnformatted(kSfizzLicense);
        ImGui::PopFont();
        ImGui::EndChild();
        if (ImGui::Button("Close") || ImGui::IsKeyPressed(ImGuiKey_Escape)) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
}

} // namespace scp
