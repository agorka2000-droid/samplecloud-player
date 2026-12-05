#include "editor_ui.h"

#include "editor_platform.h"
#include "player_plugin.h"
#include "plugin_info.h"
#include "third_party_notices.h"

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>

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
} // namespace

EditorUi::EditorUi(PlayerPlugin& plugin, void* nativeWindow) : m_plugin(plugin), m_nativeWindow(nativeWindow) {}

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
                if (ImFont* f = io.Fonts->AddFontFromFileTTF(files[i].u8string().c_str(), px * scale)) return f;
        if (fileIndex > 0 && !files.empty() && fs::exists(files[0], ec))
            if (ImFont* f = io.Fonts->AddFontFromFileTTF(files[0].u8string().c_str(), px * scale)) return f;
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
    st.WindowRounding = 0;
    st.ChildRounding = 8;
    st.FrameRounding = 6;
    st.PopupRounding = 8;
    st.GrabRounding = 6;
    st.ScrollbarRounding = 6;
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
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->WorkPos);
    ImGui::SetNextWindowSize(vp->WorkSize);
    ImGui::Begin("##main", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus);
    DrawHeader();
    ImGui::Spacing();
    DrawInstrument();
    ImGui::Spacing();
    DrawVolume();
    DrawAbout();
    ImGui::End();
}

void EditorUi::DrawHeader()
{
    ImGui::PushFont(m_fontTitle);
    ImGui::TextUnformatted(SCP_NAME);
    ImGui::PopFont();
    ImGui::SameLine();
    ImGui::PushFont(m_fontSmall);
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("v" SCP_VERSION);
    ImGui::PopFont();

    const float aboutW = ImGui::CalcTextSize("About").x + ImGui::GetStyle().FramePadding.x * 2;
    ImGui::SameLine(ImGui::GetContentRegionMax().x - aboutW);
    if (ImGui::Button("About")) m_openAbout = true;
    ImGui::Separator();
}

void EditorUi::DrawInstrument()
{
    const SfzEngine::Info info = m_plugin.Engine().GetInfo();

    if (ImGui::Button("Open SFZ...")) m_pickRequested = true; // the modal dialog runs outside the frame
    if (!info.path.empty())
    {
        ImGui::SameLine();
        if (ImGui::Button("Reload")) m_plugin.LoadSfz(info.path);
        ImGui::SameLine();
        if (ImGui::Button("Unload")) m_plugin.LoadSfz(std::string());
    }

    const float h = ImGui::GetTextLineHeightWithSpacing() * 4.6f;
    ImGui::BeginChild("##instrument", ImVec2(0, h), ImGuiChildFlags_Borders);
    if (info.path.empty())
    {
        ImGui::TextDisabled("No instrument loaded.");
        ImGui::PushFont(m_fontSmall);
        ImGui::TextDisabled("Open an .sfz file or drop one here. The sample.cloud catalog browser comes next.");
        ImGui::PopFont();
    }
    else
    {
        ImGui::PushFont(m_fontTitle);
        ImGui::TextUnformatted(FileNameOf(info.path).c_str());
        ImGui::PopFont();
        ImGui::PushFont(m_fontSmall);
        ImGui::PushStyleColor(ImGuiCol_Text, ColV(kTextDim));
        ImGui::TextWrapped("%s", info.path.c_str());
        ImGui::PopStyleColor();
        switch (info.status)
        {
        case SfzEngine::Status::Loading: ImGui::TextColored(ColV(kWarn), "Loading..."); break;
        case SfzEngine::Status::Ready:
            ImGui::TextColored(ColV(kOk), "%d regions, %d groups, %d masters, %zu samples preloaded", info.regions, info.groups, info.masters,
                               info.preloadedSamples);
            break;
        case SfzEngine::Status::Failed: ImGui::TextColored(ColV(kError), "Failed: %s", info.error.c_str()); break;
        case SfzEngine::Status::Empty: break;
        }
        if (!info.unknownOpcodes.empty())
        {
            std::string list;
            for (size_t i = 0; i < info.unknownOpcodes.size() && i < 12; ++i)
            {
                if (i) list += ", ";
                list += info.unknownOpcodes[i];
            }
            if (info.unknownOpcodes.size() > 12) list += ", ...";
            ImGui::TextColored(ColV(kWarn), "Unsupported opcodes: %s", list.c_str());
        }
        ImGui::PopFont();
    }
    ImGui::EndChild();
}

void EditorUi::DrawVolume()
{
    float db = float(m_plugin.VolumeDb());
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Volume");
    ImGui::SameLine();
    const float voicesW = ImGui::CalcTextSize("Voices: 000").x;
    ImGui::SetNextItemWidth(std::max(80.0f, ImGui::GetContentRegionAvail().x - voicesW - ImGui::GetStyle().ItemSpacing.x));
    const char* fmt = db <= float(kVolumeMinDb) + 1e-3f ? "-inf dB" : "%.1f dB";
    const bool changed = ImGui::SliderFloat("##volume", &db, float(kVolumeMinDb), float(kVolumeMaxDb), fmt);
    if (ImGui::IsItemActivated())
    {
        m_volumeActive = true;
        m_plugin.BeginVolumeGesture();
    }
    if (changed) m_plugin.SetVolumeFromUi(db);
    if (ImGui::IsItemDeactivated() && m_volumeActive)
    {
        m_volumeActive = false;
        m_plugin.EndVolumeGesture();
    }
    if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) // reset to 0 dB
    {
        m_plugin.BeginVolumeGesture();
        m_plugin.SetVolumeFromUi(kVolumeDefaultDb);
        m_plugin.EndVolumeGesture();
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) ImGui::SetTooltip("Right-click: 0 dB. Ctrl+click: type a value.");
    ImGui::SameLine();
    ImGui::TextDisabled("Voices: %d", m_plugin.Engine().activeVoices.load(std::memory_order_relaxed));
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
                           "used under the BSD 2-Clause license:");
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
