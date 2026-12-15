#include "sample_edit.h"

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
#include <clocale>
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
constexpr const char* kRenderVersion = "edit1";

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
    if (x == y) return true;
    // sfizz names its files by their canonical path: on macOS /var/... is /private/var/...
    std::error_code ec;
    return fs::equivalent(U8Path(a), U8Path(b), ec);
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
// ---- numbers in the saved state, whatever the locale ----

std::string Num(double v)
{
    char buf[48];
    std::snprintf(buf, sizeof(buf), "%.4f", v);
    for (char* p = buf; *p; ++p)
        if (*p == ',') *p = '.';
    return buf;
}

bool ParseNum(std::string s, float& out)
{
    const char point = std::localeconv()->decimal_point[0];
    for (char& c : s)
        if (c == '.' || c == ',') c = point;
    char* end = nullptr;
    const double v = std::strtod(s.c_str(), &end);
    if (end == s.c_str() || !std::isfinite(v)) return false;
    out = float(v);
    return true;
}

/// "-6", "2.5": a step's amount in a file name.
std::string Short(double v)
{
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%.2f", v);
    std::string s = buf;
    for (char& c : s)
        if (c == ',') c = '.';
    while (!s.empty() && s.back() == '0') s.pop_back();
    if (!s.empty() && s.back() == '.') s.pop_back();
    if (s == "-0") s = "0";
    return s;
}

// ---- resampling: windowed sinc, the cutoff lowered when the pitch goes up ----

/// out = in read at `rate` input frames per output frame (rate > 1: higher and shorter).
std::vector<float> Resample(const std::vector<float>& in, int64_t inFrames, double rate, int64_t outFrames)
{
    const double fc = std::min(1.0, 1.0 / rate); // of the input's Nyquist
    constexpr int kZeros = 24;                   // zero crossings each side
    const double half = kZeros / fc;             // kernel half-width in input frames
    constexpr int kSteps = 512;                  // table points per input frame
    const int tableSize = int(std::ceil(half * kSteps)) + 2;
    std::vector<float> table(static_cast<size_t>(tableSize));
    constexpr double pi = 3.14159265358979323846;
    for (int i = 0; i < tableSize; ++i)
    {
        const double d = double(i) / kSteps;
        if (d >= half)
        {
            table[size_t(i)] = 0;
            continue;
        }
        const double x = pi * fc * d;
        const double sinc = d == 0 ? 1.0 : std::sin(x) / x;
        const double w = d / half; // Blackman-Harris over -half..half
        const double p = pi * (1.0 + w);
        const double win = 0.35875 - 0.48829 * std::cos(p) + 0.14128 * std::cos(2 * p) - 0.01168 * std::cos(3 * p);
        table[size_t(i)] = float(fc * sinc * win);
    }
    std::vector<float> out(size_t(outFrames), 0.0f);
    const int reach = int(std::ceil(half));
    for (int64_t o = 0; o < outFrames; ++o)
    {
        const double t = double(o) * rate;
        const int64_t c = int64_t(std::floor(t));
        double acc = 0;
        const int64_t j0 = std::max<int64_t>(0, c - reach + 1), j1 = std::min<int64_t>(inFrames - 1, c + reach);
        for (int64_t j = j0; j <= j1; ++j)
        {
            const double pos = std::fabs(t - double(j)) * kSteps;
            const int k = int(pos);
            if (k + 1 >= tableSize) continue;
            const float f = float(pos - k);
            acc += double(in[size_t(j)]) * (table[size_t(k)] + (table[size_t(k + 1)] - table[size_t(k)]) * f);
        }
        out[size_t(o)] = float(acc);
    }
    return out;
}

/// A region's text in the main file: from its '<' to the next block of the main file, or to an
/// #include / #define line before that.
size_t RegionEnd(const std::string& content, const std::vector<size_t>& starts, size_t a)
{
    const auto next = std::upper_bound(starts.begin(), starts.end(), a);
    size_t end = next == starts.end() ? content.size() : *next;
    for (size_t p = content.find('\n', a); p != std::string::npos && p < end; p = content.find('\n', p + 1))
    {
        size_t q = p + 1;
        while (q < end && (content[q] == ' ' || content[q] == '\t')) ++q;
        if (q < end && content[q] == '#') return p + 1;
    }
    return end;
}

/// Where each block of the main file starts, sorted; false if the text is not what was loaded.
bool BlockStarts(const ProgramMap& prog, const std::string& sfzPath, const std::string& content, std::vector<size_t>& starts, std::string& file)
{
    starts.clear();
    for (const auto& b : prog.blocks)
        if (SamePath(b.file, sfzPath))
        {
            const size_t o = Offset(content, b.line, b.column);
            if (o == std::string::npos || content.compare(o, 1, "<") != 0) return false;
            starts.push_back(o);
            file = b.file;
        }
    std::sort(starts.begin(), starts.end());
    return true;
}

/// An insertion at a byte offset of the main file.
TextEdit Insertion(const std::string& file, const std::string& content, size_t at, const std::string& text)
{
    TextEdit e;
    e.file = file;
    LineColumn(content, at, e.line, e.column);
    e.endLine = e.line;
    e.endColumn = e.column;
    e.text = (at > 0 && content[at - 1] != '\n' ? "\n" : "") + text;
    return e;
}

/// A value of the region's chain as written (empty: not written anywhere).
std::string Written(const ProgramMap& prog, const sfz::Sfizz::RegionSummary& r, const char* name)
{
    if (const Found f = FindValue(prog, ChainOf(r), kRegion, name); f.level >= 0) return prog.blocks[size_t(f.block)].opcodes[size_t(f.opcode)].value;
    return {};
}
} // namespace

// ---- SampleEdit ----

double SampleEdit::LengthRatio() const
{
    return double(std::clamp(stretch, 0.1f, 10.0f)) / std::pow(2.0, double(resample) / 12.0);
}

std::string SampleEdit::Serialize() const
{
    return std::to_string(region) + "|" + Num(stretch) + "|" + Num(resample) + "|" + Num(pitch) + "|" + Num(formant) + "|" + (bypass ? "1" : "0") + "|" +
           (inTune ? "1" : "0") + "|" + sample;
}

bool SampleEdit::Parse(const std::string& s, SampleEdit& out)
{
    std::vector<std::string> f;
    size_t a = 0;
    for (int i = 0; i < 7; ++i)
    {
        const size_t b = s.find('|', a);
        if (b == std::string::npos) return false;
        f.push_back(s.substr(a, b - a));
        a = b + 1;
    }
    SampleEdit e;
    e.region = std::atoi(f[0].c_str());
    if (e.region < 0 || !ParseNum(f[1], e.stretch) || !ParseNum(f[2], e.resample) || !ParseNum(f[3], e.pitch) || !ParseNum(f[4], e.formant)) return false;
    e.stretch = std::clamp(e.stretch, 0.1f, 10.0f);
    e.bypass = f[5] == "1";
    e.inTune = f[6] != "0";
    e.sample = s.substr(a);
    out = std::move(e);
    return true;
}

// ---- cache ----

std::string EditCacheDir()
{
    if (const char* env = std::getenv("SCP_RENDER_CACHE"); env && *env) return env;
#ifdef SCP_HAVE_LIBRARY_ROOT
    return samplecloud::PathToUtf8(samplecloud::LocalLibrary::DefaultRoot().parent_path() / "cache" / "edited-samples");
#else
    return PathU8(fs::temp_directory_path() / "scp-edited-samples");
#endif
}

void PruneEditCache(const std::string& cacheDir, uint64_t maxBytes, const std::vector<std::string>& keep)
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


bool CanEditZone(const ProgramMap& prog, const std::string& sfzPath, int region, std::string* why)
{
    auto no = [&](const char* reason) {
        if (why) *why = reason;
        return false;
    };
    if (region < 0 || region >= int(prog.regions.size())) return no("No zone");
    const auto& r = prog.regions[size_t(region)];
    if (r.generator) return no("This zone plays a generator, not a sample");
    if (r.sample.empty()) return no("This zone has no sample");
    if (r.regionBlock < 0 || r.regionBlock >= int(prog.blocks.size()) || !SamePath(prog.blocks[size_t(r.regionBlock)].file, sfzPath))
        return no("This zone is in an #include file; only zones of the main file can be edited");
    return true;
}

std::vector<EditJob> PlanEdits(const ProgramMap& prog, const std::string& sfzPath, const std::vector<SampleEdit>& edits, const std::string& cacheDir)
{
    std::map<int, SampleEdit> byRegion; // the last edit of a zone counts
    for (const SampleEdit& e : edits)
        if (!e.bypass && !e.Identity() && e.region >= 0 && e.region < int(prog.regions.size()) && prog.regions[size_t(e.region)].sample == e.sample &&
            CanEditZone(prog, sfzPath, e.region))
            byRegion[e.region] = e;
    std::vector<EditJob> jobs;
    const fs::path folder = U8Path(sfzPath).parent_path();
    const fs::path cache = U8Path(cacheDir);
    for (const auto& [i, e] : byRegion)
    {
        const auto& r = prog.regions[size_t(i)];
        const fs::path rel = U8Path(r.sample); // with the default_path in front, as sfizz names it
        const fs::path source = rel.is_absolute() ? rel : folder / rel;
        std::error_code ec;
        const auto size = fs::file_size(source, ec);
        if (ec) continue;
        const auto time = fs::last_write_time(source, ec);
        if (ec) continue;
        std::string stem;
        for (char c : PathU8(source.stem()))
            if (std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '-') stem += c;
        if (stem.size() > 32) stem.resize(32);
        EditJob j;
        j.region = i;
        j.edit = e;
        j.source = PathU8(source);
        j.baseHz = 440.0f * std::pow(2.0f, (float(r.keyCenter) - 69.0f) / 12.0f);
        char key[512];
        std::snprintf(key, sizeof(key), "%s|%llu|%lld|%.4f|%.4f|%.4f|%.4f|%.3f|", kRenderVersion, (unsigned long long)size, (long long)time.time_since_epoch().count(),
                      double(e.stretch), double(e.resample), double(e.pitch), double(e.formant), double(j.baseHz));
        char hex[17];
        std::snprintf(hex, sizeof(hex), "%016llx", (unsigned long long)Fnv1a(key + j.source));
        j.cacheFile = PathU8(cache / U8Path((stem.empty() ? std::string("sample") : stem) + "_" + hex + ".wav"));
        jobs.push_back(std::move(j));
    }
    return jobs;
}

bool RenderEdit(const EditJob& job, std::string& error)
{
    sfz::Sfizz::SampleFileData d;
    if (!sfz::Sfizz::readSampleFile(job.source, d, kMaxSeconds * 192000, false) || d.frames <= 0 || d.channels == 0 || d.sampleRate == 0)
    {
        error = "Can't read " + PathU8(U8Path(job.source).filename());
        return false;
    }
    const SampleEdit& e = job.edit;
    const unsigned channels = d.channels, sr = d.sampleRate;
    const bool sixteen = Is16Bit(d.data);
    const int64_t frames = std::min<int64_t>(d.frames, int64_t(sr) * kMaxSeconds);
    std::vector<std::vector<float>> cur(channels, std::vector<float>(size_t(frames), 0.0f));
    for (int64_t i = 0; i < frames; ++i)
        for (unsigned c = 0; c < channels; ++c) cur[c][size_t(i)] = d.data[size_t(i) * channels + c];
    d.data.clear();
    d.data.shrink_to_fit();
    int64_t len = frames;

    // steps 1 and 3 in one Signalsmith pass (the resampling of step 2 moves everything by the same
    // ratio, so it can come after: the pitch and formants end up where the chain puts them)
    const float stretch = std::clamp(e.stretch, 0.1f, 10.0f);
    if (stretch != 1.0f || e.pitch != 0.0f || e.formant != 0.0f)
    {
        const int block = int(kBlockSeconds * sr), interval = int(kIntervalSeconds * sr);
        // the tail gets a block of silence, so the end comes out whole; the output is cut back
        const int64_t padded = std::max<int64_t>(len + block, int64_t(2.5 * kBlockSeconds * sr));
        const int64_t outPadded = std::max<int64_t>(1, std::llround(double(padded) * stretch));
        const int64_t outLen = std::max<int64_t>(1, std::llround(double(len) * stretch));
        if (padded > INT32_MAX / 2 || outPadded > INT32_MAX / 2)
        {
            error = "Too long to edit";
            return false;
        }
        std::vector<std::vector<float>> in(channels, std::vector<float>(size_t(padded), 0.0f)), out(channels, std::vector<float>(size_t(outPadded), 0.0f));
        for (unsigned c = 0; c < channels; ++c)
        {
            std::copy(cur[c].begin(), cur[c].begin() + len, in[c].begin());
            cur[c].clear();
            cur[c].shrink_to_fit();
        }
        signalsmith::stretch::SignalsmithStretch<float> ss(0x5c1d); // a fixed seed: the same result every time
        ss.configure(int(channels), block, interval);
        ss.setTransposeSemitones(e.pitch, float(kTonalityHz / sr));
        ss.setFormantSemitones(e.formant, true); // formants kept, then moved by `formant`
        ss.setFormantBase(float(job.baseHz / sr)); // normalised frequency (cycles per sample), not Hz
        if (!ss.exact(in, int(padded), out, int(outPadded)))
        {
            error = "Too short to edit";
            return false;
        }
        // exact() lines the output up with the input; should the attack come out early or late, put it back
        const int64_t a0 = Onset(in, len, sr), b = Onset(out, outLen, sr);
        const int64_t a = a0 < 0 ? -1 : std::llround(double(a0) * stretch);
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
        for (unsigned c = 0; c < channels; ++c)
        {
            out[c].resize(size_t(outLen));
            cur[c] = std::move(out[c]);
        }
        len = outLen;
    }
    // step 2: resampling, the formants move with the pitch
    if (e.resample != 0.0f)
    {
        const double rate = std::pow(2.0, double(e.resample) / 12.0);
        const int64_t outLen = std::max<int64_t>(1, std::llround(double(len) / rate));
        for (unsigned c = 0; c < channels; ++c) cur[c] = Resample(cur[c], len, rate, outLen);
        len = outLen;
    }

    const fs::path target = U8Path(job.cacheFile);
    std::error_code ec;
    fs::create_directories(target.parent_path(), ec);
    std::random_device rd;
    const fs::path tmp = target.parent_path() / (target.filename().native() + U8Path(".part" + std::to_string(rd() % 1000000)).native());
    if (!WriteWav(tmp, cur, len, sr, sixteen))
    {
        fs::remove(tmp, ec);
        error = "Can't write to the cache folder " + PathU8(target.parent_path());
        return false;
    }
    fs::rename(tmp, target, ec);
    if (ec)
    {
        fs::remove(tmp, ec);
        if (!fs::exists(target, ec)) // another thread may have written the same edit
        {
            error = "Can't write to the cache folder " + PathU8(target.parent_path());
            return false;
        }
    }
    return true;
}

bool EditZoneEdits(const ProgramMap& prog, const std::string& sfzPath, const std::string& content, const std::vector<EditJob>& jobs,
                   const std::vector<std::string>& values, std::vector<TextEdit>& edits, std::string& error)
{
    edits.clear();
    if (values.size() != jobs.size())
    {
        error = "Internal error: a value for every edit";
        return false;
    }
    std::vector<size_t> starts;
    std::string file;
    if (!BlockStarts(prog, sfzPath, content, starts, file))
    {
        error = "The file has changed since it was loaded.";
        return false;
    }
    for (size_t j = 0; j < jobs.size(); ++j)
    {
        const EditJob& job = jobs[j];
        if (values[j].empty()) continue;
        const auto& r = prog.regions[size_t(job.region)];
        const double ratio = job.edit.LengthRatio();
        auto scaled = [&](int64_t frame) { return std::to_string(std::max<int64_t>(0, std::llround(double(frame) * ratio))); };
        auto scaledLast = [&](int64_t last) { return std::to_string(std::max<int64_t>(0, std::llround(double(last + 1) * ratio) - 1)); };
        std::vector<std::pair<std::string, std::string>> sets{{"sample", values[j]}};
        std::vector<std::string> removes;
        // where it starts and ends, its loop: in frames of the new file (a loop from the old file's own
        // markers is written out, the new file has none)
        if (r.offset > 0 || !Written(prog, r, "offset").empty()) sets.push_back({"offset", scaled(r.offset)});
        if (!Written(prog, r, "end").empty()) sets.push_back({"end", scaledLast(r.end)});
        if (r.loopMode >= 2 && r.loopEnd > r.loopStart)
        {
            sets.push_back({"loop_mode", r.loopMode == 2 ? "loop_continuous" : "loop_sustain"});
            sets.push_back({"loop_start", scaled(r.loopStart)});
            sets.push_back({"loop_end", scaledLast(r.loopEnd)});
            for (const char* alias : {"loopmode", "loopstart", "loopend"}) removes.push_back(alias);
        }
        // the zone stays in tune: the new pitch is its root (and the cents left over its tune)
        const double shift = double(job.edit.resample) + double(job.edit.pitch);
        if (shift != 0.0 && job.edit.inTune)
        {
            float keytrack = 100.0f;
            if (const std::string kt = Written(prog, r, "pitch_keytrack"); !kt.empty()) keytrack = ParseOpcodeValue(kt, 100.0f);
            std::string tuneText = Written(prog, r, "tune");
            if (tuneText.empty()) tuneText = Written(prog, r, "pitch");
            double tune = tuneText.empty() ? 0.0 : double(ParseOpcodeValue(tuneText, 0.0f));
            double rest = shift;
            if (std::fabs(keytrack - 100.0f) < 0.01f)
            {
                const int n = int(std::lround(shift));
                const int kc = std::clamp(int(r.keyCenter) + n, 0, 127);
                rest = shift - double(kc - int(r.keyCenter));
                sets.push_back({"pitch_keycenter", std::to_string(kc)});
            }
            if (std::fabs(rest) > 1e-6)
            {
                tune -= rest * 100.0;
                char t[32];
                std::snprintf(t, sizeof(t), "%.1f", tune);
                std::string ts = t;
                for (char& c : ts)
                    if (c == ',') c = '.';
                if (ts.size() > 2 && ts.compare(ts.size() - 2, 2, ".0") == 0) ts.resize(ts.size() - 2);
                sets.push_back({"tune", ts});
                removes.push_back("pitch");
            }
        }
        std::vector<TextEdit> own = SetOpcodesEdits(prog, r.regionBlock, sets, removes);
        for (TextEdit& e : own)
        {
            if (e.file.empty()) continue;
            if (!EditFits(content, e))
            {
                error = "A zone is written with a $variable; change it in the text editor first.";
                return false;
            }
            edits.push_back(std::move(e));
        }
    }
    return true;
}

std::string LiveSampleValue(const ProgramMap& prog, const std::string& sfzPath, int region, const std::string& cacheFile)
{
    if (region < 0 || region >= int(prog.regions.size())) return {};
    std::string dp = DefaultPathAt(prog, prog.regions[size_t(region)].regionBlock);
    const fs::path file = U8Path(cacheFile);
    if (dp.empty())
    {
        const auto u = file.lexically_normal().generic_u8string(); // absolute: sfizz takes it as it is
        return std::string(u.begin(), u.end());
    }
    for (char& c : dp)
        if (c == '\\') c = '/';
    const fs::path base = (U8Path(sfzPath).parent_path() / U8Path(dp)).lexically_normal();
    const fs::path rel = file.lexically_normal().lexically_relative(base);
    if (rel.empty() || rel.is_absolute()) return {};
    const auto u = rel.generic_u8string();
    return std::string(u.begin(), u.end());
}

bool ZoneCopyEdits(const ProgramMap& prog, const std::string& sfzPath, const std::string& content, int region, bool perKey, std::vector<TextEdit>& edits,
                   int& added, std::string& error)
{
    edits.clear();
    added = 0;
    if (!CanEditZone(prog, sfzPath, region, &error)) return false;
    std::vector<size_t> starts;
    std::string file;
    if (!BlockStarts(prog, sfzPath, content, starts, file))
    {
        error = "The file has changed since it was loaded.";
        return false;
    }
    const auto& r = prog.regions[size_t(region)];
    const auto& block = prog.blocks[size_t(r.regionBlock)];
    const size_t a = Offset(content, block.line, block.column);
    const size_t end = RegionEnd(content, starts, a);
    std::string copies;
    if (!perKey)
    {
        copies = "<region>" + CopyOpcodes(block, true, true);
        for (const auto& op : block.opcodes)
            if (IsOneOf(CanonicalOpcode(op.name), {"key", "lokey", "hikey", "pitch_keycenter"})) copies += " " + op.name + "=" + op.value;
        copies += "\n";
        added = 1;
    }
    else
    {
        if (r.loKey >= r.hiKey)
        {
            error = "This zone plays one key already";
            return false;
        }
        const std::string kc = std::to_string(r.keyCenter);
        std::vector<std::pair<std::string, std::string>> sets{{"lokey", std::to_string(r.loKey)}, {"hikey", std::to_string(r.loKey)}, {"pitch_keycenter", kc}};
        std::vector<std::string> removes;
        if (FindInBlock(block, "key") >= 0) removes.push_back("key");
        for (TextEdit& e : SetOpcodesEdits(prog, r.regionBlock, sets, removes))
        {
            if (e.file.empty()) continue;
            if (!EditFits(content, e))
            {
                error = "This zone is written with a $variable; change it in the text editor first.";
                return false;
            }
            edits.push_back(std::move(e));
        }
        const std::string rest = CopyOpcodes(block, true, true);
        for (int k = r.loKey + 1; k <= r.hiKey; ++k)
        {
            copies += "<region>" + rest + " pitch_keycenter=" + kc + " lokey=" + std::to_string(k) + " hikey=" + std::to_string(k) + "\n";
            ++added;
        }
    }
    // an edit of the region's own that inserts at the same place: the copies go after its text
    TextEdit ins = Insertion(file, content, end, copies);
    for (TextEdit& e : edits)
        if (e.line == ins.line && e.column == ins.column && e.endLine == ins.line && e.endColumn == ins.column)
        {
            e.text += ins.text;
            return true;
        }
    edits.push_back(std::move(ins));
    return true;
}

std::string AppliedEditName(const EditJob& job)
{
    const fs::path src = U8Path(job.source);
    std::string name = PathU8(src.stem());
    const SampleEdit& e = job.edit;
    if (e.stretch != 1.0f) name += "_x" + Short(e.stretch);
    if (e.resample != 0.0f) name += "_rs" + Short(e.resample);
    if (e.pitch != 0.0f) name += "_p" + Short(e.pitch);
    if (e.formant != 0.0f) name += "_f" + Short(e.formant);
    return name + ".wav";
}

std::string AppliedEditValue(const ProgramMap& prog, int region, const std::string& fileName)
{
    std::string written;
    if (region >= 0 && region < int(prog.regions.size())) written = Written(prog, prog.regions[size_t(region)], "sample");
    const size_t slash = written.find_last_of("/\\");
    return (slash == std::string::npos ? std::string() : written.substr(0, slash + 1)) + fileName;
}

// ---- the pool ----

EditRenderPool::EditRenderPool(std::function<void(uint64_t)> onDone) : m_onDone(std::move(onDone))
{
    const unsigned hw = std::max(1u, std::thread::hardware_concurrency());
    const unsigned n = std::clamp(hw / 4, 1u, 4u);
    for (unsigned i = 0; i < n; ++i) m_threads.emplace_back([this] { Worker(); });
}

EditRenderPool::~EditRenderPool()
{
    {
        std::lock_guard<std::mutex> lk(m_mutex);
        m_quit = true;
        m_plan.reset();
    }
    m_cv.notify_all();
    for (auto& t : m_threads) t.join();
}

void EditRenderPool::Start(std::shared_ptr<EditPlan> plan)
{
    {
        std::lock_guard<std::mutex> lk(m_mutex);
        m_plan = std::move(plan);
        m_next = 0;
        m_busy.store(m_plan != nullptr, std::memory_order_release);
    }
    m_cv.notify_all();
}

void EditRenderPool::Cancel() { Start(nullptr); }

void EditRenderPool::Worker()
{
    std::unique_lock<std::mutex> lk(m_mutex);
    for (;;)
    {
        m_cv.wait(lk, [this] { return m_quit || (m_plan && m_next < m_plan->jobs.size()); });
        if (m_quit) return;
        const std::shared_ptr<EditPlan> plan = m_plan;
        const size_t j = m_next++;
        lk.unlock();
        bool last = false;
        if (plan->state[j].load(std::memory_order_acquire) == 0)
        {
            std::string error;
            const bool ok = RenderEdit(plan->jobs[j], error);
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
