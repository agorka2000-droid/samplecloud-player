#include "note_render.h"

// Signalsmith's headers are not written for /W4 or -Wextra
#if defined(_MSC_VER)
#pragma warning(push, 0)
#pragma warning(disable : 4244 4267 4305 4456 4458 4459)
#elif defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wshadow"
#pragma GCC diagnostic ignored "-Wunused-parameter"
#pragma GCC diagnostic ignored "-Wunused-variable"
#pragma GCC diagnostic ignored "-Wsign-compare"
#endif
#include <signalsmith-stretch/signalsmith-stretch.h>
#if defined(_MSC_VER)
#pragma warning(pop)
#elif defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <random>
#include <set>
#include <system_error>

#if __has_include(<samplecloud/paths.h>)
#include <samplecloud/library.h>
#include <samplecloud/paths.h>
#define SCP_HAVE_LIBRARY_ROOT 1
#endif

namespace scp
{

namespace fs = std::filesystem;

namespace
{
// What worked on piano zones (SampleCloud docs/ai-multisamples.md): a 360 ms block every 90 ms (the
// default 120/30 adds a breath-like noise between partials), no pitch change above 6 kHz.
constexpr double kBlockSeconds = 0.36, kIntervalSeconds = 0.09, kTonalityHz = 6000.0;
constexpr int64_t kMaxSeconds = 600; // a longer file is cut
constexpr const char* kRenderVersion = "notes2";

fs::path U8Path(const std::string& s)
{
#if defined(__cpp_char8_t)
    return fs::path(reinterpret_cast<const char8_t*>(s.c_str()));
#else
    return fs::u8path(s);
#endif
}

std::string PathU8(const fs::path& p)
{
    const auto u = p.u8string();
    return std::string(u.begin(), u.end());
}

std::string Lower(std::string s)
{
    for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

bool SamePath(const std::string& a, const std::string& b)
{
    if (a == b) return true;
    const auto u = U8Path(a).lexically_normal().generic_u8string(), v = U8Path(b).lexically_normal().generic_u8string();
    std::string x(u.begin(), u.end()), y(v.begin(), v.end());
#ifdef _WIN32
    x = Lower(x);
    y = Lower(y);
#endif
    return x == y;
}

uint64_t Fnv1a(const std::string& s)
{
    uint64_t h = 1469598103934665603ull;
    for (unsigned char c : s)
    {
        h ^= c;
        h *= 1099511628211ull;
    }
    return h;
}

std::string NoteName(int key)
{
    static const char* const names[] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
    return std::string(names[key % 12]) + std::to_string(key / 12 - 1); // 60 = C4
}

/// The byte offset of (line from 1, column from 0) as sfizz counts them; npos if it is not there.
size_t Offset(const std::string& s, int line, int column)
{
    if (line < 1 || column < 0) return std::string::npos;
    size_t start = 0;
    for (int l = 1; l < line; ++l)
    {
        start = s.find('\n', start);
        if (start == std::string::npos) return std::string::npos;
        ++start;
    }
    size_t end = s.find('\n', start);
    if (end == std::string::npos) end = s.size();
    if (end > start && s[end - 1] == '\r') --end;
    return start + size_t(column) <= end ? start + size_t(column) : std::string::npos;
}

/// (line, column) of a byte offset, the other way round.
void LineColumn(const std::string& s, size_t offset, int& line, int& column)
{
    line = 1;
    size_t start = 0;
    for (size_t p = s.find('\n'); p != std::string::npos && p < offset; p = s.find('\n', p + 1))
    {
        ++line;
        start = p + 1;
    }
    column = int(offset - start);
}

/// Whether an edit finds the text it expects (ApplyTextEdits would take it).
bool EditFits(const std::string& content, const TextEdit& e)
{
    const size_t a = Offset(content, e.line, e.column), b = Offset(content, e.endLine, e.endColumn);
    return a != std::string::npos && b != std::string::npos && b >= a && content.compare(a, b - a, e.expect) == 0;
}

/// default_path as it stands where a block is read: the last <control> before it says it.
std::string DefaultPathAt(const ProgramMap& prog, int block)
{
    std::string dp;
    for (int i = 0; i < block && i < int(prog.blocks.size()); ++i)
    {
        const auto& b = prog.blocks[size_t(i)];
        if (b.header != "control") continue;
        dp.clear(); // a new <control> starts over
        if (const int o = FindInBlock(b, "default_path"); o >= 0) dp = b.opcodes[size_t(o)].value;
    }
    return dp;
}

bool IsOneOf(const std::string& name, std::initializer_list<const char*> names)
{
    for (const char* n : names)
        if (name == n) return true;
    return false;
}

/// A region block written out again, without the opcodes the copy sets itself.
std::string CopyOpcodes(const sfz::Sfizz::SourceBlock& block, bool keepSample, bool keepLoops)
{
    std::string s;
    for (const auto& op : block.opcodes)
    {
        const std::string name = CanonicalOpcode(op.name);
        if (IsOneOf(name, {"key", "lokey", "hikey", "pitch_keycenter", "scp_from"})) continue;
        if (!keepSample && name == "sample") continue;
        if (!keepLoops && IsOneOf(name, {"loop_mode", "loopmode", "loop_start", "loopstart", "loop_end", "loopend"})) continue;
        s += " " + op.name + "=" + op.value;
    }
    return s;
}

std::string LoopOpcodes(const sfz::Sfizz::RegionSummary& r)
{
    if (r.loopMode < 2 || r.reversed || r.loopEnd <= r.loopStart) return {};
    return std::string(" loop_mode=") + (r.loopMode == 2 ? "loop_continuous" : "loop_sustain") + " loop_start=" + std::to_string(r.loopStart) +
           " loop_end=" + std::to_string(r.loopEnd);
}

bool RendersLoops(const sfz::Sfizz::RegionSummary& r) { return !LoopOpcodes(r).empty(); }

// ---- WAV out ----

void Put16(std::string& s, uint16_t v)
{
    s += char(v & 0xff);
    s += char(v >> 8);
}
void Put32(std::string& s, uint32_t v)
{
    for (int i = 0; i < 4; ++i) s += char((v >> (8 * i)) & 0xff);
}

/// Whether a file read as float was 16-bit: every value on the 1/32768 grid (the first million).
bool Is16Bit(const std::vector<float>& data)
{
    const size_t n = std::min<size_t>(data.size(), 1u << 20);
    for (size_t i = 0; i < n; ++i)
    {
        const float v = data[i] * 32768.0f;
        if (v != std::floor(v)) return false;
    }
    return true;
}

/// 16-bit PCM (dithered) for a 16-bit sample, else 24-bit; 32-bit float when the note is louder
/// than full scale.
bool WriteWav(const fs::path& path, const std::vector<std::vector<float>>& ch, int64_t frames, unsigned sampleRate, bool sixteen)
{
    float peak = 0;
    for (const auto& c : ch)
        for (int64_t i = 0; i < frames; ++i) peak = std::max(peak, std::fabs(c[size_t(i)]));
    const bool asFloat = peak > 1.0f;
    const unsigned channels = unsigned(ch.size()), bytes = asFloat ? 4 : sixteen ? 2 : 3;
    const uint64_t dataSize = uint64_t(frames) * channels * bytes;
    if (dataSize > 0xF0000000ull) return false;
    std::string h;
    h += "RIFF";
    Put32(h, uint32_t(36 + dataSize));
    h += "WAVEfmt ";
    Put32(h, 16);
    Put16(h, asFloat ? 3 : 1);
    Put16(h, uint16_t(channels));
    Put32(h, sampleRate);
    Put32(h, sampleRate * channels * bytes);
    Put16(h, uint16_t(channels * bytes));
    Put16(h, uint16_t(bytes * 8));
    h += "data";
    Put32(h, uint32_t(dataSize));
    std::string body;
    body.resize(size_t(dataSize));
    char* p = body.data();
    std::minstd_rand dither(12345);
    std::uniform_real_distribution<float> lsb(-0.5f, 0.5f);
    for (int64_t i = 0; i < frames; ++i)
        for (unsigned c = 0; c < channels; ++c)
        {
            const float v = ch[c][size_t(i)];
            if (asFloat)
            {
                std::memcpy(p, &v, 4);
                p += 4;
            }
            else if (bytes == 2)
            {
                const float d = lsb(dither) + lsb(dither); // triangular, one step wide each way
                const int32_t q = std::clamp(int32_t(std::lround(v * 32767.0f + d)), -32768, 32767);
                *p++ = char(q & 0xff);
                *p++ = char((q >> 8) & 0xff);
            }
            else
            {
                const int32_t q = int32_t(std::lround(std::clamp(v, -1.0f, 1.0f) * 8388607.0f));
                *p++ = char(q & 0xff);
                *p++ = char((q >> 8) & 0xff);
                *p++ = char((q >> 16) & 0xff);
            }
        }
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) return false;
    out.write(h.data(), std::streamsize(h.size()));
    out.write(body.data(), std::streamsize(body.size()));
    return bool(out);
}

/// Where a note starts: the first frame at which a 1 ms RMS envelope (all channels) reaches a
/// quarter of its loudest, within the first second. -1 if silent.
int64_t Onset(const std::vector<std::vector<float>>& ch, int64_t frames, unsigned sampleRate)
{
    const int64_t look = std::min<int64_t>(frames, sampleRate);
    const int64_t w = std::max<int64_t>(1, sampleRate / 1000);
    std::vector<float> env(size_t(look), 0.0f);
    double acc = 0;
    for (int64_t i = 0; i < look; ++i)
    {
        double e = 0;
        for (const auto& c : ch) e += double(c[size_t(i)]) * c[size_t(i)];
        acc += e;
        if (i >= w)
        {
            double o = 0;
            for (const auto& c : ch) o += double(c[size_t(i - w)]) * c[size_t(i - w)];
            acc -= o;
        }
        env[size_t(i)] = float(std::sqrt(std::max(acc, 0.0) / double(w)));
    }
    const float top = env.empty() ? 0.0f : *std::max_element(env.begin(), env.end());
    if (top <= 1e-6f) return -1;
    for (int64_t i = 0; i < look; ++i)
        if (env[size_t(i)] >= 0.25f * top) return i;
    return -1;
}
} // namespace

std::string NoteCacheDir()
{
    if (const char* env = std::getenv("SCP_RENDER_CACHE"); env && *env) return env;
#ifdef SCP_HAVE_LIBRARY_ROOT
    return samplecloud::PathToUtf8(samplecloud::LocalLibrary::DefaultRoot().parent_path() / "cache" / "rendered-notes");
#else
    return PathU8(fs::temp_directory_path() / "scp-rendered-notes");
#endif
}

void PruneNoteCache(const std::string& cacheDir, uint64_t maxBytes, const std::vector<std::string>& keep)
{
    std::error_code ec;
    const auto now = fs::file_time_type::clock::now();
    std::set<std::string> kept;
    for (const std::string& k : keep)
    {
        fs::last_write_time(U8Path(k), now, ec); // used now
        kept.insert(k);
    }
    static std::mutex mutex;
    static std::chrono::steady_clock::time_point last{};
    {
        std::lock_guard<std::mutex> lk(mutex);
        const auto t = std::chrono::steady_clock::now();
        if (last != std::chrono::steady_clock::time_point{} && t - last < std::chrono::minutes(5)) return;
        last = t;
    }
    struct File
    {
        fs::path path;
        uint64_t bytes;
        fs::file_time_type time;
    };
    std::vector<File> files;
    uint64_t total = 0;
    for (fs::directory_iterator it(U8Path(cacheDir), ec), end; !ec && it != end; it.increment(ec))
    {
        if (!it->is_regular_file(ec)) continue;
        const uint64_t bytes = it->file_size(ec);
        const auto time = it->last_write_time(ec);
        if (ec) continue;
        total += bytes;
        files.push_back({it->path(), bytes, time});
    }
    if (total <= maxBytes) return;
    std::sort(files.begin(), files.end(), [](const File& a, const File& b) { return a.time < b.time; });
    for (const File& f : files)
    {
        if (total <= maxBytes) break;
        if (kept.count(PathU8(f.path))) continue;
        if (fs::remove(f.path, ec)) total -= f.bytes; // one another instance plays fails to go: fine
    }
}

std::vector<NoteJob> PlanNotes(const ProgramMap& prog, const std::string& sfzPath, const NoteSettings& settings, const std::string& cacheDir)
{
    std::vector<NoteJob> jobs;
    if (!settings.on) return jobs;
    const fs::path folder = U8Path(sfzPath).parent_path();
    const fs::path cache = U8Path(cacheDir);
    for (size_t i = 0; i < prog.regions.size(); ++i)
    {
        const auto& r = prog.regions[i];
        if (!r.onNote || r.releaseTrigger || r.generator || r.sample.empty() || r.loKey > r.hiKey) continue;
        if (r.loKey == r.hiKey && r.loKey == r.keyCenter) continue;
        if (r.regionBlock < 0 || r.regionBlock >= int(prog.blocks.size()) || !SamePath(prog.blocks[size_t(r.regionBlock)].file, sfzPath)) continue;
        float keytrack = 100.0f;
        if (const Found f = FindValue(prog, ChainOf(r), kRegion, "pitch_keytrack"); f.level >= 0)
            keytrack = ParseOpcodeValue(prog.blocks[size_t(f.block)].opcodes[size_t(f.opcode)].value, 100.0f);
        if (std::fabs(keytrack) < 0.01f) continue; // a drum: the same pitch on every key
        const fs::path rel = U8Path(r.sample);
        const fs::path source = rel.is_absolute() ? rel : folder / rel;
        std::error_code ec;
        const auto size = fs::file_size(source, ec);
        if (ec) continue;
        const auto time = fs::last_write_time(source, ec);
        if (ec) continue;
        // a readable part of the name for the cache file, and a hash of everything the note depends on
        std::string stem;
        for (char c : PathU8(source.stem()))
            if (std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '-') stem += c;
        if (stem.size() > 32) stem.resize(32);
        const float baseHz = 440.0f * std::pow(2.0f, (float(r.keyCenter) - 69.0f) / 12.0f);
        for (int k = r.loKey; k <= r.hiKey; ++k)
        {
            if (k == r.keyCenter) continue;
            NoteJob j;
            j.region = int(i);
            j.key = k;
            j.source = PathU8(source);
            j.semitones = float(k - int(r.keyCenter)) * keytrack / 100.0f;
            j.formant = j.semitones * std::clamp(settings.formantShare, 0.0f, 1.0f);
            j.baseHz = baseHz;
            char key[512];
            std::snprintf(key, sizeof(key), "%s|%llu|%lld|%.4f|%.4f|%.3f|", kRenderVersion, (unsigned long long)size,
                          (long long)time.time_since_epoch().count(), double(j.semitones), double(j.formant), double(j.baseHz));
            char hex[17];
            std::snprintf(hex, sizeof(hex), "%016llx", (unsigned long long)Fnv1a(key + j.source));
            j.cacheFile = PathU8(cache / U8Path((stem.empty() ? std::string("note") : stem) + "_" + hex + ".wav"));
            jobs.push_back(std::move(j));
        }
    }
    return jobs;
}

bool RenderNote(const NoteJob& job, std::string& error)
{
    sfz::Sfizz::SampleFileData d;
    if (!sfz::Sfizz::readSampleFile(job.source, d, kMaxSeconds * 192000, false) || d.frames <= 0 || d.channels == 0 || d.sampleRate == 0)
    {
        error = "Can't read " + PathU8(U8Path(job.source).filename());
        return false;
    }
    const unsigned channels = d.channels, sr = d.sampleRate;
    const bool sixteen = Is16Bit(d.data);
    const int64_t frames = std::min<int64_t>(d.frames, int64_t(sr) * kMaxSeconds);
    // the tail gets a block of silence, so the end comes out whole; the output is cut back
    const int block = int(kBlockSeconds * sr), interval = int(kIntervalSeconds * sr);
    const int64_t padded = std::max<int64_t>(frames + block, int64_t(2.5 * kBlockSeconds * sr));
    std::vector<std::vector<float>> in(channels, std::vector<float>(size_t(padded), 0.0f)), out(channels, std::vector<float>(size_t(padded), 0.0f));
    for (int64_t i = 0; i < frames; ++i)
        for (unsigned c = 0; c < channels; ++c) in[c][size_t(i)] = d.data[size_t(i) * channels + c];
    d.data.clear();
    d.data.shrink_to_fit();

    signalsmith::stretch::SignalsmithStretch<float> stretch(0x5c1d); // a fixed seed: the same note every time
    stretch.configure(int(channels), block, interval);
    stretch.setTransposeSemitones(job.semitones, float(kTonalityHz / sr));
    stretch.setFormantSemitones(job.formant, true);
    stretch.setFormantBase(float(job.baseHz / sr)); // normalised frequency (cycles per sample), not Hz
    if (!stretch.exact(in, int(padded), out, int(padded)))
    {
        error = "Too short to stretch";
        return false;
    }
    // exact() lines the output up with the input; should it come out early or late, the attack puts it back
    const int64_t a = Onset(in, frames, sr), b = Onset(out, frames, sr);
    if (a >= 0 && b >= 0 && b != a && std::llabs(b - a) > 32 && std::llabs(b - a) < int64_t(sr) / 20)
    {
        const int64_t shift = a - b; // > 0: move later
        for (auto& c : out)
        {
            if (shift > 0)
            {
                std::move_backward(c.begin(), c.end() - shift, c.end());
                std::fill(c.begin(), c.begin() + shift, 0.0f);
            }
            else
            {
                std::move(c.begin() - shift, c.end(), c.begin());
                std::fill(c.end() + shift, c.end(), 0.0f);
            }
        }
    }

    const fs::path target = U8Path(job.cacheFile);
    std::error_code ec;
    fs::create_directories(target.parent_path(), ec);
    std::random_device rd;
    const fs::path tmp = target.parent_path() / (target.filename().native() + U8Path(".part" + std::to_string(rd() % 1000000)).native());
    if (!WriteWav(tmp, out, frames, sr, sixteen))
    {
        fs::remove(tmp, ec);
        error = "Can't write to the cache folder " + PathU8(target.parent_path());
        return false;
    }
    fs::rename(tmp, target, ec);
    if (ec)
    {
        fs::remove(tmp, ec);
        if (!fs::exists(target, ec)) // another thread may have written the same note
        {
            error = "Can't write to the cache folder " + PathU8(target.parent_path());
            return false;
        }
    }
    return true;
}

bool NoteZoneEdits(const ProgramMap& prog, const std::string& sfzPath, const std::string& content, const std::vector<NoteJob>& jobs,
                   const std::vector<std::string>& values, bool live, std::vector<TextEdit>& edits, std::string& error)
{
    edits.clear();
    if (values.size() != jobs.size())
    {
        error = "Internal error: a value for every note";
        return false;
    }
    std::map<int, std::vector<size_t>> byRegion;
    for (size_t j = 0; j < jobs.size(); ++j) byRegion[jobs[j].region].push_back(j);

    // where each block of the main file starts: a region's text runs to the next one
    std::vector<size_t> starts;
    std::string file; // the main file's name as sfizz wrote it
    for (const auto& b : prog.blocks)
        if (SamePath(b.file, sfzPath))
        {
            const size_t o = Offset(content, b.line, b.column);
            if (o == std::string::npos || content.compare(o, 1, "<") != 0)
            {
                error = "The file has changed since it was loaded.";
                return false;
            }
            starts.push_back(o);
            file = b.file;
        }
    std::sort(starts.begin(), starts.end());

    for (size_t i = 0; i < prog.regions.size(); ++i)
    {
        const auto& r = prog.regions[i];
        if (r.regionBlock < 0 || r.regionBlock >= int(prog.blocks.size())) continue;
        const auto& block = prog.blocks[size_t(r.regionBlock)];
        if (!SamePath(block.file, sfzPath)) continue;
        const auto it = byRegion.find(int(i));
        if (!live && it == byRegion.end()) continue;
        const size_t a = Offset(content, block.line, block.column);
        const auto next = std::upper_bound(starts.begin(), starts.end(), a);
        size_t end = next == starts.end() ? content.size() : *next;
        // an #include or #define between this region and the next block: the region ends before it
        for (size_t p = content.find('\n', a); p != std::string::npos && p < end; p = content.find('\n', p + 1))
        {
            size_t q = p + 1;
            while (q < end && (content[q] == ' ' || content[q] == '\t')) ++q;
            if (q < end && content[q] == '#')
            {
                end = p + 1;
                break;
            }
        }

        std::vector<std::pair<std::string, std::string>> sets;
        std::vector<std::string> removes;
        std::string tag = std::to_string(i);
        std::string plain, rendered; // copies that go after the region
        bool absolute = false;       // rendered copies name their files with absolute paths (live)

        if (it != byRegion.end())
        {
            std::vector<size_t> js = it->second;
            std::set<int> keys;
            for (size_t j : js) keys.insert(jobs[j].key);
            // the keys left to the original sample, in runs
            std::vector<std::pair<int, int>> runs;
            for (int k = r.loKey; k <= r.hiKey; ++k)
            {
                if (keys.count(k)) continue;
                if (!runs.empty() && runs.back().second == k - 1)
                    runs.back().second = k;
                else
                    runs.emplace_back(k, k);
            }
            const std::string dp = live ? DefaultPathAt(prog, r.regionBlock) : std::string();
            absolute = live;
            const bool hasKey = FindInBlock(block, "key") >= 0;
            if (hasKey) removes.push_back("key");
            if (!runs.empty())
            {
                sets.push_back({"lokey", std::to_string(runs[0].first)});
                sets.push_back({"hikey", std::to_string(runs[0].second)});
                if (hasKey) sets.push_back({"pitch_keycenter", std::to_string(r.keyCenter)});
                for (size_t s = 1; s < runs.size(); ++s)
                    plain += "<region>" + CopyOpcodes(block, true, true) + " pitch_keycenter=" + std::to_string(r.keyCenter) +
                             " lokey=" + std::to_string(runs[s].first) + " hikey=" + std::to_string(runs[s].second) +
                             (live ? " scp_from=" + tag : std::string()) + "\n";
            }
            else if (live && !dp.empty())
            {
                // under a default_path the region can't name a cached file: it keeps one key as it was
                const size_t j0 = js.front();
                js.erase(js.begin());
                sets.push_back({"lokey", std::to_string(jobs[j0].key)});
                sets.push_back({"hikey", std::to_string(jobs[j0].key)});
                if (hasKey) sets.push_back({"pitch_keycenter", std::to_string(r.keyCenter)});
            }
            else
            {
                // every key is rendered: the region itself plays the first one
                const size_t j0 = js.front();
                js.erase(js.begin());
                const std::string k = std::to_string(jobs[j0].key);
                sets.push_back({"sample", values[j0]});
                sets.push_back({"pitch_keycenter", k});
                sets.push_back({"lokey", k});
                sets.push_back({"hikey", k});
                if (RendersLoops(r))
                {
                    sets.push_back({"loop_mode", r.loopMode == 2 ? "loop_continuous" : "loop_sustain"});
                    sets.push_back({"loop_start", std::to_string(r.loopStart)});
                    sets.push_back({"loop_end", std::to_string(r.loopEnd)});
                    for (const char* alias : {"loopmode", "loopstart", "loopend"}) removes.push_back(alias);
                }
                tag += ":" + k;
            }
            for (size_t j : js)
                rendered += "<region> sample=" + values[j] + " key=" + std::to_string(jobs[j].key) + CopyOpcodes(block, false, !RendersLoops(r)) +
                            LoopOpcodes(r) + (live ? " scp_from=" + std::to_string(i) + ":" + std::to_string(jobs[j].key) : std::string()) + "\n";
            if (!rendered.empty() && absolute && !dp.empty())
                rendered = "<control>\n" + rendered + "<control> default_path=" + dp + "\n"; // the paths are absolute
        }
        if (live) sets.push_back({"scp_from", tag});

        std::vector<TextEdit> own = SetOpcodesEdits(prog, r.regionBlock, sets, removes);
        bool fits = true;
        for (const TextEdit& e : own) fits = fits && (e.file.empty() || EditFits(content, e));
        if (!fits)
        {
            if (live) continue; // this region plays as it is
            error = "A zone is written with a $variable; change it in the text editor first.";
            return false;
        }
        const std::string copies = plain + rendered;
        if (!copies.empty())
        {
            const std::string text = (end > 0 && content[end - 1] != '\n' ? "\n" : "") + copies;
            // an edit of the region's own that inserts at the same place: the copies go after its text
            bool merged = false;
            for (TextEdit& e : own)
                if (!e.file.empty() && e.line == e.endLine && e.column == e.endColumn && Offset(content, e.line, e.column) == end)
                {
                    e.text += text;
                    merged = true;
                }
            if (!merged)
            {
                TextEdit e;
                e.file = file;
                LineColumn(content, end, e.line, e.column);
                e.endLine = e.line;
                e.endColumn = e.column;
                e.text = text;
                own.push_back(std::move(e));
            }
        }
        for (TextEdit& e : own)
            if (!e.file.empty()) edits.push_back(std::move(e));
    }
    return true;
}

std::vector<NoteOrigin> ReadNoteOrigins(const ProgramMap& original, const std::vector<sfz::Sfizz::RegionSummary>& regions,
                                        const std::vector<sfz::Sfizz::SourceBlock>& blocks)
{
    // regions not in the main file (in an #include) are where they were: by file and place
    std::map<std::tuple<std::string, int, int>, int> byPlace;
    for (const auto& r : original.regions)
        if (r.regionBlock >= 0 && r.regionBlock < int(original.blocks.size()))
        {
            const auto& b = original.blocks[size_t(r.regionBlock)];
            byPlace[{b.file, b.line, b.column}] = r.id;
        }
    std::vector<NoteOrigin> out;
    for (const auto& r : regions)
    {
        if (r.id < 0 || r.id > 1000000 || r.regionBlock < 0 || r.regionBlock >= int(blocks.size())) continue;
        NoteOrigin o;
        const auto& b = blocks[size_t(r.regionBlock)];
        if (const int t = FindInBlock(b, "scp_from"); t >= 0)
        {
            const std::string& v = b.opcodes[size_t(t)].value;
            const int i = std::atoi(v.c_str());
            if (i >= 0 && i < int(original.regions.size())) o.id = original.regions[size_t(i)].id;
            if (const size_t colon = v.find(':'); colon != std::string::npos) o.key = std::atoi(v.c_str() + colon + 1);
        }
        else if (const auto p = byPlace.find({b.file, b.line, b.column}); p != byPlace.end())
            o.id = p->second;
        if (size_t(r.id) >= out.size()) out.resize(size_t(r.id) + 1);
        out[size_t(r.id)] = o;
    }
    return out;
}

std::string AppliedNoteName(const NoteJob& job)
{
    const fs::path src = U8Path(job.source);
    std::string note = NoteName(std::clamp(job.key, 0, 127));
    if (const size_t sharp = note.find('#'); sharp != std::string::npos) note.replace(sharp, 1, "s"); // "Cs4": no # in file names
    return PathU8(src.stem()) + "_" + note + ".wav";
}

std::string AppliedNoteValue(const ProgramMap& prog, const NoteJob& job, const std::string& fileName)
{
    std::string written;
    if (job.region >= 0 && job.region < int(prog.regions.size()))
        if (const Found f = FindValue(prog, ChainOf(prog.regions[size_t(job.region)]), kRegion, "sample"); f.level >= 0)
            written = prog.blocks[size_t(f.block)].opcodes[size_t(f.opcode)].value;
    const size_t slash = written.find_last_of("/\\");
    return (slash == std::string::npos ? std::string() : written.substr(0, slash + 1)) + fileName;
}

// ---- the pool ----

NoteRenderPool::NoteRenderPool(std::function<void(uint64_t)> onDone) : m_onDone(std::move(onDone))
{
    const unsigned hw = std::max(1u, std::thread::hardware_concurrency());
    const unsigned n = std::clamp(hw / 4, 1u, 4u);
    for (unsigned i = 0; i < n; ++i) m_threads.emplace_back([this] { Worker(); });
}

NoteRenderPool::~NoteRenderPool()
{
    {
        std::lock_guard<std::mutex> lk(m_mutex);
        m_quit = true;
        m_plan.reset();
    }
    m_cv.notify_all();
    for (auto& t : m_threads) t.join();
}

void NoteRenderPool::Start(std::shared_ptr<NotePlan> plan)
{
    {
        std::lock_guard<std::mutex> lk(m_mutex);
        m_plan = std::move(plan);
        m_next = 0;
        m_busy.store(m_plan != nullptr, std::memory_order_release);
    }
    m_cv.notify_all();
}

void NoteRenderPool::Cancel() { Start(nullptr); }

void NoteRenderPool::Worker()
{
    std::unique_lock<std::mutex> lk(m_mutex);
    for (;;)
    {
        m_cv.wait(lk, [this] { return m_quit || (m_plan && m_next < m_plan->jobs.size()); });
        if (m_quit) return;
        const std::shared_ptr<NotePlan> plan = m_plan;
        const size_t j = m_next++;
        lk.unlock();
        bool last = false;
        if (plan->state[j].load(std::memory_order_acquire) == 0)
        {
            std::string error;
            const bool ok = RenderNote(plan->jobs[j], error);
            plan->state[j].store(ok ? 1 : 2, std::memory_order_release);
            if (!ok)
            {
                std::lock_guard<std::mutex> el(plan->errorMutex);
                if (plan->firstError.empty()) plan->firstError = error;
            }
            (ok ? plan->done : plan->failed).fetch_add(1, std::memory_order_acq_rel);
            last = plan->tried.fetch_add(1, std::memory_order_acq_rel) + 1 == int(plan->jobs.size());
        }
        lk.lock();
        if (last && m_plan == plan)
        {
            m_busy.store(false, std::memory_order_release);
            lk.unlock();
            m_onDone(plan->generation);
            lk.lock();
        }
    }
}

} // namespace scp
