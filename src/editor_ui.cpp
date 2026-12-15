#include "editor_ui.h"

#include "cloud_session.h"
#include "editor_platform.h"
#include "embedded_files.h"
#include "key_map.h"
#include "logo_mask.h"
#include "params.h"
#include "player_plugin.h"
#include "plugin_info.h"
#include "sample_wave.h"
#include "settings.h"
#include "skin.h"
#include "theme.h"
#include "third_party_notices.h"

#include <imgui.h>

#include <algorithm>
#include <atomic>
#include <thread>
#include <cctype>
#include <cfloat>
#include <cmath>
#include <map>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <functional>
#include <set>
#include <sstream>
#include <filesystem>
#include <initializer_list>
#include <optional>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace fs = std::filesystem;

namespace scp
{

namespace
{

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

/// A button; skeuomorphic themes give it an edge and a gloss.
bool Button(const char* label, const ImVec2& size = ImVec2(0, 0))
{
    const bool r = ImGui::Button(label, size);
    skin::Gloss();
    return r;
}

bool SmallButton(const char* label)
{
    const bool r = ImGui::SmallButton(label);
    skin::Gloss();
    return r;
}

/// A button in the accent color (the main action of a row or dialog).
bool AccentButton(const char* label, const ImVec2& size = ImVec2(0, 0))
{
    ImGui::PushStyleColor(ImGuiCol_Button, ColV(Th().accentFill));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ColV(Th().accentFillHover));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, ColV(Th().accentFillActive));
    const bool r = Button(label, size);
    ImGui::PopStyleColor(3);
    return r;
}

/// Width of the category tree on the catalog page, for a page width.
float CategoryTreeWidth(float pageWidth, float scale)
{
    return std::min(230.0f * scale, pageWidth * 0.3f);
}

/// A sound not yet published. Only staff see drafts: the server sends them to an admin's token.
/// Read from the raw JSON so it works with any samplecloud-cpp version.
bool IsDraft(const samplecloud::Asset& a)
{
    if (!a.raw.is_object()) return false;
    const auto it = a.raw.find("status");
    return it != a.raw.end() && it->is_string() && it->get_ref<const std::string&>() == "draft";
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

/// Writing a new instrument (copying its samples) away from the editor's thread.
struct EditorUi::ImportJob
{
    std::thread thread;
    std::atomic<size_t> done{0}, total{0};
    std::atomic<bool> cancel{false}, finished{false};
    std::string parent;      ///< where it went
    std::string sfz, error;  ///< read once finished
    ~ImportJob()
    {
        cancel = true;
        if (thread.joinable()) thread.join();
    }
};

EditorUi::~EditorUi() = default;

EditorUi::EditorUi(PlayerPlugin& plugin, void* nativeWindow) : m_plugin(plugin), m_nativeWindow(nativeWindow)
{
    // Development aid: open on the sample.cloud tab (screenshots from the test host).
    UseTheme(GetSettings().theme);
    m_samplePanel = GetSettings().mapSamplePanel;
    m_followPlaying = GetSettings().mapFollowPlaying;
    m_computerOctave = GetSettings().computerKeysOctave;
    m_computerKeyNote.fill(-1);
    m_waves = std::make_unique<SampleWaveCache>();
    // Development aids for screenshots from the test host: a page, a theme (not saved).
    if (const char* tab = std::getenv("SCP_EDITOR_TAB"))
    {
        if (std::strcmp(tab, "cloud") == 0) m_tab = Tab::Cloud;
        if (std::strcmp(tab, "disk") == 0)
        {
            m_tab = Tab::Cloud;
            m_cloudMode = CloudMode::Disk;
        }
        if (std::strcmp(tab, "generate") == 0)
        {
            m_tab = Tab::Cloud;
            m_cloudMode = CloudMode::Generate;
        }
        if (std::strcmp(tab, "settings") == 0) m_tab = Tab::Settings;
        if (std::strncmp(tab, "mapping", 7) == 0)
        {
            // mapping, mapping-samples, mapping-structure, mapping-sound
            m_tab = Tab::Mapping;
            m_devMappingPage = true;
            if (std::strcmp(tab, "mapping-samples") == 0) m_mapView = 1;
            if (std::strcmp(tab, "mapping-structure") == 0) m_mapView = 2;
            if (std::strcmp(tab, "mapping-sound") == 0) m_mapSoundTab = true;
            if (std::strcmp(tab, "mapping-new") == 0) StartImportEmpty();
            if (std::strcmp(tab, "mapping-cloud") == 0)
            {
                StartImportEmpty();
                m_cloudPickOpen = true;
                if (const char* q = std::getenv("SCP_EDITOR_QUERY")) std::snprintf(m_cloudPickQuery, sizeof m_cloudPickQuery, "%s", q);
            }
        }
    }
    if (const char* theme = std::getenv("SCP_EDITOR_THEME")) UseTheme(theme);
    // "Apply all changes" pressed once the edits play (screenshots of the list of unused samples), and
    // an edit set once the instrument has loaded
    m_devApplyEdits = std::getenv("SCP_EDITOR_APPLY_EDITS") != nullptr;
    if (const char* e = std::getenv("SCP_EDITOR_EDIT")) m_devEdit = e;
    // the standalone's audio and MIDI settings, opened with the first frame
    m_devShowAudio = std::getenv("SCP_EDITOR_AUDIO") != nullptr;
    // keys played and held once the instrument has loaded, "60" or "60,64,67" (MIDI numbers)
    if (const char* play = std::getenv("SCP_EDITOR_PLAY"))
        for (const char* p = play; *p;)
        {
            char* end = nullptr;
            const long k = std::strtol(p, &end, 10);
            if (end == p) break;
            if (k >= 0 && k <= 127) m_devPlayKeys.push_back(int(k));
            p = *end == ',' ? end + 1 : end;
        }
    // files as if dropped on the window, separated by '|'
    if (const char* drop = std::getenv("SCP_EDITOR_DROP"))
    {
        std::vector<std::string> paths;
        std::string all = drop;
        for (size_t at = 0; at <= all.size();)
        {
            const size_t bar = std::min(all.find('|', at), all.size());
            if (bar > at) paths.push_back(all.substr(at, bar - at));
            at = bar + 1;
        }
        OnFilesDropped(paths);
    }
}

void EditorUi::SetupFontsAndStyle(float scale, float rasterizerDensity)
{
    m_scale = scale;
    ImGuiIO& io = ImGui::GetIO();
    io.Fonts->Clear();

    // IBM Plex Sans Condensed, built in; the system UI font fills in what it lacks (Cyrillic, ...)
    const std::vector<fs::path> files = platform::UIFontFiles();
    ImFontConfig cfg;
    cfg.RasterizerDensity = rasterizerDensity; // glyphs at the display's pixel density
    cfg.FontDataOwnedByAtlas = false;
    auto addFont = [&](EmbeddedFile file, float px) -> ImFont* {
        ImFont* f = io.Fonts->AddFontFromMemoryTTF(const_cast<unsigned char*>(file.data), int(file.size), px * scale, &cfg,
                                                   io.Fonts->GetGlyphRangesCyrillic());
        if (!f)
        {
            ImFontConfig def = cfg;
            def.SizePixels = px * scale;
            return io.Fonts->AddFontDefault(&def);
        }
        std::error_code ec;
        if (!files.empty() && fs::exists(files[0], ec))
        {
            ImFontConfig merge;
            merge.RasterizerDensity = rasterizerDensity;
            merge.MergeMode = true; // only glyphs the built-in font does not have
            io.Fonts->AddFontFromFileTTF(files[0].u8string().c_str(), px * scale, &merge, io.Fonts->GetGlyphRangesCyrillic());
        }
        return f;
    };
    m_fontRegular = addFont(embedded::FontRegular(), 16.0f);
    m_fontSmall = addFont(embedded::FontRegular(), 13.5f);
    m_fontTitle = addFont(embedded::FontMedium(), 20.0f);
    m_fontLabel = addFont(embedded::FontSemiBold(), 11.5f);
    io.FontDefault = m_fontRegular;

    // The logotype goes into the font atlas, white with the mask as alpha, so it is drawn with
    // AddImage in any color and needs nothing from the platform's renderer. It is scaled to its size
    // on screen here (an area average), not by the texture sampler.
    {
        m_logoDensity = std::max(1.0f, rasterizerDensity);
        const int h = std::max(8, int(std::lround(24.0f * scale * m_logoDensity)));
        const int w = std::max(8, int(std::lround(float(kLogoWidth) * float(h) / float(kLogoHeight))));
        m_logoRect = io.Fonts->AddCustomRectRegular(w, h);
        // room for a cover, filled when one arrives
        m_artPx = std::clamp(int(std::lround(96.0f * scale * m_logoDensity)), 32, 512);
        m_artRect = io.Fonts->AddCustomRectRegular(m_artPx, m_artPx);
        io.Fonts->Build();
        unsigned char* pixels = nullptr;
        int texW = 0, texH = 0;
        io.Fonts->GetTexDataAsRGBA32(&pixels, &texW, &texH);
        if (const ImFontAtlasCustomRect* r = io.Fonts->GetCustomRectByIndex(m_logoRect); r && r->IsPacked() && pixels)
        {
            const float sx = float(kLogoWidth) / float(w), sy = float(kLogoHeight) / float(h);
            for (int y = 0; y < h; ++y)
                for (int x = 0; x < w; ++x)
                {
                    const int x0 = int(float(x) * sx), x1 = std::max(x0 + 1, int(float(x + 1) * sx));
                    const int y0 = int(float(y) * sy), y1 = std::max(y0 + 1, int(float(y + 1) * sy));
                    int sum = 0, n = 0;
                    for (int yy = y0; yy < std::min(y1, kLogoHeight); ++yy)
                        for (int xx = x0; xx < std::min(x1, kLogoWidth); ++xx, ++n) sum += kLogoMask[size_t(yy) * kLogoWidth + size_t(xx)];
                    unsigned char* px = pixels + (size_t(r->Y + y) * size_t(texW) + size_t(r->X + x)) * 4;
                    px[0] = px[1] = px[2] = 255;
                    px[3] = static_cast<unsigned char>(n ? sum / n : 0);
                }
        }
        else
            m_logoRect = -1;
        m_artShown = false;
        FillArt();
    }

    ImGuiStyle& st = ImGui::GetStyle();
    st = ImGuiStyle();
    st.WindowPadding = ImVec2(18, 14);
    st.FramePadding = ImVec2(10, 6);
    st.ItemSpacing = ImVec2(10, 8);
    st.ItemInnerSpacing = ImVec2(8, 6);
    st.CellPadding = ImVec2(8, 5);
    st.WindowRounding = 0;
    st.ChildRounding = 4;
    st.FrameRounding = 3;
    st.PopupRounding = 4;
    st.GrabRounding = 3;
    st.ScrollbarRounding = 3;
    st.TabRounding = 3;
    st.WindowBorderSize = 0;
    st.PopupBorderSize = 1;
    st.GrabMinSize = 12;

    st.ScaleAllSizes(scale);
    ApplyThemeColors();
    m_textureDirty = false; // the window uploads the new atlas anyway
}

void EditorUi::FillArt()
{
    ImFontAtlas* atlas = ImGui::GetIO().Fonts;
    const ImFontAtlasCustomRect* r = m_artRect >= 0 ? atlas->GetCustomRectByIndex(m_artRect) : nullptr;
    unsigned char* pixels = nullptr;
    int texW = 0, texH = 0;
    atlas->GetTexDataAsRGBA32(&pixels, &texW, &texH);
    if (m_artRgba.empty() || !r || !r->IsPacked() || !pixels)
    {
        m_artShown = false;
        return;
    }
    // the middle square of the picture, each pixel the average of the source pixels it covers
    const int side = std::min(m_artW, m_artH), ox = (m_artW - side) / 2, oy = (m_artH - side) / 2;
    const float k = float(side) / float(m_artPx);
    for (int y = 0; y < m_artPx; ++y)
        for (int x = 0; x < m_artPx; ++x)
        {
            const int x0 = ox + int(float(x) * k), x1 = std::max(x0 + 1, ox + int(float(x + 1) * k));
            const int y0 = oy + int(float(y) * k), y1 = std::max(y0 + 1, oy + int(float(y + 1) * k));
            unsigned sum[3] = {0, 0, 0}, n = 0;
            for (int yy = y0; yy < std::min(y1, m_artH); ++yy)
                for (int xx = x0; xx < std::min(x1, m_artW); ++xx, ++n)
                {
                    const unsigned char* s = &m_artRgba[(size_t(yy) * size_t(m_artW) + size_t(xx)) * 4];
                    sum[0] += s[0];
                    sum[1] += s[1];
                    sum[2] += s[2];
                }
            unsigned char* d = pixels + (size_t(r->Y + y) * size_t(texW) + size_t(r->X + x)) * 4;
            for (int c = 0; c < 3; ++c) d[c] = static_cast<unsigned char>(n ? sum[c] / n : 0);
            d[3] = 255;
        }
    m_artShown = true;
    m_textureDirty = true;
}

void EditorUi::UpdateArt(const std::string& path, int64_t color)
{
    m_artColor = color;
    if (path == m_artPath) return;
    m_artPath = path;
    m_artRgba.clear();
    m_artShown = false;
    if (!path.empty() && !platform::DecodeImage(path, m_artW, m_artH, m_artRgba)) m_artRgba.clear();
    FillArt();
}

void EditorUi::ApplyThemeColors()
{
    m_appliedTheme = &Th();
    ImGuiStyle& st = ImGui::GetStyle();
    ImVec4* c = st.Colors;
    c[ImGuiCol_Text] = ColV(Th().text);
    c[ImGuiCol_TextDisabled] = ColV(Th().textDim);
    c[ImGuiCol_WindowBg] = ColV(Th().bg);
    c[ImGuiCol_ChildBg] = ColV(Th().panel);
    c[ImGuiCol_PopupBg] = ColV(Th().panel);
    c[ImGuiCol_Border] = ColV(Th().border);
    c[ImGuiCol_FrameBg] = ColV(Th().panel2);
    c[ImGuiCol_FrameBgHovered] = ColV(Th().frameHover);
    c[ImGuiCol_FrameBgActive] = ColV(Th().frameActive);
    c[ImGuiCol_TitleBg] = ColV(Th().panel);
    c[ImGuiCol_TitleBgActive] = ColV(Th().panel);
    c[ImGuiCol_Button] = ColV(Th().panel2);
    c[ImGuiCol_ButtonHovered] = ColV(Th().hover);
    c[ImGuiCol_ButtonActive] = ColV(Th().pressed);
    c[ImGuiCol_Header] = ColV(Th().header);
    c[ImGuiCol_HeaderHovered] = ColV(Th().headerHover);
    c[ImGuiCol_HeaderActive] = ColV(Th().headerActive);
    c[ImGuiCol_SliderGrab] = ColV(Th().accent);
    c[ImGuiCol_SliderGrabActive] = ColV(Th().accentText);
    c[ImGuiCol_CheckMark] = ColV(Th().accent);
    c[ImGuiCol_Separator] = ColV(Th().border);
    c[ImGuiCol_TextSelectedBg] = ColV(Th().accent, 0.35f);
    c[ImGuiCol_ModalWindowDimBg] = ColV(0x000000, 0.55f);
    c[ImGuiCol_Tab] = ColV(Th().panel);
    c[ImGuiCol_TabHovered] = ColV(Th().headerHover);
    c[ImGuiCol_TabSelected] = ColV(Th().header);
    c[ImGuiCol_TabSelectedOverline] = ColV(Th().accent);
    c[ImGuiCol_TableHeaderBg] = ColV(Th().panel2);
    c[ImGuiCol_TableRowBg] = ColV(Th().panel, 0.0f);
    c[ImGuiCol_TableRowBgAlt] = ColV(Th().text, 0.025f);
    c[ImGuiCol_TableBorderLight] = ColV(Th().border);
    c[ImGuiCol_PlotHistogram] = ColV(Th().accent);
    c[ImGuiCol_ScrollbarBg] = ColV(Th().panel, 0.0f);
    c[ImGuiCol_ScrollbarGrab] = ColV(Th().border);
    c[ImGuiCol_ScrollbarGrabHovered] = ColV(Th().textDim, 0.6f);
    c[ImGuiCol_ScrollbarGrabActive] = ColV(Th().textDim);
    c[ImGuiCol_TableBorderStrong] = ColV(Th().border);
    c[ImGuiCol_NavCursor] = ColV(Th().accent);
    c[ImGuiCol_ResizeGrip] = ColV(Th().border, 0.6f);
    c[ImGuiCol_ResizeGripHovered] = ColV(Th().textDim, 0.7f);
    c[ImGuiCol_ResizeGripActive] = ColV(Th().accent);
    c[ImGuiCol_DragDropTarget] = ColV(Th().accent);
}

void EditorUi::RunDeferredActions()
{
    if (m_importJob && m_importJob->finished) FinishCreate();
    TakeCloudSamples();
    if (m_devShowAudio)
    {
        m_devShowAudio = false;
        m_plugin.ShowAudioSettings();
    }
    if (!m_openUrl.empty())
    {
        platform::OpenUrl(m_openUrl.c_str());
        m_openUrl.clear();
    }
    if (!m_openFolder.empty())
    {
        const std::string folder = std::move(m_openFolder);
        m_openFolder.clear();
        m_settingsError = platform::OpenFolder(folder) ? std::string() : "Could not open " + folder;
    }
    if (!m_openInEditor.empty())
    {
        const std::string file = std::move(m_openInEditor);
        m_openInEditor.clear();
        m_mapStatus = platform::OpenInTextEditor(file) ? std::string() : "Could not open " + file + " in a text editor";
    }
    if (m_importPick)
    {
        m_importPick = false;
        const auto files = platform::PickAudioFiles(m_nativeWindow, "Samples for a new instrument");
        if (!files.empty()) StartImport(files);
    }
    if (m_importFolderPick)
    {
        m_importFolderPick = false;
        if (auto picked = platform::PickFolder(m_nativeWindow, "Where the new instrument goes", m_importFolder.empty() ? MyInstrumentsFolder() : m_importFolder))
            m_importFolder = *picked;
    }
    if (m_pickRequested)
    {
        m_pickRequested = false;
        if (auto picked = platform::PickSfzFile(m_nativeWindow, m_plugin.Engine().RequestedPath())) m_plugin.LoadSfz(*picked);
    }
    if (m_folderPick != FolderPick::None)
    {
        const FolderPick what = m_folderPick;
        m_folderPick = FolderPick::None;
        Settings st = GetSettings();
        const bool lib = what == FolderPick::Library;
        const auto picked = platform::PickFolder(m_nativeWindow, lib ? "Downloads folder" : "Add a folder with SFZ instruments",
                                                 lib ? EffectiveLibraryRoot() : (st.sampleFolders.empty() ? std::string() : st.sampleFolders.back()));
        if (!picked) return;
        if (lib)
            st.libraryRoot = *picked == DefaultLibraryRoot() ? std::string() : *picked;
        else if (std::find(st.sampleFolders.begin(), st.sampleFolders.end(), *picked) == st.sampleFolders.end())
            st.sampleFolders.push_back(*picked);
        m_settingsError = SetSettings(st) ? std::string() : "Could not save the settings to " + SettingsFilePath();
        if (m_scan.Started()) m_scan.Start(DiskRoots());
    }
}

namespace
{
std::filesystem::path FsPath(const std::string& utf8);
}

void EditorUi::OnFilesDropped(const std::vector<std::string>& utf8Paths)
{
    // an instrument loads (the first one); audio files, and the ones in folders, make a new one
    if (m_importJob) return; // one is being written
    for (const auto& p : utf8Paths)
        if (HasSfzExtension(p))
        {
            m_plugin.LoadSfz(p);
            m_importOpen = false;
            return;
        }
    std::vector<std::string> audio;
    for (const auto& p : utf8Paths)
    {
        std::error_code ec;
        const fs::path path = FsPath(p);
        if (fs::is_directory(path, ec))
        {
            for (auto it = fs::recursive_directory_iterator(path, fs::directory_options::skip_permission_denied, ec);
                 !ec && it != fs::recursive_directory_iterator() && audio.size() < 2000; it.increment(ec))
                if (it->is_regular_file(ec) && IsAudioFile(it->path().u8string())) audio.push_back(it->path().u8string());
        }
        else if (IsAudioFile(p))
            audio.push_back(p);
    }
    if (!audio.empty()) StartImport(audio);
}

namespace
{
constexpr float kPi = 3.14159265f;

std::string Upper(const char* s)
{
    std::string t(s);
    for (char& c : t) c = char(std::toupper(static_cast<unsigned char>(c)));
    return t;
}

/// Width of text drawn by Caps().
float CapsWidth(ImFont* font, const std::string& t, float tracking)
{
    float w = 0;
    for (size_t i = 0; i < t.size(); ++i)
        w += font->CalcTextSizeA(font->FontSize, FLT_MAX, 0, &t[i], &t[i] + 1).x + (i + 1 < t.size() ? tracking : 0.0f);
    return w;
}

/// A legend in capitals with letter spacing, as printed on hardware; returns its width.
float Caps(ImDrawList* dl, ImFont* font, ImVec2 pos, const std::string& t, ImU32 col, float tracking)
{
    float x = pos.x;
    for (size_t i = 0; i < t.size(); ++i)
    {
        dl->AddText(font, font->FontSize, ImVec2(std::round(x), std::round(pos.y)), col, &t[i], &t[i] + 1);
        x += font->CalcTextSizeA(font->FontSize, FLT_MAX, 0, &t[i], &t[i] + 1).x + tracking;
    }
    return t.empty() ? 0.0f : x - tracking - pos.x;
}

/// A filled area under a curve, its color fading from top (at the curve) to bottom (at yb).
void FillUnder(ImDrawList* dl, const ImVec2* pts, int n, float yb, ImU32 top, ImU32 bottom)
{
    if (n < 2) return;
    const ImVec2 uv = ImGui::GetFontTexUvWhitePixel();
    dl->PrimReserve((n - 1) * 6, (n - 1) * 4);
    for (int i = 0; i + 1 < n; ++i)
    {
        const ImDrawIdx idx = static_cast<ImDrawIdx>(dl->_VtxCurrentIdx);
        dl->PrimWriteVtx(pts[i], uv, top);
        dl->PrimWriteVtx(pts[i + 1], uv, top);
        dl->PrimWriteVtx(ImVec2(pts[i + 1].x, yb), uv, bottom);
        dl->PrimWriteVtx(ImVec2(pts[i].x, yb), uv, bottom);
        dl->PrimWriteIdx(idx);
        dl->PrimWriteIdx(static_cast<ImDrawIdx>(idx + 1));
        dl->PrimWriteIdx(static_cast<ImDrawIdx>(idx + 2));
        dl->PrimWriteIdx(idx);
        dl->PrimWriteIdx(static_cast<ImDrawIdx>(idx + 2));
        dl->PrimWriteIdx(static_cast<ImDrawIdx>(idx + 3));
    }
}

/// A trace with a soft glow around it, like a lit line on a screen.
void GlowLine(ImDrawList* dl, const ImVec2* pts, int n, uint32_t rgb, float alpha, float width)
{
    dl->AddPolyline(pts, n, Col(rgb, 0.07f * alpha), ImDrawFlags_None, width * 4.5f);
    dl->AddPolyline(pts, n, Col(rgb, 0.16f * alpha), ImDrawFlags_None, width * 2.4f);
    dl->AddPolyline(pts, n, Col(rgb, alpha), ImDrawFlags_None, width);
}

/// Faint division lines on a screen.
void ScreenGrid(ImDrawList* dl, ImVec2 a, ImVec2 b, int cols, int rows)
{
    const ImU32 c = Col(Th().screenGrid, 0.6f);
    for (int i = 1; i < cols; ++i)
    {
        const float x = std::floor(a.x + (b.x - a.x) * float(i) / float(cols)) + 0.5f;
        dl->AddLine(ImVec2(x, a.y), ImVec2(x, b.y), c);
    }
    for (int i = 1; i < rows; ++i)
    {
        const float y = std::floor(a.y + (b.y - a.y) * float(i) / float(rows)) + 0.5f;
        dl->AddLine(ImVec2(a.x, y), ImVec2(b.x, y), c);
    }
}

/// A line pressed into the panel between two sections (vertical or horizontal).
void Groove(ImDrawList* dl, ImVec2 a, ImVec2 b)
{
    const bool vertical = std::fabs(b.x - a.x) < std::fabs(b.y - a.y);
    a = ImVec2(std::floor(a.x) + 0.5f, std::floor(a.y) + 0.5f);
    b = ImVec2(std::floor(b.x) + 0.5f, std::floor(b.y) + 0.5f);
    if (!Th().skeuo)
    {
        dl->AddLine(a, b, Col(Th().border));
        return;
    }
    const float dx = vertical ? 1.0f : 0.0f, dy = vertical ? 0.0f : 1.0f;
    dl->AddLine(a, b, IM_COL32(0, 0, 0, 120));
    dl->AddLine(ImVec2(a.x + dx, a.y + dy), ImVec2(b.x + dx, b.y + dy), IM_COL32(255, 255, 255, 30));
}

/// What kind of instrument a program is, for the picture on its tile.
enum class Family
{
    Keys,
    Drums,
    Strings,
    Other,
};

Family GuessFamily(const std::optional<samplecloud::Asset>& asset, const std::string& name)
{
    auto has = [](const std::string& s, std::initializer_list<const char*> words) {
        std::string l = s;
        std::transform(l.begin(), l.end(), l.begin(), [](unsigned char c) { return char(std::tolower(c)); });
        for (const char* w : words)
            if (l.find(w) != std::string::npos) return true;
        return false;
    };
    if (asset)
        for (const std::string& i : asset->instruments)
        {
            if (i.rfind("keys", 0) == 0) return Family::Keys;
            if (i.rfind("drums", 0) == 0 || i.rfind("percussion", 0) == 0) return Family::Drums;
            if (i.rfind("strings", 0) == 0 || i.rfind("guitar", 0) == 0 || i.rfind("bass", 0) == 0) return Family::Strings;
        }
    if (has(name, {"piano", "rhodes", "keys", "organ", "harpsichord", "clavi", "celest", "wurl", "ep "})) return Family::Keys;
    if (has(name, {"drum", "kit", "perc", "snare", "kick", "cymbal", "tom"})) return Family::Drums;
    if (has(name, {"string", "violin", "viola", "cello", "guitar", "sitar", "bass", "harp", "martin"})) return Family::Strings;
    return Family::Other;
}

/// The program's tile: its cover (uv into the font atlas) or, without one, a dark glass square with
/// a drawing of its kind of instrument.
void ArtTile(ImDrawList* dl, ImVec2 a, ImVec2 b, Family family, bool loaded, const ImVec2* coverUv, float s)
{
    const float rounding = 3 * s;
    const uint32_t tint = skin::Shade(Th().screenLine, -0.55f);
    if (coverUv)
        dl->AddImageRounded(ImGui::GetIO().Fonts->TexID, a, b, coverUv[0], coverUv[1], IM_COL32_WHITE, rounding);
    else
    {
        dl->AddRectFilled(a, b, Col(Th().screen), rounding);
        dl->AddRectFilledMultiColor(ImVec2(a.x + 1, a.y + 1), ImVec2(b.x - 1, b.y - 1), Col(tint, 0.0f), Col(tint, 0.25f), Col(tint, 0.6f), Col(tint, 0.3f));
    }
    if (loaded && !coverUv)
    {
        const float w = b.x - a.x, h = b.y - a.y;
        const ImVec2 c((a.x + b.x) * 0.5f, (a.y + b.y) * 0.5f);
        const ImU32 line = Col(Th().screenLine, 0.9f), soft = Col(Th().screenLine, 0.25f);
        const float lw = std::max(1.0f, 1.4f * s);
        switch (family)
        {
        case Family::Keys:
        {
            // an octave seen from above
            const float kw = w * 0.62f, kh = h * 0.46f, x0 = c.x - kw * 0.5f, y0 = c.y - kh * 0.5f, ww = kw / 7.0f;
            dl->AddRectFilled(ImVec2(x0, y0), ImVec2(x0 + kw, y0 + kh), soft, 1.5f * s);
            for (int i = 0; i <= 7; ++i) dl->AddLine(ImVec2(x0 + ww * float(i), y0), ImVec2(x0 + ww * float(i), y0 + kh), line, lw);
            dl->AddLine(ImVec2(x0, y0), ImVec2(x0 + kw, y0), line, lw);
            dl->AddLine(ImVec2(x0, y0 + kh), ImVec2(x0 + kw, y0 + kh), line, lw);
            for (int i : {1, 2, 4, 5, 6})
                dl->AddRectFilled(ImVec2(x0 + ww * float(i) - ww * 0.3f, y0), ImVec2(x0 + ww * float(i) + ww * 0.3f, y0 + kh * 0.6f), line, 1.0f);
            break;
        }
        case Family::Drums:
        {
            const float rx = w * 0.27f, ry = h * 0.1f, top = c.y - h * 0.08f, bottom = c.y + h * 0.2f;
            dl->AddLine(ImVec2(c.x - rx, top), ImVec2(c.x - rx, bottom), line, lw);
            dl->AddLine(ImVec2(c.x + rx, top), ImVec2(c.x + rx, bottom), line, lw);
            dl->AddEllipse(ImVec2(c.x, bottom), ImVec2(rx, ry), line, 0, 32, lw);
            dl->AddEllipseFilled(ImVec2(c.x, top), ImVec2(rx, ry), soft, 0, 32);
            dl->AddEllipse(ImVec2(c.x, top), ImVec2(rx, ry), line, 0, 32, lw);
            dl->AddLine(ImVec2(c.x - rx * 0.2f, top - ry * 0.4f), ImVec2(c.x - rx * 1.05f, top - h * 0.24f), line, lw * 1.5f);
            dl->AddLine(ImVec2(c.x + rx * 0.25f, top - ry * 0.2f), ImVec2(c.x + rx * 1.1f, top - h * 0.2f), line, lw * 1.5f);
            break;
        }
        case Family::Strings:
        {
            // strings over a bridge
            const float sw = w * 0.4f, x0 = c.x - sw * 0.5f, y0 = a.y + h * 0.2f, y1 = b.y - h * 0.2f;
            for (int i = 0; i < 5; ++i)
            {
                const float x = x0 + sw * float(i) / 4.0f;
                dl->AddLine(ImVec2(x, y0), ImVec2(x, y1), line, std::max(1.0f, (1.6f - 0.2f * float(i)) * s));
            }
            dl->AddRectFilled(ImVec2(x0 - w * 0.06f, c.y + h * 0.12f), ImVec2(x0 + sw + w * 0.06f, c.y + h * 0.17f), line, 1.0f);
            dl->AddCircle(ImVec2(c.x, c.y - h * 0.08f), w * 0.12f, soft, 24, lw);
            break;
        }
        case Family::Other:
        {
            constexpr int kPoints = 40;
            ImVec2 pts[kPoints];
            for (int i = 0; i < kPoints; ++i)
            {
                const float t = float(i) / (kPoints - 1);
                const float env = std::sin(t * kPi);
                pts[i] = ImVec2(a.x + w * (0.18f + 0.64f * t), c.y - h * 0.22f * env * std::sin(t * kPi * 6.0f));
            }
            GlowLine(dl, pts, kPoints, Th().screenLine, 0.9f, lw);
            break;
        }
        }
    }
    skin::ScreenGlass(dl, a, b, rounding, s);
    if (!Th().skeuo) dl->AddRect(a, b, Col(Th().border), rounding);
}

/// A play-direction triangle for the program arrows.
void Arrow(ImDrawList* dl, ImVec2 c, float size, int dir, ImU32 col)
{
    const float h = size * 0.5f;
    if (dir < 0)
        dl->AddTriangleFilled(ImVec2(c.x - h * 0.6f, c.y), ImVec2(c.x + h * 0.5f, c.y - h), ImVec2(c.x + h * 0.5f, c.y + h), col);
    else
        dl->AddTriangleFilled(ImVec2(c.x + h * 0.6f, c.y), ImVec2(c.x - h * 0.5f, c.y - h), ImVec2(c.x - h * 0.5f, c.y + h), col);
}

float Luma(uint32_t rgb) { return (0.2126f * float((rgb >> 16) & 255) + 0.7152f * float((rgb >> 8) & 255) + 0.0722f * float(rgb & 255)) / 255.0f; }

/// Links on a screen: its second trace color, or the first where that one would be too faint.
uint32_t ScreenLinkColor()
{
    const float bg = Luma(Th().screen);
    return std::fabs(Luma(Th().screenLine2) - bg) >= 0.35f ? Th().screenLine2 : Th().screenLine;
}

/// Path comparison that ignores the case and the kind of slash (Windows paths).
std::string PathKey(const std::string& p)
{
    std::string k = p;
    for (char& c : k) c = c == '\\' ? '/' : char(std::tolower(static_cast<unsigned char>(c)));
    return k;
}
} // namespace

float EditorUi::Tracking() const { return 0.9f * m_scale; }

void EditorUi::Frame()
{
    if (!m_devPlayKeys.empty() && m_plugin.Engine().GetInfo().status == SfzEngine::Status::Ready && ImGui::GetTime() > 1.0)
    {
        for (int k : m_devPlayKeys) m_plugin.PlayNoteFromUi(k, 0.8f);
        m_devPlayKeys.clear();
    }
    // Development aid for the test host: a mouse drag "x0,y0,x1,y1[,alt[,hold]]" (window pixels)
    // once the program has loaded, over a few frames; hold: not let go, for a screenshot.
    if (static const char* drag = std::getenv("SCP_EDITOR_DRAG"); drag && m_devDragStep < 40)
    {
        float x0 = 0, y0 = 0, x1 = 0, y1 = 0;
        int alt = 0, hold = 0;
        char* end = nullptr;
        x0 = std::strtof(drag, &end);
        if (*end == ',') y0 = std::strtof(end + 1, &end);
        if (*end == ',') x1 = std::strtof(end + 1, &end);
        if (*end == ',') y1 = std::strtof(end + 1, &end);
        if (*end == ',') alt = int(std::strtol(end + 1, &end, 10));
        if (*end == ',') hold = int(std::strtol(end + 1, &end, 10));
        ImGuiIO& io = ImGui::GetIO();
        if (m_devDragStep > 0 || m_plugin.Engine().GetInfo().status == SfzEngine::Status::Ready)
        {
            const int s = m_devDragStep++;
            if (s == 5) io.AddMousePosEvent(x0, y0);
            if (s == 7)
            {
                io.AddKeyEvent(ImGuiMod_Alt, alt != 0);
                io.AddMouseButtonEvent(0, true);
            }
            if (s > 7 && s <= 27) io.AddMousePosEvent(x0 + (x1 - x0) * float(s - 7) / 20.0f, y0 + (y1 - y0) * float(s - 7) / 20.0f);
            if (s == 30 && !hold) io.AddMouseButtonEvent(0, false);
            if (s == 31) io.AddKeyEvent(ImGuiMod_Alt, false);
        }
    }
    // A finished download is normally handed over by the host's main-thread callback, but some
    // wrappers only serve it while the plugin is active (clap-wrapper's VST3 idle timer). The
    // editor runs on the main thread too, so it takes the program as soon as it is ready.
    m_plugin.OnMainThread();
    PlayComputerKeys();
    UpdateMeter();
    if (m_appliedTheme != &Th()) ApplyThemeColors(); // chosen here or in another instance's editor
    const bool mappingPage = GetSettings().mappingPage || m_devMappingPage;
    if (!mappingPage && m_tab == Tab::Mapping) m_tab = Tab::Instrument;
    if (mappingPage) WatchProgramFiles(m_plugin.Engine().GetInfo());

    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->WorkPos);
    ImGui::SetNextWindowSize(vp->WorkSize);
    // wood or metal cheeks take the side margins: the content moves in
    const float cheekW = skin::CheekWidth(m_scale);
    if (cheekW > 0) ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(cheekW + 10 * m_scale, ImGui::GetStyle().WindowPadding.y));
    ImGui::Begin("##main", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus |
                     ImGuiWindowFlags_NoScrollWithMouse); // the keyboard may reach into the side margins: never scroll to it
    if (cheekW > 0) ImGui::PopStyleVar();
    skin::WindowBackground(m_scale);
    DrawHeader();

    // the instrument page is one panel (program, sound shaping) over the keyboard; the other pages
    // take the whole window under the header, which keeps the output controls
    if (m_tab == Tab::Instrument)
    {
        const float avail = ImGui::GetContentRegionAvail().y;
        const float keyboardH = std::clamp(avail * 0.27f, 100.0f * m_scale, 170.0f * m_scale);
        DrawInstrument(avail - keyboardH - ImGui::GetStyle().ItemSpacing.y);
        const SfzEngine::Info info = m_plugin.Engine().GetInfo();
        DrawKeyboard(info.status == SfzEngine::Status::Ready ? info.keyMap.get() : nullptr, ImGui::GetContentRegionAvail().y);
    }
    else
    {
        // the standalone app has no DAW to play from: its keyboard stays at the bottom of the
        // catalog and settings too (the Mapping page has its own, under the zones)
        const bool keyboard = m_plugin.IsStandalone() && m_tab != Tab::Mapping;
        const float avail = ImGui::GetContentRegionAvail().y;
        const float keyboardH = keyboard ? std::clamp(avail * 0.17f, 80.0f * m_scale, 120.0f * m_scale) : 0.0f;
        ImGui::BeginChild("##page", ImVec2(0, keyboard ? -(keyboardH + ImGui::GetStyle().ItemSpacing.y) : 0.0f), ImGuiChildFlags_None,
                          ImGuiWindowFlags_NoBackground);
        if (m_tab == Tab::Settings)
            DrawSettings();
        else if (m_tab == Tab::Mapping)
            DrawMapping();
        else
            DrawCloud();
        ImGui::EndChild();
        if (keyboard)
        {
            const SfzEngine::Info info = m_plugin.Engine().GetInfo();
            DrawKeyboard(info.status == SfzEngine::Status::Ready ? info.keyMap.get() : nullptr, ImGui::GetContentRegionAvail().y);
        }
    }
    DrawAbout();
    DrawUnusedSamples();
    DrawParamMenu();
    ImGui::End();

    // Actions collected while the cloud state was locked.
    auto actions = std::move(m_actions);
    m_actions.clear();
    for (auto& a : actions) a();
}

void EditorUi::DrawHeader()
{
    // one line: the logotype, the pages; at the right the output (pan, volume with the meter), the
    // settings and About; a rule under it
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float h = std::round(36 * m_scale);
    const float y0 = ImGui::GetCursorScreenPos().y;
    const float track = Tracking();
    auto centeredText = [&](ImFont* font, uint32_t rgb, const char* text) {
        ImGui::PushFont(font);
        const ImVec2 p = ImGui::GetCursorScreenPos();
        const ImVec2 ts = ImGui::CalcTextSize(text);
        ImGui::Dummy(ImVec2(ts.x, h));
        dl->AddText(ImVec2(p.x, std::round(y0 + (h - ts.y) * 0.5f)), Col(rgb), text);
        ImGui::PopFont();
    };
    // the logotype, printed on the panel in the theme's accent (the name in text if it is missing)
    if (const ImFontAtlasCustomRect* logo = m_logoRect >= 0 ? ImGui::GetIO().Fonts->GetCustomRectByIndex(m_logoRect) : nullptr)
    {
        ImVec2 uv0, uv1;
        ImGui::GetIO().Fonts->CalcCustomRectUV(logo, &uv0, &uv1);
        const ImVec2 size(float(logo->Width) / m_logoDensity, float(logo->Height) / m_logoDensity);
        const ImVec2 lp = ImGui::GetCursorScreenPos();
        ImGui::Dummy(ImVec2(size.x, h));
        const ImVec2 a(lp.x, std::round(y0 + (h - size.y) * 0.5f));
        dl->AddImage(ImGui::GetIO().Fonts->TexID, a, ImVec2(a.x + size.x, a.y + size.y), uv0, uv1, Col(Th().accent));
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) ImGui::SetTooltip("%s %s", SCP_NAME, SCP_VERSION);
    }
    else
        centeredText(m_fontTitle, Th().text, SCP_NAME);
    ImGui::SameLine(0, 8 * m_scale);
    centeredText(m_fontSmall, Th().textDim, "v" SCP_VERSION);
    ImGui::SameLine(0, 30 * m_scale);

    // the pages: legends in capitals, the open one bright with a bar under it
    auto page = [&](const char* label, Tab t) {
        const std::string text = Upper(label);
        const float tw = CapsWidth(m_fontLabel, text, track);
        const ImVec2 p = ImGui::GetCursorScreenPos();
        const float padX = 12 * m_scale;
        ImGui::InvisibleButton(label, ImVec2(tw + padX * 2, h));
        const bool on = m_tab == t;
        if (ImGui::IsItemClicked()) m_tab = t;
        const bool hovered = ImGui::IsItemHovered();
        Caps(dl, m_fontLabel, ImVec2(p.x + padX, y0 + (h - m_fontLabel->FontSize) * 0.5f), text,
             Col(on ? Th().text : Th().textDim, on || hovered ? 1.0f : 0.8f), track);
        if (on || hovered)
            dl->AddRectFilled(ImVec2(p.x + padX, y0 + h - 2 * m_scale), ImVec2(p.x + padX + tw, y0 + h), Col(on ? Th().accent : Th().border), 1 * m_scale);
        ImGui::SameLine(0, 0);
    };
    page("Instrument", Tab::Instrument);
    page("Browse", Tab::Cloud);
    if (GetSettings().mappingPage || m_devMappingPage) page("Mapping", Tab::Mapping);

    // right end: About, the gear before it, the output before them
    const float maxX = ImGui::GetWindowPos().x + ImGui::GetContentRegionMax().x;
    const float aboutW = ImGui::CalcTextSize("About").x + ImGui::GetStyle().FramePadding.x * 2;
    const float xAbout = maxX - aboutW, xGear = xAbout - h - 2 * m_scale;
    {
        ImGui::SetCursorScreenPos(ImVec2(xGear, y0));
        const ImVec2 gp = ImGui::GetCursorScreenPos();
        ImGui::InvisibleButton("##settings", ImVec2(h, h));
        const bool on = m_tab == Tab::Settings;
        if (ImGui::IsItemClicked()) m_tab = on ? Tab::Instrument : Tab::Settings;
        const bool hot = ImGui::IsItemHovered();
        if (hot) ImGui::SetTooltip(on ? "Close the settings" : "Settings: theme, downloads folder, folders with instruments");
        const ImU32 col = Col(on || hot ? Th().text : Th().textDim);
        if (on) dl->AddRectFilled(ImVec2(gp.x + h * 0.2f, y0 + h - 2 * m_scale), ImVec2(gp.x + h * 0.8f, y0 + h), Col(Th().accent), 1 * m_scale);
        const ImVec2 c(gp.x + h * 0.5f, y0 + h * 0.5f);
        const float r = h * 0.24f;
        for (int i = 0; i < 8; ++i) // teeth
        {
            const float a = kPi * 2.0f * float(i) / 8.0f;
            dl->AddLine(ImVec2(c.x + std::cos(a) * r * 0.6f, c.y + std::sin(a) * r * 0.6f), ImVec2(c.x + std::cos(a) * r * 1.22f, c.y + std::sin(a) * r * 1.22f),
                        col, r * 0.42f);
        }
        dl->AddCircleFilled(c, r * 0.9f, col, 24);
        dl->AddCircleFilled(c, r * 0.38f, Col(Th().bg), 16);
    }
    ImGui::SetCursorScreenPos(ImVec2(xAbout, y0 + (h - ImGui::GetFrameHeight()) * 0.5f));
    ImGui::PushStyleColor(ImGuiCol_Button, ColV(Th().bg, 0.0f));
    ImGui::PushStyleColor(ImGuiCol_Text, ColV(Th().textDim));
    if (ImGui::Button("About")) m_openAbout = true;
    ImGui::PopStyleColor(2);

    // the output: pan, the volume fader with the level meter over it, the value
    {
        const float right = xGear - 18 * m_scale;
        const float valueW = 62 * m_scale;
        const float faderW = std::clamp(ImGui::GetWindowWidth() * 0.15f, 130.0f * m_scale, 200.0f * m_scale);
        const float panD = std::round(h * 0.78f);
        const float xValue = right - valueW, xFader = xValue - 8 * m_scale - faderW, xPan = xFader - 12 * m_scale - panD;
        const std::string outLabel = "OUT";
        const float outW = CapsWidth(m_fontLabel, outLabel, track);
        Caps(dl, m_fontLabel, ImVec2(xPan - 10 * m_scale - outW, y0 + (h - m_fontLabel->FontSize) * 0.5f), outLabel, Col(Th().textDim, 0.8f), track);
        ImGui::SetCursorScreenPos(ImVec2(xPan, y0 + (h - panD) * 0.5f));
        Knob(kParamPan, "Pan", panD, true, 0, false, true);
        DrawMasterFader(ImVec2(xFader, y0), faderW, h);
        DrawVolumeValue(ImVec2(xValue, y0), valueW, h);
    }

    const float ruleY = y0 + h + 3 * m_scale;
    const ImVec2 wp = ImGui::GetWindowPos();
    const float cheekW = skin::CheekWidth(m_scale);
    dl->AddLine(ImVec2(wp.x + cheekW, ruleY), ImVec2(wp.x + ImGui::GetWindowWidth() - cheekW, ruleY), Col(Th().border));
    ImGui::SetCursorScreenPos(ImVec2(wp.x + ImGui::GetCursorStartPos().x, ruleY + ImGui::GetStyle().ItemSpacing.y + 2 * m_scale));
}

void EditorUi::DrawInstrument(float height)
{
    const SfzEngine::Info info = m_plugin.Engine().GetInfo();
    const std::string assetId = m_plugin.AssetId();
    if (!assetId.empty())
    {
        m_plugin.Cloud().LoadAssetInfo(assetId); // author, links, license
        if (!info.path.empty()) m_assetOfPath[PathKey(info.path)] = assetId; // the arrows can come back to it
    }
    if (!m_scan.Started()) m_scan.Start(DiskRoots()); // the programs the arrows step through

    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(12 * m_scale, 10 * m_scale));
    ImGui::BeginChild("##chassis", ImVec2(0, height), ImGuiChildFlags_Borders, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleVar();
    skin::PanelBackground(ImGui::GetStyle().ChildRounding, m_scale);

    DrawProgramStrip(info, assetId);
    if (m_plugin.CloudIfStarted()) DrawInstallStatus();

    // a groove across the panel, then the sound shaping takes the rest
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 wp = ImGui::GetWindowPos();
    const float gy = ImGui::GetCursorScreenPos().y + 2 * m_scale;
    Groove(dl, ImVec2(wp.x + 2, gy), ImVec2(wp.x + ImGui::GetWindowWidth() - 3, gy));
    ImGui::SetCursorScreenPos(ImVec2(ImGui::GetCursorScreenPos().x, gy + 10 * m_scale));
    DrawModules(std::max(ImGui::GetContentRegionAvail().y, 120.0f * m_scale));
    ImGui::EndChild();
}

float EditorUi::ProgramStripHeight() const
{
    // two rows of buttons beside a display of three lines
    const float buttons = ImGui::GetFrameHeight() * 2 + ImGui::GetStyle().ItemSpacing.y;
    const float display = m_fontTitle->FontSize + m_fontSmall->FontSize * 2 + 20 * m_scale;
    return std::max(buttons, display);
}

void EditorUi::DrawProgramStrip(const SfzEngine::Info& info, const std::string& assetId)
{
    const ImGuiStyle& st = ImGui::GetStyle();
    const float h = ProgramStripHeight();
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const float fullW = ImGui::GetContentRegionAvail().x;
    const float gap = 10 * m_scale;
    const bool loaded = !info.path.empty();
    const bool offerDownload = info.status == SfzEngine::Status::Failed && !assetId.empty();

    // what sample.cloud says about it, if it came from there
    std::optional<samplecloud::Asset> asset;
    std::string artPath;
    int64_t artColor = -1;
    if (!assetId.empty())
        if (CloudSession* cloud = m_plugin.CloudIfStarted())
            cloud->Read([&](const CloudSession::View& v) {
                if (v.infoAssetId != assetId) return;
                asset = v.info;
                artPath = v.infoArtPath;
                artColor = v.infoArtColor;
            });
    UpdateArt(loaded ? artPath : std::string(), artColor);

    // the tile at the left: the cover, or a drawing of the kind of instrument
    const ImVec2 ta = origin, tb(origin.x + h, origin.y + h);
    const std::string name = asset && !asset->title.empty() ? asset->title : FileNameOf(info.path);
    ImVec2 coverUv[2];
    const ImFontAtlasCustomRect* art = m_artShown && m_artRect >= 0 ? ImGui::GetIO().Fonts->GetCustomRectByIndex(m_artRect) : nullptr;
    if (art) ImGui::GetIO().Fonts->CalcCustomRectUV(art, &coverUv[0], &coverUv[1]);
    ArtTile(ImGui::GetWindowDrawList(), ta, tb, GuessFamily(asset, name), loaded, art ? coverUv : nullptr, m_scale);
    if (art)
    {
        ImGui::SetCursorScreenPos(ta);
        ImGui::InvisibleButton("##cover", ImVec2(h, h));
        if (ImGui::IsItemHovered())
        {
            // the cover larger in the tooltip
            ImGui::BeginTooltip();
            const float big = std::min(float(m_artPx) / m_logoDensity * 2.5f, 260.0f * m_scale);
            ImGui::Image(ImGui::GetIO().Fonts->TexID, ImVec2(big, big), coverUv[0], coverUv[1]);
            ImGui::EndTooltip();
        }
    }

    // the buttons at the right: open, and reload / unload (or download again) under it
    auto buttonW = [&](const char* label) { return ImGui::CalcTextSize(label).x + st.FramePadding.x * 2; };
    const float colW = std::max({buttonW("Open SFZ..."), buttonW("Reload") + buttonW("Unload") + st.ItemSpacing.x, offerDownload ? buttonW("Download again") : 0.0f});
    const float colX = origin.x + fullW - colW;
    const float by = origin.y + (h - (ImGui::GetFrameHeight() * 2 + st.ItemSpacing.y)) * 0.5f;
    ImGui::SetCursorScreenPos(ImVec2(colX, by));
    if (Button("Open SFZ...", ImVec2(colW, 0))) m_pickRequested = true; // the modal dialog runs outside the frame
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) ImGui::SetTooltip("Open an .sfz file. You can also drop one on the window.");
    ImGui::SetCursorScreenPos(ImVec2(colX, by + ImGui::GetFrameHeight() + st.ItemSpacing.y));
    if (offerDownload)
    {
        if (AccentButton("Download again", ImVec2(colW, 0)))
        {
            const std::string title = FileNameOf(info.path);
            m_actions.push_back([this, assetId, title] { m_plugin.Cloud().Get(samplecloud::Target::Asset(assetId), title); });
        }
    }
    else
    {
        ImGui::BeginDisabled(!loaded);
        const float halfW = (colW - st.ItemSpacing.x) * 0.5f;
        if (Button("Reload", ImVec2(halfW, 0))) m_plugin.LoadSfz(info.path, assetId);
        ImGui::SameLine();
        if (Button("Unload", ImVec2(halfW, 0))) m_plugin.LoadSfz(std::string());
        ImGui::EndDisabled();
    }

    // the display between them
    DrawInstrumentDisplay(info, assetId, asset, ImVec2(tb.x + gap, origin.y), ImVec2(colX - gap, origin.y + h));
    ImGui::SetCursorScreenPos(ImVec2(origin.x, origin.y + h + st.ItemSpacing.y));
    ImGui::Dummy(ImVec2(fullW, 0));
}

void EditorUi::StepProgram(int dir)
{
    std::vector<LocalScan::Item> items = m_scan.Items();
    if (items.empty()) return;
    const std::string current = m_plugin.Engine().RequestedPath();
    const std::string key = PathKey(current);
    size_t index = items.size();
    for (size_t i = 0; i < items.size(); ++i)
        if (PathKey(items[i].path) == key) index = i;
    const size_t n = items.size();
    const size_t next = index == n ? (dir > 0 ? 0 : n - 1) : (index + n + size_t(dir > 0 ? 1 : n - 1)) % n;
    LoadProgram(items[next].path);
}

void EditorUi::LoadProgram(const std::string& path)
{
    const auto it = m_assetOfPath.find(PathKey(path));
    m_plugin.LoadSfz(path, it == m_assetOfPath.end() ? std::string() : it->second);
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

float EditorUi::KnobHeight(float diameter) const
{
    return m_fontLabel->FontSize + 4 * m_scale + diameter + m_fontSmall->FontSize + 3 * m_scale;
}

void EditorUi::Knob(clap_id param, const char* label, float diameter, bool enabled, float cellWidth, bool lit, bool mini)
{
    ImGui::PushID(int(param));
    ImGui::BeginGroup();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const float labelH = mini ? 0.0f : m_fontLabel->FontSize + 4 * m_scale;
    const float cellW = mini ? diameter : (cellWidth > 0 ? std::max(cellWidth, diameter) : KnobWidth(diameter));
    const ImVec2 size(cellW, mini ? diameter : KnobHeight(diameter));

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
    const bool learning = m_plugin.MidiLearnParam() == param;
    const int cc = m_plugin.CcOfParam(param);
    if (learning && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("%s: move a knob, fader or pedal on your MIDI controller\nRight-click to cancel", Param(param).name);
    else if (hovered && !active && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
        ImGui::SetTooltip("%s: %s%s\nDrag up or down (Shift: finer), wheel, double-click: default\nRight-click: MIDI learn, reset", Param(param).name,
                          FormatParam(param, value).c_str(), cc >= 0 ? ("\nMIDI CC " + std::to_string(cc)).c_str() : "");
    ImGui::EndDisabled();
    ParamMenuOn(param, -1.0f); // -1: the dial's circle, drawn below

    const float alpha = enabled ? 1.0f : 0.4f;
    const bool hot = (hovered || active) && enabled;
    if (!mini)
    {
        const std::string text = Upper(label);
        const float tw = CapsWidth(m_fontLabel, text, Tracking() * 0.7f);
        Caps(dl, m_fontLabel, ImVec2(origin.x + (cellW - tw) * 0.5f, origin.y), text, Col(hot ? Th().text : Th().textDim, alpha), Tracking() * 0.7f);
    }
    const float r = diameter * 0.5f;
    const ImVec2 c(origin.x + cellW * 0.5f, origin.y + labelH + r);
    constexpr float a0 = kPi * 0.75f, a1 = kPi * 2.25f;
    const float rTrack = mini ? r - 1.5f * m_scale : r - 5.5f * m_scale;
    if (!mini)
        for (int i = 0; i <= 10; ++i) // a scale of eleven ticks round the dial
        {
            const float a = a0 + (a1 - a0) * float(i) / 10.0f;
            const ImVec2 d(std::cos(a), std::sin(a));
            const float in = r - (i % 5 == 0 ? 3.6f : 2.6f) * m_scale;
            dl->AddLine(ImVec2(c.x + d.x * in, c.y + d.y * in), ImVec2(c.x + d.x * (r - 0.3f * m_scale), c.y + d.y * (r - 0.3f * m_scale)),
                        Col(Th().textDim, (i % 5 == 0 ? 0.75f : 0.45f) * alpha), std::max(1.0f, m_scale));
        }
    const float arcW = (mini ? 2.0f : 2.5f) * m_scale;
    dl->PathArcTo(c, rTrack, a0, a1, 40);
    dl->PathStroke(Col(Th().border, alpha), ImDrawFlags_None, arcW);
    const bool bipolar = Param(param).min < 0 && Param(param).max > 0;
    const float from = bipolar ? (a0 + a1) * 0.5f : a0;
    const float to = a0 + (a1 - a0) * pos;
    if (std::fabs(to - from) > 0.01f)
    {
        // the accent marks what changes the sound; a section that is off shows its settings in grey
        dl->PathArcTo(c, rTrack, std::min(from, to), std::max(from, to), 40);
        dl->PathStroke(lit && enabled ? Col(Th().accent) : Col(Th().textDim, 0.8f * alpha), ImDrawFlags_None, arcW);
    }
    skin::KnobDial(dl, c, rTrack - (Th().skeuo ? 3.5f : 2.5f) * m_scale, to, alpha, hot, m_scale);
    if (learning) // waiting for a controller: a pulsing ring round the dial
        dl->AddCircle(c, r + 1.5f * m_scale, Col(Th().accent, 0.3f + 0.7f * LearnPulse()), 0, 2.0f * m_scale);
    const std::string text = learning ? std::string("LEARN") : FormatParam(param, value);
    if (!mini)
    {
        ImGui::PushFont(m_fontSmall);
        const ImVec2 vsz = ImGui::CalcTextSize(text.c_str());
        dl->AddText(ImVec2(origin.x + (cellW - vsz.x) * 0.5f, c.y + r + 3 * m_scale),
                    learning ? Col(Th().accent, 0.5f + 0.5f * LearnPulse()) : Col(hot ? Th().text : Th().textDim, alpha), text.c_str());
        ImGui::PopFont();
    }
    if (active)
    {
        // while turning: the value large, over the knob (under it for the small knobs in the header)
        ImDrawList* fg = ImGui::GetForegroundDrawList();
        const ImVec2 ts = m_fontTitle->CalcTextSizeA(m_fontTitle->FontSize, FLT_MAX, 0, text.c_str());
        const float padX = 8 * m_scale, padY = 3 * m_scale;
        const float top = mini ? c.y + r + 6 * m_scale : origin.y - ts.y - padY * 2 - 2 * m_scale;
        const ImVec2 ba(std::round(c.x - ts.x * 0.5f - padX), std::round(top)), bb(std::round(c.x + ts.x * 0.5f + padX), std::round(top + ts.y + padY * 2));
        fg->AddRectFilled(ImVec2(ba.x + 1, ba.y + 2 * m_scale), ImVec2(bb.x + 1, bb.y + 2 * m_scale), IM_COL32(0, 0, 0, 90), 4 * m_scale);
        fg->AddRectFilled(ba, bb, Col(Th().panel), 4 * m_scale);
        fg->AddRect(ba, bb, Col(Th().border), 4 * m_scale);
        fg->AddText(m_fontTitle, m_fontTitle->FontSize, ImVec2(ba.x + padX, ba.y + padY), Col(Th().text), text.c_str());
    }
    ImGui::EndGroup();
    ImGui::PopID();
}

float EditorUi::SwitchWidth(const char* const* labels, int count, float buttonWidth)
{
    ImGui::PushFont(m_fontLabel);
    float w = 0;
    for (int i = 0; i < count; ++i)
        w += (buttonWidth > 0 ? buttonWidth : ImGui::CalcTextSize(Upper(labels[i]).c_str()).x + 14 * m_scale) + (i ? 2 * m_scale : 0.0f);
    ImGui::PopFont();
    return w;
}

void EditorUi::Switch(clap_id param, const char* const* labels, int count, float buttonWidth, const char* tooltip, int first)
{
    ImGui::PushID(int(param) + 1000);
    const int current = int(m_plugin.ParamValue(param) + 0.5);
    // Centered on the regular frame line it shares with a module title. Each button is placed at an
    // explicit position (SameLine would put the later ones back at the line's top), and the line is
    // closed below at the title's height.
    const ImVec2 start = ImGui::GetCursorPos();
    const float lineH = ImGui::GetFrameHeight();
    ImGui::PushFont(m_fontLabel);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(7 * m_scale, 3 * m_scale));
    const float y = start.y + (lineH - ImGui::GetFrameHeight()) * 0.5f;
    float x = start.x;
    ImVec2 groupMin, groupMax; // the buttons' rect, for MIDI learn
    for (int i = 0; i < count; ++i)
    {
        ImGui::SetCursorPos(ImVec2(x, y));
        ImGui::PushID(i);
        const bool on = i + first == current;
        if (on)
        {
            ImGui::PushStyleColor(ImGuiCol_Button, ColV(Th().accentFill));
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ColV(Th().accentFillHover));
            ImGui::PushStyleColor(ImGuiCol_Text, ColV(Th().accentText));
        }
        else
            ImGui::PushStyleColor(ImGuiCol_Text, ColV(Th().textDim));
        if (Button(Upper(labels[i]).c_str(), ImVec2(buttonWidth, 0)) && !on) m_plugin.ChangeParamFromUi(param, i + first);
        ImGui::PopStyleColor(on ? 3 : 1);
        if (tooltip && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) ImGui::SetTooltip("%s", tooltip);
        ParamMenuOn(param, -1.0f);
        if (i == 0) groupMin = ImGui::GetItemRectMin();
        groupMax = ImGui::GetItemRectMax();
        x += ImGui::GetItemRectSize().x + 2 * m_scale;
        ImGui::PopID();
    }
    if (m_plugin.MidiLearnParam() == param) LearnRect(groupMin, groupMax, ImGui::GetStyle().FrameRounding);
    ImGui::SetCursorPos(ImVec2(start.x, start.y + lineH));
    ImGui::PopStyleVar();
    ImGui::PopFont();
    ImGui::Dummy(ImVec2(0, 0)); // ends the line with the usual spacing below
    ImGui::PopID();
}

float EditorUi::LearnPulse() const { return 0.5f + 0.5f * std::sin(float(ImGui::GetTime()) * 7.0f); }

void EditorUi::ParamMenuOn(clap_id param, float rounding)
{
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled) && ImGui::IsMouseClicked(ImGuiMouseButton_Right))
    {
        m_menuParam = param;
        m_openParamMenu = true;
    }
    if (rounding >= 0 && m_plugin.MidiLearnParam() == param) LearnRect(ImGui::GetItemRectMin(), ImGui::GetItemRectMax(), rounding);
}

void EditorUi::LearnRect(ImVec2 a, ImVec2 b, float rounding)
{
    const float out = 2 * m_scale;
    ImGui::GetWindowDrawList()->AddRect(ImVec2(a.x - out, a.y - out), ImVec2(b.x + out, b.y + out), Col(Th().accent, 0.3f + 0.7f * LearnPulse()),
                                        rounding + out, 0, 2.0f * m_scale);
}

void EditorUi::DrawParamMenu()
{
    if (ImGui::IsKeyPressed(ImGuiKey_Escape, false) && !ImGui::GetIO().WantTextInput)
    {
        m_plugin.CancelMidiLearn(); // Esc gives up learning
        ImGui::SetNavCursorVisible(false); // and is no reason to frame a whole section
    }
    if (m_openParamMenu)
    {
        m_openParamMenu = false;
        ImGui::OpenPopup("##param");
    }
    if (m_menuParam >= kParamCount || !ImGui::BeginPopup("##param")) return;
    const clap_id id = m_menuParam;
    const ParamSpec& p = Param(id);
    ImGui::TextDisabled("%s", p.name);
    ImGui::Separator();
    const int cc = m_plugin.CcOfParam(id);
    const std::string ccText = cc >= 0 ? "CC " + std::to_string(cc) : std::string();
    if (m_plugin.MidiLearnParam() == id)
    {
        if (ImGui::MenuItem("Cancel MIDI learn", "Esc")) m_plugin.CancelMidiLearn();
    }
    else if (ImGui::MenuItem("MIDI learn", ccText.c_str()))
        m_plugin.StartMidiLearn(id, CcModeFromKey(GetSettings().midiCcMode));
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort))
        ImGui::SetTooltip("Then move a knob, fader or pedal on your MIDI controller:\nit will move this control, and be saved with the project.");
    if (cc >= 0 && ImGui::MenuItem(("Forget " + ccText).c_str())) m_plugin.ForgetCc(id);
    bool anyCc = false;
    for (clap_id i = 0; i < kParamCount && !anyCc; ++i) anyCc = m_plugin.CcOfParam(i) >= 0;
    if (anyCc && ImGui::MenuItem("Forget all MIDI learn")) m_plugin.ForgetAllCc();

    // How the controller sends its moves: MIDI does not tell, so the user says. The choice applies
    // to this control's controller and is what the next MIDI learn expects, in every project.
    ImGui::Separator();
    ImGui::TextDisabled(cc >= 0 ? "%s sends" : "The controller sends", ccText.c_str());
    const CcMode current = cc >= 0 ? m_plugin.CcModeOf(id) : CcModeFromKey(GetSettings().midiCcMode);
    static const char* const kModeNames[kCcModeCount] = {"Absolute: knob, fader, pedal", "Relative: 1 = +1, 127 = -1", "Relative: 65 = +1, 63 = -1"};
    static const char* const kModeTips[kCcModeCount] = {
        "The controller sends its position, 0 to 127.",
        "An endless encoder that sends steps: 1, 2, 3 up and 127, 126, 125 down\n(two's complement; Ableton Push in User mode, many others).",
        "An endless encoder that sends steps around 64: 65, 66 up and 63, 62 down\n(binary offset)."};
    for (int m = 0; m < kCcModeCount; ++m)
    {
        if (ImGui::MenuItem(kModeNames[m], nullptr, int(current) == m))
        {
            if (cc >= 0) m_plugin.SetCcMode(id, CcMode(m));
            Settings st = GetSettings();
            st.midiCcMode = CcModeKey(CcMode(m));
            m_settingsError = SetSettings(st) ? std::string() : "Could not save the settings to " + SettingsFilePath();
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) ImGui::SetTooltip("%s", kModeTips[m]);
    }
    ImGui::Separator();
    if (ImGui::MenuItem("Reset to default", FormatParam(id, p.def).c_str(), false, m_plugin.ParamValue(id) != p.def)) m_plugin.ChangeParamFromUi(id, p.def);
    ImGui::EndPopup();
}

// ---- envelope, filter, effects ---------------------------------------------------------------------

void EditorUi::DrawModules(float height)
{
    const ImGuiStyle& st = ImGui::GetStyle();
    const float total = ImGui::GetContentRegionAvail().x;
    const float gap = 20 * m_scale; // a groove runs down the middle of it
    const float weights[6] = {0.95f, 1.45f, 1.1f, 1.05f, 1.05f, 1.05f};
    float sum = 0;
    for (float w : weights) sum += w;
    const float unit = (total - gap * 5) / sum;

    const float knobD = std::clamp(height * 0.24f, 32.0f * m_scale, 50.0f * m_scale);
    const float heroD = std::min(knobD * 1.3f, 64.0f * m_scale);
    const float headH = ImGui::GetFrameHeight() + st.ItemSpacing.y;
    const float graphH = std::max(28.0f * m_scale, height - headH - KnobHeight(heroD) - st.ItemSpacing.y - 4 * m_scale);
    ImDrawList* parentDl = ImGui::GetWindowDrawList();

    // a section: an LED that switches it on and off, a legend, then its screen and knobs (with no
    // power tip, no LED and no legend: the section draws its own header)
    bool first = true;
    auto begin = [&](const char* id, const char* title, float weight, bool lit, const char* powerTip) -> bool {
        if (!first) ImGui::SameLine(0, gap);
        const ImVec2 at = ImGui::GetCursorScreenPos();
        if (!first) Groove(parentDl, ImVec2(at.x - gap * 0.5f, at.y + 2 * m_scale), ImVec2(at.x - gap * 0.5f, at.y + height - 2 * m_scale));
        first = false;
        ImGui::BeginChild(id, ImVec2(unit * weight, height), ImGuiChildFlags_None,
                          ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
        if (!powerTip) return false;
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const ImVec2 p = ImGui::GetCursorScreenPos();
        const float h = ImGui::GetFrameHeight();
        const float r = 4 * m_scale;
        ImGui::InvisibleButton("##power", ImVec2(r * 2 + 6 * m_scale, h));
        const bool clicked = ImGui::IsItemClicked();
        const bool hot = ImGui::IsItemHovered();
        if (hot) ImGui::SetTooltip("%s", powerTip);
        const ImVec2 c(p.x + r + 1 * m_scale, p.y + h * 0.5f);
        // the glow reaches past the section's edge: let it, rather than cut it off
        const float glowR = r * 2.6f;
        dl->PushClipRect(ImVec2(c.x - glowR - 1, c.y - glowR - 1), ImVec2(c.x + glowR + 1, c.y + glowR + 1), false);
        if (lit)
        {
            dl->AddCircleFilled(c, glowR, Col(Th().accent, 0.10f), 24);
            dl->AddCircleFilled(c, r * 1.7f, Col(Th().accent, 0.22f), 24);
        }
        dl->AddCircleFilled(c, r, lit ? Col(Th().accent) : Col(skin::Shade(Th().border, -0.2f)), 20);
        dl->AddCircleFilled(ImVec2(c.x - r * 0.3f, c.y - r * 0.35f), r * 0.38f, IM_COL32(255, 255, 255, lit ? 150 : 40), 12);
        dl->AddCircle(c, r, hot ? Col(Th().accent, 0.8f) : IM_COL32(0, 0, 0, 110), 20, 1.0f);
        dl->PopClipRect();
        ImGui::SameLine(0, 4 * m_scale);
        const std::string text = Upper(title);
        const float tw = CapsWidth(m_fontLabel, text, Tracking());
        const ImVec2 tp = ImGui::GetCursorScreenPos();
        ImGui::Dummy(ImVec2(tw, h));
        Caps(dl, m_fontLabel, ImVec2(tp.x, tp.y + (h - m_fontLabel->FontSize) * 0.5f), text, Col(Th().text, lit ? 1.0f : 0.7f), Tracking());
        return clicked;
    };
    // knobs across the section; a hero knob is bigger, all of them share the bottom line
    struct KnobSpec
    {
        clap_id id;
        const char* label;
        bool hero;
    };
    auto knobRow = [&](std::initializer_list<KnobSpec> knobs, bool enabled, bool lit) {
        const float w = ImGui::GetContentRegionAvail().x;
        const float cell = w / float(knobs.size());
        const float bottom = ImGui::GetContentRegionMax().y;
        const float x0 = ImGui::GetCursorPosX();
        int i = 0;
        for (const KnobSpec& k : knobs)
        {
            const float d = std::min(k.hero ? heroD : knobD, cell - 6 * m_scale);
            const float knobW = std::min(KnobWidth(d), cell);
            ImGui::SetCursorPos(ImVec2(x0 + cell * float(i) + (cell - knobW) * 0.5f, bottom - KnobHeight(d)));
            Knob(k.id, k.label, d, enabled, knobW, lit);
            ++i;
        }
    };
    auto screen = [&]() {
        const ImVec2 p = ImGui::GetCursorScreenPos();
        const ImVec2 size(ImGui::GetContentRegionAvail().x, graphH);
        ImGui::Dummy(size);
        const ImVec2 b(p.x + size.x, p.y + size.y);
        ImDrawList* dl = ImGui::GetWindowDrawList();
        skin::ScreenBack(dl, p, b, 3 * m_scale, m_scale);
        ScreenGrid(dl, p, b, 4, 2);
        return std::make_pair(p, size);
    };
    auto glass = [&](std::pair<ImVec2, ImVec2> s) {
        skin::ScreenGlass(ImGui::GetWindowDrawList(), s.first, ImVec2(s.first.x + s.second.x, s.first.y + s.second.y), 3 * m_scale, m_scale);
        if (!Th().skeuo) ImGui::GetWindowDrawList()->AddRect(s.first, ImVec2(s.first.x + s.second.x, s.first.y + s.second.y), Col(Th().border), 3 * m_scale);
    };

    // playing: poly or mono, and how hard a key has to be hit
    begin("##play", nullptr, weights[0], true, nullptr);
    {
        static const char* const modes[] = {"Poly", "Mono"};
        const float sw = std::floor((ImGui::GetContentRegionAvail().x - 2 * m_scale) / 2); // buttons sit 2 px apart
        Switch(kParamPlayMode, modes, 2, sw,
               "Poly: every key sounds.\nMono: one note at a time; letting go of it brings back the key still held.");
        const auto scr = screen();
        const auto [p, size] = scr;
        // velocity in (x) to velocity out (y), with the straight line for reference
        const double curve = m_plugin.ParamValue(kParamVelCurve);
        const float pad = 5 * m_scale;
        const float x0 = p.x + pad, w = size.x - pad * 2, yt = p.y + pad, h = size.y - pad * 2, yb = yt + h;
        ImDrawList* dl = ImGui::GetWindowDrawList();
        dl->AddLine(ImVec2(x0, yb), ImVec2(x0 + w, yt), Col(Th().screenText, 0.25f), 1.0f);
        constexpr int kPoints = 48;
        ImVec2 pts[kPoints];
        for (int i = 0; i < kPoints; ++i)
        {
            const float t = float(i) / (kPoints - 1);
            pts[i] = ImVec2(x0 + t * w, yb - h * CurveVelocity(t, curve));
        }
        FillUnder(dl, pts, kPoints, yb, Col(Th().screenLine, 0.3f), Col(Th().screenLine, 0.02f));
        GlowLine(dl, pts, kPoints, Th().screenLine, 1.0f, 1.8f * m_scale);
        // each key played lights a dot where its velocity sits on the curve: it blooms on the hit,
        // stays lit while the key is held and fades out after
        const float dt = std::min(ImGui::GetIO().DeltaTime, 0.1f);
        dl->PushClipRect(p, ImVec2(p.x + size.x, p.y + size.y), true);
        for (int k = 0; k < 128; ++k)
        {
            VelocityDot& dot = m_velDots[size_t(k)];
            const uint32_t hits = m_plugin.KeyHits(k);
            if (hits != dot.hits)
            {
                dot.hits = hits;
                if (m_velDotsSeen)
                {
                    dot.velocity = std::clamp(m_plugin.KeyVelocity(k), 0.0f, 1.0f);
                    dot.glow = 1.0f;
                    dot.flash = 1.0f;
                }
            }
            else if (!m_plugin.KeyDown(k))
                dot.glow = std::max(0.0f, dot.glow - dt / 0.9f);
            dot.flash = std::max(0.0f, dot.flash - dt / 0.25f);
            if (dot.glow <= 0.0f) continue;
            const float g = dot.glow * dot.glow * (3.0f - 2.0f * dot.glow); // eases out at the end
            const ImVec2 c(x0 + dot.velocity * w, yb - h * CurveVelocity(dot.velocity, curve));
            const float r = 2.6f * m_scale;
            // where it came in and where it goes out, faintly, to the axes
            dl->AddLine(ImVec2(c.x, yb), c, Col(Th().screenLine, 0.22f * g), 1.0f);
            dl->AddLine(ImVec2(x0, c.y), c, Col(Th().screenLine, 0.22f * g), 1.0f);
            dl->AddCircleFilled(c, r * (3.2f + 2.5f * dot.flash), Col(Th().screenLine, (0.10f + 0.15f * dot.flash) * g), 24);
            dl->AddCircleFilled(c, r * 1.8f, Col(Th().screenLine, 0.35f * g), 20);
            dl->AddCircleFilled(c, r, Col(Th().screenLine, g), 16);
            dl->AddCircleFilled(c, r * 0.5f, IM_COL32(255, 255, 255, int(200 * g)), 12);
        }
        m_velDotsSeen = true;
        dl->PopClipRect();
        Caps(dl, m_fontLabel, ImVec2(x0 + 2 * m_scale, yt + 1 * m_scale), "VEL", Col(Th().screenText, 0.8f), Tracking());
        glass(scr);
        knobRow({{kParamVelCurve, "Velocity", false}}, true, std::fabs(curve) >= 0.005);
    }
    ImGui::EndChild();

    // amp envelope
    const bool custom = m_plugin.ParamValue(kParamEnvMode) >= 0.5;
    if (begin("##env", "Amp envelope", weights[1], custom, custom ? "Use the instrument's own envelope" : "Use your envelope for every key and layer"))
        m_plugin.ChangeParamFromUi(kParamEnvMode, custom ? 0.0 : 1.0);
    {
        static const char* const modes[] = {"Own", "Custom"};
        const float sw = SwitchWidth(modes, 2, 0);
        ImGui::SameLine(ImGui::GetContentRegionMax().x - sw);
        Switch(kParamEnvMode, modes, 2, 0, "Own: the envelope the instrument was made with.\nCustom: yours, for every key and layer.");
        const auto scr = screen();
        const auto [p, size] = scr;
        // segment widths follow the knob positions, so every setting stays visible
        const float a = float(m_plugin.ParamValue(kParamAttack)), d = float(m_plugin.ParamValue(kParamDecay));
        const float s = float(m_plugin.ParamValue(kParamSustain)), r = float(m_plugin.ParamValue(kParamRelease));
        const float pad = 5 * m_scale;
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
        FillUnder(dl, pts, 5, yb, Col(Th().screenLine, 0.32f * alpha), Col(Th().screenLine, 0.02f));
        GlowLine(dl, pts, 5, Th().screenLine, alpha, 1.8f * m_scale);
        if (!custom)
        {
            ImGui::PushFont(m_fontSmall);
            const char* t = "The instrument's own envelope";
            const ImVec2 ts = ImGui::CalcTextSize(t);
            if (ts.x < size.x - 8 * m_scale) dl->AddText(ImVec2(p.x + (size.x - ts.x) * 0.5f, p.y + (size.y - ts.y) * 0.5f), Col(Th().screenText), t);
            ImGui::PopFont();
        }
        glass(scr);
        knobRow({{kParamAttack, "Attack", false}, {kParamDecay, "Decay", false}, {kParamSustain, "Sustain", false}, {kParamRelease, "Release", false}},
                custom, custom);
    }
    ImGui::EndChild();

    // filter
    const int ftype = int(m_plugin.ParamValue(kParamFilterType) + 0.5);
    const bool filterOn = ftype != kFilterOff;
    if (begin("##filter", "Filter", weights[2], filterOn, filterOn ? "Turn the filter off" : "Turn the filter on"))
    {
        if (filterOn) m_lastFilterType = ftype;
        m_plugin.ChangeParamFromUi(kParamFilterType, filterOn ? double(kFilterOff) : double(m_lastFilterType));
    }
    {
        static const char* const types[] = {"LP", "HP", "BP"};
        const float sw = SwitchWidth(types, 3, 0);
        ImGui::SameLine(ImGui::GetContentRegionMax().x - sw);
        Switch(kParamFilterType, types, 3, 0, nullptr, 1);
        const auto scr = screen();
        const auto [p, size] = scr;
        // response of the 2-pole filter, 20 Hz .. 20 kHz, -24 .. +24 dB
        const int shownType = filterOn ? ftype : m_lastFilterType;
        const double fc = ToUnits(kParamCutoff, m_plugin.ParamValue(kParamCutoff));
        const double res = m_plugin.ParamValue(kParamResonance);
        const double q = shownType == kFilterBandpass ? 0.4 + 14.0 * res : 0.707 * std::pow(10.0, res * 1.2);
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
            switch (shownType)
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
        const float alpha = filterOn ? 1.0f : 0.3f;
        FillUnder(dl, pts, kPoints, p.y + size.y, Col(Th().screenLine, 0.3f * alpha), Col(Th().screenLine, 0.0f));
        GlowLine(dl, pts, kPoints, Th().screenLine, alpha, 1.8f * m_scale);
        glass(scr);
        knobRow({{kParamCutoff, "Cutoff", true}, {kParamResonance, "Resonance", false}}, filterOn, filterOn);
    }
    ImGui::EndChild();

    // effects: each one is on while its mix is up; the LED turns the mix down and back up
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
        const Fx& f = fx[i];
        const float mix = float(m_plugin.ParamValue(f.mix));
        const bool on = mix > 0.0005f;
        if (begin(f.id, f.title, weights[3 + i], on, on ? "Turn it off (the mix goes to 0)" : "Turn it on (the mix comes back)"))
        {
            if (on) m_lastMix[i] = mix;
            m_plugin.ChangeParamFromUi(f.mix, on ? 0.0 : (m_lastMix[i] > 0.0005f ? double(m_lastMix[i]) : 0.3));
        }

        // a picture of what it does, like the envelope and filter screens; dim while the mix is 0
        const auto scr = screen();
        const auto [p, size] = scr;
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const float pad = 5 * m_scale;
        const float x0 = p.x + pad, w = size.x - pad * 2, yt = p.y + pad, h = size.y - pad * 2, yb = yt + h;
        const float alpha = on ? 1.0f : 0.3f;
        const float shownMix = on ? mix : (m_lastMix[i] > 0.0005f ? m_lastMix[i] : 0.3f);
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
                if (c)
                    dl->AddPolyline(pts, kPoints, Col(Th().screenLine2, alpha * 0.5f), ImDrawFlags_None, 1.4f * m_scale);
                else
                {
                    FillUnder(dl, pts, kPoints, yb + pad, Col(Th().screenLine, 0.18f * alpha), Col(Th().screenLine, 0.0f));
                    GlowLine(dl, pts, kPoints, Th().screenLine, alpha, 1.6f * m_scale);
                }
            }
        }
        else if (f.mix == kParamDelayMix)
        {
            // the note, then its repeats fading by the feedback, on a fixed 3 s scale; heights follow
            // the mix like the chain does (0: dry only, 0.5: both full, 1: repeats only)
            const float time = float(ToUnits(kParamDelayTime, m_plugin.ParamValue(kParamDelayTime)));
            const float fb = 0.9f * float(m_plugin.ParamValue(kParamDelayFeedback));
            const float dry = std::min(1.0f, 2.0f * (1.0f - shownMix)), wet = std::min(1.0f, 2.0f * shownMix);
            constexpr float kWindow = 3.0f;
            const float barW = std::max(2.0f * m_scale, w * 0.014f);
            dl->AddRectFilled(ImVec2(x0, yb - h * std::max(dry, 0.02f)), ImVec2(x0 + barW, yb), Col(Th().screenText, 0.8f * alpha), 1);
            float level = 0.85f;
            for (int n = 1; n < 160 && level > 0.02f; ++n)
            {
                const float x = x0 + w * (time * float(n) / kWindow);
                if (x > x0 + w) break;
                const float top = yb - h * std::max(level * wet, 0.02f);
                dl->AddRectFilled(ImVec2(x - 2 * m_scale, top - 2 * m_scale), ImVec2(x + barW + 2 * m_scale, yb), Col(Th().screenLine, 0.12f * alpha), 2 * m_scale);
                dl->AddRectFilledMultiColor(ImVec2(x, top), ImVec2(x + barW, yb), Col(Th().screenLine, alpha), Col(Th().screenLine, alpha),
                                            Col(Th().screenLine, 0.35f * alpha), Col(Th().screenLine, 0.35f * alpha));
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
            const ImVec4 bright = ColV(Th().screenLine2), bg = ColV(Th().screen);
            const ImVec4 dark(bg.x + (bright.x - bg.x) * 0.4f, bg.y + (bright.y - bg.y) * 0.4f, bg.z + (bright.z - bg.z) * 0.4f, 1.0f);
            const ImVec4 cv(dark.x + (bright.x - dark.x) * tone, dark.y + (bright.y - dark.y) * tone, dark.z + (bright.z - dark.z) * tone, alpha);
            const ImU32 color = ImGui::GetColorU32(cv);
            const ImU32 faded = ImGui::GetColorU32(ImVec4(cv.x, cv.y, cv.z, alpha * 0.25f));
            const float step = std::max(2.0f, 2.5f * m_scale);
            uint32_t seed = 0x9E3779B9u;
            for (float x = 0; x < w; x += step)
            {
                const float t = 3.0f * x / w;
                const float db = -60.0f * t / rt60;
                if (db < -60.0f) break;
                seed = seed * 1664525u + 1013904223u;
                const float jitter = 0.65f + 0.35f * float(seed >> 8) / float(1u << 24);
                const float level = std::max(0.02f, (1.0f + db / 60.0f) * jitter * std::min(1.0f, 2.0f * shownMix));
                dl->AddRectFilledMultiColor(ImVec2(x0 + x, yb - h * level), ImVec2(x0 + x + std::max(1.0f, m_scale), yb), color, color, faded, faded);
            }
        }
        dl->PopClipRect();
        glass(scr);
        knobRow({{f.a, f.la, false}, {f.b, f.lb, false}, {f.mix, "Mix", false}}, true, on);
        ImGui::EndChild();
    }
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

// The computer keyboard as a piano, as trackers and DAWs have it: the lower letter row from Z with
// the black keys on the home row, the upper row from Q (an octave higher) with the black keys on
// the digits. The lower row runs on into the upper row's first notes (, L . ; /); the keys show
// one letter each.
struct ComputerKey
{
    ImGuiKey key;
    int offset; ///< semitones from the lower row's C
    const char* label;
    bool shown; ///< its letter is drawn on the key
};
const ComputerKey kComputerKeys[] = {
    {ImGuiKey_Z, 0, "Z", true},       {ImGuiKey_S, 1, "S", true},           {ImGuiKey_X, 2, "X", true},
    {ImGuiKey_D, 3, "D", true},       {ImGuiKey_C, 4, "C", true},           {ImGuiKey_V, 5, "V", true},
    {ImGuiKey_G, 6, "G", true},       {ImGuiKey_B, 7, "B", true},           {ImGuiKey_H, 8, "H", true},
    {ImGuiKey_N, 9, "N", true},       {ImGuiKey_J, 10, "J", true},          {ImGuiKey_M, 11, "M", true},
    {ImGuiKey_Comma, 12, ",", false}, {ImGuiKey_L, 13, "L", false},         {ImGuiKey_Period, 14, ".", false},
    {ImGuiKey_Semicolon, 15, ";", false}, {ImGuiKey_Slash, 16, "/", false},
    {ImGuiKey_Q, 12, "Q", true},      {ImGuiKey_2, 13, "2", true},          {ImGuiKey_W, 14, "W", true},
    {ImGuiKey_3, 15, "3", true},      {ImGuiKey_E, 16, "E", true},          {ImGuiKey_R, 17, "R", true},
    {ImGuiKey_5, 18, "5", true},      {ImGuiKey_T, 19, "T", true},          {ImGuiKey_6, 20, "6", true},
    {ImGuiKey_Y, 21, "Y", true},      {ImGuiKey_7, 22, "7", true},          {ImGuiKey_U, 23, "U", true},
    {ImGuiKey_I, 24, "I", true},      {ImGuiKey_9, 25, "9", true},          {ImGuiKey_O, 26, "O", true},
    {ImGuiKey_0, 27, "0", true},      {ImGuiKey_P, 28, "P", true},          {ImGuiKey_LeftBracket, 29, "[", true},
    {ImGuiKey_Equal, 30, "=", true},  {ImGuiKey_RightBracket, 31, "]", true},
};
constexpr int kComputerOctaveMin = 0, kComputerOctaveMax = 8;
} // namespace

bool EditorUi::ComputerKeysOn() const { return m_plugin.IsStandalone() && GetSettings().computerKeys; }

void EditorUi::ReleaseComputerKeys()
{
    for (int& note : m_computerKeyNote)
    {
        if (note >= 0 && m_computerNoteHeld[size_t(note)] > 0 && --m_computerNoteHeld[size_t(note)] == 0) m_plugin.StopNoteFromUi(note);
        note = -1;
    }
}

void EditorUi::PlayComputerKeys()
{
    static_assert(std::size(kComputerKeys) <= std::tuple_size_v<decltype(m_computerKeyNote)>);
    ImGuiIO& io = ImGui::GetIO();
    // keyboard navigation would take the arrows (octave, velocity) and move a focus nobody asked for
    if (ComputerKeysOn())
        io.ConfigFlags &= ~ImGuiConfigFlags_NavEnableKeyboard;
    else
        io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    // not while typing or in a menu; with Ctrl, Alt or Cmd held the keys are shortcuts
    const bool off = !ComputerKeysOn() || io.WantTextInput || ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel);
    const bool modifiers = io.KeyCtrl || io.KeyAlt || io.KeySuper;
    if (off)
    {
        ReleaseComputerKeys();
        return;
    }
    const int base = (m_computerOctave + 1) * 12;
    for (size_t i = 0; i < std::size(kComputerKeys); ++i)
    {
        const ComputerKey& ck = kComputerKeys[i];
        int& note = m_computerKeyNote[i];
        if (note >= 0 && !ImGui::IsKeyDown(ck.key))
        {
            if (m_computerNoteHeld[size_t(note)] > 0 && --m_computerNoteHeld[size_t(note)] == 0) m_plugin.StopNoteFromUi(note);
            note = -1;
        }
        else if (note < 0 && !modifiers && ImGui::IsKeyPressed(ck.key, false))
        {
            const int n = base + ck.offset;
            if (n < 0 || n > 127) continue;
            note = n;
            if (m_computerNoteHeld[size_t(n)]++ == 0) m_plugin.PlayNoteFromUi(n, m_computerVelocity);
        }
    }
    if (modifiers) return;
    // octave (held notes end where they started) and velocity
    const int octave = std::clamp(m_computerOctave + (ImGui::IsKeyPressed(ImGuiKey_RightArrow) ? 1 : 0) - (ImGui::IsKeyPressed(ImGuiKey_LeftArrow) ? 1 : 0),
                                  kComputerOctaveMin, kComputerOctaveMax);
    if (octave != m_computerOctave)
    {
        m_computerOctave = octave;
        Settings s = GetSettings();
        s.computerKeysOctave = octave;
        SetSettings(s);
    }
    if (ImGui::IsKeyPressed(ImGuiKey_UpArrow)) m_computerVelocity = std::min(1.0f, m_computerVelocity + 0.1f);
    if (ImGui::IsKeyPressed(ImGuiKey_DownArrow)) m_computerVelocity = std::max(0.1f, m_computerVelocity - 0.1f);
}

void EditorUi::DrawKeyboard(const KeyMap* map, float height)
{
    // lines over the keys (one per sample: the keys it is stretched over, a dot on the key it was
    // recorded on), the keys, octave names under them; the rest is in the tooltips
    const float spanRowH = 8 * m_scale;
    const float stripH = spanRowH * float(std::max(1, map ? map->spanRows : 0)), stripGap = 2 * m_scale;
    const float namesH = m_fontSmall->FontSize + 2 * m_scale;
    const float statusH = m_fontSmall->FontSize + 6 * m_scale; // the status line under the names
    const float kbH = std::max(48.0f * m_scale, height - stripH - stripGap - namesH - statusH);
    // between wood or metal cheeks the keys run from cheek to cheek, over the window's side padding
    const float cheekW = skin::CheekWidth(m_scale);
    const ImVec2 winPos = ImGui::GetWindowPos(), winSize = ImGui::GetWindowSize();
    const float width = cheekW > 0 ? winSize.x - cheekW * 2 : ImGui::GetContentRegionAvail().x;
    if (cheekW > 0) ImGui::SetCursorScreenPos(ImVec2(winPos.x + cheekW, ImGui::GetCursorScreenPos().y));
    ImGui::PushClipRect(winPos, ImVec2(winPos.x + winSize.x, winPos.y + winSize.y), false);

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

    const ImVec2 s0 = ImGui::GetCursorScreenPos();
    const float stripX0 = cheekW > 0 ? s0.x + 3 * m_scale : s0.x, stripX1 = s0.x + width - (cheekW > 0 ? 3 * m_scale : 0.0f);
    ImGui::InvisibleButton("##range", ImVec2(width, stripH + stripGap));
    const bool stripHovered = ImGui::IsItemHovered();
    const ImVec2 p(s0.x, s0.y + stripH + stripGap);
    ImGui::SetCursorScreenPos(p);
    ImGui::InvisibleButton("##keyboard", ImVec2(width, kbH));
    // the button's state, read before the names strip below becomes the last item
    const bool hovered = ImGui::IsItemHovered();
    const bool activated = ImGui::IsItemActivated();
    const bool active = ImGui::IsItemActive();
    ImGui::Dummy(ImVec2(1, namesH + statusH - ImGui::GetStyle().ItemSpacing.y));
    ImDrawList* dl = ImGui::GetWindowDrawList();
    std::string status; // what the status line says about the thing under the mouse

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

    // the sample lines: |---*---| over the keys a sample plays on, the dot on the key it was
    // recorded on; amber lines over keyswitches. Each key owns the space halfway to its neighbours.
    auto centerX = [&](int k) { return keyX[size_t(k)] + (IsBlack(k) ? bw : ww) * 0.5f; };
    auto edgeL = [&](int k) { return k <= lo ? std::max(keyX[size_t(lo)], stripX0) : (centerX(k - 1) + centerX(k)) * 0.5f; };
    auto edgeR = [&](int k) { return k >= hi ? std::min(keyX[size_t(hi)] + ww, stripX1) : (centerX(k) + centerX(k + 1)) * 0.5f; };
    const KeySpan* spanUnder = nullptr;
    int switchUnder = -1;
    auto bracket = [&](float x0, float x1, float y, ImU32 c) {
        const float t = 3.0f * m_scale;
        dl->AddLine(ImVec2(x0, y), ImVec2(x1, y), c, 2.0f * m_scale);
        dl->AddLine(ImVec2(x0, y - t), ImVec2(x0, y + t), c, 2.0f * m_scale);
        dl->AddLine(ImVec2(x1, y - t), ImVec2(x1, y + t), c, 2.0f * m_scale);
    };
    const float gap = 1.5f * m_scale;
    if (map)
    {
        for (const KeySpan& s : map->spans)
        {
            if (s.hi < lo || s.lo > hi) continue;
            const int k0 = std::max(s.lo, lo), k1 = std::min(s.hi, hi);
            const float x0 = edgeL(k0) + gap, x1 = std::max(edgeR(k1) - gap, x0 + 1);
            const float y = s0.y + spanRowH * (float(s.row) + 0.5f);
            const bool over = stripHovered && mouse.x >= x0 - gap && mouse.x < x1 + gap && mouse.y >= y - spanRowH * 0.5f && mouse.y < y + spanRowH * 0.5f;
            if (over) spanUnder = &s;
            const ImU32 c = over ? Col(Th().accent) : Col(Th().textDim);
            bracket(x0, x1, y, c);
            if (s.root >= k0 && s.root <= k1) dl->AddCircleFilled(ImVec2(centerX(s.root), y), 3.0f * m_scale, over ? Col(Th().accent) : Col(Th().text));
        }
        for (int k = lo; k <= hi; ++k)
        {
            if (!map->keys[size_t(k)].keyswitch || (k > lo && map->keys[size_t(k - 1)].keyswitch)) continue;
            int e = k;
            while (e < hi && map->keys[size_t(e + 1)].keyswitch) ++e;
            const float x0 = edgeL(k) + gap, x1 = std::max(edgeR(e) - gap, x0 + 1), y = s0.y + spanRowH * 0.5f;
            bracket(x0, x1, y, Col(Th().warn));
            if (stripHovered && mouse.x >= x0 - gap && mouse.x < x1 + gap) switchUnder = k;
        }
    }
    if (stripHovered)
    {
        if (spanUnder)
        {
            const int n = spanUnder->hi - spanUnder->lo + 1;
            std::string t = spanUnder->lo == spanUnder->hi ? NoteName(spanUnder->lo) + ": one key"
                                                           : NoteName(spanUnder->lo) + " - " + NoteName(spanUnder->hi) + ": " + std::to_string(n) + " keys";
            if (spanUnder->root >= 0)
                t += std::string(n > 1 ? " play" : " plays") + " the sample recorded on " + NoteName(spanUnder->root) + " (the dot)" +
                     (n > 1 ? ", retuned for the others" : "");
            else
                t += n > 1 ? " play one sample" : " plays one sample";
            const KeyInfo& ki = map->keys[size_t(std::clamp(spanUnder->root >= 0 ? spanUnder->root : spanUnder->lo, 0, 127))];
            if (ki.velocityLayers > 1) t += ", " + std::to_string(ki.velocityLayers) + " velocity layers";
            if (ki.roundRobins > 1) t += std::string(", ") + std::to_string(ki.roundRobins) + " round robins";
            status = t;
        }
        else if (switchUnder >= 0)
            status = "Keyswitches: these keys pick which sounds play";
        else
            status = "Each line is one sample and the keys it plays on; the dot is the key it was recorded on. Amber: keyswitches.";
    }

    // colors: a normal key plays, a dark one is silent; amber = keyswitch; green = down
    auto fill = [&](int k) -> uint32_t {
        const bool black = IsBlack(k);
        if (m_plugin.KeyDown(k) || k == m_mouseKey || m_computerNoteHeld[size_t(k)] > 0) return black ? Th().keyDownBlack : Th().keyDownWhite;
        const KeyInfo* ki = map ? &map->keys[size_t(k)] : nullptr;
        if (ki && ki->keyswitch) return black ? Th().keySwitchBlack : Th().keySwitchWhite;
        if (!map || (ki && ki->regions > 0)) return black ? Th().keyBlack : Th().keyWhite;
        return black ? Th().keyBlackSilent : Th().keyWhiteSilent; // silent
    };
    const float round = 3 * m_scale;
    for (int k = lo; k <= hi; ++k)
    {
        if (IsBlack(k)) continue;
        const ImVec2 a(keyX[size_t(k)] + 0.5f, p.y), b(keyX[size_t(k)] + ww - 0.5f, p.y + kbH);
        dl->AddRectFilled(a, b, Col(fill(k)), round, ImDrawFlags_RoundCornersBottom);
        skin::KeyDepth(dl, a, b, fill(k), false, round, m_scale);
        if (hovered && under == k) dl->AddRectFilled(a, b, Col(Th().accent, 0.22f), round, ImDrawFlags_RoundCornersBottom);
    }
    for (int k = lo; k <= hi; ++k)
    {
        if (!IsBlack(k)) continue;
        const ImVec2 a(keyX[size_t(k)], p.y), b(keyX[size_t(k)] + bw, p.y + bh);
        dl->AddRectFilled(ImVec2(a.x - 1, a.y), ImVec2(b.x + 1, b.y + 1), Col(Th().bg), round, ImDrawFlags_RoundCornersBottom);
        dl->AddRectFilled(a, b, Col(fill(k)), round, ImDrawFlags_RoundCornersBottom);
        skin::KeyDepth(dl, a, b, fill(k), true, round, m_scale);
        if (hovered && under == k) dl->AddRectFilled(a, b, Col(Th().accent, 0.3f), round, ImDrawFlags_RoundCornersBottom);
    }
    skin::CheekShadows(dl, p, ImVec2(p.x + width, p.y + kbH), m_scale);
    skin::Felt(dl, p, width, m_scale);

    // the computer keyboard's letters at the bottom of the keys they play
    if (ComputerKeysOn())
    {
        ImGui::PushFont(m_fontSmall);
        const int base = (m_computerOctave + 1) * 12;
        for (const ComputerKey& ck : kComputerKeys)
        {
            const int k = base + ck.offset;
            if (!ck.shown || k < lo || k > hi) continue;
            const bool black = IsBlack(k);
            const float w = black ? bw : ww, h = black ? bh : kbH;
            const ImVec2 ts = ImGui::CalcTextSize(ck.label);
            if (ts.x > w - 2 * m_scale || ts.y > h * 0.5f) continue;
            const uint32_t f = fill(k);
            const float luma = 0.299f * float((f >> 16) & 0xFF) + 0.587f * float((f >> 8) & 0xFF) + 0.114f * float(f & 0xFF);
            dl->AddText(ImVec2(std::round(keyX[size_t(k)] + (w - ts.x) * 0.5f), std::round(p.y + h - ts.y - 4 * m_scale)),
                        luma > 128 ? IM_COL32(0, 0, 0, 120) : IM_COL32(255, 255, 255, 150), ck.label);
        }
        ImGui::PopFont();
    }

    // octave names under the C keys
    ImGui::PushFont(m_fontSmall);
    for (int k = lo; k <= hi; ++k)
        if (!IsBlack(k) && k % 12 == 0)
        {
            const std::string name = NoteName(k);
            const ImVec2 ts = ImGui::CalcTextSize(name.c_str());
            dl->AddText(ImVec2(keyX[size_t(k)] + std::max(0.0f, (ww - ts.x) * 0.5f), p.y + kbH + 1 * m_scale), Col(Th().textDim), name.c_str());
        }
    ImGui::PopFont();

    // the key under the mouse
    if (hovered && under >= 0)
    {
        status = NoteName(under) + " (key " + std::to_string(under) + ")";
        const KeyInfo* ki = map ? &map->keys[size_t(under)] : nullptr;
        if (ki)
        {
            if (!ki->label.empty()) status += ", " + ki->label;
            if (ki->keyswitch) status += ki->keyswitchLabel.empty() ? ", keyswitch" : ", keyswitch: " + ki->keyswitchLabel;
            if (ki->regions > 0)
            {
                status += ki->ownSample ? ": its own sample" : ": a neighbouring key's sample, retuned";
                if (!ki->sampleNames.empty())
                {
                    status += ", " + ki->sampleNames.front();
                    if (ki->samples > 1) status += " and " + std::to_string(ki->samples - 1) + " more";
                }
                if (ki->velocityLayers > 1) status += ", " + std::to_string(ki->velocityLayers) + " velocity layers";
                if (ki->roundRobins > 1) status += ", " + std::to_string(ki->roundRobins) + " round robins";
            }
            else if (!ki->keyswitch)
                status += ki->releaseSamples ? ": only release samples" : ": silent";
        }
    }

    // the status line: the thing under the mouse, else the samples playing, else how to play; in the
    // standalone app the computer keyboard's octave and velocity at the right
    {
        ImGui::PushFont(m_fontSmall);
        const float inset = cheekW > 0 ? 6 * m_scale : 0.0f;
        const float x0 = s0.x + inset, x1 = s0.x + width - inset;
        const float y = std::round(p.y + kbH + namesH + 2 * m_scale);
        float rightW = 0;
        if (ComputerKeysOn())
        {
            const std::string right = "Z = " + NoteName((m_computerOctave + 1) * 12) + ", velocity " + std::to_string(int(std::lround(m_computerVelocity * 127.0f)));
            rightW = ImGui::CalcTextSize(right.c_str()).x;
            dl->AddText(ImVec2(x1 - rightW, y), Col(Th().textDim), right.c_str());
        }
        bool playing = false;
        if (status.empty())
        {
            status = PlayingSamplesText();
            playing = !status.empty();
        }
        if (status.empty())
            status = ComputerKeysOn() ? "Click the keys or type the letters on them; left and right arrows change the octave, up and down the velocity."
                                      : "Click the keys to play; lower on a key plays louder.";
        const float maxW = x1 - x0 - (rightW > 0 ? rightW + 24 * m_scale : 0.0f);
        dl->AddText(ImVec2(x0, y), Col(playing ? Th().accentText : Th().textDim), Ellipsize(status, maxW).c_str());
        ImGui::PopFont();
    }

    ImGui::PopClipRect();
}

std::string EditorUi::PlayingSamplesText()
{
    // the sample files of the voices playing, newest first, each once; notes let go come after
    const SfzEngine::Info info = m_plugin.Engine().GetInfo();
    const ProgramMap* prog = info.status == SfzEngine::Status::Ready ? info.program.get() : nullptr;
    if (!prog) return {};
    if (m_statusProgram != info.program)
    {
        m_statusProgram = info.program;
        m_statusRegionById.clear();
        for (size_t i = 0; i < prog->regions.size(); ++i)
        {
            const int id = prog->regions[i].id;
            if (id < 0 || id > 1000000) continue;
            if (size_t(id) >= m_statusRegionById.size()) m_statusRegionById.resize(size_t(id) + 1, -1);
            m_statusRegionById[size_t(id)] = int(i);
        }
    }
    std::vector<PlayerPlugin::ShownVoice> voices;
    m_plugin.PlayingVoices(voices);
    if (voices.empty()) return {};
    std::stable_sort(voices.begin(), voices.end(), [](const PlayerPlugin::ShownVoice& a, const PlayerPlugin::ShownVoice& b) {
        if (a.voice.released != b.voice.released) return !a.voice.released;
        return a.started > b.started;
    });
    std::vector<std::string> names;
    for (const auto& v : voices)
    {
        const int id = v.voice.regionId;
        const int idx = id >= 0 && size_t(id) < m_statusRegionById.size() ? m_statusRegionById[size_t(id)] : -1;
        if (idx < 0 || idx >= int(prog->regions.size())) continue;
        std::string name = prog->regions[size_t(idx)].sample;
        if (const size_t slash = name.find_last_of("/\\"); slash != std::string::npos) name.erase(0, slash + 1);
        if (name.empty()) continue;
        name += " (" + NoteName(std::clamp(v.voice.note, 0, 127)) + (v.edited ? ", edited" : "") + ")";
        if (std::find(names.begin(), names.end(), name) == names.end()) names.push_back(std::move(name));
    }
    if (names.empty()) return {};
    std::string t = "Playing: ";
    for (size_t i = 0; i < names.size(); ++i) t += (i ? ", " : "") + names[i];
    return t;
}

// ---- the instrument's display ---------------------------------------------------------------------

float EditorUi::Link(ImDrawList* dl, ImVec2 pos, const std::string& text, const std::string& url, uint32_t rgb, const char* id)
{
    const ImVec2 ts = ImGui::CalcTextSize(text.c_str());
    if (url.empty())
    {
        dl->AddText(pos, Col(rgb), text.c_str());
        return ts.x;
    }
    ImGui::SetCursorScreenPos(pos);
    ImGui::InvisibleButton(id, ImVec2(std::max(ts.x, 1.0f), ts.y));
    const bool hot = ImGui::IsItemHovered();
    if (ImGui::IsItemClicked()) m_openUrl = url;
    dl->AddText(pos, Col(rgb, hot ? 1.0f : 0.92f), text.c_str());
    // links are underlined faintly, fully on hover
    dl->AddLine(ImVec2(pos.x, pos.y + ts.y), ImVec2(pos.x + ts.x, pos.y + ts.y), Col(rgb, hot ? 0.9f : 0.3f), 1.0f);
    if (hot)
    {
        ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        ImGui::SetTooltip("%s", url.c_str());
    }
    return ts.x;
}

void EditorUi::DrawInstrumentDisplay(const SfzEngine::Info& info, const std::string& assetId, const std::optional<samplecloud::Asset>& asset, ImVec2 a,
                                     ImVec2 b)
{
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float rounding = 3 * m_scale;
    skin::ScreenBack(dl, a, b, rounding, m_scale);
    const bool loaded = !info.path.empty();
    if (m_artShown && m_artColor >= 0)
    {
        // the cover's color glows in from the left
        const uint32_t c = uint32_t(m_artColor);
        const float w = (b.x - a.x) * 0.55f;
        dl->AddRectFilledMultiColor(ImVec2(a.x + 1, a.y + 1), ImVec2(a.x + w, b.y - 1), Col(c, 0.30f), Col(c, 0.0f), Col(c, 0.0f), Col(c, 0.30f));
    }

    // arrows at both ends step through the instruments on disk
    const float arrowW = 24 * m_scale;
    const size_t programs = m_scan.Count();
    const bool canStep = programs > 1 || (programs == 1 && !loaded);
    auto arrow = [&](const char* id, float x, int dir) {
        ImGui::SetCursorScreenPos(ImVec2(x, a.y));
        ImGui::BeginDisabled(!canStep);
        ImGui::InvisibleButton(id, ImVec2(arrowW, b.y - a.y));
        ImGui::EndDisabled();
        const bool hot = ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled) && canStep;
        if (ImGui::IsItemClicked()) StepProgram(dir);
        if (hot)
        {
            dl->AddRectFilled(ImVec2(x, a.y), ImVec2(x + arrowW, b.y), Col(Th().screenLine, 0.08f), dir < 0 ? rounding : 0.0f,
                              dir < 0 ? ImDrawFlags_RoundCornersLeft : ImDrawFlags_RoundCornersRight);
            ImGui::SetTooltip(dir < 0 ? "Previous instrument on disk" : "Next instrument on disk");
        }
        Arrow(dl, ImVec2(x + arrowW * 0.5f, (a.y + b.y) * 0.5f), 9 * m_scale, dir, Col(hot ? Th().screenLine : Th().screenText, canStep ? 1.0f : 0.35f));
        const float lx = dir < 0 ? x + arrowW : x;
        dl->AddLine(ImVec2(lx, a.y + 6 * m_scale), ImVec2(lx, b.y - 6 * m_scale), Col(Th().screenGrid));
    };
    arrow("##prev", a.x, -1);
    arrow("##next", b.x - arrowW, 1);

    const ImVec2 ia(a.x + arrowW, a.y), ib(b.x - arrowW, b.y);
    dl->PushClipRect(ia, ib, true);
    const float padY = 6 * m_scale;
    const float cx = (ia.x + ib.x) * 0.5f;
    float y = a.y + padY;

    // the state lamp at the top right, the voices playing under it
    std::string state;
    uint32_t stateColor = Th().screenText;
    switch (info.status)
    {
    case SfzEngine::Status::Loading: state = "LOADING"; stateColor = Th().warn; break;
    case SfzEngine::Status::Ready: state = "READY"; stateColor = Th().ok; break;
    case SfzEngine::Status::Failed: state = "FAILED"; stateColor = Th().error; break;
    case SfzEngine::Status::Empty: break;
    }
    const std::string voices = std::to_string(m_plugin.Engine().activeVoices.load(std::memory_order_relaxed)) + " voices";
    ImGui::PushFont(m_fontSmall);
    const float sideW = std::max(state.empty() ? 0.0f : CapsWidth(m_fontLabel, state, Tracking() * 0.6f) + 14 * m_scale, ImGui::CalcTextSize(voices.c_str()).x) +
                        10 * m_scale;
    ImGui::PopFont();
    const float maxW = (ib.x - ia.x) - sideW * 2;
    if (!state.empty())
    {
        const float sw = CapsWidth(m_fontLabel, state, Tracking() * 0.6f);
        const ImVec2 sp(ib.x - 8 * m_scale - sw, y + 2 * m_scale);
        const float r = 2.8f * m_scale;
        const ImVec2 lc(sp.x - r - 5 * m_scale, sp.y + m_fontLabel->FontSize * 0.5f);
        dl->AddCircleFilled(lc, r * 2.2f, Col(stateColor, 0.18f));
        dl->AddCircleFilled(lc, r, Col(stateColor));
        Caps(dl, m_fontLabel, sp, state, Col(stateColor), Tracking() * 0.6f);
    }
    if (loaded)
    {
        ImGui::PushFont(m_fontSmall);
        const ImVec2 vs = ImGui::CalcTextSize(voices.c_str());
        dl->AddText(ImVec2(ib.x - 8 * m_scale - vs.x, b.y - padY - vs.y), Col(Th().screenText), voices.c_str());
        ImGui::PopFont();
    }

    // line 1: the name, centered; a click lists the instruments on disk
    const std::string name = asset && !asset->title.empty() ? asset->title : (loaded ? FileNameOf(info.path) : std::string("No instrument"));
    ImGui::PushFont(m_fontTitle);
    const std::string shownName = Ellipsize(name, maxW);
    const ImVec2 ns = ImGui::CalcTextSize(shownName.c_str());
    const ImVec2 np(std::round(cx - ns.x * 0.5f), y);
    ImGui::SetCursorScreenPos(np);
    ImGui::InvisibleButton("##name", ImVec2(std::max(1.0f, ns.x + 14 * m_scale), ns.y));
    const bool nameHot = ImGui::IsItemHovered();
    if (ImGui::IsItemClicked()) ImGui::OpenPopup("##programs");
    if (nameHot) ImGui::SetTooltip("%s\nClick for the instruments on disk", loaded ? info.path.c_str() : "Nothing loaded");
    dl->AddText(np, Col(Th().screenLine), shownName.c_str());
    // a small caret after it says it opens a list
    const float cs = 4 * m_scale;
    const ImVec2 cc(np.x + ns.x + 8 * m_scale, np.y + ns.y * 0.55f);
    dl->AddTriangleFilled(ImVec2(cc.x - cs, cc.y - cs * 0.5f), ImVec2(cc.x + cs, cc.y - cs * 0.5f), ImVec2(cc.x, cc.y + cs * 0.6f),
                          Col(nameHot ? Th().screenLine : Th().screenText, 0.9f));
    const float titleH = ImGui::GetFontSize();
    ImGui::PopFont();
    y += titleH + 4 * m_scale;

    ImGui::PushFont(m_fontSmall);
    const float lineH = ImGui::GetFontSize() + 4 * m_scale;
    const uint32_t textCol = Th().screenText, linkCol = ScreenLinkColor();

    // a centered line of pieces, some of them links; pieces that do not fit are left out
    struct Piece
    {
        std::string text;
        std::string url;
        uint32_t rgb;
        const char* id;
        std::string tooltip;
    };
    auto drawLine = [&](const std::vector<Piece>& pieces) {
        std::vector<float> widths;
        float total = 0;
        size_t count = 0;
        for (const Piece& pc : pieces)
        {
            const float w = ImGui::CalcTextSize(pc.text.c_str()).x;
            if (total + w > maxW) break;
            widths.push_back(w);
            total += w;
            ++count;
        }
        // a separator left at the end is dropped
        while (count > 0 && pieces[count - 1].url.empty() && pieces[count - 1].tooltip.empty() && pieces[count - 1].text.find_first_not_of(" \xC2\xB7") == std::string::npos)
            total -= widths[--count];
        float x = std::round(cx - total * 0.5f);
        for (size_t i = 0; i < count; ++i)
        {
            const Piece& pc = pieces[i];
            if (!pc.url.empty())
                Link(dl, ImVec2(x, y), pc.text, pc.url, pc.rgb, pc.id);
            else
            {
                dl->AddText(ImVec2(x, y), Col(pc.rgb), pc.text.c_str());
                if (!pc.tooltip.empty())
                {
                    ImGui::SetCursorScreenPos(ImVec2(x, y));
                    ImGui::InvisibleButton(pc.id, ImVec2(std::max(1.0f, widths[i]), ImGui::GetFontSize()));
                    if (ImGui::IsItemHovered())
                    {
                        ImGui::PushTextWrapPos(ImGui::GetFontSize() * 30);
                        ImGui::SetTooltip("%s", pc.tooltip.c_str());
                        ImGui::PopTextWrapPos();
                    }
                }
            }
            x += widths[i];
        }
        y += lineH;
    };

    // line 2: who made it and under what terms, with links to them
    const std::string sep = "  \xC2\xB7  ";
    std::vector<Piece> credits;
    if (!m_plugin.StartupNote().empty())
        credits.push_back({Ellipsize(m_plugin.StartupNote(), maxW), {}, Th().warn, nullptr, {}});
    else if (!loaded)
        credits.push_back({"Open an .sfz file, drop one on the window, or pick one on the Browse page", {}, textCol, nullptr, {}});
    else if (info.status == SfzEngine::Status::Failed)
        credits.push_back({Ellipsize(info.error + (assetId.empty() ? std::string() : " - not in this library yet? Download it again."), maxW), {}, Th().error, nullptr, {}});
    else if (asset)
    {
        const std::string by = !asset->author.empty() ? asset->author : asset->publisherName;
        if (!by.empty())
        {
            credits.push_back({"by ", {}, textCol, nullptr, {}});
            credits.push_back({by, asset->authorUrl, linkCol, "##author", {}});
        }
        if (asset->pack)
        {
            if (!credits.empty()) credits.push_back({sep, {}, textCol, nullptr, {}});
            credits.push_back({"from ", {}, textCol, nullptr, {}});
            credits.push_back({asset->pack->title, asset->pack->sourceUrl, linkCol, "##pack", {}});
        }
        if (asset->license)
        {
            if (!credits.empty()) credits.push_back({sep, {}, textCol, nullptr, {}});
            credits.push_back({asset->license->title, asset->license->url, linkCol, "##license", {}});
            if (asset->license->attributionRequired) credits.push_back({", credit required", {}, textCol, nullptr, {}});
        }
        if (!credits.empty()) credits.push_back({sep, {}, textCol, nullptr, {}});
        credits.push_back({"sample.cloud page", CloudSession::AssetPageUrl(assetId), linkCol, "##page", {}});
    }
    else if (!assetId.empty())
        credits.push_back({"sample.cloud page", CloudSession::AssetPageUrl(assetId), linkCol, "##page", {}});
    else
        credits.push_back({Ellipsize(info.path, maxW), {}, textCol, nullptr, {}});
    drawLine(credits);

    // line 3: the numbers
    if (info.status == SfzEngine::Status::Ready)
    {
        std::vector<Piece> parts;
        auto add = [&](const std::string& t, uint32_t rgb, const char* id = nullptr, const std::string& tip = {}) {
            if (!parts.empty()) parts.push_back({sep, {}, textCol, nullptr, {}});
            parts.push_back({t, {}, rgb, id, tip});
        };
        add(std::to_string(info.regions) + " regions", textCol);
        if (info.sampleFiles > 0)
        {
            std::string files = std::to_string(info.sampleFiles) + (info.sampleFiles == 1 ? " sample" : " samples");
            if (info.sampleBytes > 0) files += ", " + FormatSize(info.sampleBytes);
            if (!info.sampleFormats.empty()) files += " " + info.sampleFormats;
            add(files, textCol);
        }
        if (info.missingSampleFiles > 0) add(std::to_string(info.missingSampleFiles) + " missing", Th().error);
        if (const KeyMap* map = info.keyMap.get(); map && !map->Empty())
        {
            int playing = 0, rr = 0;
            for (const KeyInfo& k : map->keys)
            {
                if (k.regions > 0) playing++;
                rr = std::max(rr, k.roundRobins);
            }
            add(NoteName(map->lowest) + "-" + NoteName(map->highest) + ", " + std::to_string(playing) + " keys", textCol);
            if (map->maxLayers > 1) add(std::to_string(map->maxLayers) + " velocity layers", textCol);
            if (rr > 1) add(std::to_string(rr) + " round robins", textCol);
        }
        if (asset && asset->downloadSizeBytes > 0 && info.sampleBytes <= 0) add(FormatSize(asset->downloadSizeBytes) + " download", textCol);
        if (!info.unknownOpcodes.empty())
        {
            std::string opcodes;
            for (size_t k = 0; k < info.unknownOpcodes.size(); ++k) opcodes += (k ? ", " : "") + info.unknownOpcodes[k];
            add(std::to_string(info.unknownOpcodes.size()) + " unsupported opcodes", Th().warn, "##opcodes", "Opcodes this player ignores:\n" + opcodes);
        }
        drawLine(parts);
    }
    else if (info.status == SfzEngine::Status::Loading)
        drawLine({{"Reading the file and its samples...", {}, textCol, nullptr, {}}});
    ImGui::PopFont();
    dl->PopClipRect();
    skin::ScreenGlass(dl, a, b, rounding, m_scale);
    if (!Th().skeuo) dl->AddRect(a, b, Col(Th().border), rounding);

    // the list under the name
    ImGui::SetNextWindowPos(ImVec2(cx, b.y + 2 * m_scale), ImGuiCond_Appearing, ImVec2(0.5f, 0.0f));
    if (ImGui::BeginPopup("##programs"))
    {
        const std::vector<LocalScan::Item> items = m_scan.Items();
        const std::string key = PathKey(m_plugin.Engine().RequestedPath());
        ImGui::PushFont(m_fontSmall);
        ImGui::TextDisabled(m_scan.Scanning() ? "Instruments on disk (still looking...)" : "Instruments on disk");
        ImGui::PopFont();
        const float listH = std::min(float(items.size()) * ImGui::GetTextLineHeightWithSpacing() + 8 * m_scale, 320.0f * m_scale);
        ImGui::BeginChild("##programList", ImVec2(420 * m_scale, std::max(listH, ImGui::GetTextLineHeightWithSpacing() * 2)), ImGuiChildFlags_Borders);
        if (items.empty()) ImGui::TextDisabled("None found. Add folders in the settings.");
        for (const LocalScan::Item& item : items)
        {
            const bool current = PathKey(item.path) == key;
            // the folder, without the library's "Sounds"; the name alone where the folder says it
            std::string folder = item.folder == "." ? std::string() : item.folder;
            std::replace(folder.begin(), folder.end(), '\\', '/');
            if (folder == "Sounds") folder.clear();
            if (folder.rfind("Sounds/", 0) == 0) folder = folder.substr(7);
            const size_t cut = folder.find_last_of('/');
            const std::string last = cut == std::string::npos ? folder : folder.substr(cut + 1);
            const std::string shown = folder.empty() ? item.name : (PathKey(last) == PathKey(item.name) ? folder : folder + "  /  " + item.name);
            const std::string label = shown + "##" + item.path;
            if (ImGui::Selectable(label.c_str(), current))
            {
                LoadProgram(item.path);
                ImGui::CloseCurrentPopup();
            }
            if (current && ImGui::IsWindowAppearing()) ImGui::SetScrollHereY(0.5f);
        }
        ImGui::EndChild();
        if (Button("Browse..."))
        {
            m_tab = Tab::Cloud;
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
}

// ---- output: pan, volume fader, meter ------------------------------------------------------------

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

void EditorUi::DrawMasterFader(ImVec2 p, float w, float h)
{
    // the level meter (L over R) on top, the fader under it on the same scale, the clip lamp at the end
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float capW = 10 * m_scale, capH = 15 * m_scale;
    const float lampW = 5 * m_scale;
    const float x0 = p.x + capW * 0.5f, x1 = p.x + w - lampW - 4 * m_scale - capW * 0.5f;
    const float travel = x1 - x0;
    auto xOf = [&](float db) { return x0 + travel * PosOfDb(db); };
    const float barH = 3 * m_scale, barGap = 2 * m_scale;
    const float blockH = barH * 2 + barGap + 3 * m_scale + capH;
    const float top = std::round(p.y + (h - blockH) * 0.5f);
    const float meterY[2] = {top, top + barH + barGap};
    const float trackCy = top + barH * 2 + barGap + 3 * m_scale + capH * 0.5f;

    // fader
    ImGui::SetCursorScreenPos(ImVec2(p.x, trackCy - capH * 0.5f));
    ImGui::InvisibleButton("##volumeFader", ImVec2(x1 + capW * 0.5f - p.x, capH));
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
        if (std::fabs(io.MousePos.x - (x0 + travel * pos)) > capW * 0.7f)
        {
            pos = std::clamp((io.MousePos.x - x0) / travel, 0.0f, 1.0f);
            m_plugin.SetParamFromUi(kParamVolume, DbOfPos(pos));
        }
    }
    else if (active && io.MouseDelta.x != 0.0f)
    {
        pos = std::clamp(pos + io.MouseDelta.x / (travel * (io.KeyShift ? 8.0f : 1.0f)), 0.0f, 1.0f);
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
    if (m_plugin.MidiLearnParam() == kParamVolume)
    {
        if (hovered) ImGui::SetTooltip("Volume: move a knob or fader on your MIDI controller\nRight-click to cancel");
    }
    else if (hovered && !active)
    {
        const int cc = m_plugin.CcOfParam(kParamVolume);
        ImGui::SetTooltip("Volume: %s%s\nDrag (Shift: finer), wheel, double-click: 0 dB\nRight-click: MIDI learn, reset", FormatParam(kParamVolume, value).c_str(),
                          cc >= 0 ? ("\nMIDI CC " + std::to_string(cc)).c_str() : "");
    }
    ParamMenuOn(kParamVolume, 3 * m_scale);

    // meter: green to -12 dB, amber to 0 dB, red above; a held peak
    ImGui::SetCursorScreenPos(ImVec2(p.x, top));
    ImGui::InvisibleButton("##meter", ImVec2(w, barH * 2 + barGap));
    if (ImGui::IsItemClicked()) m_clipped = false;
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Output level: L %s, R %s (peak)%s", m_holdDb[0] > -89 ? (std::to_string(int(std::round(m_holdDb[0]))) + " dB").c_str() : "-inf",
                          m_holdDb[1] > -89 ? (std::to_string(int(std::round(m_holdDb[1]))) + " dB").c_str() : "-inf",
                          m_clipped ? "\nIt went over 0 dB: turn the volume down. Click to clear." : "");
    for (int c = 0; c < 2; ++c)
    {
        const float y0 = meterY[c], y1 = y0 + barH;
        dl->AddRectFilled(ImVec2(x0, y0), ImVec2(x1, y1), Col(Th().screen), 1);
        const float level = m_meterDb[c] > -60.0f ? xOf(m_meterDb[c]) : x0 - 1;
        if (Th().skeuo && Th().ledMeter)
        {
            // LED segments from the left, each lit in its zone's color when the level reaches it
            const float seg = 3 * m_scale, segGap = std::max(1.0f, 1.0f * m_scale);
            for (float sx = x0 + 1; sx + seg < x1; sx += seg + segGap)
            {
                const float mid = sx + seg * 0.5f;
                const uint32_t zone = mid > xOf(0.0f) ? Th().error : mid > xOf(-12.0f) ? Th().warn : Th().ok;
                dl->AddRectFilled(ImVec2(sx, y0), ImVec2(sx + seg, y1), Col(zone, mid <= level ? 1.0f : 0.13f));
            }
        }
        else if (level > x0)
        {
            const float xg = std::min(level, xOf(-12.0f)), xa = std::min(level, xOf(0.0f));
            dl->AddRectFilled(ImVec2(x0, y0), ImVec2(xg, y1), Col(Th().ok));
            if (xa > xg) dl->AddRectFilled(ImVec2(xg, y0), ImVec2(xa, y1), Col(Th().warn));
            if (level > xa) dl->AddRectFilled(ImVec2(xa, y0), ImVec2(level, y1), Col(Th().error));
        }
        if (m_holdDb[c] > -60.0f)
        {
            const float hx = xOf(m_holdDb[c]);
            dl->AddRectFilled(ImVec2(hx - 1.5f * m_scale, y0), ImVec2(hx, y1), Col(m_holdDb[c] > 0 ? Th().error : Th().screenLine2, 0.9f));
        }
    }
    dl->AddRectFilled(ImVec2(p.x + w - lampW, meterY[0]), ImVec2(p.x + w, meterY[1] + barH), m_clipped ? Col(Th().error) : Col(Th().screen), 1);

    // the fader's track: ticks at -24, -12 and 0 dB, the travel filled up to the cap, the cap
    for (float db : {-24.0f, -12.0f, 0.0f, 6.0f})
    {
        const float x = std::round(xOf(db)) + 0.5f;
        dl->AddLine(ImVec2(x, trackCy + 3.5f * m_scale), ImVec2(x, trackCy + capH * 0.5f), Col(Th().textDim, db == 0.0f ? 0.9f : 0.45f));
    }
    const float capX = x0 + travel * pos;
    dl->AddRectFilled(ImVec2(x0, trackCy - 2 * m_scale), ImVec2(x1, trackCy + 2 * m_scale), Col(Th().screen), 2 * m_scale);
    dl->AddRectFilled(ImVec2(x0, trackCy - 2 * m_scale), ImVec2(capX, trackCy + 2 * m_scale), Col(Th().textDim, 0.75f), 2 * m_scale);
    skin::FaderCap(dl, ImVec2(capX - capW * 0.5f, trackCy - capH * 0.5f), ImVec2(capX + capW * 0.5f, trackCy + capH * 0.5f), hovered, active, m_scale);
}

void EditorUi::DrawVolumeValue(ImVec2 p, float w, float h)
{
    // the value: drag sideways, or Ctrl+click / double-click to type it
    ImGui::PushFont(m_fontSmall);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(4 * m_scale, 3 * m_scale));
    ImGui::SetCursorScreenPos(ImVec2(p.x, p.y + (h - ImGui::GetFrameHeight()) * 0.5f));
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
    ImGui::PopStyleVar();
    ImGui::PopFont();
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
        if (selected) ImGui::PushStyleColor(ImGuiCol_Text, ColV(Th().accentText));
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
            if (Button("Cancel")) m_actions.push_back([cloud] { cloud->CancelInstall(); });
        }
        else if (!v.installMessage.empty())
        {
            ImGui::AlignTextToFramePadding();
            ImGui::PushStyleColor(ImGuiCol_Text, ColV(v.installFailed ? Th().error : Th().textDim));
            ImGui::TextWrapped("%s", v.installMessage.c_str());
            ImGui::PopStyleColor();
            ImGui::SameLine();
            if (SmallButton("OK##clearInstall")) m_actions.push_back([cloud] { cloud->ClearInstallMessage(); });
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
            static const char* const modes[] = {"Catalog", "My library", "On disk", "Generate"};
            ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(2 * m_scale, st.ItemSpacing.y));
            for (int i = 0; i < 4; ++i)
            {
                if (i) ImGui::SameLine();
                const bool on = int(m_cloudMode) == i;
                if (on)
                {
                    ImGui::PushStyleColor(ImGuiCol_Button, ColV(Th().accentFill));
                    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ColV(Th().accentFillHover));
                    ImGui::PushStyleColor(ImGuiCol_Text, ColV(Th().accentText));
                }
                if (Button(modes[i])) m_cloudMode = CloudMode(i);
                if (on) ImGui::PopStyleColor(3);
                if (i == 3 && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort))
                    ImGui::SetTooltip("Make new sounds from a description with sample.cloud's open models");
            }
            ImGui::PopStyleVar();
        }
        ImGui::SameLine();
        if (m_cloudMode == CloudMode::Catalog)
        {
            // the search starts where the results start, over the column right of the categories
            const float lineW = ImGui::GetContentRegionMax().x - ImGui::GetWindowContentRegionMin().x;
            const float resultsX = ImGui::GetWindowContentRegionMin().x + CategoryTreeWidth(lineW, m_scale) + st.ItemSpacing.x;
            if (ImGui::GetCursorPosX() < resultsX) ImGui::SetCursorPosX(resultsX);
            const float searchBtnW = buttonW("Search");
            ImGui::SetNextItemWidth(std::max(80.0f * m_scale, ImGui::GetContentRegionAvail().x - searchBtnW - accountW - st.ItemSpacing.x * 3));
            const bool enter = ImGui::InputTextWithHint("##search", "Search instruments: piano, strings, 808...", m_search, sizeof m_search,
                                                        ImGuiInputTextFlags_EnterReturnsTrue);
            ImGui::SameLine();
            if (Button("Search") || enter) StartSearch();
            if (!m_initialSearch && !v.searched && !v.searching)
            {
                m_initialSearch = true;
                StartSearch();
            }
        }
        else if (m_cloudMode == CloudMode::Disk)
        {
            // filters as you type; Rescan looks at the folders again
            const float rescanW = buttonW("Rescan");
            ImGui::SetNextItemWidth(std::max(80.0f * m_scale, ImGui::GetContentRegionAvail().x - rescanW - accountW - st.ItemSpacing.x * 3));
            ImGui::InputTextWithHint("##diskFilter", "Filter instruments on this computer...", m_diskFilter, sizeof m_diskFilter);
            ImGui::SameLine();
            ImGui::BeginDisabled(m_scan.Scanning());
            if (Button("Rescan")) m_scan.Start(DiskRoots());
            ImGui::EndDisabled();
        }
        else if (m_cloudMode == CloudMode::Library && signedIn && !v.libraryLoaded && !v.libraryLoading && v.libraryError.empty())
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
            if (Button("Cancel sign-in")) m_actions.push_back([cp] { cp->CancelSignIn(); });
            break;
        case CloudSession::Account::SignedIn:
            if (Button(userLabel.c_str())) ImGui::OpenPopup("##account");
            {
                // a small down arrow in the button's right padding: it opens a menu
                const ImVec2 r = ImGui::GetItemRectMax();
                const float a = 4 * m_scale, cx = r.x - st.FramePadding.x - a, cy = (ImGui::GetItemRectMin().y + r.y) * 0.5f;
                ImGui::GetWindowDrawList()->AddTriangleFilled(ImVec2(cx - a, cy - a * 0.5f), ImVec2(cx + a, cy - a * 0.5f), ImVec2(cx, cy + a * 0.6f),
                                                              Col(Th().textDim));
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
                ImGui::TextColored(ColV(Th().accentText), "%s", v.userCode.c_str());
                ImGui::PopFont();
                ImGui::SameLine();
                if (Button("Open page"))
                {
                    const std::string url = v.verificationUrl;
                    m_actions.push_back([url] { platform::OpenUrl(url.c_str()); });
                }
                ImGui::SameLine();
                if (Button("Copy code")) ImGui::SetClipboardText(v.userCode.c_str());
            }
        }
        if (!v.accountMessage.empty())
        {
            ImGui::PushFont(m_fontSmall);
            ImGui::TextColored(ColV(Th().warn), "%s", v.accountMessage.c_str());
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

        if (m_cloudMode == CloudMode::Disk)
            DrawDisk(v, statusH);
        else if (m_cloudMode == CloudMode::Generate)
            DrawGenerate(v, cp, statusH);
        else if (m_cloudMode == CloudMode::Catalog)
        {
            // categories on the left, like the web keyboard's browser
            const float treeW = CategoryTreeWidth(ImGui::GetContentRegionAvail().x, m_scale);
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
                if (SmallButton("Clear filters"))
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
                        if (!a.attribution.empty()) ImGui::TextColored(ColV(Th().warn), "Credit: %s", a.attribution.c_str());
                        ImGui::PopTextWrapPos();
                        ImGui::EndTooltip();
                    }
                    if (IsDraft(a))
                    {
                        // a small amber tag after the title
                        const float padX = 3 * m_scale;
                        ImGui::SameLine(0, ImGui::GetStyle().ItemSpacing.x + padX);
                        ImGui::PushFont(m_fontSmall);
                        ImGui::TextColored(ColV(Th().warn), "Draft");
                        ImGui::PopFont();
                        const ImVec2 r0 = ImGui::GetItemRectMin(), r1 = ImGui::GetItemRectMax();
                        ImGui::GetWindowDrawList()->AddRect(ImVec2(r0.x - padX, r0.y), ImVec2(r1.x + padX, r1.y), Col(Th().warn), 3 * m_scale);
                        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) ImGui::SetTooltip("Not published yet: only staff see it");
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
                        ImGui::TextColored(ColV(Th().ok), "Loaded");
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
                    if (Button("More results"))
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
                    ImGui::TextColored(ColV(Th().ok), "Loaded");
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
            if (!v.libraryError.empty()) ImGui::TextColored(ColV(Th().error), "%s", v.libraryError.c_str());
            if (v.libraryLoaded && v.library.empty()) ImGui::TextDisabled("Nothing here yet: load a program from the catalog.");
        }
        if (m_cloudMode == CloudMode::Catalog)
        {
            if (!v.searchError.empty()) ImGui::TextColored(ColV(Th().error), "%s", v.searchError.c_str());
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
            if (Button("Read the terms"))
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
            if (Button("Cancel##terms") || ImGui::IsKeyPressed(ImGuiKey_Escape))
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
            if (Button("Close##programs") || ImGui::IsKeyPressed(ImGuiKey_Escape))
            {
                m_actions.push_back([cp] { cp->ClearPackPrograms(); });
                ImGui::CloseCurrentPopup();
            }
            ImGui::EndPopup();
        }
    });
    DrawInstallStatus();
}

namespace
{
const char* const kTonics[] = {"C", "C#", "D", "Eb", "E", "F", "F#", "G", "Ab", "A", "Bb", "B"};
const char* const kMeters[] = {"Any", "2/4", "3/4", "4/4", "6/8"};
const char* const kMeterValues[] = {"", "2", "3", "4", "6"};

std::string Trimmed(const char* s)
{
    std::string t = s;
    const size_t a = t.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return {};
    return t.substr(a, t.find_last_not_of(" \t\r\n") - a + 1);
}

std::string FormatSeconds(double s)
{
    char buf[32];
    std::snprintf(buf, sizeof buf, s < 10 ? "%.1f s" : "%.0f s", s);
    return buf;
}

/// A hint drawn in an empty multi-line text field (ImGui has hints only for one-line fields).
void MultilineHint(const char* text, const char* hint)
{
    if (text[0] || ImGui::IsItemActive()) return;
    const ImVec2 p = ImGui::GetItemRectMin();
    const ImGuiStyle& st = ImGui::GetStyle();
    ImGui::GetWindowDrawList()->AddText(nullptr, 0, ImVec2(p.x + st.FramePadding.x, p.y + st.FramePadding.y), ImGui::GetColorU32(ImGuiCol_TextDisabled), hint,
                                        nullptr, ImGui::GetItemRectSize().x - st.FramePadding.x * 2);
}
} // namespace

void EditorUi::DrawGenerate(const CloudSession::View& v, CloudSession* cp, float bottomH)
{
    const bool signedIn = v.account == CloudSession::Account::SignedIn;
    if (v.genModels.empty() && !v.genModelsLoading && v.genModelsError.empty()) m_actions.push_back([cp] { cp->LoadGenerationModels(); });
    if (signedIn && !v.genNeedsScope && !v.genListLoaded && !v.genListLoading) m_actions.push_back([cp] { cp->LoadGenerations(); });

    const ImGuiStyle& st = ImGui::GetStyle();
    const float formW = std::clamp(ImGui::GetContentRegionAvail().x * 0.42f, 280.0f * m_scale, 460.0f * m_scale);

    // --- the request ---
    ImGui::BeginChild("##genForm", ImVec2(formW, -bottomH), ImGuiChildFlags_Borders);
    const samplecloud::GenerationModel* model = nullptr;
    for (const auto& m : v.genModels)
        if (m.id == m_genModel) model = &m;
    if (!model && !v.genModels.empty())
    {
        model = &v.genModels.front();
        m_genModel = model->id;
        m_genSeconds = float(model->defaultSeconds);
    }
    const float labelW = 72 * m_scale;
    auto label = [&](const char* text) {
        ImGui::AlignTextToFramePadding();
        ImGui::TextDisabled("%s", text);
        ImGui::SameLine(labelW);
        ImGui::SetNextItemWidth(-FLT_MIN);
    };

    if (!model)
    {
        if (v.genModelsLoading)
            ImGui::TextDisabled("Loading the models...");
        else if (!v.genModelsError.empty())
        {
            ImGui::PushTextWrapPos(0);
            ImGui::TextColored(ColV(Th().error), "%s", v.genModelsError.c_str());
            ImGui::PopTextWrapPos();
            if (Button("Try again")) m_actions.push_back([cp] { cp->LoadGenerationModels(); });
        }
        else
            ImGui::TextDisabled("Sound generation is not available right now.");
    }
    else
    {
        // what to make: the model by what it is for, with its description and license
        label("Sound");
        if (ImGui::BeginCombo("##genModel", model->label.c_str()))
        {
            for (const auto& m : v.genModels)
            {
                if (ImGui::Selectable((m.label + "##" + m.id).c_str(), m.id == model->id) && m.id != model->id)
                {
                    m_genModel = m.id;
                    m_genSeconds = float(m.defaultSeconds);
                }
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort) && !m.description.empty()) ImGui::SetTooltip("%s", m.description.c_str());
            }
            ImGui::EndCombo();
        }
        ImGui::PushFont(m_fontSmall);
        ImGui::PushTextWrapPos(0);
        if (!model->description.empty()) ImGui::TextDisabled("%s", model->description.c_str());
        ImGui::TextDisabled("%s, %s. %s", model->name.c_str(), model->licenseName.c_str(), model->licenseNote.c_str());
        ImGui::PopTextWrapPos();
        if (!model->licenseUrl.empty())
        {
            if (SmallButton("Model license"))
            {
                const std::string url = model->licenseUrl;
                m_actions.push_back([url] { platform::OpenUrl(url.c_str()); });
            }
        }
        ImGui::PopFont();
        ImGui::Spacing();

        // the description
        ImGui::TextDisabled("Describe the sound, in English");
        ImGui::InputTextMultiline("##genPrompt", m_genPrompt, sizeof m_genPrompt, ImVec2(-FLT_MIN, ImGui::GetTextLineHeight() * 3 + st.FramePadding.y * 2));
        MultilineHint(m_genPrompt, model->examples.empty() ? "What should it sound like?" : model->examples[0].c_str());
        if (!model->examples.empty())
        {
            ImGui::PushFont(m_fontSmall);
            ImGui::TextDisabled("Ideas:");
            for (size_t i = 0; i < model->examples.size(); ++i)
            {
                ImGui::PushID(int(i));
                ImGui::SameLine();
                // an idea that does not fit goes to the next line
                if (ImGui::GetCursorPosX() + ImGui::CalcTextSize(model->examples[i].c_str()).x + st.FramePadding.x * 2 > ImGui::GetContentRegionMax().x)
                    ImGui::NewLine();
                if (SmallButton(model->examples[i].c_str()))
                    std::snprintf(m_genPrompt, sizeof m_genPrompt, "%s", model->examples[i].c_str());
                ImGui::PopID();
            }
            ImGui::PopFont();
        }
        ImGui::Spacing();

        // length, and for music its tempo, key and meter
        m_genSeconds = std::clamp(m_genSeconds <= 0 ? float(model->defaultSeconds) : m_genSeconds, float(model->minSeconds), float(model->maxSeconds));
        label("Length");
        ImGui::SliderFloat("##genSeconds", &m_genSeconds, float(model->minSeconds), float(model->maxSeconds), "%.1f s");
        if (model->music)
        {
            label("Tempo");
            ImGui::Checkbox("Auto##bpm", &m_genAutoBpm);
            ImGui::SameLine();
            ImGui::SetNextItemWidth(-FLT_MIN);
            ImGui::BeginDisabled(m_genAutoBpm);
            ImGui::SliderInt("##genBpm", &m_genBpm, 40, 220, "%d BPM");
            ImGui::EndDisabled();
            label("Key");
            ImGui::SetNextItemWidth((ImGui::GetContentRegionAvail().x - st.ItemSpacing.x) * 0.5f);
            if (ImGui::BeginCombo("##genTonic", m_genTonic == 0 ? "Any" : kTonics[m_genTonic - 1]))
            {
                if (ImGui::Selectable("Any", m_genTonic == 0)) m_genTonic = 0;
                for (int i = 0; i < 12; ++i)
                    if (ImGui::Selectable(kTonics[i], m_genTonic == i + 1)) m_genTonic = i + 1;
                ImGui::EndCombo();
            }
            ImGui::SameLine();
            ImGui::SetNextItemWidth(-FLT_MIN);
            ImGui::BeginDisabled(m_genTonic == 0);
            static const char* const scales[] = {"major", "minor"};
            ImGui::Combo("##genScale", &m_genScale, scales, 2);
            ImGui::EndDisabled();
            label("Meter");
            ImGui::Combo("##genMeter", &m_genMeter, kMeters, 5);
        }
        if (model->lyrics)
        {
            ImGui::TextDisabled("Words to sing, any language");
            ImGui::InputTextMultiline("##genLyrics", m_genLyrics, sizeof m_genLyrics, ImVec2(-FLT_MIN, ImGui::GetTextLineHeight() * 4 + st.FramePadding.y * 2));
            MultilineHint(m_genLyrics, "[Verse] ...");
        }
        int zoneCount = 0;
        if (model->instrument)
        {
            // the zones: a note every few keys across a range, each the best of several takes
            static const char* const names[] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
            auto noteName = [](int m) { return std::string(names[((m % 12) + 12) % 12]) + std::to_string(m / 12 - 1); };
            label("Notes");
            ImGui::SetNextItemWidth((ImGui::GetContentRegionAvail().x - st.ItemSpacing.x) * 0.5f);
            ImGui::SliderInt("##genZoneLow", &m_genZoneLow, 21, 108, noteName(m_genZoneLow).c_str(), ImGuiSliderFlags_AlwaysClamp);
            ImGui::SameLine();
            ImGui::SetNextItemWidth(-FLT_MIN);
            ImGui::SliderInt("##genZoneHigh", &m_genZoneHigh, 21, 108, noteName(m_genZoneHigh).c_str(), ImGuiSliderFlags_AlwaysClamp);
            if (m_genZoneHigh < m_genZoneLow) m_genZoneHigh = m_genZoneLow;
            label("Every");
            ImGui::SliderInt("##genZoneStep", &m_genZoneStep, 1, 12, m_genZoneStep == 1 ? "key" : "%d keys", ImGuiSliderFlags_AlwaysClamp);
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) ImGui::SetTooltip("A note is generated every this many keys; the keys between play the nearest one.");
            label("Takes");
            ImGui::SliderInt("##genCandidates", &m_genCandidates, 1, 8, "%d per note", ImGuiSliderFlags_AlwaysClamp);
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort))
                ImGui::SetTooltip("Each note is generated this many times, and the take that sounds most like the other notes is kept.\nMore takes: the notes match better, the instrument takes longer.");
            label("Round robin");
            ImGui::SliderInt("##genRoundRobins", &m_genRoundRobins, 1, 4, m_genRoundRobins == 1 ? "off" : "%d versions", ImGuiSliderFlags_AlwaysClamp);
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort))
                ImGui::SetTooltip("Versions of each note that take turns, so a repeated note doesn't sound the same every time.");
            zoneCount = (m_genZoneHigh - m_genZoneLow) / std::max(1, m_genZoneStep) + 1;
            ImGui::PushFont(m_fontSmall);
            ImGui::PushTextWrapPos(0);
            ImGui::TextDisabled("%d notes, %s to %s: counts as %d of your daily sounds. {note} in the description becomes each note's name.", zoneCount,
                                noteName(m_genZoneLow).c_str(), noteName(m_genZoneLow + (zoneCount - 1) * m_genZoneStep).c_str(), zoneCount);
            ImGui::PopTextWrapPos();
            ImGui::PopFont();
        }
        label("Seed");
        ImGui::Checkbox("Fixed##seed", &m_genFixedSeed);
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) ImGui::SetTooltip("The same seed and description give the same sound. Off: a new one every time.");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(-FLT_MIN);
        ImGui::BeginDisabled(!m_genFixedSeed);
        if (ImGui::InputInt("##genSeed", &m_genSeed)) m_genSeed = std::max(0, m_genSeed);
        ImGui::EndDisabled();
        ImGui::Spacing();

        // generate
        const std::string prompt = Trimmed(m_genPrompt);
        const std::string lyrics = Trimmed(m_genLyrics);
        const samplecloud::GenerationUsage& u = v.genUsage;
        const bool overDaily = u.dailyLimit > 0 && u.usedToday >= u.dailyLimit;
        const bool overQueue = u.maxPending > 0 && u.pending >= u.maxPending;
        const char* why = nullptr;
        if (prompt.size() < 3)
            why = "Describe the sound first";
        else if (model->lyrics && lyrics.empty())
            why = "Write the words to sing";
        else if (overDaily)
            why = "You have used today's generations";
        else if (zoneCount > 32)
            why = "At most 32 notes: take a larger step or a smaller range";
        else if (zoneCount > 0 && u.dailyLimit > 0 && u.usedToday + zoneCount > u.dailyLimit)
            why = "Not enough sounds left today for this many notes";
        else if (overQueue)
            why = "Wait for one of your sounds to finish";
        if (!signedIn)
        {
            const bool signingIn = v.account == CloudSession::Account::SigningIn;
            ImGui::BeginDisabled(signingIn || v.account == CloudSession::Account::Checking);
            if (AccentButton("Sign in to generate", ImVec2(-FLT_MIN, 0))) m_actions.push_back([cp] { cp->SignIn(); });
            ImGui::EndDisabled();
            ImGui::PushFont(m_fontSmall);
            ImGui::PushTextWrapPos(0);
            ImGui::TextDisabled("Generating is free with a sample.cloud account, within a daily limit.");
            ImGui::PopTextWrapPos();
            ImGui::PopFont();
        }
        else if (v.genNeedsScope)
        {
            ImGui::PushTextWrapPos(0);
            ImGui::TextColored(ColV(Th().warn), "This computer was signed in before the player could generate sounds. Sign in again to allow it.");
            ImGui::PopTextWrapPos();
            if (AccentButton("Sign in again", ImVec2(-FLT_MIN, 0))) m_actions.push_back([cp] { cp->SignIn(); });
        }
        else
        {
            ImGui::BeginDisabled(why != nullptr || v.genStarting);
            if (AccentButton(v.genStarting ? "Starting..." : "Generate", ImVec2(-FLT_MIN, 0)))
            {
                samplecloud::GenerationRequest rq;
                rq.model = model->id;
                rq.prompt = prompt;
                rq.seconds = std::round(double(m_genSeconds) * 10.0) / 10.0;
                if (model->music)
                {
                    if (!m_genAutoBpm) rq.bpm = m_genBpm;
                    if (m_genTonic > 0)
                    {
                        rq.keyTonic = kTonics[m_genTonic - 1];
                        rq.keyScale = m_genScale == 0 ? "major" : "minor";
                    }
                    rq.timeSignature = kMeterValues[m_genMeter];
                }
                if (model->lyrics) rq.lyrics = lyrics;
                if (m_genFixedSeed) rq.seed = m_genSeed;
                if (model->instrument) rq.zones = samplecloud::GenerationZones{m_genZoneLow, m_genZoneHigh, m_genZoneStep, m_genCandidates, m_genRoundRobins};
                m_actions.push_back([cp, rq] { cp->Generate(rq); });
            }
            ImGui::EndDisabled();
            if (why && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("%s", why);
            if (u.dailyLimit > 0)
            {
                ImGui::PushFont(m_fontSmall);
                ImGui::TextDisabled("%d of %d today", u.usedToday, u.dailyLimit);
                ImGui::PopFont();
            }
        }
        if (!v.genError.empty())
        {
            ImGui::PushTextWrapPos(0);
            ImGui::TextColored(ColV(Th().error), "%s", v.genError.c_str());
            ImGui::PopTextWrapPos();
        }
    }
    ImGui::EndChild();
    ImGui::SameLine();

    // --- the user's generations ---
    ImGui::BeginGroup();
    const std::string loadedKey = PathKey(m_plugin.Engine().GetInfo().path);
    const float footH = ImGui::GetFrameHeightWithSpacing();
    const float actionW = ImGui::CalcTextSize("Loading...").x + st.FramePadding.x * 2 + 4;
    const ImGuiTableFlags flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_BordersOuter | ImGuiTableFlags_BordersInnerH |
                                  ImGuiTableFlags_SizingStretchProp;
    if (ImGui::BeginTable("##generations", 5, flags, ImVec2(0, -bottomH - footH)))
    {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn("Your sounds", ImGuiTableColumnFlags_WidthStretch, 3.0f);
        float typeW = ImGui::CalcTextSize("Sound effect").x; // as wide as the longest model label
        for (const auto& m : v.genModels) typeW = std::max(typeW, ImGui::CalcTextSize(m.label.c_str()).x);
        for (const auto& g : v.generations) typeW = std::max(typeW, ImGui::CalcTextSize(g.modelLabel.c_str()).x);
        ImGui::TableSetupColumn("Type", ImGuiTableColumnFlags_WidthFixed, typeW);
        ImGui::TableSetupColumn("Length", ImGuiTableColumnFlags_WidthFixed, ImGui::CalcTextSize("10.0 s").x);
        ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed, actionW);
        ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFrameHeight());
        ImGui::TableHeadersRow();
        for (size_t i = 0; i < v.generations.size(); ++i)
        {
            const samplecloud::Generation& g = v.generations[i];
            ImGui::PushID(g.id.c_str());
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(g.prompt.c_str());
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort) && ImGui::BeginTooltip())
            {
                ImGui::PushTextWrapPos(ImGui::GetFontSize() * 28);
                ImGui::TextUnformatted(g.prompt.c_str());
                ImGui::TextDisabled("%s", g.modelName.c_str());
                if (g.seed) ImGui::TextDisabled("Seed %lld", static_cast<long long>(*g.seed));
                ImGui::PopTextWrapPos();
                ImGui::EndTooltip();
            }
            ImGui::TableNextColumn();
            ImGui::AlignTextToFramePadding();
            ImGui::TextDisabled("%s", g.modelLabel.c_str());
            ImGui::TableNextColumn();
            ImGui::AlignTextToFramePadding();
            const double secs = g.durationMs > 0 ? double(g.durationMs) / 1000.0 : g.seconds;
            if (secs > 0) ImGui::TextDisabled("%s", FormatSeconds(secs).c_str());
            ImGui::TableNextColumn();
            const auto file = v.genFiles.find(g.id);
            const bool loaded = file != v.genFiles.end() && PathKey(file->second) == loadedKey;
            if (g.status == "queued")
            {
                ImGui::AlignTextToFramePadding();
                if (g.queuePosition > 0)
                    ImGui::TextDisabled("Queued, %d", g.queuePosition);
                else
                    ImGui::TextDisabled("Queued");
                if (ImGui::IsItemHovered()) ImGui::SetTooltip(g.queuePosition == 1 ? "It is next" : "Waiting for the sounds before it");
            }
            else if (g.status == "running")
            {
                if (g.progressTotal > 0)
                {
                    // an instrument counts its takes
                    const std::string text = std::to_string(std::max(0, g.progressDone)) + "/" + std::to_string(g.progressTotal);
                    ImGui::ProgressBar(float(std::max(0, g.progressDone)) / float(g.progressTotal), ImVec2(-FLT_MIN, 0), text.c_str());
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Takes and round robins made so far");
                }
                else
                {
                    const float frac = g.typicalMs > 0 ? std::min(0.97f, float(g.elapsedMs) / float(g.typicalMs)) : -1.0f * float(ImGui::GetTime());
                    ImGui::ProgressBar(frac, ImVec2(-FLT_MIN, 0), g.elapsedMs >= 0 ? FormatSeconds(double(g.elapsedMs) / 1000.0).c_str() : "");
                }
            }
            else if (g.status == "failed")
            {
                ImGui::AlignTextToFramePadding();
                ImGui::TextColored(ColV(Th().error), "Failed");
                if (ImGui::IsItemHovered() && !g.error.empty()) ImGui::SetTooltip("%s", g.error.c_str());
            }
            else if (g.status == "expired")
            {
                ImGui::AlignTextToFramePadding();
                ImGui::TextDisabled("Expired");
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Sounds are kept on sample.cloud for two weeks");
            }
            else if (loaded)
            {
                ImGui::AlignTextToFramePadding();
                ImGui::TextColored(ColV(Th().ok), "Loaded");
            }
            else if (v.genFetchingId == g.id)
            {
                ImGui::AlignTextToFramePadding();
                ImGui::TextDisabled("Loading...");
            }
            else
            {
                ImGui::BeginDisabled(!v.genFetchingId.empty());
                if (AccentButton("Load", ImVec2(actionW, 0)))
                {
                    const std::string id = g.id;
                    m_actions.push_back([cp, id] { cp->LoadGeneration(id); });
                }
                ImGui::EndDisabled();
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort))
                    ImGui::SetTooltip(!g.zones.empty() ? (file != v.genFiles.end() ? "Play the instrument" : "Download its notes and play the instrument")
                                      : (file != v.genFiles.end() ? "Play it across the keyboard" : "Download it and play it across the keyboard"));
            }
            ImGui::TableNextColumn();
            if (!g.Pending())
            {
                if (SmallButton("x"))
                {
                    const std::string id = g.id;
                    m_actions.push_back([cp, id] { cp->DeleteGeneration(id); });
                }
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort))
                    ImGui::SetTooltip(file != v.genFiles.end() ? "Delete it on sample.cloud (the copy on this computer stays)" : "Delete it on sample.cloud");
            }
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    if (!signedIn)
        ImGui::TextDisabled("Sign in to see the sounds you made.");
    else if (v.genNeedsScope)
    {
        // the form says what to do
    }
    else if (v.genListLoading && v.generations.empty())
        ImGui::TextDisabled("Loading your sounds...");
    else if (v.genListLoaded && v.generations.empty() && !v.genNeedsScope)
        ImGui::TextDisabled("Nothing yet: describe a sound and press Generate.");
    else if (v.genFiles.empty())
        ImGui::TextDisabled("sample.cloud keeps your sounds for two weeks; Load keeps a copy on this computer.");
    else
    {
        ImGui::AlignTextToFramePadding();
        ImGui::TextDisabled("Loaded sounds stay in the Generated folder; sample.cloud keeps them two weeks.");
        ImGui::SameLine();
        if (SmallButton("Show folder")) m_openFolder = CloudSession::GeneratedFolder();
    }
    ImGui::EndGroup();
}

std::vector<std::string> EditorUi::DiskRoots()
{
    std::vector<std::string> roots{EffectiveLibraryRoot()};
    for (const auto& f : GetSettings().sampleFolders)
        if (std::find(roots.begin(), roots.end(), f) == roots.end()) roots.push_back(f);
    return roots;
}

void EditorUi::DrawDisk(const CloudSession::View& /*v*/, float bottomH)
{
    if (!m_scan.Started()) m_scan.Start(DiskRoots());
    const std::vector<LocalScan::Item> items = m_scan.Items();
    const std::string loaded = m_plugin.Engine().GetInfo().path;
    const std::string libraryRoot = EffectiveLibraryRoot();

    // case-insensitive filter on the name and the folder
    auto lower = [](std::string t) {
        std::transform(t.begin(), t.end(), t.begin(), [](unsigned char c) { return char(std::tolower(c)); });
        return t;
    };
    const std::string filter = lower(m_diskFilter);
    std::vector<const LocalScan::Item*> shown;
    for (const auto& it : items)
        if (filter.empty() || lower(it.name).find(filter) != std::string::npos || lower(it.folder).find(filter) != std::string::npos)
            shown.push_back(&it);

    ImGui::AlignTextToFramePadding();
    if (m_scan.Scanning())
        ImGui::TextDisabled("Looking for .sfz files...");
    else
        ImGui::TextDisabled("%zu instrument%s in %zu folder%s%s", items.size(), items.size() == 1 ? "" : "s", m_scan.Roots().size(),
                            m_scan.Roots().size() == 1 ? "" : "s",
                            filter.empty() ? "" : (", " + std::to_string(shown.size()) + " match").c_str());
    ImGui::SameLine();
    if (SmallButton("Folders...")) m_tab = Tab::Settings;
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) ImGui::SetTooltip("Choose the folders searched for instruments");

    const ImGuiStyle& st = ImGui::GetStyle();
    const float actionW = ImGui::CalcTextSize("Download").x + st.FramePadding.x * 2 + 4;
    const ImGuiTableFlags flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_BordersOuter | ImGuiTableFlags_BordersInnerH |
                                  ImGuiTableFlags_SizingStretchProp;
    if (ImGui::BeginTable("##disk", 3, flags, ImVec2(0, -bottomH)))
    {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn("Instrument", ImGuiTableColumnFlags_WidthStretch, 2.0f);
        ImGui::TableSetupColumn("Folder", ImGuiTableColumnFlags_WidthStretch, 3.0f);
        ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed, actionW);
        ImGui::TableHeadersRow();
        ImGuiListClipper clipper;
        clipper.Begin(int(shown.size()));
        while (clipper.Step())
            for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i)
            {
                const LocalScan::Item& it = *shown[size_t(i)];
                ImGui::PushID(i);
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::AlignTextToFramePadding();
                ImGui::TextUnformatted(it.name.c_str());
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) ImGui::SetTooltip("%s", it.path.c_str());
                ImGui::TableNextColumn();
                ImGui::AlignTextToFramePadding();
                // downloads sit under the library's Sounds folder: that part says nothing
                std::string folder = it.folder.empty() ? FileNameOf(it.root) : it.folder;
                if (it.root == libraryRoot && folder.rfind("Sounds", 0) == 0 && folder.size() > 7) folder = folder.substr(7);
                ImGui::TextDisabled("%s", folder.c_str());
                ImGui::TableNextColumn();
                if (it.path == loaded)
                {
                    ImGui::AlignTextToFramePadding();
                    ImGui::TextColored(ColV(Th().ok), "Loaded");
                }
                else if (AccentButton("Load", ImVec2(actionW, 0)))
                {
                    const std::string path = it.path;
                    m_actions.push_back([this, path] { m_plugin.LoadSfz(path); });
                }
                ImGui::PopID();
            }
        ImGui::EndTable();
    }
    if (!m_scan.Scanning() && items.empty())
        ImGui::TextDisabled("No .sfz files here yet. Add folders with instruments in the settings, or get some from the catalog.");
}

void EditorUi::DrawSettings()
{
    Settings settings = GetSettings();
    bool changed = false;
    const ImGuiStyle& st = ImGui::GetStyle();
    auto heading = [&](const char* t) {
        ImGui::Spacing();
        ImGui::PushFont(m_fontTitle);
        ImGui::TextUnformatted(t);
        ImGui::PopFont();
    };
    auto note = [&](const char* t) {
        ImGui::PushFont(m_fontSmall);
        ImGui::PushStyleColor(ImGuiCol_Text, ColV(Th().textDim));
        ImGui::TextWrapped("%s", t);
        ImGui::PopStyleColor();
        ImGui::PopFont();
    };

    // a page: the settings in a panel, where the settings file is kept under it
    ImGui::PushFont(m_fontSmall);
    const float footH = ImGui::GetTextLineHeight() + st.ItemSpacing.y;
    ImGui::PopFont();
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(16 * m_scale, 8 * m_scale));
    ImGui::BeginChild("##settingsBody", ImVec2(0, -footH), ImGuiChildFlags_Borders | ImGuiChildFlags_AlwaysUseWindowPadding);
    ImGui::PopStyleVar();
    skin::PanelBackground(st.ChildRounding, m_scale);

    // --- the standalone app: its sound card and MIDI inputs ---
    if (m_plugin.IsStandalone())
    {
        heading("Audio and MIDI");
        if (AccentButton("Audio and MIDI settings...") && !m_plugin.ShowAudioSettings())
            m_settingsError = "This build cannot show the audio settings.";
        ImGui::SameLine();
        ImGui::AlignTextToFramePadding();
        PlayerPlugin::AudioStatus a;
        if (m_plugin.StandaloneAudio(a))
        {
            if (a.running)
                ImGui::TextDisabled("Playing at %u Hz, %u samples a block (%.1f ms).", a.sampleRate, a.bufferSize,
                                    a.sampleRate ? 1000.0 * double(a.bufferSize) / double(a.sampleRate) : 0.0);
            else
                ImGui::TextColored(ColV(Th().warn), "No sound: %s", a.error.empty() ? "no output device is open." : a.error.c_str());
        }
        note("The output device, sample rate and buffer size, and the MIDI keyboards to play from. The instrument and its "
             "settings come back the next time the app starts.");
        bool computerKeys = GetSettings().computerKeys;
        if (ImGui::Checkbox("Play with the computer keyboard", &computerKeys))
        {
            Settings s = GetSettings();
            s.computerKeys = computerKeys;
            SetSettings(s);
        }
        note("The lower letter row from Z plays one octave (S, D, G, H, J are the black keys), the upper row from Q the next "
             "(on 2, 3, 5, 6, 7); the letters are shown on the keys. Left and right arrows move the octave, up and down change "
             "the velocity. Not while you type in a text field.");
    }

    // --- theme: a card per theme with its colors; a click applies it ---
    heading("Theme");
    {
        const auto& themes = Themes();
        const float avail = ImGui::GetContentRegionAvail().x;
        const int perRow = std::max(1, int((avail + st.ItemSpacing.x) / (190.0f * m_scale + st.ItemSpacing.x)));
        const float cardW = (avail - st.ItemSpacing.x * float(perRow - 1)) / float(perRow);
        const float cardH = 74.0f * m_scale;
        ImDrawList* dl = ImGui::GetWindowDrawList();
        for (size_t i = 0; i < themes.size(); ++i)
        {
            const Theme& t = themes[i];
            if (i % size_t(perRow)) ImGui::SameLine();
            const ImVec2 p = ImGui::GetCursorScreenPos();
            ImGui::PushID(t.id);
            if (ImGui::InvisibleButton("##theme", ImVec2(cardW, cardH)) && &t != &Th())
            {
                settings.theme = t.id;
                changed = true;
                const std::string id = t.id;
                m_actions.push_back([id] { UseTheme(id); }); // the colors change after this frame
            }
            const bool hot = ImGui::IsItemHovered();
            if (hot) ImGui::SetTooltip("%s", t.blurb);
            ImGui::PopID();
            // the card shows the theme's own colors: its panel, a screen, a few keys, the accent
            const bool on = &t == &Th();
            const float r = 6 * m_scale, pad = 8 * m_scale;
            dl->AddRectFilled(p, ImVec2(p.x + cardW, p.y + cardH), ImGui::GetColorU32(ColV(t.skeuo ? t.panelBottom : t.panel)), r);
            if (t.skeuo)
            {
                // the skin in small: the panel's gradient, the cheeks at the sides
                const float cw = t.cheeks ? 6 * m_scale : 0.0f;
                dl->AddRectFilledMultiColor(ImVec2(p.x + cw, p.y + r), ImVec2(p.x + cardW - cw, p.y + cardH - r), skin::U32(t.panelTop),
                                            skin::U32(t.panelTop), skin::U32(t.panelBottom), skin::U32(t.panelBottom));
                dl->AddRectFilled(ImVec2(p.x + cw, p.y), ImVec2(p.x + cardW - cw, p.y + r), skin::U32(t.panelTop));
                if (cw > 0)
                {
                    dl->AddRectFilled(p, ImVec2(p.x + cw, p.y + cardH), skin::U32(t.cheek), r, ImDrawFlags_RoundCornersLeft);
                    dl->AddRectFilled(ImVec2(p.x + cardW - cw, p.y), ImVec2(p.x + cardW, p.y + cardH), skin::U32(t.cheek), r,
                                      ImDrawFlags_RoundCornersRight);
                }
            }
            dl->AddRect(p, ImVec2(p.x + cardW, p.y + cardH), ImGui::GetColorU32(ColV(on ? t.accent : (hot ? t.textDim : t.border))), r, 0,
                        on ? 2.5f * m_scale : 1.0f);
            ImGui::PushFont(m_fontSmall);
            dl->AddText(ImVec2(p.x + pad + (t.skeuo && t.cheeks ? 5 * m_scale : 0.0f), p.y + pad - 2 * m_scale), ImGui::GetColorU32(ColV(t.text)), t.name);
            ImGui::PopFont();
            const float sy = p.y + pad + m_fontSmall->FontSize + 4 * m_scale, sh = cardH - (sy - p.y) - pad;
            const float screenW = cardW * 0.34f;
            dl->AddRectFilled(ImVec2(p.x + pad, sy), ImVec2(p.x + pad + screenW, sy + sh), ImGui::GetColorU32(ColV(t.screen)), 3 * m_scale);
            const ImVec2 env[4] = {{p.x + pad + 3 * m_scale, sy + sh - 3 * m_scale},
                                   {p.x + pad + screenW * 0.25f, sy + 3 * m_scale},
                                   {p.x + pad + screenW * 0.6f, sy + sh * 0.45f},
                                   {p.x + pad + screenW - 3 * m_scale, sy + sh - 3 * m_scale}};
            dl->AddPolyline(env, 4, ImGui::GetColorU32(ColV(t.screenLine)), ImDrawFlags_None, 1.5f * m_scale);
            // knob
            const ImVec2 kc(p.x + pad * 2 + screenW + sh * 0.5f, sy + sh * 0.5f);
            if (t.skeuo)
                skin::KnobDial(dl, kc, sh * 0.36f, 3.14159265f * 1.8f, 1.0f, false, m_scale, &t);
            else
                dl->AddCircleFilled(kc, sh * 0.45f, ImGui::GetColorU32(ColV(t.knobFace)), 20);
            dl->PathArcTo(kc, sh * 0.45f, 3.14159265f * 0.75f, 3.14159265f * 1.8f, 16);
            dl->PathStroke(ImGui::GetColorU32(ColV(t.accent)), ImDrawFlags_None, 2 * m_scale);
            // keys
            const float kx0 = kc.x + sh * 0.5f + pad, kx1 = p.x + cardW - pad;
            const int whites = 7;
            const float kw = (kx1 - kx0) / float(whites);
            for (int k = 0; k < whites; ++k)
                dl->AddRectFilled(ImVec2(kx0 + float(k) * kw + 0.5f, sy), ImVec2(kx0 + float(k + 1) * kw - 0.5f, sy + sh),
                                  ImGui::GetColorU32(ColV(k == 2 ? t.keyDownWhite : t.keyWhite)), 1);
            for (int k : {0, 1, 3, 4, 5})
                dl->AddRectFilled(ImVec2(kx0 + float(k + 1) * kw - kw * 0.3f, sy), ImVec2(kx0 + float(k + 1) * kw + kw * 0.3f, sy + sh * 0.6f),
                                  ImGui::GetColorU32(ColV(t.keyBlack)), 1);
        }
    }

    // --- downloads ---
    heading("Downloads folder");
    {
        const std::string root = EffectiveLibraryRoot();
        ImGui::TextUnformatted(root.c_str());
        if (settings.libraryRoot.empty())
        {
            ImGui::SameLine();
            ImGui::TextDisabled("(default)");
        }
        if (Button("Change...")) m_folderPick = FolderPick::Library;
        ImGui::SameLine();
        ImGui::BeginDisabled(settings.libraryRoot.empty());
        if (Button("Use the default"))
        {
            settings.libraryRoot.clear();
            changed = true;
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (Button("Show")) m_openFolder = root;
        note("New downloads from sample.cloud go here. What is already downloaded stays where it is, and projects keep "
             "finding it there.");
    }

    // --- sample folders ---
    heading("Folders with instruments");
    {
        note("Browse > On disk lists the .sfz files in these folders and in the downloads folder.");
        int remove = -1;
        for (size_t i = 0; i < settings.sampleFolders.size(); ++i)
        {
            ImGui::PushID(int(i));
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(settings.sampleFolders[i].c_str());
            ImGui::SameLine();
            if (SmallButton("Show")) m_openFolder = settings.sampleFolders[i];
            ImGui::SameLine();
            if (SmallButton("Remove")) remove = int(i);
            ImGui::PopID();
        }
        if (remove >= 0)
        {
            settings.sampleFolders.erase(settings.sampleFolders.begin() + remove);
            changed = true;
        }
        if (settings.sampleFolders.empty()) ImGui::TextDisabled("None yet.");
        if (Button("Add folder...")) m_folderPick = FolderPick::SampleFolder;
    }
    // --- the Mapping page ---
    heading("Mapping page");
    {
        note("A page that shows every zone of the loaded instrument: keys, velocity layers, round robins, keyswitches, and the "
             "opcodes of each region with the header it comes from. It opens the .sfz in your text editor and loads it again "
             "when you save.");
        if (ImGui::Checkbox("Show the Mapping page", &settings.mappingPage)) changed = true;
    }
    if (!m_settingsError.empty()) ImGui::TextColored(ColV(Th().error), "%s", m_settingsError.c_str());
    ImGui::EndChild();

    if (changed)
    {
        const bool foldersChanged = settings.libraryRoot != GetSettings().libraryRoot || settings.sampleFolders != GetSettings().sampleFolders;
        m_settingsError = SetSettings(settings) ? std::string() : "Could not save the settings to " + SettingsFilePath();
        if (foldersChanged && m_scan.Started()) m_scan.Start(DiskRoots());
    }

    ImGui::PushFont(m_fontSmall);
    ImGui::TextDisabled("For every project and instance; kept in %s", SettingsFilePath().c_str());
    ImGui::PopFont();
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
        if (SmallButton(SCP_URL)) platform::OpenUrl(SCP_URL);
        ImGui::Spacing();
        ImGui::TextWrapped("Based on sfizz, the SFZ library by the sfizz contributors (github.com/sfztools/sfizz), "
                           "used under the BSD 2-Clause license. Downloads from sample.cloud are kept in %s.",
                           CloudSession::LibraryRoot().c_str());
        const float closeH = ImGui::GetFrameHeightWithSpacing() + ImGui::GetStyle().ItemSpacing.y;
        ImGui::BeginChild("##license", ImVec2(0, -closeH), ImGuiChildFlags_Borders);
        ImGui::PushFont(m_fontSmall);
        ImGui::TextUnformatted(kSfizzLicense);
        ImGui::Spacing();
        ImGui::TextUnformatted("The interface is set in IBM Plex Sans Condensed, (c) IBM Corp., under the SIL Open Font License 1.1:");
        ImGui::Spacing();
        ImGui::TextUnformatted(kFontLicense);
        ImGui::Spacing();
        ImGui::TextUnformatted("Sample edits are rendered with Signalsmith Stretch and Signalsmith Linear, under the MIT license:");
        ImGui::Spacing();
        ImGui::TextUnformatted(kStretchLicense);
        ImGui::Spacing();
        ImGui::TextUnformatted(kLinearLicense);
        ImGui::PopFont();
        ImGui::EndChild();
        if (Button("Close") || ImGui::IsKeyPressed(ImGuiKey_Escape)) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
}

// ---- Mapping page ------------------------------------------------------------------------------

namespace
{
std::filesystem::path FsPath(const std::string& utf8)
{
#if defined(__cpp_char8_t)
    return std::filesystem::path(reinterpret_cast<const char8_t*>(utf8.c_str()));
#else
    return std::filesystem::u8path(utf8);
#endif
}

std::filesystem::file_time_type WriteTime(const std::string& utf8)
{
    std::error_code ec;
    const auto t = std::filesystem::last_write_time(FsPath(utf8), ec);
    return ec ? std::filesystem::file_time_type::min() : t;
}

std::string ParentFolder(const std::string& utf8Path)
{
    const size_t slash = utf8Path.find_last_of("/\\");
    return slash == std::string::npos ? std::string() : utf8Path.substr(0, slash);
}

/// A hue per group, so the zones of one group read as one.
uint32_t GroupColor(int ordinal)
{
    static const uint32_t palette[] = {0x4C9BE8, 0xE8A23C, 0x5CC08A, 0xD9667A, 0x9C7FE0, 0x4CC4C4, 0xC9B84A, 0xE07E4C};
    return palette[size_t(std::max(ordinal, 0)) % (sizeof palette / sizeof palette[0])];
}

/// MIDI velocity of a region's lovel; of its hivel, which sfizz stores just under (hivel + 1) / 127
/// so that 1-62 and 63-127 meet (127 stays 1)
int Vel127(float v) { return int(std::lround(std::clamp(v, 0.0f, 1.0f) * 127.0f)); }
int HiVel127(float v) { return v >= 1.0f ? 127 : std::max(0, int(std::ceil(std::max(v, 0.0f) * 127.0f)) - 1); }

std::string KeyRange(int lo, int hi) { return lo == hi ? NoteName(lo) : NoteName(lo) + " - " + NoteName(hi); }

std::string ArticulationName(const LayerAxes::Articulation& a)
{
    const std::string keys = KeyRange(a.lo, a.hi);
    return a.label.empty() ? keys : a.label + " (" + keys + ")";
}

std::string FormatRand(float v)
{
    char buf[16];
    std::snprintf(buf, sizeof buf, "%.2f", double(v));
    return buf;
}
} // namespace

void EditorUi::WatchProgramFiles(const SfzEngine::Info& info)
{
    // the loaded .sfz and the files it includes: when one is saved (in a text editor), the
    // program loads again
    if (!m_reloadOnChange || info.path.empty() || info.status == SfzEngine::Status::Loading || m_plugin.Engine().Busy()) return;
    const double now = ImGui::GetTime();
    if (info.path != m_watchPath || info.program != m_watchProgram)
    {
        // a new load: take the files as they are now
        std::vector<std::string> files{info.path};
        if (info.program)
            files.insert(files.end(), info.program->files.begin(), info.program->files.end());
        else if (info.path == m_watchPath)
            for (const auto& f : m_watchFiles) files.push_back(f.first); // a failed reload: keep watching its includes
        std::sort(files.begin() + 1, files.end());
        files.erase(std::unique(files.begin() + 1, files.end()), files.end());
        m_watchFiles.clear();
        for (const auto& f : files) m_watchFiles.emplace_back(f, WriteTime(f));
        if (info.path != m_watchPath) m_mapReloads = 0;
        m_watchPath = info.path;
        m_watchProgram = info.program;
        m_watchNext = now + 0.5;
        m_reloadAt = -1;
        return;
    }
    if (m_reloadAt >= 0 && now >= m_reloadAt)
    {
        m_reloadAt = -1;
        m_mapReloads++;
        m_plugin.LoadSfz(info.path, m_plugin.AssetId());
        return;
    }
    if (now < m_watchNext) return;
    m_watchNext = now + 0.5;
    for (auto& [file, time] : m_watchFiles)
    {
        const auto t = WriteTime(file);
        if (t != time)
        {
            time = t;
            m_reloadAt = now + 0.3; // editors may write a file in more than one go
        }
    }
}

void EditorUi::DrawMapping()
{
    if (m_importOpen)
    {
        DrawImport();
        return;
    }
    const SfzEngine::Info info = m_plugin.Engine().GetInfo();
    const ImGuiStyle& st = ImGui::GetStyle();
    const ProgramMap* prog = info.program.get();

    // a new program: its layers; the selection stays if the regions are the same in number (a
    // reload after an edit)
    if (info.program != m_mapProgram)
    {
        const size_t before = m_mapProgram ? m_mapProgram->regions.size() : 0;
        m_mapProgram = info.program;
        m_mapAxes = prog ? AnalyzeLayers(prog->regions) : LayerAxes{};
        m_mapGroupOrdinal.clear();
        m_mapGroupOrdinalByBlock.clear();
        if (prog)
        {
            for (const auto& r : prog->regions) m_mapGroupOrdinalByBlock.emplace(r.groupBlock, int(m_mapGroupOrdinalByBlock.size()));
            for (const auto& r : prog->regions) m_mapGroupOrdinal.push_back(m_mapGroupOrdinalByBlock[r.groupBlock]);
        }
        m_mapRegionById.clear();
        if (prog)
            for (size_t i = 0; i < prog->regions.size(); ++i)
            {
                const int id = prog->regions[i].id;
                if (id < 0 || id > 1000000) continue;
                if (size_t(id) >= m_mapRegionById.size()) m_mapRegionById.resize(size_t(id) + 1, -1);
                m_mapRegionById[size_t(id)] = int(i);
            }
        m_mapVoices.clear();
        m_mapTree = prog ? BuildTree(*prog) : std::vector<TreeNode>{};
        m_mapRegionNode.assign(prog ? prog->regions.size() : 0, -1);
        for (size_t i = 0; i < m_mapTree.size(); ++i)
            if (m_mapTree[i].region >= 0) m_mapRegionNode[size_t(m_mapTree[i].region)] = int(i);
        m_mapPending.clear();
        m_mapOverridesProgram = nullptr;
        m_mapOverridesBlock = -1;
        if (!prog || prog->regions.size() != before) m_mapSelected = -1;
        if (const char* zone = std::getenv("SCP_EDITOR_ZONE"); zone && prog && before == 0)
        {
            // for screenshots: a zone selected, and the level the Sound tab writes to
            m_mapSelected = std::clamp(std::atoi(zone), 0, int(prog->regions.size()) - 1);
            if (const char* lv = std::getenv("SCP_EDITOR_LEVEL")) m_mapEditLevel = std::clamp(std::atoi(lv), 0, int(kLevelCount) - 1);
            m_mapRevealNode = true;
        }
        if (m_mapChoice.round >= m_mapAxes.roundRobins) m_mapChoice.round = -1;
        if (m_mapChoice.random >= int(m_mapAxes.randoms.size())) m_mapChoice.random = -1;
        if (m_mapChoice.articulation >= int(m_mapAxes.articulations.size())) m_mapChoice.articulation = -1;
        if (!m_mapAxes.releases) m_mapChoice.releases = false;
    }

    TrackPlayingZones(info);

    // --- the toolbar: the file, its buttons ---
    {
        const char* kOpen = "Open in text editor";
        const char* kShow = "Show in folder";
        const char* kReload = "Reload when saved";
        const char* kUndo = "Undo";
        if (!m_mapUndo.empty() && m_mapUndoPath != info.path) m_mapUndo.clear();
        const char* kNew = "New from samples";
        const bool undo = !m_mapUndo.empty();
        const float newW = ImGui::CalcTextSize(kNew).x + st.FramePadding.x * 2;
        const float buttonsW = info.path.empty() ? newW
                                                 : ImGui::CalcTextSize(kOpen).x + ImGui::CalcTextSize(kShow).x + ImGui::CalcTextSize(kReload).x +
                                                       ImGui::GetFrameHeight() + st.FramePadding.x * 4 + st.ItemSpacing.x * 4 + st.ItemInnerSpacing.x + newW +
                                                       (undo ? ImGui::CalcTextSize(kUndo).x + st.FramePadding.x * 2 + st.ItemSpacing.x : 0.0f);
        ImGui::PushFont(m_fontTitle);
        ImGui::AlignTextToFramePadding();
        const std::string name = info.path.empty() ? std::string("No instrument loaded") : FileNameOf(info.path);
        ImGui::TextUnformatted(Ellipsize(name, std::max(80.0f * m_scale, ImGui::GetContentRegionAvail().x - buttonsW - 16 * m_scale)).c_str());
        ImGui::PopFont();
        if (!info.path.empty() && ImGui::IsItemHovered()) ImGui::SetTooltip("%s", info.path.c_str());
        ImGui::SameLine(std::max(ImGui::GetCursorPosX(), ImGui::GetContentRegionMax().x - buttonsW));
        if (Button(kNew)) StartImportEmpty();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
            ImGui::SetTooltip("Make an instrument from audio files: their notes, velocity layers and round robins are read from the names.\n"
                              "You can also drop the files (or a folder of them) on the window.");
        if (!info.path.empty())
        {
            ImGui::SameLine();
            if (undo)
            {
                const bool busy = info.status == SfzEngine::Status::Loading;
                ImGui::BeginDisabled(busy);
                if (Button(kUndo) || (!busy && !ImGui::GetIO().WantTextInput && ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_Z)))
                    UndoSfzEdit(info);
                ImGui::EndDisabled();
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled) && !m_mapUndo.empty())
                    ImGui::SetTooltip("Undo: %s (Ctrl+Z)", m_mapUndo.back().what.c_str());
                ImGui::SameLine();
            }
            if (AccentButton(kOpen)) m_openInEditor = info.path;
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
                ImGui::SetTooltip("Opens the .sfz in your text editor. Save it there and the instrument loads again.");
            ImGui::SameLine();
            if (Button(kShow)) m_openFolder = ParentFolder(info.path);
            ImGui::SameLine();
            ImGui::Checkbox(kReload, &m_reloadOnChange);
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
                ImGui::SetTooltip("Loads the instrument again when the .sfz or a file it includes changes on disk.");
        }
    }

    // --- a line about the program ---
    ImGui::PushFont(m_fontSmall);
    {
        std::string line;
        switch (info.status)
        {
        case SfzEngine::Status::Empty:
            line = "Load an instrument on the Instrument page or in Browse to see its mapping here, or drop audio files to make one.";
            break;
        case SfzEngine::Status::Loading: line = "Loading..."; break;
        case SfzEngine::Status::Failed: line = info.error; break;
        case SfzEngine::Status::Ready:
            line = std::to_string(info.regions) + (info.regions == 1 ? " region" : " regions");
            if (info.groups) line += ", " + std::to_string(info.groups) + (info.groups == 1 ? " group" : " groups");
            if (info.masters) line += ", " + std::to_string(info.masters) + (info.masters == 1 ? " master" : " masters");
            if (prog && prog->files.size() > 1) line += ", " + std::to_string(prog->files.size()) + " files";
            break;
        }
        ImGui::PushStyleColor(ImGuiCol_Text, ColV(info.status == SfzEngine::Status::Failed ? Th().error : Th().textDim));
        ImGui::TextUnformatted(line.c_str());
        ImGui::PopStyleColor();
        int errors = 0, warnings = 0;
        for (const auto& msg : info.parseMessages) (msg.error ? errors : warnings)++;
        if (errors || warnings)
        {
            ImGui::SameLine();
            const std::string t = errors ? std::to_string(errors) + (errors == 1 ? " error" : " errors")
                                         : std::to_string(warnings) + (warnings == 1 ? " warning" : " warnings");
            ImGui::TextColored(ColV(errors ? Th().error : Th().warn), "%s in the file", t.c_str());
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Listed on the right while no zone is selected.");
        }
        if (m_mapReloads > 0 && info.status != SfzEngine::Status::Loading)
        {
            ImGui::SameLine();
            ImGui::TextDisabled("- reloaded after an edit");
        }
        if (!m_mapStatus.empty())
        {
            ImGui::SameLine();
            ImGui::TextColored(ColV(Th().error), "%s", m_mapStatus.c_str());
        }
        else if (!m_mapNote.empty() && info.path == m_applyPath)
        {
            ImGui::SameLine();
            ImGui::TextColored(ColV(Th().ok), "%s", m_mapNote.c_str());
        }
    }
    ImGui::PopFont();
    DrawEditsBar(info);

    // --- the view (map or list), then which layer to look at: round robin, random, articulation, release ---
    const LayerAxes& axes = m_mapAxes;
    if (prog)
    {
        auto choice = [&](const char* id, int count, int& value, const std::function<std::string(int)>& label,
                          const std::function<std::string(int)>& tip) {
            ImGui::PushID(id);
            for (int i = -1; i < count; ++i)
            {
                ImGui::SameLine(0, i < 0 ? st.ItemSpacing.x : 2 * m_scale);
                const bool on = value == i;
                const std::string text = i < 0 ? std::string("All") : label(i);
                ImGui::PushID(i);
                if (on ? AccentButton(text.c_str()) : Button(text.c_str())) value = i;
                if (i >= 0 && tip && ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tip(i).c_str());
                ImGui::PopID();
            }
            ImGui::PopID();
        };
        ImGui::PushID("view");
        if (m_mapView == 0 ? AccentButton("Map") : Button("Map")) m_mapView = 0;
        ImGui::SameLine(0, 2 * m_scale);
        if (m_mapView == 1 ? AccentButton("Samples") : Button("Samples"))
        {
            if (m_mapView != 1) m_mapScrollToRow = true;
            m_mapView = 1;
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
            ImGui::SetTooltip("Every zone of the chosen layer as a list: sample, keys, velocities, round. Sort by a column, filter by name.");
        ImGui::SameLine(0, 2 * m_scale);
        if (m_mapView == 2 ? AccentButton("Structure") : Button("Structure"))
        {
            if (m_mapView != 2) m_mapRevealNode = true;
            m_mapView = 2;
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
            ImGui::SetTooltip("The program's tree: global > master > group > zone, and which of them set the amp envelope, the filter, ...\n"
                              "Click a row to change its values on the Sound tab.");
        ImGui::PopID();
        bool first = false;
        auto legend = [&](const char* text, const char* tip) {
            if (!first) ImGui::SameLine(0, 24 * m_scale);
            first = false;
            ImGui::AlignTextToFramePadding();
            ImGui::TextDisabled("%s", text);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tip);
        };
        const bool layers = m_mapView != 2; // the structure is the same in every layer
        if (layers && axes.roundRobins > 1)
        {
            legend("Round robin", "Zones on the same keys and velocities that take turns: each note plays the next one (seq_length, seq_position).\n"
                                  "Pick a round to see what plays on that note. All shows them stacked; x4 marks four zones in one place.");
            choice("rr", axes.roundRobins, m_mapChoice.round, [](int i) { return std::to_string(i + 1); },
                   [](int i) { return "Round " + std::to_string(i + 1) + ": the zones that play on note " + std::to_string(i + 1) + " of the cycle"; });
        }
        if (layers && !axes.randoms.empty())
        {
            legend("Random", "Zones that sound for part of the notes, chosen at random (lorand, hirand). Pick a slice to see one of them.");
            choice("rand", int(axes.randoms.size()), m_mapChoice.random, [](int i) { return std::to_string(i + 1); },
                   [&](int i) { return "Random " + FormatRand(axes.randoms[size_t(i)].first) + " - " + FormatRand(axes.randoms[size_t(i)].second); });
        }
        if (layers && !axes.articulations.empty())
        {
            legend("Articulation", "Keyswitches (sw_last): a key outside the playing range picks which zones play.");
            ImGui::SameLine();
            ImGui::SetNextItemWidth(190 * m_scale);
            const std::string preview =
                m_mapChoice.articulation < 0 ? std::string("All") : ArticulationName(axes.articulations[size_t(m_mapChoice.articulation)]);
            if (ImGui::BeginCombo("##art", preview.c_str()))
            {
                if (ImGui::Selectable("All", m_mapChoice.articulation < 0)) m_mapChoice.articulation = -1;
                for (size_t i = 0; i < axes.articulations.size(); ++i)
                {
                    ImGui::PushID(int(i));
                    if (ImGui::Selectable(ArticulationName(axes.articulations[i]).c_str(), m_mapChoice.articulation == int(i)))
                        m_mapChoice.articulation = int(i);
                    ImGui::PopID();
                }
                ImGui::EndCombo();
            }
        }
        if (layers && axes.releases)
        {
            legend("Trigger", "Release zones (trigger=release) sound when a key is let go; they are shown on their own.");
            int v = m_mapChoice.releases ? 0 : -1;
            ImGui::PushID("trig");
            ImGui::SameLine();
            if (v < 0 ? AccentButton("Notes") : Button("Notes")) v = -1;
            ImGui::SameLine(0, 2 * m_scale);
            if (v == 0 ? AccentButton("Release") : Button("Release")) v = 0;
            ImGui::PopID();
            m_mapChoice.releases = v == 0;
        }
    }

    // --- the zone map on the left, the details on the right ---
    const float detailW = m_mapSoundTab ? std::clamp(ImGui::GetContentRegionAvail().x * 0.42f, 330.0f * m_scale, 520.0f * m_scale)
                                        : std::clamp(ImGui::GetContentRegionAvail().x * 0.36f, 260.0f * m_scale, 440.0f * m_scale);
    // the sample under them
    float bodyH = ImGui::GetContentRegionAvail().y;
    float panelH = 0;
    if (prog)
    {
        panelH = m_samplePanel ? std::clamp(bodyH * 0.34f, 130.0f * m_scale, 230.0f * m_scale) : ImGui::GetFrameHeight() + 10 * m_scale + 2;
        bodyH = std::max(140.0f * m_scale, bodyH - panelH - st.ItemSpacing.y);
    }
    ImGui::BeginChild("##map", ImVec2(ImGui::GetContentRegionAvail().x - detailW - st.ItemSpacing.x, bodyH), ImGuiChildFlags_Borders,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    if (m_mapView == 2)
        DrawStructure(info);
    else if (m_mapView == 1)
        DrawSampleList(info);
    else
        DrawZoneMap(info);
    ImGui::EndChild();
    ImGui::SameLine();
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(12 * m_scale, 8 * m_scale));
    ImGui::BeginChild("##detail", ImVec2(0, bodyH), ImGuiChildFlags_Borders | ImGuiChildFlags_AlwaysUseWindowPadding);
    ImGui::PopStyleVar();
    if (prog)
    {
        ImGui::PushID("tab");
        if (!m_mapSoundTab ? AccentButton("Zone") : Button("Zone")) m_mapSoundTab = false;
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) ImGui::SetTooltip("The selected zone: its sample, where it plays, every opcode it is built from.");
        ImGui::SameLine(0, 2 * m_scale);
        if (m_mapSoundTab ? AccentButton("Sound") : Button("Sound")) m_mapSoundTab = true;
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
            ImGui::SetTooltip("Envelopes, filter and volume as sliders: see where each value is set, and change it in the block you pick.");
        ImGui::PopID();
    }
    if (m_mapSoundTab && prog)
        DrawSound(info);
    else
        DrawZoneDetails(info);
    ImGui::EndChild();
    if (prog) DrawSamplePanel(info, panelH);
}

void EditorUi::DrawZoneMap(const SfzEngine::Info& info)
{
    const ProgramMap* prog = info.program.get();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 wp = ImGui::GetCursorScreenPos();
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    const float gutter = 30 * m_scale; // velocity numbers
    const float kbH = std::clamp(avail.y * 0.14f, 34.0f * m_scale, 60.0f * m_scale);
    const float namesH = m_fontSmall->FontSize + 3 * m_scale;
    const ImVec2 a(wp.x + gutter, wp.y + 4 * m_scale);
    const ImVec2 b(wp.x + avail.x - 4 * m_scale, wp.y + avail.y - kbH - namesH - 4 * m_scale);
    if (b.x - a.x < 40 || b.y - a.y < 40) return;

    // the keys: whole octaves around what the program uses, two at least
    int lo = 36, hi = 83;
    if (info.keyMap && !info.keyMap->Empty())
    {
        lo = info.keyMap->lowest - info.keyMap->lowest % 12;
        hi = info.keyMap->highest + (11 - info.keyMap->highest % 12);
        while (hi - lo + 1 < 24)
        {
            if (hi <= 127 - 12)
                hi += 12;
            else if (lo >= 12)
                lo -= 12;
            else
                break;
        }
        hi = std::min(hi, 127);
    }
    const int nKeys = hi - lo + 1;
    const float colW = (b.x - a.x) / float(nKeys);
    const float h = b.y - a.y;
    auto keyX = [&](int k) { return a.x + float(k - lo) * colW; };
    // velocity v (0..127) owns the band from v to v + 1 of 128
    auto velY = [&](int v) { return b.y - h * float(v) / 128.0f; };

    // the screen: black keys' columns a shade darker, lines at every C and every 32 velocities
    dl->AddRectFilled(a, b, Col(Th().screen));
    for (int k = lo; k <= hi; ++k)
        if (IsBlack(k)) dl->AddRectFilled(ImVec2(keyX(k), a.y), ImVec2(keyX(k) + colW, b.y), Col(Th().screenGrid, 0.35f));
    for (int k = lo; k <= hi; ++k)
        if (k % 12 == 0) dl->AddLine(ImVec2(keyX(k), a.y), ImVec2(keyX(k), b.y), Col(Th().screenGrid, 0.9f));
    ImGui::PushFont(m_fontSmall);
    for (int v : {32, 64, 96, 127})
    {
        const float y = velY(v == 127 ? 128 : v);
        if (v != 127) dl->AddLine(ImVec2(a.x, y), ImVec2(b.x, y), Col(Th().screenGrid, 0.6f));
        const std::string t = std::to_string(v);
        const ImVec2 ts = ImGui::CalcTextSize(t.c_str());
        dl->AddText(ImVec2(a.x - ts.x - 5 * m_scale, std::clamp(y - ts.y * 0.5f, a.y, b.y - ts.y)), Col(Th().textDim), t.c_str());
    }
    {
        const ImVec2 ts = ImGui::CalcTextSize("1");
        dl->AddText(ImVec2(a.x - ts.x - 5 * m_scale, b.y - ts.y), Col(Th().textDim), "1");
    }
    ImGui::PopFont();

    // the zones of the chosen layer; zones in one place are counted (round robins and randoms
    // shown together)
    struct Zone
    {
        int region;
        ImVec2 p0, p1;
        ZoneRect rect;
    };
    // where a zone is: as read, or as just dropped until the program has loaded again
    if (m_zonePendingProgram && m_zonePendingProgram.get() != prog)
    {
        m_zonePendingProgram.reset();
        m_zonePendingRects.clear();
    }
    auto rectOf = [&](int i) {
        for (const auto& [ri, zr] : m_zonePendingRects)
            if (ri == i) return zr;
        const auto& r = prog->regions[size_t(i)];
        ZoneRect z;
        z.lokey = r.loKey;
        z.hikey = r.hiKey;
        z.lovel = Vel127(r.loVel);
        z.hivel = HiVel127(r.hiVel);
        z.root = r.keyCenter;
        return z;
    };
    auto screenOf = [&](const ZoneRect& z, ImVec2& p0, ImVec2& p1) {
        const int k0 = std::max(z.lokey, lo), k1 = std::min(z.hikey, hi);
        if (k0 > k1) return false;
        p0 = ImVec2(keyX(k0), velY(z.hivel + 1));
        p1 = ImVec2(keyX(k1 + 1), velY(z.lovel));
        return true;
    };
    std::vector<Zone> zones;
    std::map<std::array<int, 4>, int> stacks;
    if (prog)
    {
        for (size_t i = 0; i < prog->regions.size(); ++i)
        {
            const auto& r = prog->regions[i];
            if (!r.onNote || !RegionInChoice(r, m_mapAxes, m_mapChoice)) continue;
            Zone z{int(i), {}, {}, rectOf(int(i))};
            if (!screenOf(z.rect, z.p0, z.p1)) continue;
            zones.push_back(z);
            stacks[{std::max(z.rect.lokey, lo), std::min(z.rect.hikey, hi), z.rect.lovel, z.rect.hivel}]++;
        }
    }
    dl->PushClipRect(a, b, true);
    const float inset = std::min(1.0f * m_scale, colW * 0.1f);
    for (const Zone& z : zones)
    {
        const auto& r = prog->regions[size_t(z.region)];
        const uint32_t c = GroupColor(m_mapGroupOrdinal.empty() ? 0 : m_mapGroupOrdinal[size_t(z.region)]);
        const ImVec2 p0(z.p0.x + inset, z.p0.y + inset), p1(z.p1.x - inset, z.p1.y - inset);
        const bool lost = std::binary_search(prog->missingSamples.begin(), prog->missingSamples.end(), r.sample);
        dl->AddRectFilled(p0, p1, Col(lost ? Th().error : c, lost ? 0.15f : 0.28f), 2 * m_scale);
        dl->AddRect(p0, p1, Col(lost ? Th().error : c, 0.85f), 2 * m_scale);
        // the key the sample was recorded on: a mark at the bottom of the zone
        if (z.rect.root >= z.rect.lokey && z.rect.root <= z.rect.hikey && z.rect.root >= lo && z.rect.root <= hi)
        {
            const float cx = keyX(z.rect.root) + colW * 0.5f;
            const float s = std::min(colW * 0.3f, 4.0f * m_scale);
            dl->AddTriangleFilled(ImVec2(cx - s, p1.y), ImVec2(cx + s, p1.y), ImVec2(cx, p1.y - s * 1.4f), Col(c, 0.95f));
        }
    }
    // zones sounding now: lit
    for (const Zone& z : zones)
        if (std::any_of(m_mapVoices.begin(), m_mapVoices.end(), [&](const MapVoice& v) { return v.region == z.region; }))
        {
            const ImVec2 p0(z.p0.x + inset, z.p0.y + inset), p1(z.p1.x - inset, z.p1.y - inset);
            dl->AddRectFilled(p0, p1, Col(Th().accent, 0.22f), 2 * m_scale);
            dl->AddRect(p0, p1, Col(Th().accent, 0.8f), 2 * m_scale, 0, 1.5f * m_scale);
        }
    // how many zones share a place, in its corner
    ImGui::PushFont(m_fontSmall);
    for (const auto& [key, n] : stacks)
    {
        if (n < 2) continue;
        const ImVec2 p0(keyX(key[0]), velY(key[3] + 1));
        const ImVec2 p1(keyX(key[1] + 1), velY(key[2]));
        const std::string t = "x" + std::to_string(n);
        const ImVec2 ts = ImGui::CalcTextSize(t.c_str());
        if (p1.x - p0.x < ts.x + 4 * m_scale || p1.y - p0.y < ts.y) continue;
        dl->AddText(ImVec2(p1.x - ts.x - 3 * m_scale, p0.y + 1 * m_scale), Col(Th().screenText), t.c_str());
    }
    ImGui::PopFont();

    // notes being played: a dot at their key and velocity, so it shows which zone they hit
    for (int k = lo; k <= hi; ++k)
    {
        if (!m_plugin.KeyDown(k)) continue;
        const float x = keyX(k) + colW * 0.5f;
        const float y = velY(Vel127(m_plugin.KeyVelocity(k))) - h / 256.0f;
        dl->AddLine(ImVec2(x, a.y), ImVec2(x, b.y), Col(Th().accent, 0.25f), std::max(1.0f, colW * 0.3f));
        dl->AddCircleFilled(ImVec2(x, y), 6 * m_scale, Col(Th().accent, 0.35f));
        dl->AddCircleFilled(ImVec2(x, y), 3.5f * m_scale, Col(Th().accent));
    }
    dl->PopClipRect();
    dl->AddRect(a, b, Col(Th().border));

    // the mouse: the zones under it in a tooltip; a click selects one, again the next under it.
    // The selected zone drags: its edges set its keys and velocities, its body moves it (along the
    // keys or along velocity; Shift: both), its root mark sets the key the sample plays unshifted.
    // Zones in the same place (round robins, randoms) go along; Alt: only the selected one.
    ImGui::SetCursorScreenPos(a);
    ImGui::InvisibleButton("##zones", ImVec2(b.x - a.x, b.y - a.y));
    const bool zonesHovered = ImGui::IsItemHovered();
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    const bool editable = prog && info.status == SfzEngine::Status::Ready && !info.path.empty() && !m_zonePendingProgram;
    enum
    {
        kLeft = 1,
        kRight = 2,
        kTop = 4,
        kBottom = 8,
        kBody = 16,
        kRoot = 32
    };
    const Zone* sel = nullptr;
    for (const Zone& z : zones)
        if (z.region == m_mapSelected) sel = &z;
    auto inside = [&](const Zone& z, ImVec2 p) { return p.x >= z.p0.x && p.x < z.p1.x && p.y >= z.p0.y && p.y < z.p1.y; };
    auto handleAt = [&](const Zone& z, ImVec2 p) {
        const float gx = std::clamp((z.p1.x - z.p0.x) * 0.25f, 2.0f * m_scale, 6.0f * m_scale);
        const float gy = std::clamp((z.p1.y - z.p0.y) * 0.25f, 2.0f * m_scale, 6.0f * m_scale);
        if (p.x < z.p0.x - gx || p.x > z.p1.x + gx || p.y < z.p0.y - gy || p.y > z.p1.y + gy) return 0;
        if (z.rect.root >= z.rect.lokey && z.rect.root <= z.rect.hikey && z.rect.root >= lo && z.rect.root <= hi)
        {
            const float cx = keyX(z.rect.root) + colW * 0.5f, s = std::max(std::min(colW * 0.3f, 4.0f * m_scale), 3.0f * m_scale);
            if (std::fabs(p.x - cx) <= s + 2 * m_scale && p.y >= z.p1.y - s * 1.4f - 4 * m_scale && p.y <= z.p1.y + 2 * m_scale) return int(kRoot);
        }
        int hdl = 0;
        if (std::fabs(p.x - z.p0.x) <= gx)
            hdl |= kLeft;
        else if (std::fabs(p.x - z.p1.x) <= gx)
            hdl |= kRight;
        if (std::fabs(p.y - z.p0.y) <= gy)
            hdl |= kTop;
        else if (std::fabs(p.y - z.p1.y) <= gy)
            hdl |= kBottom;
        if (hdl) return hdl;
        return inside(z, p) ? int(kBody) : 0;
    };
    auto cursorFor = [](int hdl) {
        if (hdl == kBody) return ImGuiMouseCursor_ResizeAll;
        if (hdl == kRoot) return ImGuiMouseCursor_ResizeEW;
        const bool x = (hdl & (kLeft | kRight)) != 0, y = (hdl & (kTop | kBottom)) != 0;
        if (x && y) return ((hdl & kLeft) != 0) == ((hdl & kTop) != 0) ? ImGuiMouseCursor_ResizeNWSE : ImGuiMouseCursor_ResizeNESW;
        return x ? ImGuiMouseCursor_ResizeEW : ImGuiMouseCursor_ResizeNS;
    };

    if (ImGui::IsItemActivated() && prog)
    {
        m_zoneDrag = 0;
        m_zoneDragMoved = false;
        m_zoneSelectedOnPress = false;
        m_zoneDragAxis = 0;
        m_zoneDragStartX = mouse.x;
        m_zoneDragStartY = mouse.y;
        int hdl = sel ? handleAt(*sel, mouse) : 0;
        const Zone* target = hdl ? sel : nullptr;
        if (!target)
        {
            // another zone: selected now, and it moves right away
            for (const Zone& z : zones)
                if (inside(z, mouse)) target = &z;
            if (target)
            {
                m_mapSelected = target->region;
                m_zoneSelectedOnPress = true;
                hdl = kBody;
            }
        }
        if (target && editable)
        {
            m_zoneDrag = hdl;
            m_zoneDragRegion = target->region;
            m_zoneFrom = m_zoneTo = target->rect;
        }
    }
    if (m_zoneDrag && ImGui::IsItemActive())
    {
        const float dx = mouse.x - m_zoneDragStartX, dy = mouse.y - m_zoneDragStartY;
        if (!m_zoneDragMoved && std::fabs(dx) + std::fabs(dy) >= 4 * m_scale) m_zoneDragMoved = true;
        if (m_zoneDragMoved)
        {
            const int dk = int(std::lround(dx / colW));
            const int dv = int(std::lround(-dy / h * 128.0f));
            const ZoneRect& f = m_zoneFrom;
            ZoneRect t = f;
            if (m_zoneDrag == kBody)
            {
                if (ImGui::GetIO().KeyShift)
                    m_zoneDragAxis = 3;
                else if (m_zoneDragAxis == 0 && std::max(std::fabs(dx), std::fabs(dy)) >= 6 * m_scale)
                    m_zoneDragAxis = std::fabs(dx) >= std::fabs(dy) ? 1 : 2;
                const int mk = (m_zoneDragAxis & 1) ? std::clamp(dk, -f.lokey, 127 - f.hikey) : 0;
                const int mv = (m_zoneDragAxis & 2) ? std::clamp(dv, std::min(0, 1 - f.lovel), 127 - f.hivel) : 0;
                t.lokey += mk;
                t.hikey += mk;
                t.root = std::clamp(f.root + mk, 0, 127);
                t.lovel += mv;
                t.hivel += mv;
            }
            else if (m_zoneDrag == kRoot)
                t.root = std::clamp(f.root + dk, 0, 127);
            else
            {
                if (m_zoneDrag & kLeft) t.lokey = std::clamp(f.lokey + dk, 0, f.hikey);
                if (m_zoneDrag & kRight) t.hikey = std::clamp(f.hikey + dk, f.lokey, 127);
                if (m_zoneDrag & kTop) t.hivel = std::clamp(f.hivel + dv, f.lovel, 127);
                if (m_zoneDrag & kBottom) t.lovel = std::clamp(f.lovel + dv, std::min(1, f.lovel), f.hivel);
            }
            m_zoneTo = t;
        }
        ImGui::SetMouseCursor(cursorFor(m_zoneDrag));
    }
    else if (zonesHovered && editable && sel)
    {
        if (const int hdl = handleAt(*sel, mouse)) ImGui::SetMouseCursor(cursorFor(hdl));
    }
    if (ImGui::IsItemDeactivated())
    {
        if (m_zoneDrag && m_zoneDragMoved)
        {
            if (m_zoneTo != m_zoneFrom) MoveZone(info, m_zoneDragRegion, m_zoneFrom, m_zoneTo, ImGui::GetIO().KeyAlt);
        }
        else if (!m_zoneSelectedOnPress && prog && mouse.x >= a.x && mouse.x < b.x && mouse.y >= a.y && mouse.y < b.y)
        {
            // a click: the top one first, then down the stack
            std::vector<int> under;
            for (const Zone& z : zones)
                if (inside(z, mouse)) under.push_back(z.region);
            if (under.empty())
                m_mapSelected = -1;
            else
            {
                const auto it = std::find(under.begin(), under.end(), m_mapSelected);
                m_mapSelected = it == under.end() ? under.back() : under[size_t((size_t(it - under.begin()) + under.size() - 1) % under.size())];
            }
        }
        m_zoneDrag = 0;
        m_zoneDragMoved = false;
    }
    const bool dragging = m_zoneDrag && m_zoneDragMoved && ImGui::IsItemActive();

    // the selected zone on top; where it goes while it is dragged, and what it becomes
    dl->PushClipRect(a, b, true);
    for (const Zone& z : zones)
        if (z.region == m_mapSelected) dl->AddRect(z.p0, z.p1, Col(Th().accent, dragging ? 0.45f : 1.0f), 2 * m_scale, 0, 2.5f * m_scale);
    if (dragging)
    {
        ImVec2 p0, p1;
        if (screenOf(m_zoneTo, p0, p1))
        {
            dl->AddRectFilled(p0, p1, Col(Th().accent, 0.18f), 2 * m_scale);
            dl->AddRect(p0, p1, Col(Th().accent), 2 * m_scale, 0, 2.5f * m_scale);
            if (m_zoneTo.root >= lo && m_zoneTo.root <= hi)
            {
                const float cx = keyX(m_zoneTo.root) + colW * 0.5f, s = std::max(std::min(colW * 0.3f, 4.0f * m_scale), 3.0f * m_scale);
                dl->AddTriangleFilled(ImVec2(cx - s, p1.y), ImVec2(cx + s, p1.y), ImVec2(cx, p1.y - s * 1.4f), Col(Th().accent));
            }
        }
    }
    dl->PopClipRect();
    if (dragging)
    {
        std::string t = m_zoneDrag == kRoot ? "Root " + NoteName(m_zoneTo.root)
                                            : KeyRange(m_zoneTo.lokey, m_zoneTo.hikey) + ", velocity " + std::to_string(m_zoneTo.lovel) + " - " +
                                                  std::to_string(m_zoneTo.hivel) + ", root " + NoteName(m_zoneTo.root);
        ImGui::SetTooltip("%s", t.c_str());
    }
    else if (zonesHovered && prog && !ImGui::IsItemActive())
    {
        std::vector<int> under;
        for (const Zone& z : zones)
            if (inside(z, mouse)) under.push_back(z.region);
        const int key = std::clamp(lo + int((mouse.x - a.x) / colW), lo, hi);
        const int vel = std::clamp(int((b.y - mouse.y) / h * 128.0f), 1, 127);
        ImGui::BeginTooltip();
        ImGui::Text("%s, velocity %d", NoteName(key).c_str(), vel);
        if (under.empty()) ImGui::TextDisabled("No zone here");
        for (size_t i = 0; i < under.size() && i < 12; ++i)
        {
            const auto& r = prog->regions[size_t(under[i])];
            std::string t = r.sample.empty() ? std::string("(no sample)") : FileNameOf(r.sample);
            if (r.sequenceLength > 1) t += "   round " + std::to_string(r.sequencePosition) + " of " + std::to_string(r.sequenceLength);
            if (r.loRand > 0 || r.hiRand < 1) t += "   random " + FormatRand(r.loRand) + " - " + FormatRand(r.hiRand);
            if (std::binary_search(prog->missingSamples.begin(), prog->missingSamples.end(), r.sample)) t += "   (missing)";
            ImGui::TextColored(ColV(under[i] == m_mapSelected ? Th().accent : Th().text), "%s", t.c_str());
        }
        if (under.size() > 12) ImGui::TextDisabled("and %d more", int(under.size() - 12));
        if (under.size() > 1) ImGui::TextDisabled("Click again for the next one");
        if (editable && sel && inside(*sel, mouse))
            ImGui::TextDisabled("Drag its edges, its body or its root mark to change it (Alt: this zone alone; Shift: move freely)");
        ImGui::EndTooltip();
    }

    // the keys under the map, as wide as their columns; a click plays (lower = louder)
    const ImVec2 k0(a.x, b.y + 3 * m_scale), k1(b.x, b.y + 3 * m_scale + kbH);
    ImGui::SetCursorScreenPos(k0);
    ImGui::InvisibleButton("##mapkeys", ImVec2(k1.x - k0.x, k1.y - k0.y));
    const bool kbHovered = ImGui::IsItemHovered();
    const bool kbActive = ImGui::IsItemActive();
    const ImVec2 m = ImGui::GetIO().MousePos;
    const int underKey = (kbHovered || kbActive) && m.x >= k0.x && m.x < k1.x ? std::clamp(lo + int((m.x - k0.x) / colW), lo, hi) : -1;
    const float vel = std::clamp(0.25f + 0.75f * (m.y - k0.y) / (k1.y - k0.y), 0.05f, 1.0f);
    if (ImGui::IsItemActivated() && underKey >= 0)
    {
        m_mouseKey = underKey;
        m_plugin.PlayNoteFromUi(underKey, vel);
    }
    else if (kbActive && underKey >= 0 && underKey != m_mouseKey)
    {
        if (m_mouseKey >= 0) m_plugin.StopNoteFromUi(m_mouseKey);
        m_mouseKey = underKey;
        m_plugin.PlayNoteFromUi(underKey, vel);
    }
    if (!kbActive && m_mouseKey >= 0)
    {
        m_plugin.StopNoteFromUi(m_mouseKey);
        m_mouseKey = -1;
    }
    for (int k = lo; k <= hi; ++k)
    {
        const bool black = IsBlack(k);
        const KeyInfo* ki = info.keyMap ? &info.keyMap->keys[size_t(k)] : nullptr;
        uint32_t c = black ? Th().keyBlack : Th().keyWhite;
        if (ki && ki->keyswitch)
            c = black ? Th().keySwitchBlack : Th().keySwitchWhite;
        else if (!ki || ki->regions == 0)
            c = black ? Th().keyBlackSilent : Th().keyWhiteSilent;
        if (m_plugin.KeyDown(k)) c = black ? Th().keyDownBlack : Th().keyDownWhite;
        const ImVec2 p0(keyX(k), k0.y), p1(keyX(k + 1), black ? k0.y + (k1.y - k0.y) * 0.62f : k1.y);
        dl->AddRectFilled(p0, p1, Col(c));
        if (!black && !IsBlack(k + 1)) dl->AddLine(ImVec2(p1.x, k0.y), ImVec2(p1.x, k1.y), Col(Th().border, 0.7f));
        if (k == underKey && !kbActive) dl->AddRectFilled(p0, p1, Col(Th().accent, 0.18f));
    }
    dl->AddRect(k0, k1, Col(Th().border));
    if (underKey >= 0 && kbHovered && info.keyMap)
    {
        const KeyInfo& ki = info.keyMap->keys[size_t(underKey)];
        std::string t = NoteName(underKey);
        if (!ki.label.empty()) t += "  " + ki.label;
        if (ki.keyswitch) t += ki.keyswitchLabel.empty() ? "  (keyswitch)" : "  (keyswitch: " + ki.keyswitchLabel + ")";
        ImGui::SetTooltip("%s", t.c_str());
    }
    // octave names under the keys
    ImGui::PushFont(m_fontSmall);
    for (int k = lo; k <= hi; ++k)
        if (k % 12 == 0) dl->AddText(ImVec2(keyX(k) + 2 * m_scale, k1.y + 1 * m_scale), Col(Th().textDim), NoteName(k).c_str());
    ImGui::PopFont();
}

namespace
{
/// The file a region plays, as sfizz finds it: next to the .sfz unless the path is absolute.
std::string SampleFilePath(const std::string& sfzPath, const std::string& sample)
{
    const std::filesystem::path rel = FsPath(sample);
    const std::filesystem::path p = rel.is_absolute() ? rel : FsPath(sfzPath).parent_path() / rel;
    const auto u8 = p.u8string();
    return std::string(u8.begin(), u8.end());
}

/// Whether the .sfz sets the region's loop itself (else it comes from the sample file).
bool LoopSetInSfz(const ProgramMap& prog, const sfz::Sfizz::RegionSummary& r)
{
    for (int b : {r.globalBlock, r.masterBlock, r.groupBlock, r.regionBlock})
    {
        if (b < 0 || size_t(b) >= prog.blocks.size()) continue;
        for (const auto& o : prog.blocks[size_t(b)].opcodes)
            if (o.name == "loop_start" || o.name == "loopstart" || o.name == "loop_end" || o.name == "loopend") return true;
    }
    return false;
}

std::string Seconds(double s)
{
    char buf[32];
    if (s < 10)
        std::snprintf(buf, sizeof buf, "%.3f s", s);
    else if (s < 100)
        std::snprintf(buf, sizeof buf, "%.2f s", s);
    else
        std::snprintf(buf, sizeof buf, "%d:%04.1f", int(s / 60), std::fmod(s, 60.0));
    return buf;
}

bool Loops(const sfz::Sfizz::RegionSummary& r) { return (r.loopMode == 2 || r.loopMode == 3) && r.loopEnd > r.loopStart; }
} // namespace

void EditorUi::SelectZone(int region)
{
    const ProgramMap* prog = m_mapProgram.get();
    if (!prog || region < 0 || region >= int(prog->regions.size())) return;
    m_mapSelected = region;
    m_mapScrollToRow = true;
    m_mapRevealNode = true;
    const auto& r = prog->regions[size_t(region)];
    LayerChoice& c = m_mapChoice;
    if (m_mapAxes.releases) c.releases = r.releaseTrigger;
    if (RegionInChoice(r, m_mapAxes, c)) return;
    // the round, the random slice and the articulation it plays in, else all of them
    if (c.round >= 0 && r.sequenceLength > 1) c.round = int(r.sequencePosition) - 1;
    if (c.random >= 0)
    {
        c.random = -1;
        for (size_t i = 0; i < m_mapAxes.randoms.size(); ++i)
        {
            const float v = (m_mapAxes.randoms[i].first + m_mapAxes.randoms[i].second) * 0.5f;
            if (v >= r.loRand && v < r.hiRand)
            {
                c.random = int(i);
                break;
            }
        }
    }
    if (c.articulation >= 0 && r.swLastLo >= 0)
    {
        c.articulation = -1;
        for (size_t i = 0; i < m_mapAxes.articulations.size(); ++i)
            if (r.swLastLo <= m_mapAxes.articulations[i].hi && r.swLastHi >= m_mapAxes.articulations[i].lo)
            {
                c.articulation = int(i);
                break;
            }
    }
    if (!RegionInChoice(r, m_mapAxes, c)) c.round = c.random = c.articulation = -1;
}

void EditorUi::TrackPlayingZones(const SfzEngine::Info& info)
{
    const ProgramMap* prog = info.program.get();
    m_mapVoices.clear();
    if (!prog || info.status != SfzEngine::Status::Ready) return;
    std::vector<PlayerPlugin::ShownVoice> voices;
    m_plugin.PlayingVoices(voices);
    // a voice of an edited zone plays the rendered file: its place in the source is that scaled back
    std::map<int, double> ratio;
    if (!voices.empty() && info.edits)
        for (const EditJob& j : info.edits->jobs) ratio[j.region] = j.edit.LengthRatio();
    for (const auto& v : voices)
    {
        const int id = v.voice.regionId;
        const int idx = id >= 0 && size_t(id) < m_mapRegionById.size() ? m_mapRegionById[size_t(id)] : -1;
        if (idx < 0 || idx >= int(prog->regions.size())) continue;
        int64_t position = v.voice.position;
        if (const auto it = ratio.find(idx); v.edited && it != ratio.end() && it->second > 0) position = int64_t(double(position) / it->second);
        m_mapVoices.push_back({idx, position, v.voice.note, v.voice.released, v.started});
    }
    std::stable_sort(m_mapVoices.begin(), m_mapVoices.end(), [](const MapVoice& x, const MapVoice& y) { return x.started > y.started; });

    // a new note (release samples don't count): Follow selects a zone it plays
    uint64_t newest = 0;
    int note = -1;
    for (const auto& v : m_mapVoices)
        if (v.started > m_followStamp && v.started > newest && !prog->regions[size_t(v.region)].releaseTrigger)
        {
            newest = v.started;
            note = v.note;
        }
    if (!newest) return;
    m_followStamp = newest;
    if (!m_followPlaying || m_zoneDrag) return;
    std::vector<int> hit;
    for (const auto& v : m_mapVoices)
        if (v.started == newest && v.note == note && !prog->regions[size_t(v.region)].releaseTrigger) hit.push_back(v.region);
    if (hit.empty() || std::find(hit.begin(), hit.end(), m_mapSelected) != hit.end()) return;
    // more than one zone (layers): one of the group being looked at, else the first
    std::sort(hit.begin(), hit.end());
    int pick = hit.front();
    if (m_mapSelected >= 0 && m_mapSelected < int(prog->regions.size()))
    {
        const int group = prog->regions[size_t(m_mapSelected)].groupBlock;
        for (int h : hit)
            if (prog->regions[size_t(h)].groupBlock == group)
            {
                pick = h;
                break;
            }
    }
    SelectZone(pick);
}

void EditorUi::DrawSamplePanel(const SfzEngine::Info& info, float height)
{
    const ProgramMap* prog = info.program.get();
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(10 * m_scale, 5 * m_scale));
    ImGui::BeginChild("##sample", ImVec2(0, height), ImGuiChildFlags_Borders | ImGuiChildFlags_AlwaysUseWindowPadding,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleVar();
    const ImGuiStyle& st = ImGui::GetStyle();
    const sfz::Sfizz::RegionSummary* r =
        prog && m_mapSelected >= 0 && m_mapSelected < int(prog->regions.size()) ? &prog->regions[size_t(m_mapSelected)] : nullptr;

    // the wave of the selected zone's sample
    std::shared_ptr<const SampleWave> wave;
    SampleWaveCache::State waveState = SampleWaveCache::State::Failed;
    std::string waveError, path;
    const bool missing = r && std::binary_search(prog->missingSamples.begin(), prog->missingSamples.end(), r->sample);
    if (r && !r->generator && !r->sample.empty() && !missing && m_samplePanel)
    {
        path = SampleFilePath(info.path, r->sample);
        wave = m_waves->Get(path, r->reversed, waveState, waveError);
    }
    const double rate = wave && wave->sampleRate ? double(wave->sampleRate) : 0.0;
    const bool loops = r && Loops(*r);

    // --- the header: open or closed, the sample, its loop; Follow and the zoom on the right ---
    const float x0 = ImGui::GetCursorPosX();
    ImGui::SetNextItemOpen(m_samplePanel, ImGuiCond_Always);
    const bool open = ImGui::CollapsingHeader("Sample##panel", ImGuiTreeNodeFlags_AllowOverlap);
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
        ImGui::SetTooltip("The selected zone's sample: where it starts and ends, its loop, and where the notes playing it are.");
    if (open != m_samplePanel)
    {
        m_samplePanel = open;
        Settings s = GetSettings();
        s.mapSamplePanel = open;
        SetSettings(s);
    }
    const char* kFollow = "Follow playing";
    const float followW = ImGui::GetFrameHeight() + st.ItemInnerSpacing.x + ImGui::CalcTextSize(kFollow).x;
    const bool zoomButtons = open && wave && rate > 0;
    const float zoomW = zoomButtons ? ImGui::CalcTextSize("Whole").x + ImGui::CalcTextSize("Loop").x + st.FramePadding.x * 4 + 2 * m_scale + st.ItemSpacing.x * 2 : 0.0f;
    const float right = ImGui::GetContentRegionMax().x - st.FramePadding.x;
    {
        const float textX = x0 + st.FramePadding.x * 3 + ImGui::GetFontSize() + ImGui::CalcTextSize("Sample").x + 14 * m_scale;
        const float textW = right - followW - zoomW - textX - 12 * m_scale;
        std::string name, details;
        if (!prog)
            details = "";
        else if (!r)
            details = "Select a zone, or play a note" + std::string(m_followPlaying ? "" : " with Follow playing on");
        else if (r->generator)
            name = r->sample, details = "a generator, no sample";
        else
        {
            name = FileNameOf(r->sample);
            if (missing)
                details = "not found on disk";
            else if (wave && rate > 0)
            {
                details = Seconds(double(wave->fileFrames) / rate) + ", " + std::to_string((wave->sampleRate + 50) / 100 / 10) + "." +
                          std::to_string((wave->sampleRate + 50) / 100 % 10) + " kHz, " +
                          (wave->channels == 1 ? std::string("mono") : wave->channels == 2 ? std::string("stereo") : std::to_string(wave->channels) + " channels");
                if (loops)
                    details += std::string(r->loopMode == 3 ? ", loops while the key is held " : ", loops ") + Seconds(double(r->loopStart) / rate) + " - " +
                               Seconds(double(r->loopEnd + 1) / rate) + (LoopSetInSfz(*prog, *r) ? " (set in the .sfz)" : " (from the file)");
                else
                    details += r->loopMode == 1 ? ", one shot: plays to the end" : ", no loop";
                if (r->reversed) details += ", reversed";
            }
            else if (waveState == SampleWaveCache::State::Failed && !path.empty())
                details = waveError;
        }
        if (textW > 40 * m_scale && (!name.empty() || !details.empty()))
        {
            // the name, then what it is (dimmer), cut to fit
            ImGui::SameLine(textX);
            ImGui::BeginGroup();
            float left = textW;
            if (!name.empty())
            {
                const std::string n = Ellipsize(name, left);
                ImGui::TextUnformatted(n.c_str());
                left -= ImGui::CalcTextSize(n.c_str()).x + st.ItemSpacing.x * 2;
            }
            if (!details.empty() && left > 40 * m_scale)
            {
                if (!name.empty()) ImGui::SameLine(0, st.ItemSpacing.x * 2);
                ImGui::TextDisabled("%s", Ellipsize(details, left).c_str());
            }
            ImGui::EndGroup();
            if (ImGui::IsItemHovered() && !path.empty()) ImGui::SetTooltip("%s\n%s", path.c_str(), details.c_str());
        }
        if (zoomButtons)
        {
            ImGui::SameLine(right - followW - zoomW);
            if (m_waveZoom == 0 ? AccentButton("Whole") : Button("Whole")) m_waveZoom = 0;
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) ImGui::SetTooltip("The whole sample (or double-click the wave).");
            ImGui::SameLine(0, 2 * m_scale);
            ImGui::BeginDisabled(!loops);
            if (m_waveZoom == 1 ? AccentButton("Loop") : Button("Loop")) m_waveZoom = 1;
            ImGui::EndDisabled();
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal | ImGuiHoveredFlags_AllowWhenDisabled))
                ImGui::SetTooltip(loops ? "Zoom to the loop, and keep to the loop of every zone you pick." : "This zone doesn't loop.");
        }
        ImGui::SameLine(right - followW);
        if (ImGui::Checkbox(kFollow, &m_followPlaying))
        {
            Settings s = GetSettings();
            s.mapFollowPlaying = m_followPlaying;
            SetSettings(s);
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
            ImGui::SetTooltip("A note you play selects the zone it sounds, on the map and here.\n"
                              "When a note sounds more than one zone (layers), they are all listed below; click one to see it.");
    }
    if (!open || !prog)
    {
        ImGui::EndChild();
        return;
    }

    // --- the zones sounding now, newest first: a click shows one ---
    {
        std::vector<const MapVoice*> zones;
        for (const auto& v : m_mapVoices)
            if (std::none_of(zones.begin(), zones.end(), [&](const MapVoice* z) { return z->region == v.region; })) zones.push_back(&v);
        ImGui::PushFont(m_fontSmall);
        ImGui::AlignTextToFramePadding();
        ImGui::TextDisabled("Playing:");
        if (zones.empty())
        {
            ImGui::SameLine();
            ImGui::TextDisabled("nothing - play a note to see which zones it sounds");
        }
        const float maxX = ImGui::GetContentRegionMax().x;
        for (size_t i = 0; i < zones.size(); ++i)
        {
            const MapVoice& v = *zones[i];
            const auto& zr = prog->regions[size_t(v.region)];
            std::string t = FileNameOf(zr.sample.empty() ? std::string("(no sample)") : zr.sample);
            t = Ellipsize(t, 150 * m_scale) + "  " + NoteName(std::clamp(v.note, 0, 127));
            if (zr.releaseTrigger) t += " release";
            const ImVec2 ts = ImGui::CalcTextSize(t.c_str());
            const float w = ts.x + st.FramePadding.x * 2 + 10 * m_scale;
            ImGui::SameLine(0, i == 0 ? st.ItemSpacing.x : 3 * m_scale);
            if (ImGui::GetCursorPosX() + w > maxX)
            {
                ImGui::TextDisabled("+%d", int(zones.size() - i));
                break;
            }
            ImGui::PushID(int(i));
            const bool shown = v.region == m_mapSelected;
            const ImVec2 p = ImGui::GetCursorScreenPos();
            const bool all_released = std::all_of(m_mapVoices.begin(), m_mapVoices.end(), [&](const MapVoice& o) { return o.region != v.region || o.released; });
            if (shown ? AccentButton("##chip", ImVec2(w, 0)) : Button("##chip", ImVec2(w, 0))) SelectZone(v.region);
            ImDrawList* cdl = ImGui::GetWindowDrawList();
            const float fh = ImGui::GetFrameHeight();
            const uint32_t gc = GroupColor(m_mapGroupOrdinal.empty() ? 0 : m_mapGroupOrdinal[size_t(v.region)]);
            cdl->AddCircleFilled(ImVec2(p.x + st.FramePadding.x + 3 * m_scale, p.y + fh * 0.5f), 3.5f * m_scale, Col(gc, all_released ? 0.5f : 1.0f));
            cdl->AddText(ImVec2(p.x + st.FramePadding.x + 10 * m_scale, p.y + (fh - ts.y) * 0.5f), Col(shown ? Th().accentText : Th().text, all_released ? 0.55f : 1.0f), t.c_str());
            if (ImGui::IsItemHovered())
            {
                std::string tip = zr.sample + "\n" + KeyRange(zr.loKey, zr.hiKey) + ", velocity " + std::to_string(Vel127(zr.loVel)) + " - " +
                                  std::to_string(HiVel127(zr.hiVel));
                if (zr.sequenceLength > 1) tip += ", round " + std::to_string(zr.sequencePosition) + " of " + std::to_string(zr.sequenceLength);
                if (all_released) tip += "\nThe key is up: it fades out";
                ImGui::SetTooltip("%s\nClick to see it", tip.c_str());
            }
            ImGui::PopID();
        }
        ImGui::PopFont();
    }

    // --- the wave ---
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 wp = ImGui::GetCursorScreenPos();
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    const float rulerH = m_fontSmall->FontSize + 2 * m_scale;
    const ImVec2 a(wp.x, wp.y + 2 * m_scale), b(wp.x + avail.x, wp.y + avail.y - rulerH);
    if (b.y - a.y < 20 * m_scale || b.x - a.x < 60 * m_scale)
    {
        ImGui::EndChild();
        return;
    }
    dl->AddRectFilled(a, b, Col(Th().screen), 3 * m_scale);
    auto centered = [&](const char* t, uint32_t c) {
        const ImVec2 ts = ImGui::CalcTextSize(t);
        dl->AddText(ImVec2((a.x + b.x - ts.x) * 0.5f, (a.y + b.y - ts.y) * 0.5f), Col(c), t);
    };
    if (!r || !wave || rate <= 0 || wave->frames <= 0)
    {
        const char* t = !r ? "No zone selected"
                        : r->generator ? "A generator: there is no sample to show"
                        : missing ? "The sample is not on disk"
                        : waveState == SampleWaveCache::State::Reading ? "Reading the sample..."
                        : waveError.empty() ? "Can't show this sample" : waveError.c_str();
        centered(t, Th().screenText);
        dl->AddRect(a, b, Col(Th().border), 3 * m_scale);
        ImGui::EndChild();
        return;
    }

    const double total = double(wave->frames);
    const double loopFrom = double(r->loopStart), loopTo = double(r->loopEnd + 1);
    // the view: the whole sample, its loop with some room around it, or as zoomed by hand
    if (m_waveKey != path + (r->reversed ? "<" : ""))
    {
        m_waveKey = path + (r->reversed ? "<" : "");
        if (m_waveZoom == 2) m_waveZoom = 0;
    }
    if (m_waveZoom == 1 && !loops) m_waveZoom = 0;
    if (m_waveZoom == 0)
        m_waveView0 = 0, m_waveView1 = total;
    else if (m_waveZoom == 1)
    {
        const double room = std::max((loopTo - loopFrom) * 0.15, 32.0);
        m_waveView0 = std::max(0.0, loopFrom - room);
        m_waveView1 = std::min(total, loopTo + room);
    }
    const double minSpan = 16;
    if (m_waveView1 - m_waveView0 < minSpan) m_waveView1 = m_waveView0 + minSpan;
    const float w = b.x - a.x;
    auto xOf = [&](double f) { return a.x + float((f - m_waveView0) / (m_waveView1 - m_waveView0) * double(w)); };
    auto frameAt = [&](float x) { return m_waveView0 + double(x - a.x) / double(w) * (m_waveView1 - m_waveView0); };

    dl->PushClipRect(a, b, true);
    const int lanes = wave->Lanes();
    const float laneGap = lanes > 1 ? 3 * m_scale : 0.0f;
    const float laneH = (b.y - a.y - laneGap) / float(lanes);
    // what plays: from offset to end; the rest is shaded
    const double playFrom = std::clamp(double(r->offset), 0.0, total), playTo = std::clamp(double(r->end) + 1.0, playFrom, total);
    // the loop: a band behind the wave, the crossfades in it a shade darker
    if (loops)
    {
        dl->AddRectFilled(ImVec2(xOf(loopFrom), a.y), ImVec2(xOf(loopTo), b.y), Col(Th().warn, 0.13f));
        const double xf = std::min(double(r->loopCrossfade) * rate, loopFrom);
        if (xf >= 1)
        {
            dl->AddRectFilled(ImVec2(xOf(loopTo - xf), a.y), ImVec2(xOf(loopTo), b.y), Col(Th().warn, 0.12f));
            dl->AddRectFilled(ImVec2(xOf(loopFrom - xf), a.y), ImVec2(xOf(loopFrom), b.y), Col(Th().warn, 0.12f));
        }
    }
    const double fpp = (m_waveView1 - m_waveView0) / double(w);
    for (int lane = 0; lane < lanes; ++lane)
    {
        const float top = a.y + float(lane) * (laneH + laneGap), mid = top + laneH * 0.5f, half = laneH * 0.5f - 1 * m_scale;
        dl->AddLine(ImVec2(a.x, mid), ImVec2(b.x, mid), Col(Th().screenGrid, 0.8f));
        const int x0i = int(std::floor(std::max(a.x, xOf(0)))), x1i = int(std::ceil(std::min(b.x, xOf(total))));
        if (fpp < 1.5 && wave->HasRaw())
        {
            // zoomed in: a line through the frames
            ImVec2 prev;
            for (int x = x0i; x <= x1i; ++x)
            {
                const double f = frameAt(float(x));
                const ImVec2 pt(float(x), mid - wave->At(lane, f) * half);
                const bool played = f >= playFrom && f < playTo;
                if (x > x0i) dl->AddLine(prev, pt, Col(Th().screenLine, played ? 1.0f : 0.35f), 1.5f * m_scale);
                prev = pt;
            }
            if (fpp < 0.2) // single frames as dots
                for (int64_t f = int64_t(std::max(0.0, std::floor(m_waveView0))); f <= int64_t(std::min(total - 1, m_waveView1)); ++f)
                    dl->AddCircleFilled(ImVec2(xOf(double(f)), mid - wave->At(lane, double(f)) * half), 2 * m_scale, Col(Th().screenLine));
        }
        else
            for (int x = x0i; x < x1i; ++x)
            {
                const double f0 = frameAt(float(x)), f1 = frameAt(float(x + 1));
                float lo, hi;
                wave->MinMax(lane, int64_t(std::floor(f0)), std::max(int64_t(std::floor(f0)) + 1, int64_t(std::ceil(f1))), lo, hi);
                const bool played = f1 > playFrom && f0 < playTo;
                dl->AddRectFilled(ImVec2(float(x), mid - hi * half - 0.5f), ImVec2(float(x + 1), mid - lo * half + 0.5f), Col(Th().screenLine, played ? 0.9f : 0.3f));
            }
    }
    // the part that doesn't play, shaded
    if (playFrom > 0) dl->AddRectFilled(ImVec2(a.x, a.y), ImVec2(xOf(playFrom), b.y), Col(Th().screen, 0.45f));
    if (playTo < total) dl->AddRectFilled(ImVec2(xOf(playTo), a.y), ImVec2(b.x, b.y), Col(Th().screen, 0.45f));

    // markers: start (offset), end, loop start and end, each with a tag at the top
    ImGui::PushFont(m_fontSmall);
    auto marker = [&](double f, uint32_t c, const char* tag, bool tagLeft) {
        const float x = xOf(f);
        if (x < a.x - 1 || x > b.x + 1) return;
        dl->AddLine(ImVec2(x, a.y), ImVec2(x, b.y), Col(c, 0.95f), 1.5f * m_scale);
        const ImVec2 ts = ImGui::CalcTextSize(tag);
        const float tx = tagLeft ? x - ts.x - 6 * m_scale : x;
        dl->AddRectFilled(ImVec2(tx, a.y), ImVec2(tx + ts.x + 6 * m_scale, a.y + ts.y + 2 * m_scale), Col(c, 0.95f), 2 * m_scale);
        dl->AddText(ImVec2(tx + 3 * m_scale, a.y + 1 * m_scale), Col(Th().screen), tag);
    };
    if (r->offset > 0) marker(playFrom, Th().screenText, "start", false);
    if (playTo < total) marker(playTo, Th().screenText, "end", true);
    if (loops)
    {
        marker(loopFrom, Th().warn, "loop", false);
        marker(loopTo, Th().warn, "loop end", true);
    }
    // the notes playing it: a line where each is, dimmer once the key is up
    for (const auto& v : m_mapVoices)
    {
        if (v.region != m_mapSelected) continue;
        const float x = xOf(double(v.position));
        if (x < a.x || x > b.x) continue;
        const float alpha = v.released ? 0.45f : 1.0f;
        dl->AddLine(ImVec2(x, a.y), ImVec2(x, b.y), Col(Th().accent, alpha), 2 * m_scale);
        const float s = 5 * m_scale;
        dl->AddTriangleFilled(ImVec2(x - s, b.y), ImVec2(x + s, b.y), ImVec2(x, b.y - s * 1.3f), Col(Th().accent, alpha));
    }
    dl->PopClipRect();
    dl->AddRect(a, b, Col(Th().border), 3 * m_scale);

    // the time under it: a tick at round numbers of seconds
    {
        const double secs = (m_waveView1 - m_waveView0) / rate;
        const double target = secs / std::max(2.0, double(w) / (80 * m_scale));
        double step = 0.001;
        for (double s : {0.001, 0.002, 0.005, 0.01, 0.02, 0.05, 0.1, 0.2, 0.5, 1.0, 2.0, 5.0, 10.0, 15.0, 30.0, 60.0})
            if (s >= target)
            {
                step = s;
                break;
            }
            else
                step = s;
        const double t0 = std::ceil(m_waveView0 / rate / step) * step;
        for (double t = t0; t * rate <= m_waveView1 && t < t0 + step * 200; t += step)
        {
            const float x = xOf(t * rate);
            dl->AddLine(ImVec2(x, b.y), ImVec2(x, b.y + 3 * m_scale), Col(Th().textDim));
            char buf[24];
            std::snprintf(buf, sizeof buf, step < 0.01 ? "%.3f" : step < 0.1 ? "%.2f" : step < 1 ? "%.1f" : "%.0f", t);
            const ImVec2 ts = ImGui::CalcTextSize(buf);
            if (x + 2 * m_scale + ts.x <= b.x) dl->AddText(ImVec2(x + 2 * m_scale, b.y + 1 * m_scale), Col(Th().textDim), buf);
        }
    }
    ImGui::PopFont();

    // the mouse: the wheel zooms where it points, a drag moves along, a double-click shows it all
    ImGui::SetCursorScreenPos(a);
    ImGui::InvisibleButton("##wave", ImVec2(b.x - a.x, b.y - a.y));
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    if (ImGui::IsItemHovered())
    {
        const float wheel = ImGui::GetIO().MouseWheel;
        if (wheel != 0)
        {
            const double at = frameAt(mouse.x);
            const double k = std::pow(0.8, double(wheel));
            const double span = std::clamp((m_waveView1 - m_waveView0) * k, minSpan, total);
            const double t = (at - m_waveView0) / (m_waveView1 - m_waveView0);
            m_waveView0 = at - t * span;
            m_waveView1 = m_waveView0 + span;
            m_waveZoom = span >= total ? 0 : 2;
        }
        if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) m_waveZoom = 0;
        const double f = frameAt(mouse.x);
        if (f >= 0 && f < total)
        {
            ImGui::BeginTooltip();
            ImGui::Text("%s  (frame %lld)", Seconds(f / rate).c_str(), (long long)f);
            if (f < playFrom) ImGui::TextDisabled("Before the start (offset): not played");
            if (f >= playTo) ImGui::TextDisabled("After the end: not played");
            if (loops && f >= loopFrom && f < loopTo)
                ImGui::TextColored(ColV(Th().warn), "In the loop: %s", r->loopMode == 3 ? "repeats while the key is held" : "repeats until the sound fades");
            ImGui::TextDisabled("Wheel: zoom   Drag: move   Double-click: all of it");
            ImGui::EndTooltip();
        }
    }
    if (ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 2.0f))
    {
        const double d = double(ImGui::GetIO().MouseDelta.x) / double(w) * (m_waveView1 - m_waveView0);
        const double span = m_waveView1 - m_waveView0;
        m_waveView0 = std::clamp(m_waveView0 - d, 0.0, std::max(0.0, total - span));
        m_waveView1 = m_waveView0 + span;
        if (span < total) m_waveZoom = 2;
    }
    if (m_waveZoom == 2)
    {
        const double span = std::min(m_waveView1 - m_waveView0, total);
        m_waveView0 = std::clamp(m_waveView0, 0.0, total - span);
        m_waveView1 = m_waveView0 + span;
    }
    ImGui::EndChild();
}

void EditorUi::DrawZoneDetails(const SfzEngine::Info& info)
{
    const ProgramMap* prog = info.program.get();
    auto heading = [&](const char* t) {
        ImGui::Spacing();
        ImGui::PushFont(m_fontLabel);
        ImGui::TextColored(ColV(Th().textDim), "%s", Upper(t).c_str());
        ImGui::PopFont();
    };
    auto fileLine = [](const std::string& file, int line) { return FileNameOf(file) + ", line " + std::to_string(line); };

    if (!prog || m_mapSelected < 0 || m_mapSelected >= int(prog->regions.size()))
    {
        // nothing selected: the program's files, what the parser said, the layers
        if (prog)
            ImGui::TextWrapped("Click a zone to see its sample and opcodes. Zones in one place are counted (x2, x4); click again to step through them.");
        if (prog && !prog->files.empty())
        {
            heading("Files");
            for (size_t i = 0; i < prog->files.size(); ++i)
            {
                ImGui::PushID(int(i));
                ImGui::AlignTextToFramePadding();
                ImGui::TextUnformatted(FileNameOf(prog->files[i]).c_str());
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", prog->files[i].c_str());
                ImGui::SameLine();
                if (SmallButton("Open")) m_openInEditor = prog->files[i];
                ImGui::PopID();
            }
        }
        if (!info.parseMessages.empty())
        {
            heading("Parser");
            ImGui::PushFont(m_fontSmall);
            for (size_t i = 0; i < info.parseMessages.size() && i < 100; ++i)
            {
                const auto& msg = info.parseMessages[i];
                ImGui::PushStyleColor(ImGuiCol_Text, ColV(msg.error ? Th().error : Th().warn));
                ImGui::TextWrapped("%s: %s", fileLine(msg.file, msg.line).c_str(), msg.text.c_str());
                ImGui::PopStyleColor();
            }
            ImGui::PopFont();
        }
        if (!info.unknownOpcodes.empty())
        {
            heading("Opcodes the player ignores");
            std::string t;
            for (const auto& o : info.unknownOpcodes) t += (t.empty() ? "" : ", ") + o;
            ImGui::PushFont(m_fontSmall);
            ImGui::TextWrapped("%s", t.c_str());
            ImGui::PopFont();
        }
        if (prog)
        {
            heading("Layers");
            const LayerAxes& axes = m_mapAxes;
            if (info.keyMap) ImGui::Text("Velocity layers: up to %d on a key", info.keyMap->maxLayers);
            if (axes.roundRobins > 1) ImGui::Text("Round robin: up to %d rounds", axes.roundRobins);
            if (!axes.randoms.empty()) ImGui::Text("Random: %d slices", int(axes.randoms.size()));
            if (!axes.articulations.empty()) ImGui::Text("Articulations: %d keyswitches", int(axes.articulations.size()));
            if (axes.releases) ImGui::TextUnformatted("Release samples: yes");
        }
        return;
    }

    const auto& r = prog->regions[size_t(m_mapSelected)];
    // the sample
    ImGui::PushFont(m_fontTitle);
    ImGui::TextWrapped("%s", r.sample.empty() ? "(no sample)" : FileNameOf(r.sample).c_str());
    ImGui::PopFont();
    if (std::binary_search(prog->missingSamples.begin(), prog->missingSamples.end(), r.sample))
        ImGui::TextColored(ColV(Th().error), "Not found on disk: this zone is silent");
    if (!r.sample.empty() && FileNameOf(r.sample) != r.sample)
    {
        ImGui::PushFont(m_fontSmall);
        ImGui::PushStyleColor(ImGuiCol_Text, ColV(Th().textDim));
        ImGui::TextWrapped("%s", r.sample.c_str());
        ImGui::PopStyleColor();
        ImGui::PopFont();
    }

    DrawZoneEdit(info, m_mapSelected);

    // what it answers to
    heading("Plays on");
    if (ImGui::BeginTable("##facts", 2, ImGuiTableFlags_SizingFixedFit))
    {
        auto row = [&](const char* name, const std::string& value) {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::TextDisabled("%s", name);
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(value.c_str());
        };
        // cells after the value: a round robin's cycle, a random slice
        auto cells = [&](int count, int lit) {
            ImGui::SameLine();
            ImDrawList* dl = ImGui::GetWindowDrawList();
            const ImVec2 p = ImGui::GetCursorScreenPos();
            const float cell = 10 * m_scale, gap = 2 * m_scale, y = p.y + (ImGui::GetTextLineHeight() - cell) * 0.5f;
            const int n = std::min(count, 32);
            for (int i = 0; i < n; ++i)
            {
                const ImVec2 c0(p.x + float(i) * (cell + gap), y);
                dl->AddRectFilled(c0, ImVec2(c0.x + cell, c0.y + cell), Col(i == lit ? Th().accent : Th().border), 2 * m_scale);
            }
            ImGui::Dummy(ImVec2(float(n) * (cell + gap), ImGui::GetTextLineHeight()));
        };
        row("Keys", KeyRange(r.loKey, r.hiKey));
        row("Root key", NoteName(r.keyCenter) + (r.keyCenter < r.loKey || r.keyCenter > r.hiKey ? "  (outside its keys)" : ""));
        row("Velocity", std::to_string(std::max(Vel127(r.loVel), 1)) + " - " + std::to_string(HiVel127(r.hiVel)));
        if (r.sequenceLength > 1)
        {
            row("Round robin", std::to_string(r.sequencePosition) + " of " + std::to_string(r.sequenceLength));
            cells(r.sequenceLength, r.sequencePosition - 1);
        }
        if (r.loRand > 0 || r.hiRand < 1)
        {
            row("Random", FormatRand(r.loRand) + " - " + FormatRand(r.hiRand));
            ImGui::SameLine();
            ImDrawList* dl = ImGui::GetWindowDrawList();
            const ImVec2 p = ImGui::GetCursorScreenPos();
            const float w = 90 * m_scale, bh = 8 * m_scale, y = p.y + (ImGui::GetTextLineHeight() - bh) * 0.5f;
            dl->AddRectFilled(ImVec2(p.x, y), ImVec2(p.x + w, y + bh), Col(Th().border), 2 * m_scale);
            dl->AddRectFilled(ImVec2(p.x + w * r.loRand, y), ImVec2(p.x + w * r.hiRand, y + bh), Col(Th().accent), 2 * m_scale);
            ImGui::Dummy(ImVec2(w, ImGui::GetTextLineHeight()));
        }
        if (r.swLastLo >= 0) row("Keyswitch", KeyRange(r.swLastLo, r.swLastHi) + (r.keyswitchLabel.empty() ? "" : "  " + r.keyswitchLabel));
        if (r.releaseTrigger) row("Trigger", "on key release");
        if (!r.onNote) row("Trigger", "by a controller, not by notes");
        ImGui::EndTable();
    }

    // the opcodes it was built from: the region's own, then what it inherits; a value set again
    // closer to the region (or later in the same header) is struck through
    heading("Opcodes");
    const int levels[4] = {r.regionBlock, r.groupBlock, r.masterBlock, r.globalBlock};
    const char* const levelNames[4] = {"region", "group", "master", "global"};
    if (r.regionBlock >= 0 && r.regionBlock < int(prog->blocks.size()))
    {
        const auto& rb = prog->blocks[size_t(r.regionBlock)];
        ImGui::PushFont(m_fontSmall);
        ImGui::AlignTextToFramePadding();
        ImGui::TextDisabled("<region> in %s", fileLine(rb.file, rb.line).c_str());
        ImGui::PopFont();
        ImGui::SameLine();
        if (SmallButton("Open file")) m_openInEditor = rb.file;
    }
    std::vector<std::string> seen; // names set closer to the region
    if (ImGui::BeginTable("##opcodes", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_BordersInnerH))
    {
        ImGui::TableSetupColumn("Opcode", ImGuiTableColumnFlags_WidthStretch, 1.2f);
        ImGui::TableSetupColumn("Value", ImGuiTableColumnFlags_WidthStretch, 1.6f);
        ImGui::TableSetupColumn("From", ImGuiTableColumnFlags_WidthFixed);
        ImGui::TableHeadersRow();
        for (int li = 0; li < 4; ++li)
        {
            const int bi = levels[li];
            if (bi < 0 || bi >= int(prog->blocks.size())) continue;
            const auto& block = prog->blocks[size_t(bi)];
            for (size_t oi = 0; oi < block.opcodes.size(); ++oi)
            {
                const auto& op = block.opcodes[oi];
                const bool dim = std::find(seen.begin(), seen.end(), op.name) != seen.end() ||
                                 std::any_of(block.opcodes.begin() + std::ptrdiff_t(oi) + 1, block.opcodes.end(),
                                             [&](const auto& o) { return o.name == op.name; });
                ImGui::TableNextRow();
                ImGui::PushID(int(oi));
                ImGui::PushID(bi);
                auto strike = [&] {
                    if (!dim) return;
                    const ImVec2 r0 = ImGui::GetItemRectMin(), r1 = ImGui::GetItemRectMax();
                    const float y = std::round((r0.y + r1.y) * 0.5f);
                    ImGui::GetWindowDrawList()->AddLine(ImVec2(r0.x, y), ImVec2(r1.x, y), Col(Th().textDim));
                };
                ImGui::PushStyleColor(ImGuiCol_Text, ColV(dim ? Th().textDim : Th().text, dim ? 0.7f : 1.0f));
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(op.name.c_str());
                strike();
                bool hovered = ImGui::IsItemHovered();
                ImGui::TableNextColumn();
                ImGui::TextWrapped("%s", op.value.c_str());
                strike();
                hovered = hovered || ImGui::IsItemHovered();
                ImGui::PopStyleColor();
                ImGui::TableNextColumn();
                ImGui::TextColored(ColV(li == 0 ? Th().accent : Th().textDim), "%s", levelNames[li]);
                if (hovered || ImGui::IsItemHovered())
                    ImGui::SetTooltip("<%s> in %s%s", block.header.c_str(), fileLine(block.file, op.line).c_str(),
                                      dim ? "\nNot used: set again closer to the region" : "");
                ImGui::PopID();
                ImGui::PopID();
            }
            for (const auto& op : block.opcodes) seen.push_back(op.name);
        }
        ImGui::EndTable();
    }
}

void EditorUi::DrawSampleList(const SfzEngine::Info& info)
{
    const ProgramMap* prog = info.program.get();
    if (!prog) return;
    auto missing = [&](const std::string& s) { return std::binary_search(prog->missingSamples.begin(), prog->missingSamples.end(), s); };

    // the zones of the chosen layer, as on the map, that match the filter
    std::string filter = m_mapFilter;
    for (char& c : filter) c = char(std::tolower(static_cast<unsigned char>(c)));
    std::vector<int> rows;
    int inLayer = 0;
    for (size_t i = 0; i < prog->regions.size(); ++i)
    {
        const auto& r = prog->regions[i];
        if (!r.onNote || !RegionInChoice(r, m_mapAxes, m_mapChoice)) continue;
        ++inLayer;
        if (m_mapOnlyMissing && !missing(r.sample)) continue;
        if (!filter.empty())
        {
            std::string s = r.sample;
            for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
            if (s.find(filter) == std::string::npos) continue;
        }
        rows.push_back(int(i));
    }

    // the filter, the count, missing files
    ImGui::SetNextItemWidth(std::min(240.0f * m_scale, ImGui::GetContentRegionAvail().x * 0.5f));
    ImGui::InputTextWithHint("##sampleFilter", "Filter by sample name", m_mapFilter, sizeof m_mapFilter);
    ImGui::SameLine();
    ImGui::AlignTextToFramePadding();
    if (int(rows.size()) == inLayer)
        ImGui::TextDisabled("%d zones", inLayer);
    else
        ImGui::TextDisabled("%d of %d zones", int(rows.size()), inLayer);
    if (!prog->missingSamples.empty())
    {
        ImGui::SameLine(0, 16 * m_scale);
        ImGui::PushStyleColor(ImGuiCol_Text, ColV(Th().error));
        const std::string t = "Only missing (" + std::to_string(prog->missingSamples.size()) + (prog->missingSamples.size() == 1 ? " file)" : " files)");
        ImGui::Checkbox(t.c_str(), &m_mapOnlyMissing);
        ImGui::PopStyleColor();
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Samples the .sfz names that are not on disk: these zones are silent.");
    }

    const ImGuiTableFlags flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_Sortable | ImGuiTableFlags_Resizable |
                                  ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_SizingFixedFit;
    if (!ImGui::BeginTable("##samples", 7, flags, ImGui::GetContentRegionAvail())) return;
    enum Column { Sample, Keys, Root, Velocity, Round, Random, Group };
    ImGui::TableSetupScrollFreeze(0, 1);
    ImGui::TableSetupColumn("Sample", ImGuiTableColumnFlags_WidthStretch, 0, Sample);
    ImGui::TableSetupColumn("Keys", ImGuiTableColumnFlags_DefaultSort, 0, Keys);
    ImGui::TableSetupColumn("Root", 0, 0, Root);
    ImGui::TableSetupColumn("Velocity", 0, 0, Velocity);
    ImGui::TableSetupColumn("Round", 0, 0, Round);
    ImGui::TableSetupColumn("Random", 0, 0, Random);
    ImGui::TableSetupColumn("Group", 0, 0, Group);
    ImGui::TableHeadersRow();

    // sorted by the clicked column, then by keys and velocity
    if (const ImGuiTableSortSpecs* specs = ImGui::TableGetSortSpecs(); specs && specs->SpecsCount > 0)
    {
        const ImGuiTableColumnSortSpecs& s = specs->Specs[0];
        const bool desc = s.SortDirection == ImGuiSortDirection_Descending;
        auto key = [&](int i) {
            const auto& r = prog->regions[size_t(i)];
            const int group = m_mapGroupOrdinal.empty() ? 0 : m_mapGroupOrdinal[size_t(i)];
            switch (s.ColumnUserID)
            {
            case Root: return std::make_tuple(int(r.keyCenter), int(r.loKey), Vel127(r.loVel), 0.0f);
            case Velocity: return std::make_tuple(Vel127(r.loVel), int(r.loKey), 0, 0.0f);
            case Round: return std::make_tuple(int(r.sequencePosition), int(r.loKey), Vel127(r.loVel), 0.0f);
            case Random: return std::make_tuple(0, int(r.loKey), Vel127(r.loVel), r.loRand);
            case Group: return std::make_tuple(group, int(r.loKey), Vel127(r.loVel), 0.0f);
            default: return std::make_tuple(int(r.loKey), Vel127(r.loVel), int(r.sequencePosition), r.loRand);
            }
        };
        if (s.ColumnUserID == Sample)
            std::stable_sort(rows.begin(), rows.end(), [&](int x, int y) {
                const auto& a = prog->regions[size_t(x)].sample;
                const auto& b = prog->regions[size_t(y)].sample;
                return desc ? b < a : a < b;
            });
        else
            std::stable_sort(rows.begin(), rows.end(), [&](int x, int y) { return desc ? key(y) < key(x) : key(x) < key(y); });
    }

    ImGuiListClipper clipper;
    clipper.Begin(int(rows.size()));
    if (m_mapScrollToRow)
    {
        // show the selected zone's row once (after switching to the list)
        m_mapScrollToRow = false;
        const auto it = std::find(rows.begin(), rows.end(), m_mapSelected);
        if (it != rows.end()) clipper.IncludeItemByIndex(int(it - rows.begin()));
        m_mapScrollRow = it != rows.end() ? int(it - rows.begin()) : -1;
    }
    while (clipper.Step())
    {
        for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; ++row)
        {
            const int i = rows[size_t(row)];
            const auto& r = prog->regions[size_t(i)];
            const bool lost = missing(r.sample);
            ImGui::TableNextRow();
            ImGui::PushID(i);
            ImGui::TableNextColumn();
            const std::string name = r.sample.empty() ? std::string("(no sample)") : FileNameOf(r.sample);
            if (lost) ImGui::PushStyleColor(ImGuiCol_Text, ColV(Th().error));
            if (ImGui::Selectable(name.c_str(), i == m_mapSelected, ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowDoubleClick))
            {
                m_mapSelected = i;
                if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) m_mapView = 0; // show it on the map
            }
            if (lost) ImGui::PopStyleColor();
            if (row == m_mapScrollRow)
            {
                ImGui::SetScrollHereY(0.5f);
                m_mapScrollRow = -1;
            }
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
                ImGui::SetTooltip("%s%s\nDouble-click to show it on the map", r.sample.c_str(), lost ? "\nNot found on disk" : "");
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(KeyRange(r.loKey, r.hiKey).c_str());
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(NoteName(r.keyCenter).c_str());
            ImGui::TableNextColumn();
            ImGui::Text("%d - %d", std::max(Vel127(r.loVel), 1), HiVel127(r.hiVel));
            ImGui::TableNextColumn();
            if (r.sequenceLength > 1)
                ImGui::Text("%d of %d", int(r.sequencePosition), int(r.sequenceLength));
            ImGui::TableNextColumn();
            if (r.loRand > 0 || r.hiRand < 1) ImGui::TextUnformatted((FormatRand(r.loRand) + " - " + FormatRand(r.hiRand)).c_str());
            ImGui::TableNextColumn();
            {
                const int g = m_mapGroupOrdinal.empty() ? 0 : m_mapGroupOrdinal[size_t(i)];
                const ImVec2 p = ImGui::GetCursorScreenPos();
                const float s = ImGui::GetTextLineHeight() * 0.6f, y = p.y + (ImGui::GetTextLineHeight() - s) * 0.5f;
                ImGui::GetWindowDrawList()->AddRectFilled(ImVec2(p.x, y), ImVec2(p.x + s, y + s), Col(GroupColor(g)), 2 * m_scale);
                ImGui::Dummy(ImVec2(s, ImGui::GetTextLineHeight()));
                ImGui::SameLine(0, 4 * m_scale);
                ImGui::Text("%d", g + 1);
            }
            ImGui::PopID();
        }
    }
    ImGui::EndTable();
}

namespace
{
/// A module's hue, the same in the Structure view's columns and on the Sound tab.
uint32_t ModuleColor(int m)
{
    static const uint32_t colors[kModuleCount] = {0x5CC08A, 0x4C9BE8, 0x9C7FE0, 0xE8A23C, 0x4CC4C4, 0x7FB8F0, 0xD9667A, 0xC9B84A, 0xE07E4C};
    return colors[size_t(std::clamp(m, 0, int(kModuleCount) - 1))];
}

/// A slider's position (0..1) for a value, and back: times and frequencies on a log scale.
float ParamNorm(const SoundParam& p, float v, float lo, float hi)
{
    constexpr float k = 0.01f; // seconds: 0 at the bottom, 10 ms a tenth of the way up
    switch (p.scale)
    {
    case SoundScale::Time: return std::log1p(std::max(v, 0.0f) / k) / std::log1p(hi / k);
    case SoundScale::Frequency: return std::log(std::clamp(v, lo, hi) / lo) / std::log(hi / lo);
    default: return hi > lo ? (v - lo) / (hi - lo) : 0.0f;
    }
}

float ParamFromNorm(const SoundParam& p, float t, float lo, float hi)
{
    constexpr float k = 0.01f;
    t = std::clamp(t, 0.0f, 1.0f);
    switch (p.scale)
    {
    case SoundScale::Time: return k * std::expm1(t * std::log1p(hi / k));
    case SoundScale::Frequency: return lo * std::pow(hi / lo, t);
    default: return lo + t * (hi - lo);
    }
}

/// A value as it reads above its slider.
std::string ParamText(const SoundParam& p, float v)
{
    char buf[32];
    const std::string_view unit = p.unit;
    if (p.scale == SoundScale::Time)
    {
        if (v < 0.0005f) return "0";
        if (v < 1.0f)
            std::snprintf(buf, sizeof buf, "%.0f ms", double(v) * 1000);
        else
            std::snprintf(buf, sizeof buf, "%.2f s", double(v));
    }
    else if (p.scale == SoundScale::Frequency)
    {
        if (v <= 0) return "off";
        if (v >= 1000)
            std::snprintf(buf, sizeof buf, "%.1fk", double(v) / 1000);
        else
            std::snprintf(buf, sizeof buf, "%.0f", double(v));
    }
    else if (unit == "%")
        std::snprintf(buf, sizeof buf, "%.0f%%", double(v));
    else if (unit == "dB")
        std::snprintf(buf, sizeof buf, "%.1f", double(v));
    else
        std::snprintf(buf, sizeof buf, "%.0f", double(v));
    return buf;
}

std::string ParamTextWithUnit(const SoundParam& p, float v)
{
    std::string t = ParamText(p, v);
    if (p.scale == SoundScale::Frequency && v > 0) t += " Hz";
    else if (p.scale == SoundScale::Linear && *p.unit && std::string_view(p.unit) != "%") t += std::string(" ") + p.unit;
    return t;
}

bool ReadWholeFile(const std::string& utf8, std::string& out)
{
    std::ifstream f(FsPath(utf8), std::ios::binary);
    if (!f) return false;
    std::ostringstream s;
    s << f.rdbuf();
    out = s.str();
    return true;
}

bool WriteWholeFile(const std::string& utf8, const std::string& data)
{
    std::ofstream f(FsPath(utf8), std::ios::binary | std::ios::trunc);
    if (!f) return false;
    f.write(data.data(), std::streamsize(data.size()));
    return bool(f);
}

/// The node at a level on the way up from a node; -1 if there is none.
int NodeAt(const std::vector<TreeNode>& tree, int node, int level)
{
    while (node >= 0 && node < int(tree.size()) && tree[size_t(node)].level != level) node = tree[size_t(node)].parent;
    return node >= 0 && node < int(tree.size()) ? node : -1;
}

std::string BlockLabel(const ProgramMap& prog, int block)
{
    if (block < 0 || block >= int(prog.blocks.size())) return {};
    const auto& b = prog.blocks[size_t(block)];
    std::string t = "<" + b.header + ">";
    const int label = FindInBlock(b, b.header == "group" ? "group_label" : b.header == "master" ? "master_label" : "global_label");
    if (label >= 0) t += " " + b.opcodes[size_t(label)].value;
    return t;
}

std::string NodeLabel(const ProgramMap& prog, const TreeNode& n)
{
    if (n.level == kRegion && n.region >= 0 && n.region < int(prog.regions.size()))
    {
        const auto& r = prog.regions[size_t(n.region)];
        return (r.sample.empty() ? std::string("(no sample)") : FileNameOf(r.sample)) + "   " + KeyRange(r.loKey, r.hiKey);
    }
    return BlockLabel(prog, n.block) + "   " + std::to_string(n.regions) + (n.regions == 1 ? " zone" : " zones");
}

std::string WhereText(const ProgramMap& prog, int block, int line = 0)
{
    if (block < 0 || block >= int(prog.blocks.size())) return {};
    const auto& b = prog.blocks[size_t(block)];
    return "<" + b.header + "> in " + FileNameOf(b.file) + ", line " + std::to_string(line > 0 ? line : b.line);
}

/// A text centred in a column of width w (inside a group).
void CenteredText(ImFont* font, const std::string& t, ImVec4 col, float w)
{
    ImGui::PushFont(font);
    const float tw = ImGui::CalcTextSize(t.c_str()).x;
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::max(0.0f, (w - tw) * 0.5f));
    ImGui::TextColored(col, "%s", t.c_str());
    ImGui::PopFont();
}

const char* const kFilterTypes[][2] = {
    {"lpf_1p", "Low-pass, 1 pole"},      {"lpf_2p", "Low-pass, 2 poles"},       {"lpf_4p", "Low-pass, 4 poles"},
    {"lpf_6p", "Low-pass, 6 poles"},     {"lpf_2p_sv", "Low-pass, 2 poles SV"}, {"hpf_1p", "High-pass, 1 pole"},
    {"hpf_2p", "High-pass, 2 poles"},    {"hpf_4p", "High-pass, 4 poles"},      {"hpf_6p", "High-pass, 6 poles"},
    {"hpf_2p_sv", "High-pass, 2 poles SV"}, {"bpf_1p", "Band-pass, 1 pole"},    {"bpf_2p", "Band-pass, 2 poles"},
    {"bpf_2p_sv", "Band-pass, 2 poles SV"}, {"brf_1p", "Notch, 1 pole"},        {"brf_2p", "Notch, 2 poles"},
    {"brf_2p_sv", "Notch, 2 poles SV"},  {"apf_1p", "All-pass"},                {"pink", "Pink"},
    {"lsh", "Low shelf"},                {"hsh", "High shelf"},                 {"peq", "Peak EQ"},
};

std::string FilterTypeName(const std::string& t)
{
    for (const auto& f : kFilterTypes)
        if (t == f[0]) return f[1];
    return t;
}
} // namespace

bool EditorUi::SoundSlider(const char* id, const SoundParam& p, float& v, float lo, float hi, ImVec2 size, uint32_t rgb, bool own)
{
    const ImVec2 a = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton(id, size);
    const unsigned iid = ImGui::GetItemID();
    const bool hovered = ImGui::IsItemHovered(), active = ImGui::IsItemActive();
    const float pad = 7 * m_scale;
    const float top = a.y + pad, bottom = a.y + size.y - pad, span = std::max(bottom - top, 1.0f);
    bool done = false;
    if (ImGui::IsItemActivated())
    {
        m_sliderDragId = iid;
        m_sliderDragNorm = std::clamp(ParamNorm(p, v, lo, hi), 0.0f, 1.0f);
        m_sliderDragValue = v;
        m_sliderMoved = false;
    }
    if (active && m_sliderDragId == iid)
    {
        // dragged from where it is (no jump on a click); Shift for finer steps
        const float dy = ImGui::GetIO().MouseDelta.y;
        if (dy != 0)
        {
            const float fine = ImGui::GetIO().KeyShift ? 0.1f : 1.0f;
            m_sliderDragNorm = std::clamp(m_sliderDragNorm - dy / span * fine, 0.0f, 1.0f);
            m_sliderDragValue = ParamFromNorm(p, m_sliderDragNorm, lo, hi);
            m_sliderMoved = true;
        }
        v = m_sliderDragValue;
    }
    if (ImGui::IsItemDeactivated() && m_sliderDragId == iid)
    {
        v = m_sliderDragValue;
        done = m_sliderMoved;
        m_sliderDragId = 0;
        m_sliderMoved = false;
    }

    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float cx = std::round(a.x + size.x * 0.5f);
    const float tw = 6 * m_scale;
    dl->AddRectFilled(ImVec2(cx - tw * 0.5f, top), ImVec2(cx + tw * 0.5f, bottom), Col(Th().screen), tw * 0.5f);
    const float t = std::clamp(ParamNorm(p, v, lo, hi), 0.0f, 1.0f);
    const bool bipolar = p.scale == SoundScale::Linear && lo < 0 && hi > 0;
    const float base = bipolar ? std::clamp(ParamNorm(p, 0.0f, lo, hi), 0.0f, 1.0f) : 0.0f;
    const float y = bottom - t * span, yb = bottom - base * span;
    dl->AddRectFilled(ImVec2(cx - tw * 0.5f, std::min(y, yb)), ImVec2(cx + tw * 0.5f, std::max(y, yb)), Col(rgb, own ? 0.9f : 0.4f), tw * 0.5f);
    // the default, a tick beside the track
    if (p.def >= lo && p.def <= hi)
    {
        const float yd = bottom - std::clamp(ParamNorm(p, p.def, lo, hi), 0.0f, 1.0f) * span;
        dl->AddLine(ImVec2(cx + tw, yd), ImVec2(cx + tw + 4 * m_scale, yd), Col(Th().textDim, 0.8f), 1.0f);
    }
    // the handle: filled when the value is set in the block being changed, hollow when it is inherited
    const float hw = std::min(size.x * 0.36f, 13 * m_scale), hh = 5 * m_scale;
    const ImVec2 h0(cx - hw, y - hh), h1(cx + hw, y + hh);
    if (own)
        dl->AddRectFilled(h0, h1, Col(hovered || active ? Th().text : rgb), 3 * m_scale);
    else
    {
        dl->AddRectFilled(h0, h1, Col(Th().panel), 3 * m_scale);
        dl->AddRect(h0, h1, Col(hovered || active ? Th().text : Th().textDim), 3 * m_scale, 0, 1.5f * m_scale);
    }
    return done;
}

bool EditorUi::EditSfz(const SfzEngine::Info& info, const std::vector<TextEdit>& edits, const std::string& what)
{
    std::string file;
    for (const auto& e : edits)
    {
        if (e.file.empty()) continue;
        if (!file.empty() && e.file != file)
        {
            m_mapStatus = "This change spans two files; make it in the text editor.";
            return false;
        }
        file = e.file;
    }
    if (file.empty()) return false;
    std::string before;
    if (!ReadWholeFile(file, before))
    {
        m_mapStatus = "Could not read " + FileNameOf(file) + ".";
        return false;
    }
    std::string after = before, why;
    if (!ApplyTextEdits(after, edits, why))
    {
        m_mapStatus = why;
        return false;
    }
    if (after == before) return false;
    if (!WriteWholeFile(file, after))
    {
        m_mapStatus = "Could not write " + FileNameOf(file) + ": is it read-only?";
        return false;
    }
    m_mapStatus.clear();
    m_mapNote.clear();
    if (m_mapUndoPath != info.path) m_mapUndo.clear();
    m_mapUndoPath = info.path;
    m_mapUndo.push_back({file, std::move(before), std::move(after), what, m_plugin.Engine().GetEdits(), m_plugin.Engine().EditsOn()});
    if (m_mapUndo.size() > 100) m_mapUndo.erase(m_mapUndo.begin());
    // load it again now, not when the watcher sees the file change
    for (auto& [f, time] : m_watchFiles)
        if (f == file) time = WriteTime(f);
    m_mapReloads++;
    m_plugin.LoadSfz(info.path, m_plugin.AssetId());
    return true;
}

void EditorUi::EditSfzValue(const SfzEngine::Info& info, const TextEdit& e, const std::string& what, int block, const std::string& opcode, float value,
                            bool removed)
{
    if (!EditSfz(info, {e}, what)) return;
    m_mapPending.erase(std::remove_if(m_mapPending.begin(), m_mapPending.end(), [&](const MapPending& p) { return p.block == block && p.opcode == opcode; }),
                       m_mapPending.end());
    m_mapPending.push_back({block, opcode, value, removed});
}

void EditorUi::UndoSfzEdit(const SfzEngine::Info& info)
{
    if (m_mapUndo.empty()) return;
    const MapUndo u = m_mapUndo.back();
    std::string now;
    if (!ReadWholeFile(u.file, now) || now != u.after)
    {
        m_mapStatus = FileNameOf(u.file) + " has changed since: undo it in the text editor.";
        m_mapUndo.clear();
        return;
    }
    if (!WriteWholeFile(u.file, u.before))
    {
        m_mapStatus = "Could not write " + FileNameOf(u.file) + ".";
        return;
    }
    m_mapUndo.pop_back();
    m_mapPending.clear();
    m_plugin.SetEdits(u.edits, u.editsOn); // the edits as they were, by the regions as they were
    m_mapStatus.clear();
    for (auto& [file, time] : m_watchFiles)
        if (file == u.file) time = WriteTime(file);
    m_mapReloads++;
    m_plugin.LoadSfz(info.path, m_plugin.AssetId());
}

namespace
{
/// The samples' velocity layers, 0 = softest: by their rank.
std::map<int, int> ImportLayers(const ImportPlan& plan)
{
    std::map<int, int> layers;
    for (const auto& s : plan.samples) layers[s.dynamicRank] = 0;
    int n = 0;
    for (auto& [rank, layer] : layers) layer = n++;
    return layers;
}

const char* ImportFromText(ImportSample::From f)
{
    switch (f)
    {
    case ImportSample::From::Name: return "name";
    case ImportSample::From::File: return "file";
    case ImportSample::From::Detected: return "pitch";
    case ImportSample::From::User: return "you";
    default: return "guessed";
    }
}
} // namespace

void EditorUi::MoveZone(const SfzEngine::Info& info, int region, const ZoneRect& from, const ZoneRect& to, bool alone)
{
    const ProgramMap* prog = info.program.get();
    if (!prog || region < 0 || region >= int(prog->regions.size())) return;
    auto rectOf = [&](const sfz::Sfizz::RegionSummary& r) {
        ZoneRect z;
        z.lokey = r.loKey;
        z.hikey = r.hiKey;
        z.lovel = Vel127(r.loVel);
        z.hivel = HiVel127(r.hiVel);
        z.root = r.keyCenter;
        return z;
    };
    // the ones in the same place in what the map shows go along
    std::vector<int> moved{region};
    if (!alone)
        for (size_t i = 0; i < prog->regions.size(); ++i)
        {
            const auto& r = prog->regions[i];
            const ZoneRect z = rectOf(r);
            if (int(i) != region && r.onNote && RegionInChoice(r, m_mapAxes, m_mapChoice) && z.lokey == from.lokey && z.hikey == from.hikey &&
                z.lovel == from.lovel && z.hivel == from.hivel)
                moved.push_back(int(i));
        }
    std::vector<TextEdit> edits;
    std::vector<std::pair<int, ZoneRect>> rects;
    for (int i : moved)
    {
        const auto& r = prog->regions[size_t(i)];
        if (r.regionBlock < 0 || r.regionBlock >= int(prog->blocks.size())) continue;
        const ZoneRect cur = rectOf(r);
        ZoneRect now = to;
        now.root = std::clamp(cur.root + (to.root - from.root), 0, 127);
        // key= sets all three; it goes, and they are written out
        const bool hasKey = FindInBlock(prog->blocks[size_t(r.regionBlock)], "key") >= 0;
        std::vector<std::pair<std::string, std::string>> values;
        if (hasKey || now.lokey != cur.lokey) values.push_back({"lokey", std::to_string(now.lokey)});
        if (hasKey || now.hikey != cur.hikey) values.push_back({"hikey", std::to_string(now.hikey)});
        if (hasKey || now.root != cur.root) values.push_back({"pitch_keycenter", std::to_string(now.root)});
        if (now.lovel != cur.lovel) values.push_back({"lovel", std::to_string(now.lovel)});
        if (now.hivel != cur.hivel) values.push_back({"hivel", std::to_string(now.hivel)});
        if (values.empty()) continue;
        const auto e = SetOpcodesEdits(*prog, r.regionBlock, values, hasKey ? std::vector<std::string>{"key"} : std::vector<std::string>{});
        if (e.empty())
        {
            m_mapStatus = "This zone's keys are set where the map cannot change them (a $variable or another file); change them in the text editor.";
            return;
        }
        edits.insert(edits.end(), e.begin(), e.end());
        rects.push_back({i, now});
    }
    if (edits.empty()) return;
    const auto& r = prog->regions[size_t(region)];
    const std::string name = r.sample.empty() ? std::string("a zone") : FileNameOf(r.sample);
    std::string what;
    if (to.root != from.root && to.lokey == from.lokey && to.hikey == from.hikey && to.lovel == from.lovel && to.hivel == from.hivel)
        what = "Root key of " + name;
    else if (to.lovel == from.lovel && to.hivel == from.hivel)
        what = "Keys of " + name;
    else if (to.lokey == from.lokey && to.hikey == from.hikey)
        what = "Velocities of " + name;
    else
        what = "Zone of " + name;
    if (rects.size() > 1) what += " and " + std::to_string(rects.size() - 1) + (rects.size() == 2 ? " other" : " others");
    if (!EditSfz(info, edits, what)) return;
    m_zonePendingProgram = info.program;
    m_zonePendingRects = std::move(rects);
}

void EditorUi::StartImport(const std::vector<std::string>& utf8Paths)
{
    if (m_importJob) return; // being written
    std::vector<std::string> all;
    std::map<std::string, int> byHand; // notes set by hand stay
    if (m_importOpen)
        for (const auto& s : m_import.samples)
        {
            all.push_back(s.path);
            if (s.from == ImportSample::From::User) byHand[s.path] = s.root;
        }
    for (const auto& p : utf8Paths)
        if (IsAudioFile(p)) all.push_back(p);
    if (all.empty()) return;
    if (!m_importOpen)
    {
        // named after the samples' folder (sounds from sample.cloud: after the first one)
        const auto named = m_importNames.find(all.front());
        const std::string folder = named != m_importNames.end() ? named->second.title : FileNameOf(ParentFolder(all.front()));
        std::snprintf(m_importName, sizeof m_importName, "%s", folder.empty() ? "New instrument" : folder.c_str());
        m_importSelected = -1;
        m_importError.clear();
        m_importCopy = true;
    }
    const bool c3 = m_importOpen && m_import.c3Is60;
    m_import = PlanImport(all, c3);
    for (auto& s : m_import.samples)
    {
        // sounds from sample.cloud: their names (the files are named by id), credits and pitch
        if (const auto it = m_importNames.find(s.path); it != m_importNames.end())
        {
            if (!it->second.title.empty()) s.stem = it->second.title;
            s.credit = it->second.credit;
            s.pitchHint = it->second.pitch;
        }
        if (const auto it = byHand.find(s.path); it != byHand.end())
        {
            s.root = it->second;
            s.from = ImportSample::From::User;
        }
    }
    LayOut(m_import);
    m_importOpen = true;
    m_tab = Tab::Mapping;
    m_devMappingPage = true; // shown for this, even if the setting is off
}

void EditorUi::StartCreate()
{
    if (m_importJob || m_import.samples.empty()) return;
    m_importError.clear();
    auto job = std::make_unique<ImportJob>();
    job->parent = m_importFolder.empty() ? MyInstrumentsFolder() : m_importFolder;
    job->total = m_import.samples.size();
    ImportJob* j = job.get();
    j->thread = std::thread([j, plan = m_import, name = std::string(m_importName), copy = m_importCopy] {
        std::string error;
        j->sfz = CreateInstrument(plan, j->parent, name, copy, error, [j](size_t done, size_t) {
            j->done = done;
            return !j->cancel.load();
        });
        j->error = error;
        j->finished = true;
    });
    m_importJob = std::move(job);
}

void EditorUi::FinishCreate()
{
    m_importJob->thread.join();
    const std::string sfz = m_importJob->sfz, parent = m_importJob->parent, error = m_importJob->error;
    m_importJob.reset();
    if (sfz.empty())
    {
        // cancelled: back to the plan, as it was
        m_importError = error == "Cancelled." ? std::string() : error;
        return;
    }
    // Browse > On disk finds it too: its folder is searched, unless a searched one holds it
    Settings settings = GetSettings();
    auto under = [&](const std::string& root) {
        return !root.empty() && (parent == root || (parent.size() > root.size() && parent.compare(0, root.size(), root) == 0 &&
                                                    (parent[root.size()] == '/' || parent[root.size()] == '\\')));
    };
    bool searched = under(EffectiveLibraryRoot());
    for (const auto& f : settings.sampleFolders) searched = searched || under(f);
    if (!searched)
    {
        settings.sampleFolders.push_back(parent);
        SetSettings(settings);
        if (m_scan.Started()) m_scan.Start(DiskRoots());
    }
    m_plugin.LoadSfz(sfz);
    m_importOpen = false;
    m_tab = Tab::Mapping;
    m_mapView = 0;
    m_mapSoundTab = false;
    m_mapSelected = -1;
}

void EditorUi::StartImportEmpty()
{
    if (m_importJob) return;
    // the panel open with nothing in it yet, and the file dialog
    if (!m_importOpen)
    {
        m_import = ImportPlan{};
        std::snprintf(m_importName, sizeof m_importName, "%s", "New instrument");
        m_importSelected = -1;
        m_importError.clear();
        m_importCopy = true;
        m_importOpen = true;
        m_importNames.clear();
    }
    m_tab = Tab::Mapping;
}

void EditorUi::DrawImport()
{
    const ImGuiStyle& st = ImGui::GetStyle();
    const float s = m_scale;
    ImportPlan& plan = m_import;
    bool relayout = false;

    // --- the title and the buttons ---
    {
        const char* kAdd = "Add samples...";
        const char* kCloud = "From sample.cloud...";
        const char* kCancel = "Cancel";
        const char* kCreate = "Create";
        const float buttonsW = ImGui::CalcTextSize(kAdd).x + ImGui::CalcTextSize(kCloud).x + ImGui::CalcTextSize(kCancel).x +
                               ImGui::CalcTextSize(kCreate).x + st.FramePadding.x * 8 + st.ItemSpacing.x * 3;
        const bool busy = m_importJob != nullptr;
        ImGui::PushFont(m_fontTitle);
        ImGui::AlignTextToFramePadding();
        ImGui::Text("New instrument from %d %s", int(plan.samples.size()), plan.samples.size() == 1 ? "sample" : "samples");
        ImGui::PopFont();
        ImGui::SameLine(std::max(ImGui::GetCursorPosX(), ImGui::GetContentRegionMax().x - buttonsW));
        ImGui::BeginDisabled(busy);
        if (Button(kAdd)) m_importPick = true;
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) ImGui::SetTooltip("Pick more audio files, or drop them (or a folder of them) on the window.");
        ImGui::SameLine();
        if (Button(kCloud)) m_cloudPickOpen = true;
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) ImGui::SetTooltip("Search sample.cloud's sounds, or use the ones you generated.");
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (Button(kCancel))
        {
            if (m_importJob)
                m_importJob->cancel = true;
            else
                m_importOpen = false;
        }
        ImGui::SameLine();
        ImGui::BeginDisabled(plan.samples.empty() || m_importJob != nullptr);
        if (AccentButton(kCreate)) StartCreate();
        ImGui::EndDisabled();
    }

    DrawImportCloudStatus();
    DrawCloudSamplesPicker();
    if (m_importJob)
    {
        const size_t done = m_importJob->done, total = std::max<size_t>(1, m_importJob->total);
        const std::string t = "Copying the samples: " + std::to_string(done) + " of " + std::to_string(m_importJob->total);
        ImGui::ProgressBar(float(done) / float(total), ImVec2(-FLT_MIN, 0), t.c_str());
    }
    ImGui::BeginDisabled(m_importJob != nullptr);

    // --- the options ---
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("Name");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(220 * s);
    ImGui::InputText("##name", m_importName, sizeof m_importName);
    ImGui::SameLine(0, 22 * s);
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("Note names");
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Which octave number middle C (MIDI 60) has in the file names: C4 in most tools, C3 in some (Yamaha, Ableton Live, FL Studio).");
    ImGui::SameLine();
    ImGui::PushID("oct");
    if (!plan.c3Is60 ? AccentButton("C4 = 60") : Button("C4 = 60"))
    {
        relayout = plan.c3Is60;
        plan.c3Is60 = false;
    }
    ImGui::SameLine(0, 2 * s);
    if (plan.c3Is60 ? AccentButton("C3 = 60") : Button("C3 = 60"))
    {
        relayout = !plan.c3Is60;
        plan.c3Is60 = true;
    }
    ImGui::PopID();
    ImGui::SameLine(0, 22 * s);
    ImGui::Checkbox("Copy the samples into its folder", &m_importCopy);
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
        ImGui::SetTooltip("On: the instrument keeps its own copies, so it still plays if the originals move.\n"
                          "Off: it plays the files where they are now.");
    {
        const std::string parent = m_importFolder.empty() ? MyInstrumentsFolder() : m_importFolder;
        ImGui::PushFont(m_fontSmall);
        ImGui::AlignTextToFramePadding();
        ImGui::TextDisabled("It goes to %s/%s/", parent.c_str(), SafeFileName(m_importName).c_str());
        ImGui::SameLine();
        if (SmallButton("Change folder")) m_importFolderPick = true;
        // what was found
        std::string line = std::to_string(plan.layers) + (plan.layers == 1 ? " velocity layer" : " velocity layers");
        if (plan.maxRounds > 1) line += ", up to " + std::to_string(plan.maxRounds) + " round robins";
        int guessed = 0;
        for (const auto& smp : plan.samples) guessed += smp.from == ImportSample::From::Order ? 1 : 0;
        ImGui::TextDisabled("%s. Notes come from the file names (C4, F#2, Bb3) or the file's own data; layers from pp/mf/ff or v1, v2; "
                            "rounds from rr1, rr2.", line.c_str());
        if (plan.drumKit && !plan.samples.empty())
            ImGui::TextColored(ColV(Th().warn), "No notes in the names: one key each from C2, like a drum kit. Set a note in the list to play it across keys.");
        else if (guessed > 0)
            ImGui::TextColored(ColV(Th().warn), "%d %s no note in the name: put on the keys above the others. Set their note in the list.", guessed,
                               guessed == 1 ? "sample has" : "samples have");
        if (!m_importError.empty()) ImGui::TextColored(ColV(Th().error), "%s", m_importError.c_str());
        ImGui::PopFont();
    }

    // --- the layout on the left, the list on the right ---
    const float bodyH = ImGui::GetContentRegionAvail().y;
    const float listW = std::clamp(ImGui::GetContentRegionAvail().x * 0.5f, 380.0f * s, 620.0f * s);
    ImGui::BeginChild("##ipreview", ImVec2(ImGui::GetContentRegionAvail().x - listW - st.ItemSpacing.x, bodyH), ImGuiChildFlags_Borders,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    DrawImportPreview(ImGui::GetContentRegionAvail().y);
    ImGui::EndChild();
    ImGui::SameLine();
    ImGui::BeginChild("##ilist", ImVec2(0, bodyH), ImGuiChildFlags_Borders);
    if (plan.samples.empty())
    {
        ImGui::TextWrapped("Drop audio files here (WAV, AIFF, FLAC, OGG), or a folder of them, or:");
        ImGui::Spacing();
        if (AccentButton("Pick files on this computer...")) m_importPick = true;
        ImGui::Spacing();
        if (AccentButton("Find sounds on sample.cloud...")) m_cloudPickOpen = true;
        ImGui::PushFont(m_fontSmall);
        ImGui::TextDisabled("Thousands of free one-shots: instruments, drums, effects. Or the sounds you generated.");
        ImGui::PopFont();
    }
    const ImGuiTableFlags flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_BordersInnerH;
    int removeAt = -1;
    if (!plan.samples.empty() && ImGui::BeginTable("##isamples", 7, flags, ImGui::GetContentRegionAvail()))
    {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn("Sample", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("Note", ImGuiTableColumnFlags_WidthFixed, 64 * s);
        ImGui::TableSetupColumn("From");
        ImGui::TableSetupColumn("Layer");
        ImGui::TableSetupColumn("Round");
        ImGui::TableSetupColumn("Keys");
        ImGui::TableSetupColumn("");
        ImGui::TableHeadersRow();
        // by note, then softest first, then round
        std::vector<int> order(plan.samples.size());
        for (size_t i = 0; i < order.size(); ++i) order[i] = int(i);
        std::stable_sort(order.begin(), order.end(), [&](int x, int y) {
            const auto &p = plan.samples[size_t(x)], &q = plan.samples[size_t(y)];
            return std::make_tuple(p.root, p.dynamicRank, p.round) < std::make_tuple(q.root, q.dynamicRank, q.round);
        });
        ImGui::PushStyleVar(ImGuiStyleVar_SelectableTextAlign, ImVec2(0.0f, 0.5f));
        // only the rows in sight are drawn; the selected one is scrolled to when picked on the map
        ImGuiListClipper clipper;
        clipper.Begin(int(order.size()));
        if (m_importScrollTo >= 0)
        {
            const auto it = std::find(order.begin(), order.end(), m_importScrollTo);
            if (it != order.end()) clipper.IncludeItemByIndex(int(it - order.begin()));
        }
        while (clipper.Step())
        for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; ++row)
        {
            const int i = order[size_t(row)];
            ImportSample& smp = plan.samples[size_t(i)];
            ImGui::TableNextRow();
            ImGui::PushID(i);
            ImGui::TableNextColumn();
            if (ImGui::Selectable(smp.stem.c_str(), i == m_importSelected, ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowOverlap,
                                  ImVec2(0, ImGui::GetFrameHeight())))
                m_importSelected = i;
            if (i == m_importScrollTo)
            {
                ImGui::SetScrollHereY(0.5f);
                m_importScrollTo = -1;
            }
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) ImGui::SetTooltip("%s", smp.path.c_str());
            ImGui::TableNextColumn();
            ImGui::SetNextItemWidth(-FLT_MIN);
            if (ImGui::BeginCombo("##note", NoteName(smp.root).c_str(), ImGuiComboFlags_HeightLarge))
            {
                for (int n = 0; n <= 127; ++n)
                {
                    const bool on = n == smp.root;
                    if (ImGui::Selectable((NoteName(n) + "  (" + std::to_string(n) + ")").c_str(), on))
                    {
                        smp.root = n;
                        smp.from = ImportSample::From::User;
                        relayout = true;
                    }
                    if (on) ImGui::SetItemDefaultFocus();
                }
                ImGui::EndCombo();
            }
            ImGui::TableNextColumn();
            ImGui::AlignTextToFramePadding();
            if (smp.from == ImportSample::From::Order)
                ImGui::TextColored(ColV(Th().warn), "%s", ImportFromText(smp.from));
            else
                ImGui::TextDisabled("%s", ImportFromText(smp.from));
            ImGui::TableNextColumn();
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(smp.dynamic.empty() ? "-" : smp.dynamic.c_str());
            ImGui::TableNextColumn();
            ImGui::AlignTextToFramePadding();
            if (smp.rounds > 1)
                ImGui::Text("%d of %d", smp.round + 1, smp.rounds);
            ImGui::TableNextColumn();
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(KeyRange(smp.lokey, smp.hikey).c_str());
            if (smp.lovel > 1 || smp.hivel < 127)
            {
                ImGui::SameLine();
                ImGui::TextDisabled("%d-%d", smp.lovel, smp.hivel);
            }
            ImGui::TableNextColumn();
            if (SmallButton("x")) removeAt = i;
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Leave this one out");
            ImGui::PopID();
        }
        ImGui::PopStyleVar();
        ImGui::EndTable();
    }
    ImGui::EndChild();
    ImGui::EndDisabled();
    if (removeAt >= 0)
    {
        plan.samples.erase(plan.samples.begin() + removeAt);
        m_importSelected = -1;
        relayout = true;
    }
    if (relayout) LayOut(plan);
}

void EditorUi::TakeCloudSamples()
{
    CloudSession* cloud = m_plugin.CloudIfStarted();
    if (!cloud) return;
    auto fetched = cloud->TakeFetchedSamples();
    if (fetched.empty()) return;
    std::vector<std::string> paths;
    for (auto& f : fetched)
    {
        m_importNames[f.path] = {f.title, f.credit, f.pitch};
        paths.push_back(f.path);
    }
    StartImport(paths);
}

void EditorUi::DrawImportCloudStatus()
{
    // fetching sounds picked on sample.cloud, what failed, the terms to accept first
    CloudSession* cloud = m_plugin.CloudIfStarted();
    if (!cloud) return;
    cloud->Read([&](const CloudSession::View& v) {
        if (v.samplesFetching)
        {
            const std::string t = "Getting the sounds from sample.cloud: " + std::to_string(v.samplesDone) + " of " + std::to_string(v.samplesTotal);
            const float cancelW = ImGui::CalcTextSize("Stop").x + ImGui::GetStyle().FramePadding.x * 2;
            ImGui::ProgressBar(v.samplesTotal > 0 ? float(v.samplesDone) / float(v.samplesTotal) : 0.0f,
                               ImVec2(ImGui::GetContentRegionAvail().x - cancelW - ImGui::GetStyle().ItemSpacing.x, 0), t.c_str());
            ImGui::SameLine();
            if (Button("Stop##fetch")) m_actions.push_back([cloud] { cloud->CancelFetchSamples(); });
        }
        else if (v.sampleTermsNeeded)
        {
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted("To get sounds from sample.cloud, accept its terms of use first.");
            ImGui::SameLine();
            if (SmallButton("Read them")) m_openUrl = v.sampleTermsUrl;
            ImGui::SameLine();
            if (SmallButton("Accept and get them")) m_actions.push_back([cloud] { cloud->AcceptSampleTerms(); });
            ImGui::SameLine();
            if (SmallButton("No##terms")) m_actions.push_back([cloud] { cloud->DeclineSampleTerms(); });
        }
        else if (!v.samplesMessage.empty())
        {
            ImGui::AlignTextToFramePadding();
            ImGui::TextColored(ColV(v.samplesFailed ? Th().error : Th().textDim), "%s", v.samplesMessage.c_str());
            ImGui::SameLine();
            if (SmallButton("OK##samplesMessage")) m_actions.push_back([cloud] { cloud->ClearSamplesMessage(); });
        }
    });
}

void EditorUi::DrawCloudSamplesPicker()
{
    const char* kTitle = "Sounds from sample.cloud";
    if (m_cloudPickOpen)
    {
        m_cloudPickOpen = false;
        ImGui::OpenPopup(kTitle);
    }
    const ImVec2 vp = ImGui::GetMainViewport()->Size;
    ImGui::SetNextWindowSize(ImVec2(std::min(vp.x - 40 * m_scale, 820 * m_scale), std::min(vp.y - 40 * m_scale, 640 * m_scale)), ImGuiCond_Appearing);
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (!ImGui::BeginPopupModal(kTitle, nullptr, ImGuiWindowFlags_NoSavedSettings)) return;
    CloudSession* cloud = &m_plugin.Cloud();
    const float s = m_scale;
    cloud->Read([&](const CloudSession::View& v) {
        const bool signedIn = v.account == CloudSession::Account::SignedIn;

        // where from: the catalog, or what the user generated
        if (!m_cloudPickGenerated ? AccentButton("Catalog") : Button("Catalog")) m_cloudPickGenerated = false;
        ImGui::SameLine(0, 2 * s);
        if (m_cloudPickGenerated ? AccentButton("My generated sounds") : Button("My generated sounds")) m_cloudPickGenerated = true;

        const float footH = ImGui::GetFrameHeightWithSpacing() + ImGui::GetStyle().ItemSpacing.y + 4 * s;
        auto pickedRow = [&](const std::string& id, const CloudSession::SampleRequest& req) {
            bool on = m_cloudPicked.count(id) > 0;
            if (ImGui::Checkbox(("##pick" + id).c_str(), &on))
            {
                if (on)
                    m_cloudPicked[id] = req;
                else
                    m_cloudPicked.erase(id);
            }
        };

        if (!m_cloudPickGenerated)
        {
            // the search: text, one-shots or loops too; the first one on opening (the most played)
            const std::string key = std::string(m_cloudPickQuery) + (m_cloudPickOneShots ? "\n1" : "\n0");
            bool search = !v.sampleSearched && !v.sampleSearching && v.sampleQuery.empty();
            ImGui::SameLine(0, 18 * s);
            ImGui::SetNextItemWidth(std::max(120.0f * s, ImGui::GetContentRegionAvail().x - 260 * s));
            if (ImGui::InputTextWithHint("##q", "Piano, strings, kick, pad...", m_cloudPickQuery, sizeof m_cloudPickQuery,
                                         ImGuiInputTextFlags_EnterReturnsTrue))
                search = true;
            ImGui::SameLine();
            if (Button("Search")) search = true;
            ImGui::SameLine();
            if (ImGui::Checkbox("One-shots only", &m_cloudPickOneShots)) search = true;
            if (search)
            {
                const std::string q = m_cloudPickQuery;
                const bool oneShots = m_cloudPickOneShots;
                m_actions.push_back([cloud, q, oneShots] { cloud->SearchSamples(q, oneShots, false); });
            }
            ImGui::PushFont(m_fontSmall);
            if (!v.sampleError.empty())
                ImGui::TextColored(ColV(Th().error), "%s", v.sampleError.c_str());
            else if (v.sampleSearching && v.sampleResults.empty())
                ImGui::TextDisabled("Searching...");
            else if (v.sampleTotal >= 0)
                ImGui::TextDisabled("%lld sounds. Notes come from the names or the pitch sample.cloud heard in them; drums get a key each.",
                                    static_cast<long long>(v.sampleTotal));
            else
                ImGui::TextDisabled(" ");
            ImGui::PopFont();
            (void)key;

            const ImGuiTableFlags flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_BordersInnerH;
            if (ImGui::BeginTable("##cloudsamples", 5, flags, ImVec2(0, ImGui::GetContentRegionAvail().y - footH)))
            {
                ImGui::TableSetupScrollFreeze(0, 1);
                ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFrameHeight());
                ImGui::TableSetupColumn("Sound", ImGuiTableColumnFlags_WidthStretch);
                ImGui::TableSetupColumn("Note");
                ImGui::TableSetupColumn("Length");
                ImGui::TableSetupColumn("From", ImGuiTableColumnFlags_WidthStretch, 0.6f);
                ImGui::TableHeadersRow();
                for (const auto& a : v.sampleResults)
                {
                    ImGui::TableNextRow();
                    ImGui::PushID(a.id.c_str());
                    const int pitch = CloudSession::DetectedPitch(a);
                    ImGui::TableNextColumn();
                    pickedRow(a.id, {a.id, false, a.title, CloudSession::CreditOf(a), pitch});
                    ImGui::TableNextColumn();
                    ImGui::AlignTextToFramePadding();
                    ImGui::TextUnformatted(a.title.c_str());
                    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
                    {
                        std::string tip = a.title;
                        if (!a.author.empty()) tip += "\nby " + a.author;
                        if (a.license) tip += "\n" + a.license->title + (a.license->attributionRequired ? " (credit the author)" : "");
                        if (!a.instruments.empty()) tip += "\n" + a.instruments.front();
                        ImGui::SetTooltip("%s", tip.c_str());
                    }
                    ImGui::TableNextColumn();
                    ImGui::AlignTextToFramePadding();
                    if (pitch >= 0)
                        ImGui::TextUnformatted(NoteName(pitch).c_str());
                    else
                        ImGui::TextDisabled("-");
                    ImGui::TableNextColumn();
                    ImGui::AlignTextToFramePadding();
                    if (a.durationMs > 0) ImGui::TextDisabled("%.1f s", double(a.durationMs) / 1000.0);
                    ImGui::TableNextColumn();
                    ImGui::AlignTextToFramePadding();
                    ImGui::TextDisabled("%s", a.pack ? a.pack->title.c_str() : a.author.c_str());
                    ImGui::PopID();
                }
                if (v.sampleHasMore)
                {
                    ImGui::TableNextRow();
                    ImGui::TableNextColumn();
                    ImGui::TableNextColumn();
                    ImGui::BeginDisabled(v.sampleSearching);
                    if (SmallButton("More"))
                    {
                        const std::string q = m_cloudPickQuery;
                        const bool oneShots = m_cloudPickOneShots;
                        m_actions.push_back([cloud, q, oneShots] { cloud->SearchSamples(q, oneShots, true); });
                    }
                    ImGui::EndDisabled();
                }
                ImGui::EndTable();
            }
        }
        else
        {
            // the user's generations that are done
            if (signedIn && !v.genListLoaded && !v.genListLoading) m_actions.push_back([cloud] { cloud->LoadGenerations(); });
            ImGui::PushFont(m_fontSmall);
            ImGui::TextDisabled(signedIn ? "Sounds you made on the Generate page. They play at C4 unless their name has a note."
                                         : "Sign in to see the sounds you generated.");
            ImGui::PopFont();
            const ImGuiTableFlags flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_BordersInnerH;
            if (ImGui::BeginTable("##cloudgens", 3, flags, ImVec2(0, ImGui::GetContentRegionAvail().y - footH)))
            {
                ImGui::TableSetupScrollFreeze(0, 1);
                ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFrameHeight());
                ImGui::TableSetupColumn("Prompt", ImGuiTableColumnFlags_WidthStretch);
                ImGui::TableSetupColumn("Length");
                ImGui::TableHeadersRow();
                int shown = 0;
                for (const auto& g : v.generations)
                {
                    if (!g.Done()) continue;
                    ++shown;
                    ImGui::TableNextRow();
                    ImGui::PushID(g.id.c_str());
                    std::string title = g.prompt.substr(0, 48);
                    if (title.empty()) title = g.id;
                    ImGui::TableNextColumn();
                    pickedRow(g.id, {g.id, true, title, std::string(), -1});
                    ImGui::TableNextColumn();
                    ImGui::AlignTextToFramePadding();
                    ImGui::TextUnformatted(g.prompt.c_str());
                    ImGui::TableNextColumn();
                    ImGui::AlignTextToFramePadding();
                    if (g.durationMs > 0) ImGui::TextDisabled("%.1f s", double(g.durationMs) / 1000.0);
                    ImGui::PopID();
                }
                ImGui::EndTable();
                if (signedIn && v.genListLoaded && shown == 0) ImGui::TextDisabled("None yet.");
            }
        }

        // what is picked, and adding it
        ImGui::Separator();
        ImGui::AlignTextToFramePadding();
        if (v.account == CloudSession::Account::SigningIn)
        {
            // the code to confirm, the browser opened once for it
            if (!v.userCode.empty() && v.verificationUrl != m_openedVerificationUrl)
            {
                m_openedVerificationUrl = v.verificationUrl;
                const std::string url = v.verificationUrl;
                m_actions.push_back([url] { platform::OpenUrl(url.c_str()); });
            }
            if (v.userCode.empty())
                ImGui::TextDisabled("Starting sign-in...");
            else
            {
                ImGui::TextUnformatted("Confirm this code in your browser:");
                ImGui::SameLine();
                ImGui::TextColored(ColV(Th().accentText), "%s", v.userCode.c_str());
                ImGui::SameLine();
                if (SmallButton("Copy code")) ImGui::SetClipboardText(v.userCode.c_str());
            }
            ImGui::SameLine();
            if (SmallButton("Cancel sign-in")) m_actions.push_back([cloud] { cloud->CancelSignIn(); });
        }
        else
        {
            if (m_cloudPicked.empty())
                ImGui::TextDisabled("Tick the sounds to put in the instrument.");
            else
            {
                ImGui::Text("%d picked", int(m_cloudPicked.size()));
                ImGui::SameLine();
                if (SmallButton("Clear")) m_cloudPicked.clear();
            }
            if (!m_cloudPickGenerated && !v.sampleResults.empty())
            {
                ImGui::SameLine();
                if (SmallButton("Tick all shown"))
                    for (const auto& a : v.sampleResults)
                        m_cloudPicked[a.id] = {a.id, false, a.title, CloudSession::CreditOf(a), CloudSession::DetectedPitch(a)};
            }
        }
        const char* kAdd = signedIn ? "Add to the instrument" : "Sign in to add them";
        const float w = ImGui::CalcTextSize(kAdd).x + ImGui::CalcTextSize("Close").x + ImGui::GetStyle().FramePadding.x * 4 + ImGui::GetStyle().ItemSpacing.x;
        ImGui::SameLine(std::max(ImGui::GetCursorPosX(), ImGui::GetContentRegionMax().x - w));
        if (!signedIn)
        {
            ImGui::BeginDisabled(v.account == CloudSession::Account::Checking || v.account == CloudSession::Account::SigningIn);
            if (AccentButton(kAdd)) m_actions.push_back([cloud] { cloud->SignIn(); });
            ImGui::EndDisabled();
        }
        else
        {
            ImGui::BeginDisabled(m_cloudPicked.empty() || v.samplesFetching);
            if (AccentButton(kAdd))
            {
                std::vector<CloudSession::SampleRequest> items;
                for (const auto& [id, req] : m_cloudPicked) items.push_back(req);
                m_cloudPicked.clear();
                m_actions.push_back([cloud, items] { cloud->FetchSamples(items); });
                ImGui::CloseCurrentPopup();
            }
            ImGui::EndDisabled();
        }
        ImGui::SameLine();
        if (Button("Close")) ImGui::CloseCurrentPopup();
    });
    ImGui::EndPopup();
}

void EditorUi::DrawImportPreview(float height)
{
    const ImportPlan& plan = m_import;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 wp = ImGui::GetCursorScreenPos();
    const ImVec2 avail(ImGui::GetContentRegionAvail().x, height);
    const float gutter = 30 * m_scale, namesH = m_fontSmall->FontSize + 3 * m_scale;
    const ImVec2 a(wp.x + gutter, wp.y + 4 * m_scale);
    const ImVec2 b(wp.x + avail.x - 4 * m_scale, wp.y + avail.y - namesH - 4 * m_scale);
    if (b.x - a.x < 40 || b.y - a.y < 40) return;
    // whole octaves around the keys used, two at least
    int lo = 36, hi = 83;
    if (!plan.samples.empty())
    {
        lo = 127;
        hi = 0;
        for (const auto& smp : plan.samples)
        {
            lo = std::min(lo, smp.lokey);
            hi = std::max(hi, smp.hikey);
        }
        lo -= lo % 12;
        hi += 11 - hi % 12;
        while (hi - lo + 1 < 24 && hi < 127) hi += 12;
        hi = std::min(hi, 127);
    }
    const int nKeys = hi - lo + 1;
    const float colW = (b.x - a.x) / float(nKeys), h = b.y - a.y;
    auto keyX = [&](int k) { return a.x + float(k - lo) * colW; };
    auto velY = [&](int v) { return b.y - h * float(v) / 128.0f; };
    dl->AddRectFilled(a, b, Col(Th().screen));
    for (int k = lo; k <= hi; ++k)
    {
        if (IsBlack(k)) dl->AddRectFilled(ImVec2(keyX(k), a.y), ImVec2(keyX(k) + colW, b.y), Col(Th().screenGrid, 0.35f));
        if (k % 12 == 0) dl->AddLine(ImVec2(keyX(k), a.y), ImVec2(keyX(k), b.y), Col(Th().screenGrid, 0.9f));
    }
    ImGui::PushFont(m_fontSmall);
    for (int v : {1, 32, 64, 96, 127})
    {
        const float y = velY(v == 127 ? 128 : v == 1 ? 0 : v);
        if (v != 127 && v != 1) dl->AddLine(ImVec2(a.x, y), ImVec2(b.x, y), Col(Th().screenGrid, 0.6f));
        const std::string t = std::to_string(v);
        const ImVec2 ts = ImGui::CalcTextSize(t.c_str());
        dl->AddText(ImVec2(a.x - ts.x - 5 * m_scale, std::clamp(y - ts.y * 0.5f, a.y, b.y - ts.y)), Col(Th().textDim), t.c_str());
    }
    for (int k = lo; k <= hi; ++k)
        if (k % 12 == 0) dl->AddText(ImVec2(keyX(k) + 2 * m_scale, b.y + 2 * m_scale), Col(Th().textDim), NoteName(k).c_str());
    // the zones, a color per layer; round robins on one place counted
    dl->PushClipRect(a, b, true);
    std::map<std::array<int, 4>, int> stacks;
    int hovered = -1;
    const ImVec2 m = ImGui::GetIO().MousePos;
    const std::map<int, int> layers = ImportLayers(plan);
    for (int i = 0; i < int(plan.samples.size()); ++i)
    {
        const auto& smp = plan.samples[size_t(i)];
        const ImVec2 p0(keyX(std::max(smp.lokey, lo)) + 1, velY(smp.hivel + 1) + 1), p1(keyX(std::min(smp.hikey, hi) + 1) - 1, velY(smp.lovel - 1 < 0 ? 0 : smp.lovel - 1) - 1);
        const uint32_t c = GroupColor(layers.at(smp.dynamicRank));
        const bool guessed = smp.from == ImportSample::From::Order;
        dl->AddRectFilled(p0, p1, Col(guessed ? Th().warn : c, 0.25f), 2 * m_scale);
        dl->AddRect(p0, p1, Col(guessed ? Th().warn : c, 0.85f), 2 * m_scale);
        if (smp.root >= lo && smp.root <= hi)
        {
            const float cx = keyX(smp.root) + colW * 0.5f, ts = std::min(colW * 0.3f, 4.0f * m_scale);
            dl->AddTriangleFilled(ImVec2(cx - ts, p1.y), ImVec2(cx + ts, p1.y), ImVec2(cx, p1.y - ts * 1.4f), Col(c, 0.95f));
        }
        stacks[{smp.lokey, smp.hikey, smp.lovel, smp.hivel}]++;
        if (m.x >= p0.x && m.x < p1.x && m.y >= p0.y && m.y < p1.y) hovered = i;
    }
    for (const auto& [key, n] : stacks)
    {
        if (n < 2) continue;
        const std::string t = "x" + std::to_string(n);
        const ImVec2 ts = ImGui::CalcTextSize(t.c_str());
        const float x1 = keyX(std::min(key[1], hi) + 1), y0 = velY(key[3] + 1);
        if (x1 - keyX(std::max(key[0], lo)) > ts.x + 4 * m_scale) dl->AddText(ImVec2(x1 - ts.x - 3 * m_scale, y0 + 1 * m_scale), Col(Th().screenText), t.c_str());
    }
    if (m_importSelected >= 0 && m_importSelected < int(plan.samples.size()))
    {
        const auto& smp = plan.samples[size_t(m_importSelected)];
        dl->AddRect(ImVec2(keyX(std::max(smp.lokey, lo)), velY(smp.hivel + 1)), ImVec2(keyX(std::min(smp.hikey, hi) + 1), velY(std::max(smp.lovel - 1, 0))),
                    Col(Th().accent), 2 * m_scale, 0, 2.5f * m_scale);
    }
    dl->PopClipRect();
    dl->AddRect(a, b, Col(Th().border));
    ImGui::PopFont();
    ImGui::SetCursorScreenPos(a);
    ImGui::InvisibleButton("##ipreviewzones", ImVec2(b.x - a.x, b.y - a.y));
    if (ImGui::IsItemHovered() && hovered >= 0)
    {
        const auto& smp = plan.samples[size_t(hovered)];
        ImGui::SetTooltip("%s\nroot %s, keys %s, velocity %d - %d%s", smp.stem.c_str(), NoteName(smp.root).c_str(), KeyRange(smp.lokey, smp.hikey).c_str(), smp.lovel,
                          smp.hivel, smp.rounds > 1 ? ("\nround " + std::to_string(smp.round + 1) + " of " + std::to_string(smp.rounds)).c_str() : "");
        if (ImGui::IsItemClicked()) m_importSelected = m_importScrollTo = hovered;
    }
}

void EditorUi::DrawStructure(const SfzEngine::Info& info)
{
    const ProgramMap* prog = info.program.get();
    if (!prog || m_mapTree.empty())
    {
        ImGui::TextDisabled("No zones to show.");
        return;
    }
    const auto& mods = Modules();
    // the columns: what some block sets, and always the amp envelope and the filter
    std::vector<int> cols;
    for (int m = 0; m < kModuleCount; ++m)
        if (m == kAmpEnv || m == kFilter ||
            std::any_of(m_mapTree.begin(), m_mapTree.end(), [&](const TreeNode& n) { return n.set[size_t(m)] > 0; }))
            cols.push_back(m);

    const int selRegionNode = m_mapSelected >= 0 && m_mapSelected < int(m_mapRegionNode.size()) ? m_mapRegionNode[size_t(m_mapSelected)] : -1;
    const int selNode = NodeAt(m_mapTree, selRegionNode, m_mapEditLevel);
    const float s = m_scale;

    // the legend
    ImGui::PushFont(m_fontSmall);
    {
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const float h = ImGui::GetTextLineHeight();
        auto mark = [&](bool filled) {
            const ImVec2 p = ImGui::GetCursorScreenPos();
            const ImVec2 c0(p.x, p.y + (h - 9 * s) * 0.5f), c1(p.x + 18 * s, c0.y + 9 * s);
            if (filled)
                dl->AddRectFilled(c0, c1, Col(Th().accent), 4.5f * s);
            else
                dl->AddRect(c0, c1, Col(Th().accent, 0.6f), 4.5f * s, 0, 1.0f * s);
            ImGui::Dummy(ImVec2(18 * s, h));
            ImGui::SameLine(0, 5 * s);
        };
        mark(true);
        ImGui::TextDisabled("set in this block");
        ImGui::SameLine(0, 16 * s);
        mark(false);
        ImGui::TextDisabled("inherited from a block above");
        ImGui::SameLine(0, 16 * s);
        ImGui::TextDisabled("Click a row to change its values on the Sound tab.");
    }
    ImGui::PopFont();

    int groups = 0;
    for (const auto& n : m_mapTree) groups += n.level == kGroup ? 1 : 0;
    const bool openGroups = groups <= 12 && prog->regions.size() <= 64;

    const ImGuiTableFlags flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingFixedFit;
    if (!ImGui::BeginTable("##structure", 1 + int(cols.size()), flags, ImGui::GetContentRegionAvail())) return;
    ImGui::TableSetupScrollFreeze(1, 1);
    ImGui::TableSetupColumn("Block", ImGuiTableColumnFlags_WidthStretch);
    for (int m : cols) ImGui::TableSetupColumn(mods[size_t(m)].shortTitle, ImGuiTableColumnFlags_WidthFixed, std::max(ImGui::CalcTextSize(mods[size_t(m)].shortTitle).x, 36 * s));
    ImGui::TableNextRow(ImGuiTableRowFlags_Headers);
    for (int c = 0; c <= int(cols.size()); ++c)
    {
        ImGui::TableSetColumnIndex(c);
        ImGui::TableHeader(ImGui::TableGetColumnName(c));
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", c == 0 ? "global > master > group > zone: each block passes its values down, and a block below can set its own instead."
                                           : mods[size_t(cols[size_t(c - 1)])].tip);
    }

    auto select = [&](int id) {
        const TreeNode& n = m_mapTree[size_t(id)];
        if (n.level == kRegion)
            m_mapSelected = n.region;
        else
        {
            // the selected zone stays if it is under this block
            if (NodeAt(m_mapTree, selRegionNode, n.level) != id) m_mapSelected = n.firstRegion;
            m_mapSoundTab = true;
        }
        m_mapEditLevel = n.level;
    };
    // the selected block's branch is opened once, when the view is shown
    std::vector<int> reveal;
    if (m_mapRevealNode)
        for (int n = selNode >= 0 ? m_mapTree[size_t(selNode)].parent : -1; n >= 0; n = m_mapTree[size_t(n)].parent) reveal.push_back(n);

    std::function<void(int, const std::array<int, kModuleCount>&)> row = [&](int id, const std::array<int, kModuleCount>& inherited) {
        const TreeNode& n = m_mapTree[size_t(id)];
        const bool leaf = n.children.empty();
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        ImGuiTreeNodeFlags tf = ImGuiTreeNodeFlags_SpanAllColumns | ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_OpenOnDoubleClick;
        if (leaf) tf |= ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen;
        if (n.level >= kMaster || (n.level == kGroup && openGroups)) tf |= ImGuiTreeNodeFlags_DefaultOpen;
        if (id == selNode) tf |= ImGuiTreeNodeFlags_Selected;
        if (std::find(reveal.begin(), reveal.end(), id) != reveal.end()) ImGui::SetNextItemOpen(true);
        const bool swatch = n.level == kGroup || n.level == kRegion;
        const std::string label = (swatch ? "     " : "") + NodeLabel(*prog, n);
        const bool open = ImGui::TreeNodeEx(reinterpret_cast<void*>(intptr_t(id)), tf, "%s", label.c_str());
        if (ImGui::IsItemClicked() && !ImGui::IsItemToggledOpen()) select(id);
        if (m_mapRevealNode && id == selNode) ImGui::SetScrollHereY(0.4f);
        if (ImGui::IsItemHovered() && ImGui::TableGetHoveredColumn() == 0)
        {
            const int line = n.block >= 0 && n.block < int(prog->blocks.size()) ? prog->blocks[size_t(n.block)].line : 0;
            ImGui::SetTooltip("%s\n%s", WhereText(*prog, n.block, line).c_str(),
                              n.level == kRegion ? "Click to see this zone." : "Click to change this block's values on the Sound tab.");
        }
        if (swatch)
        {
            // the group's color, as on the map
            const int gb = n.level == kGroup ? n.block : (n.region >= 0 ? prog->regions[size_t(n.region)].groupBlock : -1);
            const auto it = m_mapGroupOrdinalByBlock.find(gb);
            const float h = ImGui::GetTextLineHeight(), sq = h * 0.55f;
            const ImVec2 p(ImGui::GetItemRectMin().x + ImGui::GetTreeNodeToLabelSpacing(), ImGui::GetItemRectMin().y + (ImGui::GetItemRectSize().y - sq) * 0.5f);
            ImGui::GetWindowDrawList()->AddRectFilled(p, ImVec2(p.x + sq, p.y + sq), Col(GroupColor(it != m_mapGroupOrdinalByBlock.end() ? it->second : 0), n.level == kRegion ? 0.55f : 1.0f), 2 * s);
        }
        for (size_t c = 0; c < cols.size(); ++c)
        {
            ImGui::TableNextColumn();
            const int m = cols[c];
            const ImVec2 p = ImGui::GetCursorScreenPos();
            const float w = ImGui::GetContentRegionAvail().x, h = ImGui::GetTextLineHeight();
            const float pw = std::min(w - 4 * s, 22 * s), ph = 9 * s;
            const ImVec2 c0(std::round(p.x + (w - pw) * 0.5f), std::round(p.y + (h - ph) * 0.5f)), c1(c0.x + pw, c0.y + ph);
            ImDrawList* dl = ImGui::GetWindowDrawList();
            if (n.set[size_t(m)] > 0)
                dl->AddRectFilled(c0, c1, Col(ModuleColor(m)), ph * 0.5f);
            else if (inherited[size_t(m)] >= 0)
                dl->AddRect(c0, c1, Col(ModuleColor(m), 0.6f), ph * 0.5f, 0, 1.0f * s);
            if (ImGui::TableGetHoveredColumn() == int(c) + 1 && ImGui::IsMouseHoveringRect(ImVec2(p.x, p.y - 2 * s), ImVec2(p.x + w, p.y + h + 2 * s)))
            {
                std::string tip;
                if (n.set[size_t(m)] > 0 && n.block >= 0)
                {
                    tip = BlockLabel(*prog, n.block) + " sets:";
                    int shown = 0;
                    for (const auto& op : prog->blocks[size_t(n.block)].opcodes)
                        if (ModuleOf(op.name) == m && shown++ < 16) tip += "\n  " + op.name + "=" + op.value;
                    if (inherited[size_t(m)] >= 0) tip += "\nIt takes the rest from " + BlockLabel(*prog, m_mapTree[size_t(inherited[size_t(m)])].block) + ".";
                }
                else if (inherited[size_t(m)] >= 0)
                    tip = "Inherited from " + WhereText(*prog, m_mapTree[size_t(inherited[size_t(m)])].block) + ".";
                else
                    tip = std::string(mods[size_t(m)].title) + ": not set here or above, the defaults play.";
                ImGui::SetTooltip("%s", tip.c_str());
            }
        }
        if (open && !leaf)
        {
            std::array<int, kModuleCount> next = inherited;
            for (int m = 0; m < kModuleCount; ++m)
                if (n.set[size_t(m)] > 0) next[size_t(m)] = id;
            for (int child : n.children) row(child, next);
            ImGui::TreePop();
        }
    };
    std::array<int, kModuleCount> none;
    none.fill(-1);
    for (size_t i = 0; i < m_mapTree.size(); ++i)
        if (m_mapTree[i].parent < 0) row(int(i), none);
    ImGui::EndTable();
    m_mapRevealNode = false;
}

void EditorUi::DrawSound(const SfzEngine::Info& info)
{
    const ProgramMap* prog = info.program.get();
    if (!prog || m_mapSelected < 0 || m_mapSelected >= int(prog->regions.size()))
    {
        ImGui::TextWrapped("Pick a zone on the map, or a row on the Structure view, to see its envelopes, filter and volume and change them.");
        return;
    }
    const auto& mods = Modules();
    const float s = m_scale;
    auto heading = [&](const char* t) {
        ImGui::Spacing();
        ImGui::PushFont(m_fontLabel);
        ImGui::TextColored(ColV(Th().textDim), "%s", Upper(t).c_str());
        ImGui::PopFont();
    };
    const auto& r = prog->regions[size_t(m_mapSelected)];
    const Chain chain = ChainOf(r);
    // the level written to; one this zone has not got: the nearest above it, else below
    int level = std::clamp(m_mapEditLevel, 0, kLevelCount - 1);
    if (chain[size_t(level)] < 0)
    {
        int lv = level;
        while (lv < kLevelCount && chain[size_t(lv)] < 0) ++lv;
        if (lv == kLevelCount)
            for (lv = level; lv > 0 && chain[size_t(lv)] < 0;) --lv;
        level = lv;
    }
    const int block = chain[size_t(level)];
    if (block < 0 || block >= int(prog->blocks.size()))
    {
        ImGui::TextDisabled("This zone has no block to write to.");
        return;
    }
    const auto& b = prog->blocks[size_t(block)];
    const int regionNode = m_mapSelected < int(m_mapRegionNode.size()) ? m_mapRegionNode[size_t(m_mapSelected)] : -1;
    const int node = NodeAt(m_mapTree, regionNode, level);
    const int zones = node >= 0 ? m_mapTree[size_t(node)].regions : 1;
    const bool canEdit = info.status == SfzEngine::Status::Ready && !m_plugin.Engine().Busy();

    // --- where the changes go: the zone's chain, global first ---
    heading("Change values in");
    bool firstChip = true;
    for (int lv = kGlobal; lv >= kRegion; --lv)
    {
        if (chain[size_t(lv)] < 0) continue;
        if (!firstChip)
        {
            ImGui::SameLine(0, 3 * s);
            ImGui::AlignTextToFramePadding();
            ImGui::TextDisabled(">");
            ImGui::SameLine(0, 3 * s);
        }
        firstChip = false;
        const int nd = NodeAt(m_mapTree, regionNode, lv);
        const std::string label = lv == kRegion ? std::string("this zone") : LevelName(lv);
        ImGui::PushID(lv);
        if (lv == level ? AccentButton(label.c_str()) : Button(label.c_str())) m_mapEditLevel = lv;
        if (ImGui::IsItemHovered())
        {
            const int n = nd >= 0 ? m_mapTree[size_t(nd)].regions : 1;
            ImGui::SetTooltip("%s\nIts values reach %d %s, except where a block below sets its own.", WhereText(*prog, chain[size_t(lv)]).c_str(), n,
                              n == 1 ? "zone" : "zones");
        }
        ImGui::PopID();
    }
    ImGui::PushFont(m_fontSmall);
    ImGui::PushStyleColor(ImGuiCol_Text, ColV(Th().textDim));
    ImGui::TextWrapped("%s - %s", WhereText(*prog, block).c_str(),
                       level == kRegion ? "this zone only" : ("reaches " + std::to_string(zones) + (zones == 1 ? " zone" : " zones")).c_str());
    ImGui::PopStyleColor();
    {
        int uses = 0;
        for (const auto& o : prog->blocks) uses += o.file == b.file && o.line == b.line && o.header == b.header ? 1 : 0;
        if (uses > 1)
            ImGui::TextColored(ColV(Th().warn), "This block is in an included file, used %d times: a change reaches every one.", uses);
    }
    ImGui::PopFont();

    // how many zones under the block set a value themselves
    if (m_mapOverridesProgram != prog || m_mapOverridesBlock != block)
    {
        m_mapOverridesProgram = prog;
        m_mapOverridesBlock = block;
        m_mapOverrides.clear();
        if (node >= 0 && level > kRegion)
        {
            std::vector<int> stack{node};
            while (!stack.empty())
            {
                const TreeNode& n = m_mapTree[size_t(stack.back())];
                stack.pop_back();
                if (n.level == kRegion && n.region >= 0)
                {
                    const Chain c = ChainOf(prog->regions[size_t(n.region)]);
                    std::set<std::string> names;
                    for (int lv = kRegion; lv < level; ++lv)
                        if (c[size_t(lv)] >= 0)
                            for (const auto& op : prog->blocks[size_t(c[size_t(lv)])].opcodes) names.insert(CanonicalOpcode(op.name));
                    for (const auto& nm : names) m_mapOverrides[nm]++;
                }
                for (int ch : n.children) stack.push_back(ch);
            }
        }
    }

    // a value at this level: just written, the block's own, or inherited from above
    struct Val
    {
        float v = 0;
        Found f;
        bool own = false;
    };
    auto valueOf = [&](const char* opcode, float def) -> Val {
        for (const auto& pend : m_mapPending)
            if (pend.block == block && pend.opcode == opcode)
            {
                if (!pend.removed) return {pend.value, {level, block, -1}, true};
                const Found up = FindValue(*prog, chain, level + 1, opcode);
                return {up.level >= 0 ? ParseOpcodeValue(prog->blocks[size_t(up.block)].opcodes[size_t(up.opcode)].value, def) : def, up, false};
            }
        const Found f = FindValue(*prog, chain, level, opcode);
        if (f.level < 0) return {def, f, false};
        return {ParseOpcodeValue(prog->blocks[size_t(f.block)].opcodes[size_t(f.opcode)].value, def), f, f.level == level};
    };
    auto textOf = [&](const Found& f) -> std::string {
        return f.level >= 0 && f.opcode >= 0 ? prog->blocks[size_t(f.block)].opcodes[size_t(f.opcode)].value : std::string();
    };
    const std::string levelName = level == kRegion ? std::string("this zone") : "<" + b.header + ">";
    auto write = [&](const SoundParam& p, float v) {
        const std::string text = FormatOpcodeValue(v, p);
        EditSfzValue(info, SetOpcodeEdit(*prog, block, p.opcode, text), std::string(p.name) + " in " + levelName, block, p.opcode, ParseOpcodeValue(text, v), false);
    };
    auto writeText = [&](const char* opcode, const std::string& text, const char* what) {
        EditSfzValue(info, SetOpcodeEdit(*prog, block, opcode, text), std::string(what) + " in " + levelName, block, opcode, 0, false);
    };
    auto remove = [&](const SoundParam& p) {
        EditSfzValue(info, RemoveOpcodeEdit(*prog, block, p.opcode), std::string(p.name) + " out of " + levelName, block, p.opcode, 0, true);
    };
    const bool customEnv = m_plugin.ParamValue(kParamEnvMode) >= 0.5;

    for (int m : {int(kAmpEnv), int(kFilter), int(kFilterEnv), int(kPitchEnv), int(kAmplifier)})
    {
        const ModuleSpec& ms = mods[size_t(m)];
        ImGui::PushID(m);
        std::vector<Val> vals;
        for (const auto& p : ms.params) vals.push_back(valueOf(p.opcode, p.def));
        Val type = m == kFilter ? valueOf("fil_type", 0) : Val{};
        // the slider being dragged shows its value in the graph too
        for (size_t i = 0; i < ms.params.size(); ++i)
        {
            ImGui::PushID(int(i));
            if (m_sliderDragId != 0 && ImGui::GetID("##s") == m_sliderDragId) vals[i].v = m_sliderDragValue;
            ImGui::PopID();
        }
        // where its values come from, for the header
        std::set<int> levels;
        for (const Val& v : vals)
            if (v.f.level >= 0) levels.insert(v.f.level);
        if (type.f.level >= 0) levels.insert(type.f.level);
        std::string where;
        for (int lv : levels) where += (where.empty() ? "" : ", ") + std::string(LevelName(lv));
        if (where.empty()) where = "defaults";

        ImGui::Spacing();
        ImGui::SetNextItemOpen(!levels.empty() || m == kAmpEnv, ImGuiCond_Once);
        const bool open = ImGui::CollapsingHeader(ms.title, ImGuiTreeNodeFlags_AllowOverlap);
        {
            ImDrawList* dl = ImGui::GetWindowDrawList();
            const ImVec2 h0 = ImGui::GetItemRectMin(), h1 = ImGui::GetItemRectMax();
            ImGui::PushFont(m_fontSmall);
            const ImVec2 ts = ImGui::CalcTextSize(where.c_str());
            dl->AddText(ImVec2(h1.x - ts.x - 10 * s, h0.y + (h1.y - h0.y - ts.y) * 0.5f), Col(Th().textDim), where.c_str());
            ImGui::PopFont();
            const float sq = 8 * s;
            dl->AddRectFilled(ImVec2(h1.x - ts.x - 16 * s - sq, h0.y + (h1.y - h0.y - sq) * 0.5f), ImVec2(h1.x - ts.x - 16 * s, h0.y + (h1.y - h0.y + sq) * 0.5f),
                              Col(ModuleColor(m)), sq * 0.5f);
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) ImGui::SetTooltip("%s\nSet in: %s", ms.tip, where.c_str());
        if (!open)
        {
            ImGui::PopID();
            continue;
        }
        if (m == kAmpEnv && customEnv)
        {
            ImGui::PushStyleColor(ImGuiCol_Text, ColV(Th().warn));
            ImGui::TextWrapped("The Instrument page's envelope is set to Custom, so it plays instead of this one.");
            ImGui::PopStyleColor();
            if (SmallButton("Play this one")) m_plugin.ChangeParamFromUi(kParamEnvMode, 0.0);
        }
        ImGui::BeginDisabled(!canEdit);
        if (m == kFilter)
        {
            const bool hasFilter = vals[0].f.level >= 0 && vals[0].v > 0;
            if (!hasFilter)
            {
                ImGui::TextDisabled("No filter: cutoff is not set for this zone.");
                if (SmallButton(("Add a low-pass filter to " + levelName).c_str())) write(ms.params[0], 8000.0f);
                ImGui::EndDisabled();
                ImGui::PopID();
                continue;
            }
            const std::string t = textOf(type.f).empty() ? std::string("lpf_2p") : textOf(type.f);
            ImGui::AlignTextToFramePadding();
            ImGui::TextDisabled("Type");
            ImGui::SameLine();
            ImGui::SetNextItemWidth(170 * s);
            if (ImGui::BeginCombo("##ftype", FilterTypeName(t).c_str()))
            {
                for (const auto& ft : kFilterTypes)
                    if (ImGui::Selectable(ft[1], t == ft[0]) && t != ft[0]) writeText("fil_type", ft[0], "Filter type");
                ImGui::EndCombo();
            }
            ImGui::SameLine();
            ImGui::PushFont(m_fontSmall);
            ImGui::AlignTextToFramePadding();
            if (type.own)
                ImGui::TextColored(ColV(ModuleColor(m)), "%s", LevelName(level));
            else
                ImGui::TextDisabled("%s", type.f.level >= 0 ? LevelName(type.f.level) : "default");
            ImGui::PopFont();
        }
        if (ms.envelope)
        {
            // the envelope's shape: times on a log scale so short and long both show; the
            // sustain a fixed stretch
            const size_t o = ms.params.size() == 7 ? 1 : 0;
            const float depth = o ? vals[0].v : 1.0f;
            auto w = [](float t) { return std::log1p(std::max(t, 0.0f) / 0.05f); };
            const float segs[6] = {w(vals[o].v), w(vals[o + 1].v), w(vals[o + 2].v), w(vals[o + 3].v), 1.4f, w(vals[o + 5].v)};
            const float sus = std::clamp(vals[o + 4].v / 100.0f, 0.0f, 1.0f);
            float total = 0;
            for (float x : segs) total += x;
            const ImVec2 p = ImGui::GetCursorScreenPos();
            const float gw = ImGui::GetContentRegionAvail().x, gh = 58 * s, pad = 5 * s;
            ImDrawList* dl = ImGui::GetWindowDrawList();
            dl->AddRectFilled(p, ImVec2(p.x + gw, p.y + gh), Col(Th().screen), 4 * s);
            const float x0 = p.x + pad, ww = gw - 2 * pad, yb = p.y + gh - pad, hh = gh - 2 * pad;
            auto X = [&](float t) { return x0 + ww * t / std::max(total, 0.001f); };
            float t = 0;
            ImVec2 pts[7];
            pts[0] = ImVec2(X(0), yb);
            t += segs[0];
            pts[1] = ImVec2(X(t), yb);
            t += segs[1];
            pts[2] = ImVec2(X(t), yb - hh);
            t += segs[2];
            pts[3] = ImVec2(X(t), yb - hh);
            t += segs[3];
            pts[4] = ImVec2(X(t), yb - hh * sus);
            t += segs[4];
            pts[5] = ImVec2(X(t), yb - hh * sus);
            t += segs[5];
            pts[6] = ImVec2(X(t), yb);
            const float alpha = depth == 0 ? 0.3f : 1.0f;
            FillUnder(dl, pts, 7, yb, Col(ModuleColor(m), 0.3f * alpha), Col(ModuleColor(m), 0.03f));
            GlowLine(dl, pts, 7, ModuleColor(m), alpha, 1.6f * s);
            // the key let go: where the release starts
            dl->AddLine(ImVec2(pts[5].x, p.y + pad), ImVec2(pts[5].x, yb), Col(Th().textDim, 0.35f), 1.0f);
            if (o)
            {
                ImGui::PushFont(m_fontSmall);
                char buf[64];
                if (depth == 0)
                    std::snprintf(buf, sizeof buf, "Depth 0: it does nothing");
                else
                    std::snprintf(buf, sizeof buf, "Depth %+.0f cents", double(depth));
                const ImVec2 ts = ImGui::CalcTextSize(buf);
                dl->AddText(ImVec2(p.x + gw - ts.x - 6 * s, p.y + 4 * s), Col(Th().screenText), buf);
                ImGui::PopFont();
            }
            ImGui::Dummy(ImVec2(gw, gh));
        }

        // the sliders
        const size_t n = ms.params.size();
        const float gap = 4 * s;
        const float cw = std::floor(std::min((ImGui::GetContentRegionAvail().x - gap * float(n - 1)) / float(n), 58 * s));
        const float sh = 112 * s;
        bool openType = false;
        int typeParam = -1;
        for (size_t i = 0; i < n; ++i)
        {
            const SoundParam& p = ms.params[i];
            const Val& val = vals[i];
            if (i) ImGui::SameLine(0, gap);
            ImGui::BeginGroup();
            ImGui::PushID(int(i));
            float v = val.v;
            const float lo = p.scale == SoundScale::Linear ? std::min(p.lo, v) : p.lo, hi = std::max(p.hi, v);
            CenteredText(m_fontSmall, ParamText(p, v), ColV(val.own ? Th().text : Th().textDim), cw);
            if (SoundSlider("##s", p, v, lo, hi, ImVec2(cw, sh), ModuleColor(m), val.own)) write(p, v);
            const bool sliderHovered = ImGui::IsItemHovered();
            if (sliderHovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
            {
                openType = true;
                typeParam = int(i);
            }
            if (sliderHovered && ImGui::IsMouseReleased(ImGuiMouseButton_Right)) ImGui::OpenPopup("##menu");
            const auto ov = level > kRegion ? m_mapOverrides.find(p.opcode) : m_mapOverrides.end();
            const int overrides = ov != m_mapOverrides.end() ? ov->second : 0;
            if (sliderHovered && m_sliderDragId == 0)
            {
                std::string tip = std::string(p.name) + " (" + p.opcode + "): " + ParamTextWithUnit(p, val.v) + "\n";
                if (val.own)
                    tip += "Set in " + levelName + (val.f.opcode >= 0 ? ", line " + std::to_string(prog->blocks[size_t(block)].opcodes[size_t(val.f.opcode)].line) : "") + ".";
                else if (val.f.level >= 0)
                    tip += "Inherited from " + WhereText(*prog, val.f.block, prog->blocks[size_t(val.f.block)].opcodes[size_t(val.f.opcode)].line) +
                           ".\nDragging it sets it in " + levelName + ".";
                else
                    tip += "Not set: the default plays. Dragging it sets it in " + levelName + ".";
                if (overrides > 0)
                    tip += "\n" + std::to_string(overrides) + " of the " + std::to_string(zones) + " zones set their own: this one does not reach them.";
                tip += std::string("\n") + p.tip + "\nDrag (Shift: finer). Double-click to type a value; right-click for more.";
                ImGui::SetTooltip("%s", tip.c_str());
            }
            if (ImGui::BeginPopup("##menu"))
            {
                ImGui::TextDisabled("%s - %s", p.name, p.opcode);
                ImGui::Separator();
                if (ImGui::MenuItem("Type a value..."))
                {
                    openType = true;
                    typeParam = int(i);
                }
                if (val.own)
                {
                    const Found up = FindValue(*prog, chain, level + 1, p.opcode);
                    const std::string then =
                        up.level >= 0 ? std::string(LevelName(up.level)) + "'s " + textOf(up) : "the default, " + ParamTextWithUnit(p, p.def);
                    if (ImGui::MenuItem(("Take it out of " + levelName + " (then: " + then + ")").c_str())) remove(p);
                }
                else if (val.f.level > level)
                {
                    if (ImGui::MenuItem(("Go to " + std::string(LevelName(val.f.level)) + ", where it is set").c_str())) m_mapEditLevel = val.f.level;
                }
                if (p.def >= p.lo && val.v != p.def && ImGui::MenuItem(("Set to the default, " + ParamTextWithUnit(p, p.def)).c_str())) write(p, p.def);
                const std::string file = val.f.level >= 0 ? prog->blocks[size_t(val.f.block)].file : b.file;
                if (ImGui::MenuItem(("Open " + FileNameOf(file)).c_str())) m_openInEditor = file;
                ImGui::EndPopup();
            }
            CenteredText(m_fontLabel, p.label, ColV(Th().textDim), cw);
            if (val.own)
                CenteredText(m_fontSmall, LevelName(level), ColV(ModuleColor(m)), cw);
            else
                CenteredText(m_fontSmall, val.f.level >= 0 ? LevelName(val.f.level) : "default", ColV(Th().textDim, 0.8f), cw);
            if (overrides > 0) CenteredText(m_fontSmall, std::to_string(overrides) + " own", ColV(Th().warn), cw);
            ImGui::PopID();
            ImGui::EndGroup();
        }
        if (openType && typeParam >= 0)
        {
            const SoundParam& p = ms.params[size_t(typeParam)];
            m_mapTypeIn = p.opcode;
            std::snprintf(m_mapTypeBuf, sizeof m_mapTypeBuf, "%s", FormatOpcodeValue(vals[size_t(typeParam)].v, p).c_str());
            ImGui::OpenPopup("##typein");
        }
        if (ImGui::BeginPopup("##typein"))
        {
            for (const auto& p : ms.params)
                if (m_mapTypeIn == p.opcode)
                {
                    ImGui::Text("%s (%s)", p.name, p.opcode);
                    if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
                    ImGui::SetNextItemWidth(110 * s);
                    if (ImGui::InputText("##v", m_mapTypeBuf, sizeof m_mapTypeBuf, ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_CharsScientific))
                    {
                        const float nv = ParseOpcodeValue(m_mapTypeBuf, NAN);
                        if (std::isfinite(nv)) write(p, nv);
                        ImGui::CloseCurrentPopup();
                    }
                    ImGui::SameLine();
                    ImGui::TextDisabled("%s", p.unit);
                }
            ImGui::EndPopup();
        }
        ImGui::EndDisabled();
        ImGui::PopID();
    }

    // the rest of the sound: shown, changed in the text editor
    std::string others;
    for (int m : {int(kFilter2), int(kLfo), int(kFlexEg), int(kEq)})
    {
        bool set = false;
        for (int lv = 0; lv < kLevelCount && !set; ++lv)
            if (chain[size_t(lv)] >= 0)
                for (const auto& op : prog->blocks[size_t(chain[size_t(lv)])].opcodes)
                    if (ModuleOf(op.name) == m)
                    {
                        set = true;
                        break;
                    }
        if (set) others += (others.empty() ? "" : ", ") + std::string(mods[size_t(m)].title);
    }
    if (!others.empty())
    {
        heading("Also in this zone");
        ImGui::TextWrapped("%s: change them in the text editor (the Zone tab lists their opcodes).", others.c_str());
        if (SmallButton("Open in text editor")) m_openInEditor = b.file;
    }
}

// ---- sample edits --------------------------------------------------------------------------------

namespace
{
std::string U8Of(const std::filesystem::path& p)
{
    const auto u = p.u8string();
    return std::string(u.begin(), u.end());
}

/// A path to compare with another: normal, and on Windows in one case.
std::string PathKey(const std::filesystem::path& p)
{
    const auto u = p.lexically_normal().generic_u8string();
    std::string s(u.begin(), u.end());
#ifdef _WIN32
    for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
#endif
    return s;
}

std::string LowerAscii(std::string s)
{
    for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

bool IsAudioFile(const std::filesystem::path& p)
{
    const std::string ext = LowerAscii(U8Of(p.extension()));
    return ext == ".wav" || ext == ".flac" || ext == ".ogg" || ext == ".aif" || ext == ".aiff" || ext == ".mp3" || ext == ".wv";
}

std::string SizeText(int64_t bytes)
{
    char t[32];
    if (bytes >= (int64_t(1) << 20))
        std::snprintf(t, sizeof t, "%.1f MB", double(bytes) / double(1 << 20));
    else
        std::snprintf(t, sizeof t, "%d KB", int((bytes + 1023) / 1024));
    return t;
}
} // namespace

void EditorUi::DrawEditsBar(const SfzEngine::Info& info)
{
    if (info.status != SfzEngine::Status::Ready || info.path.empty() || !info.program) return;
    // "Apply" wrote the .sfz: once it has loaded again, the samples nothing plays any more
    if (m_applyReloading && info.path == m_applyPath && info.program != m_applyProgram && !m_plugin.Engine().Busy())
    {
        m_applyReloading = false;
        m_applyProgram = nullptr;
        FindUnusedSamples(info);
    }
    // development aid: an edit set once the instrument is there
    if (!m_devEdit.empty())
    {
        SampleEdit e;
        float v[5] = {-1, 1, 0, 0, 0};
        const char* p = m_devEdit.c_str();
        for (int i = 0; i < 5 && *p; ++i)
        {
            char* end = nullptr;
            v[i] = std::strtof(p, &end);
            p = *end == ',' ? end + 1 : end;
        }
        e.region = int(v[0]);
        if (e.region >= 0 && e.region < int(info.program->regions.size()))
        {
            e.sample = info.program->regions[size_t(e.region)].sample;
            e.stretch = v[1];
            e.resample = v[2];
            e.pitch = v[3];
            e.formant = v[4];
            SetZoneEdit(info, e);
            m_mapSelected = e.region;
        }
        m_devEdit.clear();
    }

    const std::vector<SampleEdit> edits = m_plugin.Engine().GetEdits();
    int count = 0;
    for (const SampleEdit& e : edits) count += e.Identity() ? 0 : 1;
    if (count == 0) return; // the zone panel is where edits start

    ImGui::PushFont(m_fontSmall);
    bool on = m_plugin.Engine().EditsOn();
    if (ImGui::Checkbox("Hear sample edits", &on)) m_plugin.SetEdits(edits, on);
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
        ImGui::SetTooltip("Off: every zone plays its sample as the .sfz has it, to compare by ear.\n"
                          "The edits are kept; the .sfz and its folder change only when you press Apply all changes.");

    const EditPlan* plan = info.edits.get();
    const int total = plan ? int(plan->jobs.size()) : 0;
    const int done = plan ? plan->done.load(std::memory_order_acquire) : 0;
    const int failed = plan ? plan->failed.load(std::memory_order_acquire) : 0;
    ImGui::SameLine(0, 14 * m_scale);
    std::string line;
    uint32_t color = Th().textDim;
    if (!on)
        line = std::to_string(count) + (count == 1 ? " zone edited, not heard now" : " zones edited, not heard now");
    else if (!plan || done + failed < total)
        line = "Rendering edits: " + std::to_string(done + failed) + " of " + std::to_string(total) + "...";
    else if (!info.editsError.empty())
    {
        line = info.editsError;
        color = Th().error;
    }
    else if (total > 0 && !info.editsPlaying)
        line = "Loading the edited samples...";
    else
    {
        line = std::to_string(done) + (done == 1 ? " zone edited, playing" : " zones edited, playing");
        if (count > total) line += " (" + std::to_string(count - total) + " bypassed or not fitting their zone)";
        color = Th().ok;
    }
    ImGui::AlignTextToFramePadding();
    ImGui::TextColored(ColV(color), "%s", line.c_str());
    if (failed && plan && ImGui::IsItemHovered())
    {
        std::lock_guard<std::mutex> lk(const_cast<EditPlan*>(plan)->errorMutex);
        ImGui::SetTooltip("%s", plan->firstError.c_str());
    }

    const bool ready = on && plan && info.editsPlaying && done > 0 && done + failed == total && !m_plugin.Engine().EditsBusy() && !m_applyReloading;
    ImGui::SameLine(0, 14 * m_scale);
    ImGui::BeginDisabled(!ready);
    if (AccentButton("Apply all changes") || (ready && m_devApplyEdits))
    {
        m_devApplyEdits = false;
        ApplyEdits(info);
    }
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal | ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("Writes each edited sample as a new WAV file next to its source and points its zone at it in the .sfz\n"
                          "(Undo takes the .sfz back). Then lists the samples in the instrument's folder that nothing plays any more,\n"
                          "to move to the %s if you want.",
                          platform::TrashName());
    ImGui::PopFont();
}

void EditorUi::SetZoneEdit(const SfzEngine::Info& info, const SampleEdit& e)
{
    std::vector<SampleEdit> edits = m_plugin.Engine().GetEdits();
    edits.erase(std::remove_if(edits.begin(), edits.end(), [&](const SampleEdit& x) { return x.region == e.region; }), edits.end());
    if (!e.Identity()) edits.push_back(e);
    std::sort(edits.begin(), edits.end(), [](const SampleEdit& a, const SampleEdit& b) { return a.region < b.region; });
    m_plugin.SetEdits(edits, m_plugin.Engine().EditsOn());
    (void)info;
}

void EditorUi::DrawZoneEdit(const SfzEngine::Info& info, int region)
{
    const ProgramMap* prog = info.program.get();
    if (!prog || region < 0 || region >= int(prog->regions.size())) return;
    const auto& r = prog->regions[size_t(region)];
    ImGui::Spacing();
    ImGui::PushFont(m_fontLabel);
    ImGui::TextColored(ColV(Th().textDim), "%s", Upper("Edit sample").c_str());
    ImGui::PopFont();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
        ImGui::SetTooltip("Changes this zone's sample for this zone alone, in three steps, each left out at 0:\n"
                          "length (time stretch), resampling (pitch and formants move together, like playing it faster),\n"
                          "and a pitch shift that keeps the formants, with a formant shift of its own (Signalsmith Stretch).\n"
                          "It is rendered in the background and heard at once; the file and the .sfz stay as they are\n"
                          "until Apply all changes.");
    std::string why;
    if (!CanEditZone(*prog, info.path, region, &why))
    {
        ImGui::TextDisabled("%s", why.c_str());
        return;
    }
    SampleEdit cur;
    cur.region = region;
    cur.sample = r.sample;
    for (const SampleEdit& e : m_plugin.Engine().GetEdits())
        if (e.region == region && e.sample == r.sample) cur = e;
    if (!m_editDragging || m_editDraft.region != region) m_editDraft = cur;
    SampleEdit& d = m_editDraft;
    bool commit = false, dragging = false;
    const float w = std::max(120 * m_scale, ImGui::GetContentRegionAvail().x - 110 * m_scale);
    auto slider = [&](const char* label, const char* id, float* v, float lo, float hi, const char* fmt, ImGuiSliderFlags flags, float neutral,
                      const char* tip) {
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(label);
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) ImGui::SetTooltip("%s", tip);
        ImGui::SameLine(100 * m_scale);
        ImGui::SetNextItemWidth(w);
        ImGui::SliderFloat(id, v, lo, hi, fmt, flags | ImGuiSliderFlags_AlwaysClamp);
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
            ImGui::SetTooltip("%s\nCtrl+click to type a value, right-click to set it back.", tip);
        if (ImGui::IsItemClicked(ImGuiMouseButton_Right))
        {
            *v = neutral;
            commit = true;
        }
        dragging = dragging || ImGui::IsItemActive();
        commit = commit || ImGui::IsItemDeactivatedAfterEdit();
    };
    ImGui::PushID("zoneEdit");
    slider("Length", "##len", &d.stretch, 0.25f, 4.0f, "x %.3f", ImGuiSliderFlags_Logarithmic, 1.0f,
           "Time stretch: 2 makes the sample twice as long, 0.5 half as long; the pitch stays.");
    slider("Resample", "##rs", &d.resample, -24.0f, 24.0f, "%+.2f st", 0, 0.0f,
           "Pitch shift by resampling, in semitones: the formants move with the pitch (and the sample gets shorter going up).");
    slider("Pitch", "##pitch", &d.pitch, -24.0f, 24.0f, "%+.2f st", 0, 0.0f,
           "Pitch shift that keeps the formants where they are, in semitones (cents as decimals: 0.10 = 10 cents).");
    slider("Formants", "##formant", &d.formant, -24.0f, 24.0f, "%+.2f st", 0, 0.0f,
           "Moves the formants on their own, in semitones, on top of the pitch shift.");
    m_editDragging = dragging;
    bool bypass = d.bypass;
    if (ImGui::Checkbox("Bypass", &bypass))
    {
        d.bypass = bypass;
        commit = true;
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) ImGui::SetTooltip("Hear this zone without its edit (A/B); the edit is kept.");
    ImGui::SameLine();
    bool inTune = d.inTune;
    if (ImGui::Checkbox("Keep in tune", &inTune))
    {
        d.inTune = inTune;
        commit = true;
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
        ImGui::SetTooltip("On: the zone's root key moves with the pitch shift (the cents left over go to its tune),\n"
                          "so its keys play the notes they did and only the sound changes.\n"
                          "Off: the zone plays higher or lower by the shift, to retune a sample that is off.");
    // a zone that plays a sample far from where it was recorded: the shift split the way that sounded
    // best on pianos, 40% of it by resampling (the formants move that far), the rest keeping them
    const int target = (int(r.loKey) + int(r.hiKey)) / 2;
    if ((r.keyCenter < r.loKey || r.keyCenter > r.hiKey) && r.loKey <= r.hiKey)
    {
        ImGui::SameLine();
        const float D = float(target - int(r.keyCenter));
        if (SmallButton(("Match " + NoteName(target)).c_str()))
        {
            d.resample = std::round(0.4f * D * 100.0f) / 100.0f;
            d.pitch = D - d.resample;
            d.formant = 0;
            d.inTune = true;
            commit = true;
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
            ImGui::SetTooltip("This zone plays a sample recorded on %s around %s: shift it %+.0f semitones,\n"
                              "40%% of it by resampling and the rest keeping the formants, so the formants move 40%% of the way.",
                              NoteName(r.keyCenter).c_str(), NoteName(target).c_str(), double(D));
    }
    if (!cur.Identity() || cur.bypass)
    {
        ImGui::SameLine();
        if (SmallButton("Reset"))
        {
            d = SampleEdit();
            d.region = region;
            d.sample = r.sample;
            commit = true;
        }
    }
    // how this zone's edit stands
    if (!cur.Identity())
    {
        std::string line;
        uint32_t color = Th().textDim;
        const EditPlan* plan = info.edits.get();
        int state = -1;
        if (plan)
            for (size_t i = 0; i < plan->jobs.size(); ++i)
                if (plan->jobs[i].region == region) state = plan->state[i].load(std::memory_order_acquire);
        if (cur.bypass)
            line = "Bypassed: the zone plays its sample as it is";
        else if (!m_plugin.Engine().EditsOn())
            line = "Sample edits are not heard now (Hear sample edits)";
        else if (state == 0 || state < 0)
            line = "Rendering...";
        else if (state == 2)
        {
            line = "Could not be rendered";
            color = Th().error;
        }
        else if (!info.editsPlaying)
            line = "Loading...";
        else
        {
            char t[96];
            std::snprintf(t, sizeof t, "Playing the edited sample (%.2fx as long)", cur.LengthRatio());
            line = t;
            color = Th().ok;
        }
        ImGui::PushFont(m_fontSmall);
        ImGui::TextColored(ColV(color), "%s", line.c_str());
        ImGui::PopFont();
    }
    // copies of the zone, each with an edit of its own
    if (SmallButton("Duplicate")) CopyZone(info, region, false);
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
        ImGui::SetTooltip("Puts a copy of this zone right after it in the .sfz (with undo): a layer on the same keys.\n"
                          "Drag it on the map to other keys or velocities, and give it an edit of its own.");
    if (r.loKey < r.hiKey)
    {
        ImGui::SameLine();
        if (SmallButton("One zone per key")) CopyZone(info, region, true);
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
            ImGui::SetTooltip("Splits this zone into %d zones of one key each, all playing this sample from the same root,\n"
                              "so each key can get an edit of its own.",
                              int(r.hiKey) - int(r.loKey) + 1);
    }
    ImGui::PopID();
    if (commit)
    {
        m_editDragging = false;
        d.stretch = std::clamp(std::round(d.stretch * 1000.0f) / 1000.0f, 0.25f, 4.0f);
        for (float* v : {&d.resample, &d.pitch, &d.formant}) *v = std::clamp(std::round(*v * 100.0f) / 100.0f, -24.0f, 24.0f);
        SetZoneEdit(info, d);
    }
}

void EditorUi::CopyZone(const SfzEngine::Info& info, int region, bool perKey)
{
    const ProgramMap* prog = info.program.get();
    if (!prog) return;
    std::string content;
    if (!ReadWholeFile(info.path, content))
    {
        m_mapStatus = "Could not read " + FileNameOf(info.path) + ".";
        return;
    }
    std::vector<TextEdit> edits;
    int added = 0;
    std::string error;
    if (!ZoneCopyEdits(*prog, info.path, content, region, perKey, edits, added, error))
    {
        m_mapStatus = error;
        return;
    }
    const std::vector<SampleEdit> before = m_plugin.Engine().GetEdits();
    const bool on = m_plugin.Engine().EditsOn();
    if (!EditSfz(info, edits, perKey ? "One zone per key" : "Duplicate zone")) return;
    // the regions after it moved down; the copies take the zone's edit along
    std::vector<SampleEdit> next;
    for (SampleEdit e : before)
    {
        const bool own = e.region == region && e.sample == prog->regions[size_t(region)].sample;
        if (e.region > region) e.region += added;
        next.push_back(e);
        if (own)
            for (int k = 1; k <= added; ++k)
            {
                SampleEdit c = e;
                c.region = region + k;
                next.push_back(c);
            }
    }
    m_plugin.SetEdits(next, on);
    if (!perKey) m_mapSelected = region + 1;
    m_applyPath = info.path; // the note below shows for this instrument
    m_mapNote = perKey ? "Split into " + std::to_string(added + 1) + " zones, one per key." : std::string("Duplicated: drag the copy on the map.");
}

void EditorUi::ApplyEdits(const SfzEngine::Info& info)
{
    namespace fs = std::filesystem;
    const EditPlan* plan = info.edits.get();
    const ProgramMap* prog = info.program.get();
    if (!plan || !prog) return;
    m_mapStatus.clear();
    m_mapNote.clear();
    std::string content;
    if (!ReadWholeFile(info.path, content) || content != plan->content)
    {
        m_mapStatus = "The .sfz has changed since it was loaded; load it again first.";
        return;
    }
    // the files the program plays: an edited sample never takes one's name
    const fs::path folder = FsPath(info.path).parent_path();
    std::set<std::string> used;
    for (const auto& r : prog->regions)
        if (!r.generator && !r.sample.empty())
        {
            const fs::path rel = FsPath(r.sample);
            used.insert(PathKey(rel.is_absolute() ? rel : folder / rel));
        }
    for (const auto& j : plan->jobs) used.insert(PathKey(FsPath(j.source)));

    std::vector<EditJob> jobs;
    std::vector<std::string> values;
    std::map<std::string, std::string> written; // destination -> the cache file it holds
    std::vector<fs::path> created;              // files that were not there before
    auto undoFiles = [&] {
        std::error_code ec;
        for (const auto& f : created) fs::remove(f, ec);
    };
    for (size_t i = 0; i < plan->jobs.size(); ++i)
    {
        if (plan->state[i].load(std::memory_order_acquire) != 1) continue;
        const EditJob& job = plan->jobs[i];
        const fs::path dir = FsPath(job.source).parent_path();
        const std::string base = AppliedEditName(job);
        std::string name = base;
        fs::path dest;
        for (int n = 2;; ++n)
        {
            dest = dir / FsPath(name);
            const std::string key = PathKey(dest);
            const auto w = written.find(key);
            if (w != written.end() ? w->second == job.cacheFile : !used.count(key)) break;
            const size_t dot = base.rfind('.');
            name = base.substr(0, dot) + "_" + std::to_string(n) + base.substr(dot);
        }
        const std::string key = PathKey(dest);
        if (!written.count(key))
        {
            std::error_code ec;
            const bool existed = fs::exists(dest, ec);
            fs::copy_file(FsPath(job.cacheFile), dest, fs::copy_options::overwrite_existing, ec);
            if (ec)
            {
                undoFiles();
                m_mapStatus = "Could not write " + name + ": is the folder read-only?";
                return;
            }
            if (!existed) created.push_back(dest);
            written[key] = job.cacheFile;
        }
        jobs.push_back(job);
        values.push_back(AppliedEditValue(*prog, job.region, name));
    }
    std::vector<TextEdit> edits;
    std::string error;
    if (jobs.empty() || !EditZoneEdits(*prog, info.path, content, jobs, values, edits, error))
    {
        undoFiles();
        m_mapStatus = jobs.empty() ? "No edit to apply." : error;
        return;
    }
    std::vector<SampleEdit> left = m_plugin.Engine().GetEdits();
    const bool on = m_plugin.Engine().EditsOn();
    if (!EditSfz(info, edits, "Apply the sample edits"))
    {
        undoFiles();
        if (m_mapStatus.empty()) m_mapStatus = "Could not change the .sfz.";
        return;
    }
    // the applied zones play their new files as they are now: their edits are done
    left.erase(std::remove_if(left.begin(), left.end(),
                              [&](const SampleEdit& e) { return std::any_of(jobs.begin(), jobs.end(), [&](const EditJob& j) { return j.region == e.region; }); }),
               left.end());
    m_plugin.SetEdits(left, on);
    m_applyReloading = true;
    m_applyPath = info.path;
    m_applyProgram = info.program;
    m_applyWritten = int(written.size());
    m_mapNote = "Applied: " + std::to_string(m_applyWritten) + (m_applyWritten == 1 ? " sample written" : " samples written") + ", the .sfz changed.";
}

void EditorUi::FindUnusedSamples(const SfzEngine::Info& info)
{
    namespace fs = std::filesystem;
    const ProgramMap* prog = info.program.get();
    if (!prog) return;
    const fs::path folder = FsPath(info.path).parent_path();
    std::set<std::string> used;
    for (const auto& r : prog->regions)
        if (!r.generator && !r.sample.empty())
        {
            const fs::path rel = FsPath(r.sample);
            used.insert(PathKey(rel.is_absolute() ? rel : folder / rel));
        }
    // only inside the instrument's folder; another .sfz there may play a file too: a file whose name
    // any .sfz in the folder mentions is kept
    std::vector<std::string> sfzTexts;
    std::vector<fs::path> audio;
    std::error_code ec;
    int seen = 0;
    for (fs::recursive_directory_iterator it(folder, fs::directory_options::skip_permission_denied, ec), end; !ec && it != end; it.increment(ec))
    {
        if (++seen > 20000) break; // not an instrument's folder
        if (it.depth() > 4) it.disable_recursion_pending();
        if (!it->is_regular_file(ec)) continue;
        const fs::path& p = it->path();
        if (LowerAscii(U8Of(p.extension())) == ".sfz")
        {
            std::string t;
            if (ReadWholeFile(U8Of(p), t)) sfzTexts.push_back(LowerAscii(std::move(t)));
        }
        else if (IsAudioFile(p))
            audio.push_back(p);
    }
    m_unused.clear();
    for (const auto& p : audio)
    {
        if (used.count(PathKey(p))) continue;
        const std::string name = LowerAscii(U8Of(p.filename()));
        if (std::any_of(sfzTexts.begin(), sfzTexts.end(), [&](const std::string& t) { return t.find(name) != std::string::npos; })) continue;
        UnusedFile f;
        f.path = U8Of(p);
        const auto rel = p.lexically_relative(folder).generic_u8string();
        f.shown.assign(rel.begin(), rel.end());
        f.bytes = int64_t(fs::file_size(p, ec));
        if (ec) f.bytes = 0;
        m_unused.push_back(std::move(f));
    }
    std::sort(m_unused.begin(), m_unused.end(), [](const UnusedFile& a, const UnusedFile& b) { return a.shown < b.shown; });
    m_unusedFolder = U8Of(folder);
    m_unusedSfz = FileNameOf(info.path);
    if (m_unused.empty())
        m_mapNote += " No sample in the folder is left unused.";
    else
        m_openUnused = true;
}

void EditorUi::DrawUnusedSamples()
{
    static const char* kTitle = "Unused samples";
    if (m_openUnused)
    {
        ImGui::OpenPopup(kTitle);
        m_openUnused = false;
    }
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(std::min(vp->WorkSize.x * 0.9f, 720 * m_scale), std::min(vp->WorkSize.y * 0.8f, 520 * m_scale)), ImGuiCond_Appearing);
    if (!ImGui::BeginPopupModal(kTitle, nullptr, ImGuiWindowFlags_NoSavedSettings)) return;
    int checked = 0;
    int64_t bytes = 0;
    for (const auto& f : m_unused)
        if (f.trash)
        {
            ++checked;
            bytes += f.bytes;
        }
    ImGui::TextWrapped("%d %s in %s %s not played by %s, and no other .sfz in the folder names %s. "
                       "Move the checked ones to the %s? You can take them back from there.",
                       int(m_unused.size()), m_unused.size() == 1 ? "file" : "files", m_unusedFolder.c_str(), m_unused.size() == 1 ? "is" : "are",
                       m_unusedSfz.c_str(), m_unused.size() == 1 ? "it" : "them", platform::TrashName());
    const float footer = ImGui::GetFrameHeightWithSpacing() + ImGui::GetStyle().ItemSpacing.y;
    ImGui::BeginChild("##unused", ImVec2(0, -footer), ImGuiChildFlags_Borders);
    for (size_t i = 0; i < m_unused.size(); ++i)
    {
        ImGui::PushID(int(i));
        ImGui::Checkbox(m_unused[i].shown.c_str(), &m_unused[i].trash);
        ImGui::SameLine();
        ImGui::TextDisabled("%s", SizeText(m_unused[i].bytes).c_str());
        ImGui::PopID();
    }
    ImGui::EndChild();
    const std::string move = "Move " + std::to_string(checked) + (checked == 1 ? " file" : " files") + " (" + SizeText(bytes) + ") to the " +
                             platform::TrashName();
    ImGui::BeginDisabled(checked == 0);
    if (AccentButton(move.c_str()))
    {
        std::vector<std::string> paths;
        for (const auto& f : m_unused)
            if (f.trash) paths.push_back(f.path);
        int moved = 0;
        std::string error;
        const bool ok = platform::MoveToTrash(m_nativeWindow, paths, moved, error);
        m_mapNote += " " + std::to_string(moved) + (moved == 1 ? " unused file" : " unused files") + " moved to the " + platform::TrashName() + ".";
        if (!ok) m_mapStatus = error;
        m_unused.clear();
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (Button("Keep them") || ImGui::IsKeyPressed(ImGuiKey_Escape))
    {
        m_unused.clear();
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

} // namespace scp
