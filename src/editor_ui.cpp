#include "editor_ui.h"

#include "cloud_session.h"
#include "editor_platform.h"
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
    else
        std::snprintf(buf, sizeof buf, "%.0f MB", double(bytes) / double(1 << 20));
    return buf;
}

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
        m_selectTab = true;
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

    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->WorkPos);
    ImGui::SetNextWindowSize(vp->WorkSize);
    ImGui::Begin("##main", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus);
    DrawHeader();

    // Tabs fill the window above the volume row.
    const float volumeRowH = ImGui::GetFrameHeightWithSpacing() + ImGui::GetStyle().ItemSpacing.y;
    if (ImGui::BeginTabBar("##tabs"))
    {
        // A requested tab stays requested until it is the one shown (SetSelected may need a frame).
        const bool select = m_selectTab;
        const Tab wanted = m_tab;
        auto tabFlags = [&](Tab t) { return select && wanted == t ? ImGuiTabItemFlags_SetSelected : ImGuiTabItemFlags_None; };
        auto shown = [&](Tab t) {
            if (select && wanted == t) m_selectTab = false;
            if (!m_selectTab) m_tab = t;
        };
        if (ImGui::BeginTabItem("Instrument", nullptr, tabFlags(Tab::Instrument)))
        {
            shown(Tab::Instrument);
            ImGui::BeginChild("##instrumentTab", ImVec2(0, -volumeRowH), ImGuiChildFlags_None, ImGuiWindowFlags_NoBackground);
            DrawInstrument();
            ImGui::EndChild();
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("sample.cloud", nullptr, tabFlags(Tab::Cloud)))
        {
            shown(Tab::Cloud);
            ImGui::BeginChild("##cloudTab", ImVec2(0, -volumeRowH), ImGuiChildFlags_None, ImGuiWindowFlags_NoBackground);
            DrawCloud();
            ImGui::EndChild();
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }
    ImGui::Separator();
    DrawVolume();
    DrawAbout();
    ImGui::End();

    // Actions collected while the cloud state was locked.
    auto actions = std::move(m_actions);
    m_actions.clear();
    for (auto& a : actions) a();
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

    ImGui::SameLine(RightAlignedX("About"));
    if (ImGui::Button("About")) m_openAbout = true;
}

void EditorUi::DrawInstrument()
{
    const SfzEngine::Info info = m_plugin.Engine().GetInfo();
    const std::string assetId = m_plugin.AssetId();

    if (ImGui::Button("Open SFZ...")) m_pickRequested = true; // the modal dialog runs outside the frame
    if (!info.path.empty())
    {
        ImGui::SameLine();
        if (ImGui::Button("Reload")) m_plugin.LoadSfz(info.path, assetId);
        ImGui::SameLine();
        if (ImGui::Button("Unload")) m_plugin.LoadSfz(std::string());
    }
    ImGui::SameLine();
    if (ImGui::Button("Browse sample.cloud"))
    {
        m_tab = Tab::Cloud;
        m_selectTab = true;
    }

    ImGui::BeginChild("##instrument", ImVec2(0, 0), ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY);
    if (info.path.empty())
    {
        ImGui::TextDisabled("No instrument loaded.");
        ImGui::PushFont(m_fontSmall);
        ImGui::TextDisabled("Open an .sfz file, drop one here, or get one from the sample.cloud tab.");
        ImGui::PopFont();
    }
    else
    {
        ImGui::PushFont(m_fontTitle);
        ImGui::TextUnformatted(FileNameOf(info.path).c_str());
        ImGui::PopFont();
        ImGui::PushFont(m_fontSmall);
        if (!assetId.empty())
        {
            ImGui::TextColored(ColV(kAccent), "From sample.cloud");
            ImGui::SameLine();
            if (ImGui::SmallButton("View on sample.cloud")) platform::OpenUrl(CloudSession::AssetPageUrl(assetId).c_str());
        }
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
        if (info.status == SfzEngine::Status::Failed && !assetId.empty())
        {
            // A project from another machine: the program is not in this library yet.
            ImGui::PopFont();
            if (AccentButton("Download it from sample.cloud"))
            {
                const std::string title = FileNameOf(info.path);
                m_actions.push_back([this, assetId, title] { m_plugin.Cloud().Get(samplecloud::Target::Asset(assetId), title); });
            }
            ImGui::PushFont(m_fontSmall);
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
    if (m_plugin.CloudIfStarted()) DrawInstallStatus();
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

        // --- account row ---
        switch (v.account)
        {
        case CloudSession::Account::Checking:
            ImGui::AlignTextToFramePadding();
            ImGui::TextDisabled("Checking your sample.cloud account...");
            break;
        case CloudSession::Account::SignedOut:
            ImGui::AlignTextToFramePadding();
            ImGui::TextDisabled("Search is open to everyone. Sign in to download.");
            ImGui::SameLine(RightAlignedX("Sign in"));
            if (AccentButton("Sign in")) m_actions.push_back([cp] { cp->SignIn(); });
            break;
        case CloudSession::Account::SigningIn:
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
            ImGui::SameLine(RightAlignedX("Cancel"));
            if (ImGui::Button("Cancel##signin")) m_actions.push_back([cp] { cp->CancelSignIn(); });
            break;
        case CloudSession::Account::SignedIn:
            ImGui::AlignTextToFramePadding();
            ImGui::TextDisabled("Signed in as");
            ImGui::SameLine();
            ImGui::TextUnformatted(v.userName.empty() ? "you" : v.userName.c_str());
            ImGui::SameLine(RightAlignedX("Sign out"));
            if (ImGui::Button("Sign out")) m_actions.push_back([cp] { cp->SignOut(); });
            break;
        }
        if (!v.accountMessage.empty())
        {
            ImGui::PushFont(m_fontSmall);
            ImGui::TextColored(ColV(kWarn), "%s", v.accountMessage.c_str());
            ImGui::PopFont();
        }

        // --- mode and search ---
        if (ImGui::RadioButton("Catalog", m_cloudMode == CloudMode::Catalog)) m_cloudMode = CloudMode::Catalog;
        ImGui::SameLine();
        if (ImGui::RadioButton("My library", m_cloudMode == CloudMode::Library)) m_cloudMode = CloudMode::Library;
        if (m_cloudMode == CloudMode::Catalog)
        {
            ImGui::SameLine();
            const float searchBtnW = ImGui::CalcTextSize("Search").x + ImGui::GetStyle().FramePadding.x * 2;
            ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - searchBtnW - ImGui::GetStyle().ItemSpacing.x);
            const bool enter = ImGui::InputTextWithHint("##search", "Search instruments: piano, strings, 808...", m_search, sizeof m_search,
                                                        ImGuiInputTextFlags_EnterReturnsTrue);
            ImGui::SameLine();
            if (ImGui::Button("Search") || enter)
            {
                const std::string q = m_search;
                m_actions.push_back([cp, q] { cp->Search(q, false); });
            }
            if (!m_initialSearch && !v.searched && !v.searching)
            {
                m_initialSearch = true;
                m_actions.push_back([cp] { cp->Search(std::string(), false); });
            }
        }
        else if (signedIn && !v.libraryLoaded && !v.libraryLoading && v.libraryError.empty())
            m_actions.push_back([cp] { cp->LoadLibrary(); });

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
            if (ImGui::BeginTable("##results", 4, tableFlags, ImVec2(0, -statusH)))
            {
                ImGui::TableSetupScrollFreeze(0, 1);
                ImGui::TableSetupColumn("Program", ImGuiTableColumnFlags_WidthStretch, 3.0f);
                ImGui::TableSetupColumn("Pack", ImGuiTableColumnFlags_WidthStretch, 2.0f);
                ImGui::TableSetupColumn("License", ImGuiTableColumnFlags_WidthFixed, ImGui::CalcTextSize("CC BY-SA 4.0").x);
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
                        const std::string q = v.query;
                        m_actions.push_back([cp, q] { cp->Search(q, true); });
                    }
                    ImGui::EndDisabled();
                }
                ImGui::EndTable();
            }
            if (v.searching && v.results.empty()) ImGui::TextDisabled("Searching...");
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
