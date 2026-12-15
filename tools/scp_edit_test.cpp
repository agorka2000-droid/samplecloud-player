// Checks the sample edits (src/sample_edit.cpp): which edits a program takes, that a rendered edit
// has the pitch and length its steps give, that the text with the edits put in (as the player loads
// it, and as "Apply" writes it) keeps the zones in tune with their offsets and loops scaled, and
// the copies of a zone. Exits with 1 on a failure.

#include "key_map.h"
#include "sample_edit.h"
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
    const fs::path dir = fs::temp_directory_path() / "scp_edit_test";
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir / "smp");
    SetEnv("SCP_RENDER_CACHE", (dir / "cache").string());
    CHECK(EditCacheDir() == (dir / "cache").string());

    const int sr = 48000;
    WriteTone(dir / "smp" / "tone_C4.wav", 60, 1.5, sr);
    const std::string sfz = (dir / "test.sfz").string();
    const std::string text = "// sample edits\n"
                             "<control> default_path=smp/\n"
                             "<group> ampeg_release=0.2\n"
                             "<region> sample=tone_C4.wav lokey=58 hikey=62 pitch_keycenter=60 volume=-3\n"
                             "<region> sample=tone_C4.wav key=72\n"
                             "<region> sample=tone_C4.wav lokey=64 hikey=65 pitch_keycenter=60 offset=4800 loop_mode=loop_continuous loop_start=24000 loop_end=47999\n"
                             "<group> pitch_keytrack=0\n"
                             "<region> sample=tone_C4.wav lokey=36 hikey=40 pitch_keycenter=38";
    WriteFile(sfz, text);

    sfz::Sfizz synth;
    synth.setSampleRate(float(sr));
    const ProgramMap prog = Load(synth, sfz);
    CHECK(prog.regions.size() == 4);

    // the saved form
    SampleEdit a;
    a.region = 1;
    a.sample = "smp/tone_C4.wav";
    a.resample = -6;
    a.pitch = -6;
    a.formant = 0.25f;
    a.inTune = false;
    SampleEdit b;
    CHECK(SampleEdit::Parse(a.Serialize(), b) && b == a);
    CHECK(!SampleEdit::Parse("1|2|3", b));

    // what renders: three edits; not one that changes nothing, a bypassed one, or one whose zone plays another sample now
    auto make = [](int region, float stretch, float resample, float pitch, float formant) {
        SampleEdit e;
        e.region = region;
        e.sample = "smp/tone_C4.wav";
        e.stretch = stretch;
        e.resample = resample;
        e.pitch = pitch;
        e.formant = formant;
        return e;
    };
    std::vector<SampleEdit> edits{make(0, 1, 0, 2, 0), make(1, 1, -6, -6, 0), make(2, 2, 0, 0, 0), make(3, 1, 0, 0, 0)};
    SampleEdit bypassed = make(3, 1, 0, 3, 0);
    bypassed.bypass = true;
    SampleEdit other = make(3, 1, 0, 3, 0);
    other.sample = "other.wav";
    edits.push_back(bypassed);
    edits.push_back(other);
    std::vector<EditJob> jobs = PlanEdits(prog, sfz, edits, EditCacheDir());
    CHECK(jobs.size() == 3);
    std::map<int, const EditJob*> byRegion;
    for (const auto& j : jobs) byRegion[j.region] = &j;
    CHECK(byRegion.count(0) && byRegion.count(1) && byRegion.count(2));
    CHECK(byRegion.count(1) && std::fabs(byRegion[1]->baseHz - 523.25f) < 0.01f); // its root, key 72
    CHECK(byRegion.count(0) && byRegion.count(2) && byRegion[0]->cacheFile != byRegion[2]->cacheFile);

    // rendering on the pool; it tells once
    auto plan = std::make_shared<EditPlan>();
    plan->generation = 7;
    plan->path = sfz;
    plan->content = text;
    plan->jobs = jobs;
    plan->state.reset(new std::atomic<uint8_t>[jobs.size()]);
    for (size_t i = 0; i < jobs.size(); ++i) plan->state[i].store(0);
    std::atomic<int> calls{0};
    std::atomic<uint64_t> told{0};
    {
        EditRenderPool pool([&](uint64_t g) {
            told = g;
            ++calls;
        });
        const auto t0 = std::chrono::steady_clock::now();
        pool.Start(plan);
        while (pool.Busy() && std::chrono::steady_clock::now() - t0 < std::chrono::seconds(60)) std::this_thread::sleep_for(std::chrono::milliseconds(5));
        CHECK(!pool.Busy());
        std::printf("rendered %d edits in %.2f s\n", plan->done.load(),
                    std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count());
    }
    CHECK(calls == 1 && told == 7);
    CHECK(plan->done == 3 && plan->failed == 0);

    // pitch and length: +2 st keeping formants; -6 resampled then -6 kept (an octave down, 1.41x as
    // long); twice as long at the same pitch
    const double c4 = 261.626;
    struct Want
    {
        int region;
        double hz, seconds;
    } wants[] = {{0, c4 * std::pow(2.0, 2.0 / 12.0), 1.5}, {1, c4 / 2.0, 1.5 * std::sqrt(2.0)}, {2, c4, 3.0}};
    for (const Want& w : wants)
    {
        if (!byRegion.count(w.region)) continue;
        int64_t frames = 0;
        const double hz = PitchOf(fs::path(byRegion[w.region]->cacheFile), &frames);
        std::printf("region %d: %.2f Hz (want %.2f), %.3f s (want %.3f)\n", w.region, hz, w.hz, double(frames) / sr, w.seconds);
        CHECK(std::fabs(hz / w.hz - 1.0) < 0.01);
        CHECK(std::llabs(frames - std::llround(w.seconds * sr)) <= 2);
    }

    // the text the player loads: the same four regions, the edited ones on the cache files (under
    // the default_path: relative to it), in tune, with the offset and loop scaled
    std::vector<std::string> values;
    for (const auto& j : jobs) values.push_back(LiveSampleValue(prog, sfz, j.region, j.cacheFile));
    for (const auto& v : values) CHECK(!v.empty() && v.rfind("../cache/", 0) == 0);
    std::vector<TextEdit> tedits;
    std::string error, live = text;
    CHECK(EditZoneEdits(prog, sfz, text, jobs, values, tedits, error) && ApplyTextEdits(live, tedits, error));
    const ProgramMap lp = Load(synth, sfz, &live);
    CHECK(lp.regions.size() == 4);
    CHECK(synth.getNumPreloadedSamples() == 4); // the source and three edits: every file found
    if (lp.regions.size() == 4)
    {
        CHECK(lp.regions[0].keyCenter == 62 && lp.regions[0].loKey == 58 && lp.regions[0].hiKey == 62); // +2: the root moves along
        CHECK(lp.regions[1].keyCenter == 60 && lp.regions[1].loKey == 72 && lp.regions[1].hiKey == 72); // -12
        CHECK(lp.regions[2].keyCenter == 60);
        CHECK(lp.regions[2].offset == 9600 && lp.regions[2].loopStart == 48000 && lp.regions[2].loopEnd == 95999 && lp.regions[2].loopMode == 2);
        CHECK(lp.regions[3].sample == "smp/tone_C4.wav");
    }
    // not kept in tune: the root stays; a few cents: the root stays and the tune takes them
    if (byRegion.count(0) && !values.empty())
    {
        std::vector<EditJob> one{*byRegion[0]};
        one[0].edit.inTune = false;
        std::string t = text;
        CHECK(EditZoneEdits(prog, sfz, text, one, {values[0]}, tedits, error) && ApplyTextEdits(t, tedits, error));
        const ProgramMap m = Load(synth, sfz, &t);
        CHECK(m.regions.size() == 4 && m.regions[0].keyCenter == 60);
        one[0].edit.inTune = true;
        one[0].edit.pitch = 0.3f;
        t = text;
        CHECK(EditZoneEdits(prog, sfz, text, one, {values[0]}, tedits, error) && ApplyTextEdits(t, tedits, error));
        CHECK(t.find("tune=-30") != std::string::npos);
    }

    // "Apply": the files next to the source, named by the steps, the zones pointed at them
    CHECK(byRegion.count(1) && AppliedEditName(*byRegion[1]) == "tone_C4_rs-6_p-6.wav");
    CHECK(byRegion.count(2) && AppliedEditName(*byRegion[2]) == "tone_C4_x2.wav");
    CHECK(AppliedEditValue(prog, 1, "tone_C4_rs-6_p-6.wav") == "tone_C4_rs-6_p-6.wav");
    std::vector<std::string> applied;
    for (const auto& j : jobs)
    {
        const std::string name = AppliedEditName(j);
        fs::copy_file(j.cacheFile, dir / "smp" / name, fs::copy_options::overwrite_existing, ec);
        applied.push_back(AppliedEditValue(prog, j.region, name));
    }
    std::string written = text;
    CHECK(EditZoneEdits(prog, sfz, text, jobs, applied, tedits, error) && ApplyTextEdits(written, tedits, error));
    WriteFile(sfz, written);
    const ProgramMap ap = Load(synth, sfz);
    CHECK(ap.regions.size() == 4 && synth.getNumPreloadedSamples() == 4);
    if (ap.regions.size() == 4) CHECK(ap.regions[1].sample == "smp/tone_C4_rs-6_p-6.wav" && ap.regions[1].keyCenter == 60);
    CHECK(PlanEdits(ap, sfz, edits, EditCacheDir()).size() == 0); // the zones play other samples now: the old edits drop
    WriteFile(sfz, text);
    const ProgramMap prog2 = Load(synth, sfz);

    // copies of a zone: one per key, and a duplicate
    {
        int added = 0;
        std::string t = text;
        CHECK(ZoneCopyEdits(prog2, sfz, text, 0, true, tedits, added, error) && ApplyTextEdits(t, tedits, error));
        CHECK(added == 4);
        const ProgramMap m = Load(synth, sfz, &t);
        CHECK(m.regions.size() == 8);
        for (int k = 58; k <= 62; ++k)
        {
            const auto on = On(m, k);
            CHECK(on.size() == 1 && m.regions[on[0]].keyCenter == 60 && m.regions[on[0]].loKey == k && m.regions[on[0]].hiKey == k);
        }
        CHECK(m.regions.size() == 8 && m.regions[5].loKey == 72); // the next zone follows the copies
        t = text;
        CHECK(ZoneCopyEdits(prog2, sfz, text, 1, false, tedits, added, error) && ApplyTextEdits(t, tedits, error));
        CHECK(added == 1);
        const ProgramMap d = Load(synth, sfz, &t);
        CHECK(d.regions.size() == 5 && d.regions[2].loKey == 72 && d.regions[2].hiKey == 72 && d.regions[2].keyCenter == 72);
        CHECK(!ZoneCopyEdits(prog2, sfz, text, 1, true, tedits, added, error)); // one key already
    }

    fs::remove_all(dir, ec);
    if (g_failures) std::fprintf(stderr, "%d check(s) failed\n", g_failures);
    else std::printf("scp_edit_test: all checks passed\n");
    return g_failures ? 1 : 0;
}
