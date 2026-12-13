// Checks what the Mapping page reads from sfizz: the blocks of a file with their lines, the blocks
// each region was built from, the parser's messages, and the layers (round robin, random,
// keyswitch, release) the page offers to look at one at a time. Exits with 1 on a failure.

#include "key_map.h"
#include "sfz_import.h"
#include "sfz_sound.h"

#include <sfizz.hpp>

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

namespace
{
int g_failures = 0;

void Check(bool ok, const char* what, int line)
{
    if (!ok)
    {
        std::fprintf(stderr, "FAILED line %d: %s\n", line, what);
        ++g_failures;
    }
}
#define CHECK(x) Check((x), #x, __LINE__)

void WriteFile(const std::filesystem::path& p, const std::string& text)
{
    std::ofstream f(p, std::ios::binary);
    f << text;
}

std::string ReadFile(const std::filesystem::path& p)
{
    std::ifstream f(p, std::ios::binary);
    std::stringstream s;
    s << f.rdbuf();
    return s.str();
}

scp::ProgramMap Load(sfz::Sfizz& synth, const std::filesystem::path& p)
{
    scp::ProgramMap m;
    Check(synth.loadSfzFile(p.string()), "load", __LINE__);
    m.regions = synth.getRegionSummaries();
    m.blocks = synth.getSourceBlocks();
    return m;
}

/// One edit applied to the file on disk, as the Sound panel does; the program read again.
bool Edit(sfz::Sfizz& synth, const std::filesystem::path& p, scp::ProgramMap& m, const scp::TextEdit& e, std::string* error = nullptr)
{
    std::string content = ReadFile(p), why;
    if (!scp::ApplyTextEdit(content, e, why))
    {
        if (error) *error = why;
        return false;
    }
    WriteFile(p, content);
    m = Load(synth, p);
    return true;
}

/// Where an opcode's value comes from for a region.
int LevelOf(const scp::ProgramMap& m, size_t region, const char* opcode)
{
    return scp::FindValue(m, scp::ChainOf(m.regions[region]), scp::kRegion, opcode).level;
}

void SoundChecks(const std::filesystem::path& dir)
{
    using namespace scp;
    CHECK(ModuleOf("ampeg_attack") == kAmpEnv && ModuleOf("fileg_depth") == kFilterEnv && ModuleOf("pitcheg_decay") == kPitchEnv);
    CHECK(ModuleOf("cutoff") == kFilter && ModuleOf("cutoff1") == kFilter && ModuleOf("fil_type") == kFilter && ModuleOf("resonance_oncc3") == kFilter);
    CHECK(ModuleOf("cutoff2") == kFilter2 && ModuleOf("fil2_type") == kFilter2);
    CHECK(ModuleOf("lfo1_freq") == kLfo && ModuleOf("amplfo_depth") == kLfo && ModuleOf("eg2_time1") == kFlexEg && ModuleOf("eq1_gain") == kEq);
    CHECK(ModuleOf("volume") == kAmplifier && ModuleOf("amp_veltrack") == kAmplifier && ModuleOf("pan") == kAmplifier);
    CHECK(ModuleOf("sample") == -1 && ModuleOf("lokey") == -1 && ModuleOf("egg") == -1);
    CHECK(CanonicalOpcode("fil1_type") == "fil_type" && CanonicalOpcode("filtype") == "fil_type");
    CHECK(CanonicalOpcode("cutoff1") == "cutoff" && CanonicalOpcode("cutoff1_oncc5") == "cutoff_oncc5" && CanonicalOpcode("resonance1") == "resonance");
    CHECK(CanonicalOpcode("ampeg_veltoattack") == "ampeg_vel2attack" && CanonicalOpcode("cutoff2") == "cutoff2");

    // CRLF, as many .sfz files are
    const std::filesystem::path p = dir / "sound.sfz";
    WriteFile(p, "<global> ampeg_release=0.3 cutoff=2000\r\n"                  // 1
                 "<group> ampeg_attack=0.01 fil_type=lpf_2p\r\n"               // 2
                 "  ampeg_decay=1 // the decay\r\n"                            // 3
                 "<region> sample=*sine key=60 ampeg_attack=0.2\r\n"          // 4
                 "<region> sample=*saw key=61\r\n");                          // 5
    sfz::Sfizz synth;
    synth.setSampleRate(48000);
    ProgramMap m = Load(synth, p);
    CHECK(m.regions.size() == 2 && m.blocks.size() == 4);
    if (m.regions.size() != 2 || m.blocks.size() != 4) return;
    CHECK(m.blocks[1].column == 0 && m.blocks[1].endLine == 2 && m.blocks[1].endColumn == 7);
    CHECK(m.blocks[1].opcodes[2].name == "ampeg_decay" && m.blocks[1].opcodes[2].line == 3 && m.blocks[1].opcodes[2].column == 2);
    CHECK(m.blocks[1].opcodes[2].valueColumn == 14 && m.blocks[1].opcodes[2].valueEndColumn == 15);

    CHECK(LevelOf(m, 0, "ampeg_attack") == kRegion && LevelOf(m, 1, "ampeg_attack") == kGroup);
    CHECK(LevelOf(m, 1, "ampeg_release") == kGlobal && LevelOf(m, 1, "ampeg_sustain") == -1);
    CHECK(LevelOf(m, 1, "fil_type") == kGroup && LevelOf(m, 1, "cutoff") == kGlobal);

    const auto tree = BuildTree(m);
    CHECK(tree.size() == 4);
    if (tree.size() == 4)
    {
        CHECK(tree[0].level == kGlobal && tree[0].regions == 2 && tree[0].children.size() == 1);
        CHECK(tree[1].level == kGroup && tree[1].set[kAmpEnv] == 2 && tree[1].set[kFilter] == 1 && tree[1].children.size() == 2);
        CHECK(tree[2].level == kRegion && tree[2].region == 0 && tree[2].set[kAmpEnv] == 1 && tree[3].region == 1);
    }

    const int global = m.regions[0].globalBlock, group = m.regions[0].groupBlock;
    // a value that is there changes in place
    CHECK(Edit(synth, p, m, SetOpcodeEdit(m, group, "ampeg_attack", "0.5")));
    CHECK(ReadFile(p).find("<group> ampeg_attack=0.5 fil_type=lpf_2p\r\n") != std::string::npos);
    // a new one goes after the module's last one in the block
    CHECK(Edit(synth, p, m, SetOpcodeEdit(m, group, "ampeg_sustain", "50")));
    CHECK(ReadFile(p).find("  ampeg_decay=1 ampeg_sustain=50 // the decay\r\n") != std::string::npos);
    CHECK(LevelOf(m, 1, "ampeg_sustain") == kGroup);
    // or right after the header
    CHECK(Edit(synth, p, m, SetOpcodeEdit(m, m.regions[1].regionBlock, "ampeg_release", "2")));
    CHECK(ReadFile(p).find("<region> ampeg_release=2 sample=*saw key=61\r\n") != std::string::npos);
    CHECK(LevelOf(m, 1, "ampeg_release") == kRegion && LevelOf(m, 0, "ampeg_release") == kGlobal);
    // taking one out: the region inherits the group's again
    CHECK(Edit(synth, p, m, RemoveOpcodeEdit(m, m.regions[0].regionBlock, "ampeg_attack")));
    CHECK(ReadFile(p).find("<region> sample=*sine key=60\r\n") != std::string::npos);
    CHECK(LevelOf(m, 0, "ampeg_attack") == kGroup);
    CHECK(Edit(synth, p, m, RemoveOpcodeEdit(m, global, "cutoff")));
    CHECK(ReadFile(p).find("<global> ampeg_release=0.3\r\n") != std::string::npos);
    CHECK(RemoveOpcodeEdit(m, global, "cutoff").file.empty()); // nothing left to take out

    // a stale edit is refused
    TextEdit stale = SetOpcodeEdit(m, group, "ampeg_attack", "1");
    stale.expect = "0.7";
    std::string why;
    CHECK(!Edit(synth, p, m, stale, &why) && !why.empty());

    // a $variable is not written over
    WriteFile(p, "#define $A 0.2\n<group> ampeg_attack=$A\n<region> sample=*sine\n");
    m = Load(synth, p);
    why.clear();
    CHECK(m.blocks.size() == 2 && !Edit(synth, p, m, SetOpcodeEdit(m, 0, "ampeg_attack", "1"), &why) && why.find("$variable") != std::string::npos);

    const SoundParam& release = Modules()[kAmpEnv].params.back();
    CHECK(std::string(release.opcode) == "ampeg_release");
    CHECK(FormatOpcodeValue(0.25f, release) == "0.25" && FormatOpcodeValue(1.23456f, release) == "1.235" && FormatOpcodeValue(0.0001f, release) == "0");
    CHECK(FormatOpcodeValue(1999.6f, Modules()[kFilter].params[0]) == "2000" && FormatOpcodeValue(50.0f, Modules()[kAmpEnv].params[4]) == "50");
    CHECK(ParseOpcodeValue("0.5", 1) == 0.5f && ParseOpcodeValue("x", 1) == 1.0f);

    // a zone moved on the map: several opcodes at once; a key= taken out so lokey/hikey count
    WriteFile(p, "<group> lovel=1 hivel=80\r\n"
                 "<region> sample=*sine key=60 // a note\r\n"
                 "<region> sample=*saw lokey=61 hikey=64 pitch_keycenter=62\r\n");
    m = Load(synth, p);
    CHECK(m.regions.size() == 2);
    if (m.regions.size() == 2)
    {
        std::string content = ReadFile(p);
        auto edits = SetOpcodesEdits(m, m.regions[0].regionBlock, {{"lokey", "55"}, {"hikey", "59"}, {"pitch_keycenter", "57"}, {"hivel", "100"}}, {"key"});
        CHECK(ApplyTextEdits(content, edits, why));
        CHECK(content.find("<region> sample=*sine lokey=55 hikey=59 pitch_keycenter=57 hivel=100 // a note\r\n") != std::string::npos);
        WriteFile(p, content);
        m = Load(synth, p);
        CHECK(m.regions[0].loKey == 55 && m.regions[0].hiKey == 59 && m.regions[0].keyCenter == 57);
        // values already there change in place, the rest of the line stays
        content = ReadFile(p);
        edits = SetOpcodesEdits(m, m.regions[1].regionBlock, {{"lokey", "60"}, {"hikey", "66"}, {"lovel", "20"}});
        CHECK(edits.size() == 3);
        CHECK(ApplyTextEdits(content, edits, why));
        CHECK(content.find("<region> sample=*saw lokey=60 hikey=66 pitch_keycenter=62 lovel=20\r\n") != std::string::npos);
        // a stale one spoils all of them
        edits = SetOpcodesEdits(m, m.regions[1].regionBlock, {{"lokey", "1"}, {"hikey", "2"}});
        CHECK(!ApplyTextEdits(content, edits, why));
    }
}

void ImportChecks(const std::filesystem::path& dir)
{
    using namespace scp;
    CHECK(NoteFromName("Piano_C4_mf") == 60 && NoteFromName("cello-F#2") == 42 && NoteFromName("Bb3") == 58 && NoteFromName("c-1") == 0);
    CHECK(NoteFromName("E-Piano_A3") == 57 && NoteFromName("Gtr Ds3 rr1") == 51 && NoteFromName("C3", true) == 60);
    CHECK(NoteFromName("C64") == -1 && NoteFromName("Bass_01") == -1 && NoteFromName("Kick") == -1 && NoteFromName("Deep3") == -1);
    CHECK(IsAudioFile("a/b.WAV") && IsAudioFile("x.flac") && !IsAudioFile("x.sfz") && !IsAudioFile("wav"));

    // short WAVs; one says it was recorded on A3 (57)
    auto wav = [&](const std::string& name, int root) {
        std::string d;
        auto u32 = [&](uint32_t v) { for (int i = 0; i < 4; ++i) d += char((v >> (8 * i)) & 255); };
        auto u16 = [&](uint16_t v) { d += char(v & 255); d += char(v >> 8); };
        const uint32_t frames = 4800;
        const uint32_t smplSize = root >= 0 ? 8 + 36 : 0;
        d += "RIFF";
        u32(4 + 24 + smplSize + 8 + frames * 2);
        d += "WAVEfmt ";
        u32(16);
        u16(1); u16(1); u32(48000); u32(96000); u16(2); u16(16);
        if (root >= 0)
        {
            d += "smpl";
            u32(36);
            u32(0); u32(0); u32(20833); u32(uint32_t(root)); u32(0); u32(0); u32(0); u32(0); u32(0);
        }
        d += "data";
        u32(frames * 2);
        for (uint32_t i = 0; i < frames; ++i) u16(uint16_t(int16_t(8000.0 * std::sin(double(i) * 0.05))));
        const auto path = dir / "import" / name;
        WriteFile(path, d);
        return path.string();
    };
    std::filesystem::create_directories(dir / "import");
    CHECK(FileRootNote(wav("plain.wav", -1)) == -1 && FileRootNote(wav("tagged.wav", 57)) == 57);

    // notes and dynamics in the names, two rounds on C4 forte
    ImportPlan plan = PlanImport({wav("Piano_C3_p.wav", -1), wav("Piano_C3_f.wav", -1), wav("Piano_C4_p.wav", -1), wav("Piano_C4_f.wav", -1),
                                  wav("Piano_C4_f_rr2.wav", -1), wav("notes.txt", -1)});
    CHECK(plan.samples.size() == 5 && plan.layers == 2 && plan.maxRounds == 2 && !plan.drumKit);
    for (const auto& s : plan.samples)
    {
        if (s.stem == "Piano_C3_p") CHECK(s.root == 48 && s.lokey == 36 && s.hikey == 54 && s.lovel == 1 && s.hivel == 63);
        if (s.stem == "Piano_C4_f") CHECK(s.root == 60 && s.lokey == 55 && s.hikey == 72 && s.lovel == 64 && s.hivel == 127 && s.round == 0 && s.rounds == 2);
        if (s.stem == "Piano_C4_f_rr2") CHECK(s.round == 1 && s.from == ImportSample::From::Name);
    }
    // the other octave numbering moves them all up
    plan.c3Is60 = true;
    LayOut(plan);
    CHECK(plan.samples[0].root == 60 || plan.samples[0].root == 72);
    plan.c3Is60 = false;
    LayOut(plan);

    // the instrument: a folder with the .sfz and the samples, and sfizz plays it as planned
    std::string error;
    const std::string sfz = CreateInstrument(plan, (dir / "made").string(), "My: Piano?", true, error);
    CHECK(!sfz.empty() && error.empty());
    CHECK(std::filesystem::path(sfz).filename() == "My_ Piano_.sfz");
    CHECK(std::filesystem::exists(std::filesystem::path(sfz).parent_path() / "samples" / "Piano_C4_f_rr2.wav"));
    const std::string again = CreateInstrument(plan, (dir / "made").string(), "My: Piano?", true, error);
    CHECK(std::filesystem::path(again).parent_path().filename() == "My_ Piano_ 2");
    // cancelled halfway: nothing left behind
    size_t heard = 0;
    const std::string cancelled = CreateInstrument(plan, (dir / "made").string(), "Gone", true, error, [&](size_t done, size_t total) {
        heard++;
        return done < 2 && total == 5;
    });
    CHECK(cancelled.empty() && error == "Cancelled." && heard == 3 && !std::filesystem::exists(dir / "made" / "Gone"));
    // an AIFF says its note in its INST chunk
    {
        std::string d = "FORM";
        auto be32 = [&](uint32_t v) { for (int i = 3; i >= 0; --i) d += char((v >> (8 * i)) & 255); };
        be32(4 + 8 + 20);
        d += "AIFFINST";
        be32(20);
        d += char(45);
        d += std::string(19, '\0');
        WriteFile(dir / "import" / "x.aif", d);
        CHECK(FileRootNote((dir / "import" / "x.aif").string()) == 45);
    }
    sfz::Sfizz synth;
    synth.setSampleRate(48000);
    ProgramMap m = Load(synth, sfz);
    CHECK(m.regions.size() == 5 && synth.getUnknownOpcodes().empty());
    for (const auto& r : m.regions)
        if (r.sample.find("Piano_C4_f_rr2") != std::string::npos) CHECK(r.loKey == 55 && r.hiKey == 72 && r.keyCenter == 60 && r.sequencePosition == 2);

    // no notes: a drum kit, one key each from C2; a snare in two layers shares its key
    plan = PlanImport({wav("Kick.wav", -1), wav("Snare_v1.wav", -1), wav("Snare_v2.wav", -1), wav("HatClosed.wav", -1)});
    CHECK(plan.drumKit);
    for (const auto& s : plan.samples)
    {
        if (s.stem == "HatClosed") CHECK(s.root == 36 && s.lokey == 36 && s.hikey == 36 && s.lovel == 1 && s.hivel == 127);
        if (s.stem == "Kick") CHECK(s.root == 37);
        if (s.stem == "Snare_v1") CHECK(s.root == 38 && s.hivel == 63);
        if (s.stem == "Snare_v2") CHECK(s.root == 38 && s.lovel == 64);
    }
    // sample.cloud's: note names without an octave, placed by the pitch heard in them
    CHECK(PitchClassFromName("Piano Eb") == 3 && PitchClassFromName("Bass_F#") == 6 && PitchClassFromName("a kick") == -1 &&
          PitchClassFromName("Snare B 2") == 11 && PitchClassFromName("Beat") == -1);
    plan = PlanImport({wav("Piano B.wav", -1), wav("Piano Eb.wav", -1), wav("Pad.wav", -1)});
    for (auto& s : plan.samples)
    {
        if (s.stem == "Piano B") s.pitchHint = 71;
        if (s.stem == "Piano Eb") s.pitchHint = 50; // heard an octave below its name's: D3, so Eb3
        if (s.stem == "Pad") s.pitchHint = 57;
        s.credit = s.stem == "Pad" ? "Pad by someone (CC BY 4.0)" : "";
    }
    LayOut(plan);
    for (const auto& s : plan.samples)
    {
        if (s.stem == "Piano B") CHECK(s.root == 71 && s.from == ImportSample::From::Name);
        if (s.stem == "Piano Eb") CHECK(s.root == 51 && s.from == ImportSample::From::Name);
        if (s.stem == "Pad") CHECK(s.root == 57 && s.from == ImportSample::From::Detected);
    }
    CHECK(ImportSfzText(plan, {}, "x").find("// Samples:\n//   Pad by someone (CC BY 4.0)\n") != std::string::npos);
    // without a hint they count only if every sample has one
    plan = PlanImport({wav("Keys C.wav", -1), wav("Keys G.wav", -1)});
    CHECK(!plan.drumKit && plan.samples[0].root == 60 && plan.samples[1].root == 67);
    plan = PlanImport({wav("Snare B.wav", -1), wav("Kick.wav", -1)});
    CHECK(plan.drumKit);
    // the files' own notes, when they differ
    plan = PlanImport({wav("one.wav", 57), wav("two.wav", 69)});
    CHECK(!plan.drumKit && plan.samples.size() == 2 && plan.samples[0].root == 57 && plan.samples[0].from == ImportSample::From::File);
    // all of them saying the same note says nothing
    plan = PlanImport({wav("x1.wav", 60), wav("x2.wav", 60)});
    CHECK(plan.drumKit);
    // set by hand: kept through a new layout
    plan.samples[0].root = 70;
    plan.samples[0].from = ImportSample::From::User;
    LayOut(plan);
    CHECK(plan.samples[0].root == 70 && !plan.drumKit);
}
/// A sample's loop from its file and from the .sfz, the sample read whole, the key spans.
void WaveChecks(const std::filesystem::path& dir)
{
    // 1000 frames, mono, a loop in the file over frames 100..899
    std::string d;
    auto u32 = [&](uint32_t v) { for (int i = 0; i < 4; ++i) d += char((v >> (8 * i)) & 255); };
    auto u16 = [&](uint16_t v) { d += char(v & 255); d += char(v >> 8); };
    const uint32_t frames = 1000;
    d += "RIFF";
    u32(4 + 24 + 8 + 60 + 8 + frames * 2);
    d += "WAVEfmt ";
    u32(16);
    u16(1); u16(1); u32(48000); u32(96000); u16(2); u16(16);
    d += "smpl";
    u32(60);
    u32(0); u32(0); u32(20833); u32(60); u32(0); u32(0); u32(0); u32(1); u32(0);
    u32(0); u32(0); u32(100); u32(899); u32(0); u32(0);
    d += "data";
    u32(frames * 2);
    for (uint32_t i = 0; i < frames; ++i) u16(uint16_t(int16_t(i == 500 ? 16384 : 0)));
    WriteFile(dir / "loop.wav", d);
    WriteFile(dir / "wave.sfz",
              "<region> sample=loop.wav lokey=48 hikey=52 pitch_keycenter=50\n"
              "<region> sample=loop.wav lokey=48 hikey=52 pitch_keycenter=50 lovel=100 offset=20 loop_start=200 loop_end=700 loop_crossfade=0.001\n"
              "<region> sample=loop.wav key=55 direction=reverse loop_mode=one_shot\n"
              "<region> sample=loop.wav lokey=50 hikey=56 trigger=release\n");
    sfz::Sfizz synth;
    synth.setSampleRate(48000);
    CHECK(synth.loadSfzFile((dir / "wave.sfz").string()));
    const auto regions = synth.getRegionSummaries();
    CHECK(regions.size() == 4);
    if (regions.size() == 4)
    {
        CHECK(regions[0].loopMode == 2 && regions[0].loopStart == 100 && regions[0].loopEnd == 899 && regions[0].offset == 0);
        CHECK(regions[1].loopMode == 2 && regions[1].loopStart == 200 && regions[1].loopEnd == 700 && regions[1].offset == 20);
        CHECK(regions[1].loopCrossfade > 0.0009f && regions[1].loopCrossfade < 0.0011f);
        CHECK(regions[2].loopMode == 1 && regions[2].reversed);
        CHECK(regions[0].id != regions[1].id && regions[1].id != regions[2].id);

        // the spans over the keyboard: one for the two layers on 48-52, one for key 55; the
        // release region left out
        const scp::KeyMap map = scp::BuildKeyMap(regions, {});
        CHECK(map.spans.size() == 2 && map.spanRows == 1);
        if (map.spans.size() == 2)
        {
            CHECK(map.spans[0].lo == 48 && map.spans[0].hi == 52 && map.spans[0].root == 50 && map.spans[0].row == 0);
            CHECK(map.spans[1].lo == 55 && map.spans[1].hi == 55 && map.spans[1].root == 55);
        }
    }
    // overlapping ranges go on rows of their own
    std::vector<sfz::Sfizz::RegionSummary> overlap(3);
    overlap[0].loKey = 40, overlap[0].hiKey = 50, overlap[0].keyCenter = 45;
    overlap[1].loKey = 48, overlap[1].hiKey = 60, overlap[1].keyCenter = 70; // root outside its keys
    overlap[2].loKey = 51, overlap[2].hiKey = 55, overlap[2].keyCenter = 53;
    const scp::KeyMap om = scp::BuildKeyMap(overlap, {});
    CHECK(om.spans.size() == 3 && om.spanRows == 2);
    if (om.spans.size() == 3) CHECK(om.spans[0].row == 0 && om.spans[1].row == 1 && om.spans[1].root == -1 && om.spans[2].row == 0);

    // the file read whole, and backwards
    sfz::Sfizz::SampleFileData data;
    CHECK(sfz::Sfizz::readSampleFile((dir / "loop.wav").string(), data, 1 << 20));
    CHECK(data.sampleRate == 48000 && data.channels == 1 && data.frames == 1000 && data.fileFrames == 1000 && data.data.size() == 1000);
    if (data.data.size() == 1000) CHECK(data.data[500] > 0.49f && data.data[499] == 0.0f);
    CHECK(sfz::Sfizz::readSampleFile((dir / "loop.wav").string(), data, 300) && data.frames == 300 && data.fileFrames == 1000);
    CHECK(sfz::Sfizz::readSampleFile((dir / "loop.wav").string(), data, 1 << 20, true) && data.frames == 1000);
    if (data.data.size() == 1000) CHECK(data.data[499] > 0.49f);
    CHECK(!sfz::Sfizz::readSampleFile((dir / "missing.wav").string(), data, 100));

    // the voices that sound: one note, held
    float l[256], r[256];
    float* outs[2] = {l, r};
    synth.setSamplesPerBlock(256);
    synth.noteOn(0, 50, 64);
    synth.renderBlock(outs, 256, 1);
    sfz::Sfizz::PlayingVoice voices[8];
    const int n = synth.getPlayingVoices(voices, 8);
    CHECK(n == 1);
    if (n == 1 && regions.size() == 4)
        CHECK(voices[0].regionId == regions[0].id && voices[0].note == 50 && !voices[0].released && voices[0].position > 0);
}
} // namespace

int main()
{
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / "scp_mapping_test";
    fs::create_directories(dir);
    WriteFile(dir / "common.sfzh", "<master> ampeg_release=0.5\n");
    WriteFile(dir / "test.sfz",
              "// a test program\n"                                          // 1
              "#define $VOL -3\n"                                            // 2
              "<global> volume=$VOL ampeg_release=0.1\n"                     // 3
              "#include \"common.sfzh\"\n"                                   // 4
              "<group> seq_length=2 lokey=60 hikey=62 pitch_keycenter=61\n" // 5
              "<region> seq_position=1 sample=*sine\n"                       // 6
              "<region> seq_position=2 sample=*saw ampeg_release=1\n"        // 7
              "<group> lorand=0 hirand=0.5 key=64 sw_last=24 sw_label=Soft\n" // 8
              "<region> sample=*sine\n"                                      // 9
              "<region> lorand=0.5 hirand=1 sample=*square\n"               // 10
              "<group> trigger=release key=65\n"                             // 11
              "<region> sample=*noise\n"                                     // 12
              "<region> sample=*sine lovel=200\n"                            // 13: a bad value
              "<region sample=*sine\n");                                     // 14: a broken header

    sfz::Sfizz synth;
    synth.setSampleRate(48000);
    CHECK(synth.loadSfzFile((dir / "test.sfz").string()));

    const auto blocks = synth.getSourceBlocks();
    const auto regions = synth.getRegionSummaries();
    CHECK(regions.size() == 6);
    // global, master (included), 3 groups, 6 regions
    CHECK(blocks.size() == 11);
    if (blocks.size() == 11 && regions.size() == 6)
    {
        CHECK(blocks[0].header == "global" && blocks[0].line == 3);
        CHECK(blocks[0].opcodes.size() == 2 && blocks[0].opcodes[0].name == "volume" && blocks[0].opcodes[0].value == "-3");
        CHECK(blocks[1].header == "master" && blocks[1].line == 1 && fs::path(blocks[1].file).filename() == "common.sfzh");
        CHECK(fs::path(blocks[0].file).filename() == "test.sfz");
        CHECK(blocks[2].header == "group" && blocks[2].line == 5);

        const auto& r1 = regions[1]; // the second round robin
        CHECK(r1.globalBlock == 0 && r1.masterBlock == 1 && r1.groupBlock == 2 && r1.regionBlock == 4);
        CHECK(blocks[size_t(r1.regionBlock)].line == 7);
        CHECK(blocks[size_t(r1.regionBlock)].opcodes.size() == 3 && blocks[size_t(r1.regionBlock)].opcodes[2].name == "ampeg_release");
        CHECK(blocks[size_t(r1.regionBlock)].opcodes[2].line == 7);
        CHECK(r1.sequenceLength == 2 && r1.sequencePosition == 2);
        CHECK(regions[2].groupBlock == 5 && regions[2].swLastLo == 24);

        const scp::LayerAxes axes = scp::AnalyzeLayers(regions);
        CHECK(axes.roundRobins == 2);
        CHECK(axes.randoms.size() == 2);
        CHECK(axes.articulations.size() == 1 && axes.articulations[0].lo == 24 && axes.articulations[0].label == "Soft");
        CHECK(axes.releases);

        scp::LayerChoice c;
        int shown = 0;
        for (const auto& r : regions) shown += scp::RegionInChoice(r, axes, c) ? 1 : 0;
        CHECK(shown == 4); // every note region, no release ones
        c.round = 1;
        CHECK(!scp::RegionInChoice(regions[0], axes, c) && scp::RegionInChoice(regions[1], axes, c));
        CHECK(scp::RegionInChoice(regions[2], axes, c)); // no round robin: in every round
        c.round = -1;
        c.random = 1;
        CHECK(!scp::RegionInChoice(regions[2], axes, c) && scp::RegionInChoice(regions[3], axes, c));
        c.random = -1;
        c.releases = true;
        CHECK(!scp::RegionInChoice(regions[0], axes, c) && scp::RegionInChoice(regions[5], axes, c));
    }

    // the broken header is reported with its line
    bool reported = false;
    for (const auto& m : synth.getParseMessages())
    {
        std::printf("parser: %s line %d: %s\n", fs::path(m.file).filename().string().c_str(), m.line, m.text.c_str());
        if (m.line == 14) reported = true;
    }
    CHECK(reported);

    SoundChecks(dir);
    ImportChecks(dir);
    WaveChecks(dir);

    std::error_code ec;
    fs::remove_all(dir, ec);

    std::printf(g_failures ? "%d check(s) failed\n" : "all checks passed\n", g_failures);
    return g_failures ? 1 : 0;
}
