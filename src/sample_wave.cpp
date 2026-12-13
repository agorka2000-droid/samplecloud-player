#include "sample_wave.h"

#include <sfizz.hpp>

#include <algorithm>
#include <cmath>

namespace scp
{

namespace
{
/// Frames read at most: about six minutes at 44.1 kHz.
constexpr int64_t kMaxFrames = 16 * 1024 * 1024;
constexpr size_t kCacheSize = 8;

int16_t ToI16(float v) { return int16_t(std::lround(std::clamp(v, -1.0f, 1.0f) * 32767.0f)); }
float FromI16(int16_t v) { return float(v) / 32767.0f; }
} // namespace

void SampleWave::MinMax(int lane, int64_t from, int64_t to, float& lo, float& hi) const
{
    lane = std::clamp(lane, 0, Lanes() - 1);
    from = std::clamp<int64_t>(from, 0, frames);
    to = std::clamp<int64_t>(to, from, frames);
    lo = hi = 0;
    if (to <= from) return;
    int16_t mn = 32767, mx = -32767;
    const int64_t span = to - from;
    if (HasRaw() && span < kStep1 * 2)
    {
        for (int64_t i = from; i < to; ++i)
        {
            mn = std::min(mn, raw[lane][size_t(i)]);
            mx = std::max(mx, raw[lane][size_t(i)]);
        }
    }
    else
    {
        const bool coarse = span >= kStep2 * 2 || min1[lane].empty();
        const int64_t step = coarse ? kStep2 : kStep1;
        const auto& mins = coarse ? min2[lane] : min1[lane];
        const auto& maxs = coarse ? max2[lane] : max1[lane];
        const int64_t b0 = from / step, b1 = std::max(b0 + 1, (to + step - 1) / step);
        for (int64_t b = b0; b < b1 && b < int64_t(mins.size()); ++b)
        {
            mn = std::min(mn, mins[size_t(b)]);
            mx = std::max(mx, maxs[size_t(b)]);
        }
    }
    if (mn > mx) return;
    lo = FromI16(mn);
    hi = FromI16(mx);
}

float SampleWave::At(int lane, double frame) const
{
    lane = std::clamp(lane, 0, Lanes() - 1);
    if (!HasRaw() || frames <= 0) return 0;
    const double f = std::clamp(frame, 0.0, double(frames - 1));
    const int64_t i = int64_t(f);
    const float t = float(f - double(i));
    const float a = FromI16(raw[lane][size_t(i)]);
    const float b = i + 1 < frames ? FromI16(raw[lane][size_t(i + 1)]) : a;
    return a + (b - a) * t;
}

std::shared_ptr<const SampleWave> SampleWave::Read(const std::string& utf8Path, bool reversed, std::string& error)
{
    sfz::Sfizz::SampleFileData data;
    if (!sfz::Sfizz::readSampleFile(utf8Path, data, kMaxFrames, reversed))
    {
        error = "Can't read the file";
        return nullptr;
    }
    auto w = std::make_shared<SampleWave>();
    w->sampleRate = data.sampleRate;
    w->channels = data.channels;
    w->frames = data.frames;
    w->fileFrames = data.fileFrames;
    const int lanes = w->Lanes();
    const size_t n = size_t(data.frames), ch = data.channels;
    const bool keepRaw = data.frames <= kRawFrames;
    float peak = 0;
    for (int l = 0; l < lanes; ++l)
    {
        if (keepRaw) w->raw[l].resize(n);
        w->min1[l].assign((n + kStep1 - 1) / kStep1, 32767);
        w->max1[l].assign((n + kStep1 - 1) / kStep1, -32767);
        for (size_t i = 0; i < n; ++i)
        {
            const float v = data.data[i * ch + size_t(l)];
            peak = std::max(peak, std::fabs(v));
            const int16_t s = ToI16(v);
            if (keepRaw) w->raw[l][i] = s;
            int16_t& mn = w->min1[l][i / kStep1];
            int16_t& mx = w->max1[l][i / kStep1];
            mn = std::min(mn, s);
            mx = std::max(mx, s);
        }
        constexpr int64_t per = kStep2 / kStep1;
        const size_t n2 = (w->min1[l].size() + per - 1) / per;
        w->min2[l].assign(n2, 32767);
        w->max2[l].assign(n2, -32767);
        for (size_t b = 0; b < w->min1[l].size(); ++b)
        {
            w->min2[l][b / per] = std::min(w->min2[l][b / per], w->min1[l][b]);
            w->max2[l][b / per] = std::max(w->max2[l][b / per], w->max1[l][b]);
        }
    }
    w->peak = std::min(peak, 1.0f);
    return w;
}

SampleWaveCache::SampleWaveCache()
{
    m_thread = std::thread([this] { Worker(); });
}

SampleWaveCache::~SampleWaveCache()
{
    {
        std::lock_guard<std::mutex> lk(m_mutex);
        m_quit = true;
    }
    m_cv.notify_all();
    if (m_thread.joinable()) m_thread.join();
}

std::shared_ptr<const SampleWave> SampleWaveCache::Get(const std::string& utf8Path, bool reversed, State& state, std::string& error)
{
    std::lock_guard<std::mutex> lk(m_mutex);
    auto it = std::find_if(m_entries.begin(), m_entries.end(), [&](const Entry& e) { return e.path == utf8Path && e.reversed == reversed; });
    if (it == m_entries.end())
    {
        Entry e;
        e.path = utf8Path;
        e.reversed = reversed;
        m_entries.push_front(std::move(e));
        // forget the oldest ones that are read (one being read stays until it is done)
        while (m_entries.size() > kCacheSize)
        {
            auto last = std::prev(m_entries.end());
            while (last != m_entries.begin() && last->state == State::Reading) --last;
            if (last == m_entries.begin()) break;
            m_entries.erase(last);
        }
        m_cv.notify_one();
        it = m_entries.begin();
    }
    else if (it != m_entries.begin())
        m_entries.splice(m_entries.begin(), m_entries, it); // newest first: read before the others
    state = it->state;
    error = it->error;
    return it->wave;
}

void SampleWaveCache::Worker()
{
    for (;;)
    {
        std::string path;
        bool reversed = false;
        {
            std::unique_lock<std::mutex> lk(m_mutex);
            auto pending = [&] {
                return std::find_if(m_entries.begin(), m_entries.end(), [](const Entry& e) { return e.state == State::Reading && e.wave == nullptr && e.error.empty(); });
            };
            m_cv.wait(lk, [&] { return m_quit || pending() != m_entries.end(); });
            if (m_quit) return;
            const auto it = pending();
            path = it->path;
            reversed = it->reversed;
        }
        std::string error;
        auto wave = SampleWave::Read(path, reversed, error);
        std::lock_guard<std::mutex> lk(m_mutex);
        for (Entry& e : m_entries)
            if (e.path == path && e.reversed == reversed && e.state == State::Reading)
            {
                e.wave = wave;
                e.error = wave ? std::string() : error;
                e.state = wave ? State::Ready : State::Failed;
            }
        // an entry forgotten while it was read is simply dropped
    }
}

} // namespace scp
