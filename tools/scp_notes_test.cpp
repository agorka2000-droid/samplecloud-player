// Checks the notes between zones (src/note_render.cpp): which notes a program stretches to, that a
// rendered note has the pitch of its key and the length of its sample, and that the text with the
// notes put in (as the player loads it, and as "Apply" writes it) gives every key one zone of its
// own. Exits with 1 on a failure.

#include "key_map.h"
#include "note_render.h"
#include "sfz_sound.h"

#include <sfizz.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <thread>

namespace fs = std::filesystem;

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

void WriteFile(const fs::path& p, const std::string& text)
{
    std::ofstream f(p, std::ios::binary);
    f << text;
}

std::string ReadFile(const fs::path& p)
{
    std::ifstream f(p, std::ios::binary);
    std::stringstream s;
    s << f.rdbuf();
    return s.str();
}

void Put16(std::string& s, uint16_t v)
{
    s += char(v & 0xff);
    s += char(v >> 8);
}
void Put32(std::string& s, uint32_t v)
{
    for (int i = 0; i < 4; ++i) s += char((v >> (8 * i)) & 0xff);
}

/// A plucked tone on a key: sharp attack, harmonics falling off, 16-bit mono.
void WriteTone(const fs::path& p, int key, double seconds, int sr)
{
    const double f0 = 440.0 * std::pow(2.0, (key - 69) / 12.0);
    const int n = int(seconds * sr);
    std::string data;
    for (int i = 0; i < n; ++i)
    {
        const double t = double(i) / sr;
        double v = 0;
        for (int h = 1; h <= 10; ++h) v += std::sin(2 * M_PI * f0 * h * t) / h;
        const int16_t q = int16_t(std::lround(9000.0 * v * std::exp(-t * 1.5)));
        Put16(data, uint16_t(q));
    }
    std::string h = "RIFF";
    Put32(h, uint32_t(36 + data.size()));
    h += "WAVEfmt ";
    Put32(h, 16);
    Put16(h, 1);
    Put16(h, 1);
    Put32(h, uint32_t(sr));
    Put32(h, uint32_t(sr * 2));
    Put16(h, 2);
    Put16(h, 16);
    h += "data";
    Put32(h, uint32_t(data.size()));
    WriteFile(p, h + data);
}

/// The pitch of a file, from the autocorrelation of 0.2 s from 0.3 s in.
double PitchOf(const fs::path& p, int64_t* frames = nullptr)
{
    sfz::Sfizz::SampleFileData d;
    if (!sfz::Sfizz::readSampleFile(p.string(), d, 1 << 24, false)) return 0;
    if (frames) *frames = d.frames;
    const int sr = int(d.sampleRate), ch = int(d.channels);
    const int a = int(0.3 * sr), n = int(0.2 * sr);
    if (a + n + sr / 50 > d.frames) return 0;
    auto x = [&](int i) { return double(d.data[size_t(i) * size_t(ch)]); };
    int best = -1;
    double bestR = -1;
    std::vector<double> r(size_t(sr / 50) + 2, 0.0);
    for (int lag = sr / 1000; lag <= sr / 50; ++lag)
    {
        double s = 0, e0 = 0, e1 = 0;
        for (int i = a; i < a + n; ++i)
        {
            s += x(i) * x(i + lag);
            e0 += x(i) * x(i);
            e1 += x(i + lag) * x(i + lag);
        }
        r[size_t(lag)] = s / std::sqrt(e0 * e1 + 1e-12);
    }
    // the first peak that comes close to the best one: the period, not a multiple of it
    for (int lag = sr / 1000; lag <= sr / 50; ++lag) bestR = std::max(bestR, r[size_t(lag)]);
    for (int lag = sr / 1000 + 1; lag < sr / 50; ++lag)
        if (r[size_t(lag)] > 0.9 * bestR && r[size_t(lag)] >= r[size_t(lag - 1)] && r[size_t(lag)] >= r[size_t(lag + 1)])
        {
            best = lag;
            break;
        }
    if (best < 0) return 0;
    const double y0 = r[size_t(best - 1)], y1 = r[size_t(best)], y2 = r[size_t(best + 1)];
    const double shift = 0.5 * (y0 - y2) / (y0 - 2 * y1 + y2);
    return sr / (best + shift);
}

scp::ProgramMap Load(sfz::Sfizz& synth, const std::string& path, const std::string* text = nullptr)
{
    scp::ProgramMap m;
    const bool ok = text ? synth.loadSfzString(path, *text) : synth.loadSfzFile(path);
    Check(ok, "load", __LINE__);
    m.regions = synth.getRegionSummaries();
    m.blocks = synth.getSourceBlocks();
    return m;
}

/// The note regions that cover a key.
std::vector<size_t> On(const scp::ProgramMap& m, int key)
{
    std::vector<size_t> out;
    for (size_t i = 0; i < m.regions.size(); ++i)
        if (m.regions[i].onNote && !m.regions[i].releaseTrigger && m.regions[i].loKey <= key && key <= m.regions[i].hiKey) out.push_back(i);
    return out;
}

void SetEnv(const char* name, const std::string& value)
{
#ifdef _WIN32
    _putenv_s(name, value.c_str());
#else
    setenv(name, value.c_str(), 1);
#endif
}
} // namespace

int main()
{
    using namespace scp;
    const fs::path dir = fs::temp_directory_path() / "scp_notes_test";
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir / "smp");
    SetEnv("SCP_RENDER_CACHE", (dir / "cache").string());
    CHECK(NoteCacheDir() == (dir / "cache").string());

    const int sr = 48000;
    WriteTone(dir / "smp" / "tone_C4.wav", 60, 1.5, sr);
    const std::string sfz = (dir / "test.sfz").string();
    const std::string text = "// notes between zones\n"
                             "<control> default_path=smp/\n"
                             "<group> ampeg_release=0.2\n"
                             "<region> sample=tone_C4.wav lokey=58 hikey=62 pitch_keycenter=60 volume=-3\n"
                             "<region> sample=tone_C4.wav key=72\n"
                             "<region> sample=tone_C4.wav lokey=64 hikey=65 pitch_keycenter=60\n"
                             "<group> pitch_keytrack=0\n"
                             "<region> sample=tone_C4.wav lokey=36 hikey=40 pitch_keycenter=38";
    WriteFile(sfz, text);

    sfz::Sfizz synth;
    synth.setSampleRate(float(sr));
    const ProgramMap prog = Load(synth, sfz);
    CHECK(prog.regions.size() == 4);

    // what stretches: keys 58, 59, 61, 62 and 64, 65; not the key=72 zone, not the drum
    NoteSettings settings;
    std::vector<NoteJob> jobs = PlanNotes(prog, sfz, settings, NoteCacheDir());
    CHECK(jobs.size() == 6);
    std::map<int, const NoteJob*> byKey;
    for (const auto& j : jobs) byKey[j.key] = &j;
    CHECK(byKey.count(58) && byKey.count(59) && byKey.count(61) && byKey.count(62) && byKey.count(64) && byKey.count(65));
    CHECK(byKey.count(62) && std::fabs(byKey[62]->semitones - 2.0f) < 1e-4f && std::fabs(byKey[62]->formant - 0.8f) < 1e-4f);
    CHECK(byKey.count(58) && std::fabs(byKey[58]->baseHz - 261.63f) < 0.01f);
    NoteSettings off;
    off.on = false;
    CHECK(PlanNotes(prog, sfz, off, NoteCacheDir()).empty());
    // another share: other cache files
    NoteSettings other;
    other.formantShare = 0.3f;
    CHECK(PlanNotes(prog, sfz, other, NoteCacheDir())[0].cacheFile != jobs[0].cacheFile);

    // the pool renders them all and says so once
    auto plan = std::make_shared<NotePlan>();
    plan->generation = 7;
    plan->path = sfz;
    plan->content = ReadFile(sfz);
    plan->jobs = jobs;
    plan->state.reset(new std::atomic<uint8_t>[jobs.size()]);
    for (size_t i = 0; i < jobs.size(); ++i) plan->state[i].store(0);
    std::atomic<int> calls{0};
    std::atomic<uint64_t> generation{0};
    {
        NoteRenderPool pool([&](uint64_t g) {
            generation = g;
            ++calls;
        });
        const auto t0 = std::chrono::steady_clock::now();
        pool.Start(plan);
        while (pool.Busy() && std::chrono::steady_clock::now() - t0 < std::chrono::seconds(60))
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        std::printf("rendered %d notes in %.2f s\n", plan->done.load(),
                    std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count());
    }
    CHECK(calls == 1 && generation == 7);
    CHECK(plan->done == int(jobs.size()) && plan->failed == 0);

    // a rendered note has its key's pitch and its sample's length
    int64_t srcFrames = 0, outFrames = 0;
    const double srcPitch = PitchOf(dir / "smp" / "tone_C4.wav", &srcFrames);
    CHECK(std::fabs(srcPitch - 261.63) < 1.0);
    for (const auto& j : jobs)
    {
        const double f = PitchOf(fs::path(j.cacheFile), &outFrames);
        const double want = 440.0 * std::pow(2.0, (j.key - 69) / 12.0);
        std::printf("key %d: %.2f Hz (want %.2f)\n", j.key, f, want);
        CHECK(std::fabs(f / want - 1.0) < 0.01);
        CHECK(outFrames == srcFrames);
    }

    // the text the player loads: one zone per key, rendered keys on their cache files
    std::vector<std::string> values;
    for (const auto& j : jobs) values.push_back(fs::path(j.cacheFile).generic_string());
    std::vector<TextEdit> edits;
    std::string error, live = plan->content;
    CHECK(NoteZoneEdits(prog, sfz, plan->content, jobs, values, true, edits, error));
    CHECK(ApplyTextEdits(live, edits, error));
    sfz::Sfizz liveSynth;
    liveSynth.setSampleRate(float(sr));
    const ProgramMap lm = Load(liveSynth, sfz, &live);
    for (int k : {58, 59, 60, 61, 62, 64, 72})
    {
        const auto on = On(lm, k);
        CHECK(on.size() == 1);
        if (on.size() != 1)
        {
            std::fprintf(stderr, "key %d: %zu regions\n%s\n", k, on.size(), live.c_str());
            continue;
        }
        const auto& r = lm.regions[on[0]];
        const bool rendered = k != 60 && k != 72 && k != 64; // 64: under default_path the region keeps it
        CHECK(rendered ? (r.keyCenter == k && r.sample.find("cache") != std::string::npos) : r.sample == "smp/tone_C4.wav");
    }
    CHECK(On(lm, 65).size() == 1 && lm.regions[On(lm, 65)[0]].keyCenter == 65);
    CHECK(On(lm, 63).empty() && On(lm, 38).size() == 1 && lm.regions[On(lm, 38)[0]].sample == "smp/tone_C4.wav"); // default_path back
    // where each region of the live text comes from
    const auto origins = ReadNoteOrigins(prog, lm.regions, lm.blocks);
    for (const auto& r : lm.regions)
    {
        CHECK(r.id >= 0 && size_t(r.id) < origins.size() && origins[size_t(r.id)].id >= 0);
        if (r.id < 0 || size_t(r.id) >= origins.size()) continue;
        const NoteOrigin o = origins[size_t(r.id)];
        const bool rendered = r.sample.find("cache") != std::string::npos;
        CHECK(rendered == (o.key >= 0));
        if (rendered) CHECK(o.key == r.keyCenter);
    }
    // the copies keep what the region says besides its keys and sample
    CHECK(live.find("key=61 volume=-3") != std::string::npos);

    // "Apply": the notes as files next to the sample, the zones in the .sfz
    std::vector<std::string> applied;
    for (const auto& j : jobs)
    {
        const std::string name = AppliedNoteName(j);
        fs::copy_file(j.cacheFile, dir / "smp" / name, fs::copy_options::overwrite_existing);
        applied.push_back(name);
    }
    CHECK(AppliedNoteName(*byKey[61]) == "tone_C4_Cs4.wav");
    CHECK(NoteZoneEdits(prog, sfz, plan->content, jobs, applied, false, edits, error));
    std::string written = plan->content;
    CHECK(ApplyTextEdits(written, edits, error));
    CHECK(written.find("scp_from") == std::string::npos && written.find("<control>\n<region>") == std::string::npos);
    WriteFile(sfz, written);
    sfz::Sfizz appliedSynth;
    appliedSynth.setSampleRate(float(sr));
    const ProgramMap am = Load(appliedSynth, sfz);
    for (int k : {58, 59, 60, 61, 62, 64, 65, 72})
    {
        const auto on = On(am, k);
        CHECK(on.size() == 1 && am.regions[on[0]].keyCenter == (k == 72 ? 72 : (k == 60 ? 60 : k)));
        if (on.size() == 1 && k != 60 && k != 72) CHECK(am.regions[on[0]].sample == "smp/" + AppliedNoteName(*byKey[k]));
    }
    // and nothing is left to stretch
    CHECK(PlanNotes(am, sfz, settings, NoteCacheDir()).empty());
    if (g_failures) std::fprintf(stderr, "--- applied text ---\n%s\n--- live text ---\n%s\n", written.c_str(), live.c_str());

    fs::remove_all(dir, ec);
    std::printf(g_failures ? "%d FAILED\n" : "all passed\n", g_failures);
    return g_failures ? 1 : 0;
}
