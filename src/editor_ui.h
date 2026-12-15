#pragma once
// EditorUi: the Dear ImGui content of the plugin window, shared by all platforms.
// The platform EditorWindow owns the ImGui context and makes it current before calling in.

#include "cloud_session.h"
#include "local_scan.h"
#include "sfz_engine.h"
#include "sfz_import.h"
#include "sfz_sound.h"

#include <clap/clap.h>

#include <array>
#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <memory>
#include <string>
#include <vector>

struct ImDrawList;
struct ImFont;
struct ImVec2;

namespace scp
{

class PlayerPlugin;
class SampleWaveCache;
struct KeyMap;

class EditorUi
{
public:
    EditorUi(PlayerPlugin& plugin, void* nativeWindow);
    ~EditorUi(); ///< waits for an instrument being written (cancelled)

    /// (Re)builds fonts and style for a DPI scale. Call with the context current, before a frame.
    /// scale: layout units per point; rasterizerDensity: pixels per layout unit for glyphs and the
    /// logotype (2 on a Retina display laid out in points, 1 where layout is in pixels).
    void SetupFontsAndStyle(float scale, float rasterizerDensity = 1.0f);
    /// One ImGui frame (between NewFrame and Render).
    void Frame();
    /// Actions that run a native modal loop (file dialog). Call after the frame was rendered, never
    /// inside it; the window must not render re-entrantly while this runs.
    void RunDeferredActions();
    /// A file dropped onto the window (UTF-8).
    /// Files dropped on the editor: an .sfz loads; audio files (or folders of them) start a new
    /// instrument on the Mapping page.
    void OnFilesDropped(const std::vector<std::string>& utf8Paths);
    /// True once after the font atlas got new pixels (a cover): the window uploads its texture
    /// again before the next frame.
    bool TakeTextureDirty()
    {
        const bool dirty = m_textureDirty;
        m_textureDirty = false;
        return dirty;
    }

private:
    enum class Tab
    {
        Instrument,
        Cloud,
        Settings, ///< opened with the gear
        Mapping,  ///< zones and opcodes of the program; on in the settings
    };
    enum class CloudMode
    {
        Catalog,
        Library,
        Disk,
        Generate,
    };
    enum class FolderPick
    {
        None,
        Library,
        SampleFolder,
    };

    void DrawHeader();
    /// The instrument page's panel: the program strip over the sound shaping sections.
    void DrawInstrument(float height);
    float ProgramStripHeight() const;
    /// The program's tile, display and buttons.
    void DrawProgramStrip(const SfzEngine::Info& info, const std::string& assetId);
    /// The instrument's display: arrows, name, credits with links, numbers; a and b in screen space.
    void DrawInstrumentDisplay(const SfzEngine::Info& info, const std::string& assetId, const std::optional<samplecloud::Asset>& asset, ImVec2 a,
                               ImVec2 b);
    /// Loads the instrument dir places after (1) or before (-1) the loaded one on disk.
    void StepProgram(int dir);
    /// Loads an .sfz from disk, with the sample.cloud program it was loaded as before, if any.
    void LoadProgram(const std::string& path);
    /// Text that opens url when clicked (after the frame); returns its width.
    float Link(ImDrawList* dl, ImVec2 pos, const std::string& text, const std::string& url, uint32_t rgb, const char* id);
    void DrawModules(float height);
    void DrawKeyboard(const KeyMap* map, float height);
    /// The standalone app: notes from the computer keyboard (Z..M and Q..P rows, arrows for octave and velocity).
    bool ComputerKeysOn() const;
    void PlayComputerKeys();
    void ReleaseComputerKeys();
    /// "Playing: <sample> (<note>), ..." for the keyboard's status line; empty when nothing sounds.
    std::string PlayingSamplesText();
    /// The volume fader with the level meter, across w at p (screen space), h high.
    void DrawMasterFader(ImVec2 p, float w, float h);
    void DrawVolumeValue(ImVec2 p, float w, float h);
    void DrawAbout();
    void DrawSettings();
    /// Sample edits, on the Mapping page: hear them or not, how far the rendering is, and "Apply all
    /// changes".
    void DrawEditsBar(const SfzEngine::Info& info);
    /// The selected zone's edit: length, resampling, pitch with the formants kept, formants; A/B;
    /// copies of the zone.
    void DrawZoneEdit(const SfzEngine::Info& info, int region);
    /// Sets (or, when it changes nothing, drops) a zone's edit.
    void SetZoneEdit(const SfzEngine::Info& info, const SampleEdit& e);
    /// A copy of the zone right after it, or the zone split into one zone per key; edits follow.
    void CopyZone(const SfzEngine::Info& info, int region, bool perKey);
    /// Writes the edited samples next to their sources and points their zones at them in the .sfz.
    void ApplyEdits(const SfzEngine::Info& info);
    /// After "Apply", once the instrument has loaded again: the samples in its folder nothing plays.
    void FindUnusedSamples(const SfzEngine::Info& info);
    /// The list of them, to move to the trash or keep.
    void DrawUnusedSamples();
    /// The Mapping page: the program's zones by key and velocity, one layer at a time, and the
    /// opcodes of the selected one.
    void DrawMapping();
    void DrawZoneMap(const SfzEngine::Info& info);
    void DrawZoneDetails(const SfzEngine::Info& info);
    /// The voices sounding now; with "Follow" on, a new note selects the zone it plays.
    void TrackPlayingZones(const SfzEngine::Info& info);
    /// Selects a zone and widens the layer choice (round, random, articulation) until it shows.
    void SelectZone(int region);
    /// Under the map: the selected zone's sample with its start, end and loop, and where the
    /// voices playing it are; the zones sounding now to pick from.
    void DrawSamplePanel(const SfzEngine::Info& info, float height);
    /// The zones of the chosen layer as a table (the Mapping page's Samples view).
    void DrawSampleList(const SfzEngine::Info& info);
    /// The program's global > master > group > region tree, with what each block sets: amp
    /// envelope, filter, ... (the Mapping page's Structure view).
    void DrawStructure(const SfzEngine::Info& info);
    /// The selected zone's envelopes, filter and amplifier as sliders, written into the block of
    /// the chosen level (the Mapping page's Sound tab).
    void DrawSound(const SfzEngine::Info& info);
    /// A vertical slider for one opcode. True when a drag ends with the value changed (in v).
    bool SoundSlider(const char* id, const SoundParam& p, float& v, float lo, float hi, ImVec2 size, uint32_t rgb, bool own);
    /// Changes the .sfz on disk and loads the program again; the change can be undone.
    bool EditSfz(const SfzEngine::Info& info, const std::vector<TextEdit>& edits, const std::string& what);
    /// One value from the Sound tab, shown as written until the program has loaded again.
    void EditSfzValue(const SfzEngine::Info& info, const TextEdit& e, const std::string& what, int block, const std::string& opcode, float value, bool removed);
    /// The Mapping page's "New from samples": the plan, its options, Create.
    void DrawImport();
    void DrawImportPreview(float height);
    /// Adds audio files (and the ones in dropped folders) to the new instrument, opening it.
    void StartImport(const std::vector<std::string>& utf8Paths);
    void StartImportEmpty();
    /// Sounds from sample.cloud for the new instrument: the picker, what is being fetched, and
    /// taking the fetched ones in.
    void DrawCloudSamplesPicker();
    void DrawImportCloudStatus();
    void TakeCloudSamples();
    /// Create: writes the instrument on a thread of its own; FinishCreate loads it when it is done.
    void StartCreate();
    void FinishCreate();
    /// A zone on the map: its keys, velocities and root key.
    struct ZoneRect
    {
        int lokey = 0, hikey = 127, lovel = 1, hivel = 127, root = 60;
        bool operator==(const ZoneRect& o) const { return lokey == o.lokey && hikey == o.hikey && lovel == o.lovel && hivel == o.hivel && root == o.root; }
        bool operator!=(const ZoneRect& o) const { return !(*this == o); }
    };
    /// Writes a dragged zone's new keys, velocities and root into its <region> (and the ones in the
    /// same place with it, unless `alone`).
    void MoveZone(const SfzEngine::Info& info, int region, const ZoneRect& from, const ZoneRect& to, bool alone);
    void UndoSfzEdit(const SfzEngine::Info& info);
    /// Loads the program again when its .sfz (or an included file) changes on disk.
    void WatchProgramFiles(const SfzEngine::Info& info);
    void DrawDisk(const CloudSession::View& v, float bottomH);
    /// Browse > Generate: the request on the left, the user's generations on the right.
    void DrawGenerate(const CloudSession::View& v, CloudSession* cloud, float bottomH);
    void ApplyThemeColors();
    /// Writes the decoded cover into its place in the atlas (cropped square, scaled down).
    void FillArt();
    /// Takes the loaded program's cover when it arrives or changes.
    void UpdateArt(const std::string& path, int64_t color);
    /// Where Browse > On disk looks: the downloads folder and the sample folders.
    static std::vector<std::string> DiskRoots();
    void DrawCloud();
    void DrawCategoryTree(const CloudSession::View& v, CloudSession* cloud);
    void DrawInstallStatus();

    /// A knob for a parameter; drag up/down (Shift: fine), wheel, double-click resets.
    /// cellWidth: the width it takes (0 = KnobWidth(diameter)); lit: its section changes the sound
    /// (the arc in the accent, grey otherwise); mini: the dial alone, no legend or value under it.
    void Knob(clap_id param, const char* label, float diameter, bool enabled = true, float cellWidth = 0, bool lit = true, bool mini = false);
    float KnobWidth(float diameter) const;
    /// Height of a knob with its legend and value.
    float KnobHeight(float diameter) const;
    /// Buttons side by side for a choice parameter; labels[i] sets the value first + i.
    void Switch(clap_id param, const char* const* labels, int count, float buttonWidth = 0, const char* tooltip = nullptr, int first = 0);
    float SwitchWidth(const char* const* labels, int count, float buttonWidth);
    /// Call after a parameter's control: a right click on it opens the parameter menu (MIDI learn,
    /// reset to default), and while the parameter waits for a controller its rect pulses.
    void ParamMenuOn(clap_id param, float rounding = 0);
    /// The parameter menu, drawn once a frame in the main window.
    void DrawParamMenu();
    /// 0..1, pulsing: a control waiting for MIDI learn.
    float LearnPulse() const;
    /// A pulsing outline round a control waiting for MIDI learn (screen space).
    void LearnRect(ImVec2 a, ImVec2 b, float rounding);
    /// Letter spacing of the legends in capitals.
    float Tracking() const;
    void StartSearch(bool more = false);
    /// Updates the meter levels from the plugin's peaks (once a frame).
    void UpdateMeter();

    PlayerPlugin& m_plugin;
    void* m_nativeWindow;
    float m_scale = 1.0f;
    ImFont* m_fontRegular = nullptr;
    ImFont* m_fontSmall = nullptr;
    ImFont* m_fontTitle = nullptr;
    ImFont* m_fontLabel = nullptr; ///< legends in capitals
    int m_logoRect = -1; ///< the logotype in the font atlas (custom rect), drawn tinted
    int m_artRect = -1;  ///< room in the font atlas for the loaded program's cover
    int m_artPx = 0;     ///< its side in pixels
    std::string m_artPath;                 ///< the cover file last looked at
    std::vector<unsigned char> m_artRgba;  ///< it decoded, empty if there is none
    int m_artW = 0, m_artH = 0;
    bool m_artShown = false;  ///< the atlas holds the cover of the loaded program
    int64_t m_artColor = -1;  ///< its main color
    bool m_textureDirty = false;
    float m_logoDensity = 1.0f; ///< its pixels per layout unit
    clap_id m_dragParam = CLAP_INVALID_ID; ///< knob or slider being dragged
    clap_id m_menuParam = CLAP_INVALID_ID; ///< the parameter menu's parameter
    bool m_openParamMenu = false;
    bool m_openAbout = false;
    FolderPick m_folderPick = FolderPick::None;
    std::string m_openFolder; ///< shown in the file manager after the frame
    const void* m_appliedTheme = nullptr; ///< the theme the style colors are from
    LocalScan m_scan;
    char m_diskFilter[256] = {};
    std::string m_settingsError;
    bool m_pickRequested = false;
    std::string m_openUrl; ///< opened in the browser after the frame
    std::map<std::string, std::string> m_assetOfPath; ///< sample.cloud program ids of files loaded as one (key: PathKey)
    int m_lastFilterType = 1;     ///< the filter's type before its LED turned it off (low-pass at first)
    float m_lastMix[3] = {0, 0, 0}; ///< chorus, delay, reverb mix before their LEDs turned them off
    // a dot on the velocity curve for each key played: lit while held, fading after
    struct VelocityDot
    {
        uint32_t hits = 0; ///< the plugin's count of note-ons when last seen
        float velocity = 0; ///< as played, before the curve
        float glow = 0;     ///< 1 while held, down to 0 after
        float flash = 0;    ///< the bloom of the hit itself
    };
    std::array<VelocityDot, 128> m_velDots{};
    bool m_velDotsSeen = false; ///< the counts have been read once (no dots for notes from before)

    Tab m_tab = Tab::Instrument;
    CloudMode m_cloudMode = CloudMode::Catalog;
    char m_search[256] = {};
    CloudSession::SearchFilters m_filters; ///< what the next search asks for

    // Browse > Generate: the request being written
    std::string m_genModel;         ///< model id; empty = the first one
    char m_genPrompt[301] = {};
    float m_genSeconds = 0;         ///< 0 = the model's default
    bool m_genAutoBpm = true;
    int m_genBpm = 120;
    int m_genTonic = 0;             ///< 0 = any key, else kTonics[i - 1]
    int m_genScale = 1;             ///< 0 major, 1 minor
    int m_genMeter = 0;             ///< 0 = any
    char m_genLyrics[1001] = {};
    bool m_genFixedSeed = false;
    int m_genSeed = 1;
    // an instrument (GenerationModel::instrument): its zones, MIDI notes
    int m_genZoneLow = 36, m_genZoneHigh = 84, m_genZoneStep = 3;
    int m_genCandidates = 4;  ///< takes per zone to choose from
    int m_genRoundRobins = 1; ///< versions of each note

    // Mapping page
    std::shared_ptr<const ProgramMap> m_mapProgram; ///< the program the page shows
    LayerAxes m_mapAxes;
    std::vector<int> m_mapGroupOrdinal; ///< per region: its group's number, for its color
    LayerChoice m_mapChoice;
    int m_mapSelected = -1; ///< region index
    std::string m_mapStatus;
    std::string m_mapNote; ///< a message that is not an error
    int m_mapReloads = 0;
    // sample edits
    SampleEdit m_editDraft;                         ///< the selected zone's edit while a slider is dragged
    bool m_editDragging = false;
    bool m_applyReloading = false;                  ///< "Apply" wrote the .sfz; it loads again
    std::string m_applyPath;                        ///< the .sfz applied to
    std::shared_ptr<const ProgramMap> m_applyProgram; ///< the program before
    int m_applyWritten = 0;                         ///< edited files written
    struct UnusedFile
    {
        std::string path;  ///< UTF-8
        std::string shown; ///< relative to the folder
        int64_t bytes = 0;
        bool trash = true;
    };
    std::vector<UnusedFile> m_unused;
    std::string m_unusedFolder, m_unusedSfz;
    bool m_openUnused = false;
    bool m_devApplyEdits = false; ///< development aid: "Apply all changes" once the edits play
    std::string m_devEdit;        ///< development aid: an edit "region,stretch,resample,pitch,formant" to set once loaded
    std::string m_openInEditor; ///< opened in a text editor after the frame
    bool m_reloadOnChange = true;
    int m_mapView = 0; ///< 0 the map, 1 the list of samples, 2 the structure
    bool m_mapSoundTab = false; ///< the right side shows the Sound tab, not the zone's details
    int m_mapEditLevel = kGroup; ///< the level (scp::Level) the Sound tab writes to
    std::vector<TreeNode> m_mapTree;
    std::vector<int> m_mapRegionNode; ///< per region: its node in m_mapTree
    std::map<int, int> m_mapGroupOrdinalByBlock; ///< group block (-1: none) -> its color's number
    struct MapPending
    {
        int block = -1;
        std::string opcode;
        float value = 0;
        bool removed = false;
    };
    std::vector<MapPending> m_mapPending; ///< written, shown until the program has loaded again
    struct MapUndo
    {
        std::string file, before, after, what;
        std::vector<SampleEdit> edits; ///< the zone edits before: they follow the regions' order
        bool editsOn = true;
    };
    std::vector<MapUndo> m_mapUndo;
    /// For the block the Sound tab writes to: how many of its zones set an opcode themselves.
    const ProgramMap* m_mapOverridesProgram = nullptr;
    int m_mapOverridesBlock = -1;
    std::map<std::string, int> m_mapOverrides;
    std::string m_mapUndoPath; ///< the program the undo steps belong to
    bool m_mapRevealNode = false; ///< the Structure view opens the selected block's branch once
    std::string m_mapTypeIn; ///< the opcode whose value is being typed in
    char m_mapTypeBuf[32] = {};
    unsigned m_sliderDragId = 0; ///< the slider being dragged, its value
    float m_sliderDragValue = 0, m_sliderDragNorm = 0;
    bool m_sliderMoved = false;

    // a new instrument from samples
    bool m_importOpen = false;
    ImportPlan m_import;
    char m_importName[96] = {};
    bool m_importCopy = true;
    std::string m_importFolder; ///< where it goes; empty: My Instruments
    std::string m_importError;
    int m_importSelected = -1;
    int m_importScrollTo = -1; ///< picked on the preview: the list shows it
    struct ImportName
    {
        std::string title, credit;
        int pitch = -1;
    };
    std::map<std::string, ImportName> m_importNames; ///< sounds from sample.cloud, by their path
    bool m_cloudPickOpen = false, m_cloudPickGenerated = false, m_cloudPickOneShots = true;
    char m_cloudPickQuery[128] = {};
    std::map<std::string, CloudSession::SampleRequest> m_cloudPicked; ///< by id
    bool m_importPick = false, m_importFolderPick = false;
    struct ImportJob;
    std::unique_ptr<ImportJob> m_importJob;

    // the sample panel under the map
    bool m_samplePanel = true;   ///< open (a setting)
    bool m_followPlaying = true; ///< a note played selects its zone (a setting)
    std::unique_ptr<SampleWaveCache> m_waves;
    struct MapVoice
    {
        int region = -1;      ///< index into the program's regions
        int64_t position = 0; ///< frame of the sample file
        int note = -1;
        bool released = false;
        uint64_t started = 0; ///< frame it started on (tells voices apart)
    };
    std::vector<MapVoice> m_mapVoices; ///< sounding now, newest first
    std::vector<int> m_mapRegionById;  ///< RegionSummary::id -> region index (-1: none)
    uint64_t m_followStamp = 0;        ///< when the newest note followed started
    std::string m_waveKey;             ///< the sample shown (path), to reset the zoom for another
    double m_waveView0 = 0, m_waveView1 = 0; ///< frames shown
    int m_waveZoom = 0;                ///< 0 the whole sample, 1 its loop, 2 zoomed by hand

    // dragging a zone on the map: its edges, all of it, or its root key
    int m_zoneDrag = 0; ///< what is dragged (bits: left, right, top, bottom, body, root)
    int m_zoneDragRegion = -1;
    int m_zoneDragAxis = 0; ///< a moved zone: 0 not yet, 1 along the keys, 2 along velocity, 3 both
    bool m_zoneDragMoved = false;
    bool m_zoneSelectedOnPress = false;
    int m_devDragStep = 0; ///< SCP_EDITOR_DRAG
    float m_zoneDragStartX = 0, m_zoneDragStartY = 0;
    ZoneRect m_zoneFrom, m_zoneTo;
    std::shared_ptr<const ProgramMap> m_zonePendingProgram; ///< zones dropped on it, shown where they went until it loads again
    std::vector<std::pair<int, ZoneRect>> m_zonePendingRects;
    char m_mapFilter[128] = {};
    bool m_mapOnlyMissing = false;
    bool m_mapScrollToRow = false; ///< bring the selected zone's row into view once
    int m_mapScrollRow = -1;
    bool m_devMappingPage = false; ///< SCP_EDITOR_TAB=mapping shows the page without the setting
    bool m_devShowAudio = false;   ///< SCP_EDITOR_AUDIO: open the standalone's audio settings
    std::vector<int> m_devPlayKeys;  ///< SCP_EDITOR_PLAY: keys held down once the program has loaded
    std::string m_watchPath;
    std::shared_ptr<const ProgramMap> m_watchProgram;
    std::vector<std::pair<std::string, std::filesystem::file_time_type>> m_watchFiles;
    double m_watchNext = 0;
    double m_reloadAt = -1;

    // keyboard: the key the mouse plays
    int m_mouseKey = -1;
    // the computer keyboard (standalone): the note each of its keys holds (-1: none), how many of
    // its keys hold a note (two keys can share one), the lower row's octave and the velocity
    std::array<int, 40> m_computerKeyNote{};
    std::array<uint8_t, 128> m_computerNoteHeld{};
    int m_computerOctave = 3;
    float m_computerVelocity = 0.8f;
    // the status line: the program its region ids were mapped for, and the map
    std::shared_ptr<const ProgramMap> m_statusProgram;
    std::vector<int> m_statusRegionById;
    // meter, in dB
    float m_meterDb[2] = {-90.0f, -90.0f};
    float m_holdDb[2] = {-90.0f, -90.0f};
    double m_holdTime[2] = {0, 0};
    bool m_clipped = false;
    bool m_initialSearch = false;
    std::string m_openedVerificationUrl;
    /// UI actions collected while the cloud view is locked, run after it is released.
    std::vector<std::function<void()>> m_actions;
};

} // namespace scp
