#pragma once
// SampleWave: a sample file read for display, with min/max levels for drawing it at any zoom.
// SampleWaveCache reads them on a thread of its own and keeps the last few.

#include <condition_variable>
#include <cstdint>
#include <list>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace scp
{

struct SampleWave
{
    unsigned sampleRate = 0;
    unsigned channels = 0;    ///< in the file
    int64_t frames = 0;       ///< read (a very long file is cut)
    int64_t fileFrames = 0;   ///< in the file
    /// Up to two channels (more are left out): every frame (only for files up to kRawFrames),
    /// then the lowest and highest value of every kStep1 and every kStep2 frames.
    static constexpr int64_t kStep1 = 32, kStep2 = 1024, kRawFrames = 4 * 1024 * 1024;
    std::vector<int16_t> raw[2];
    std::vector<int16_t> min1[2], max1[2], min2[2], max2[2];
    float peak = 0; ///< the loudest value, 0..1

    int Lanes() const { return channels >= 2 ? 2 : 1; }
    /// The lowest and highest value (-1..1) of a lane over frames [from, to); to > from.
    void MinMax(int lane, int64_t from, int64_t to, float& lo, float& hi) const;
    /// One value (-1..1) at a fractional frame, for drawing zoomed in past single frames.
    float At(int lane, double frame) const;
    bool HasRaw() const { return !raw[0].empty(); }

    /// Reads a file (any thread). Null if it can't be read; error says why.
    static std::shared_ptr<const SampleWave> Read(const std::string& utf8Path, bool reversed, std::string& error);
};

class SampleWaveCache
{
public:
    SampleWaveCache();
    ~SampleWaveCache();
    SampleWaveCache(const SampleWaveCache&) = delete;
    SampleWaveCache& operator=(const SampleWaveCache&) = delete;

    enum class State { Reading, Ready, Failed };
    /// The wave of a file: read now if it is not, and asked for again it comes from the cache.
    /// The newest request is read first.
    std::shared_ptr<const SampleWave> Get(const std::string& utf8Path, bool reversed, State& state, std::string& error);

private:
    struct Entry
    {
        std::string path;
        bool reversed = false;
        State state = State::Reading;
        std::shared_ptr<const SampleWave> wave;
        std::string error;
    };
    void Worker();

    std::mutex m_mutex;
    std::condition_variable m_cv;
    std::list<Entry> m_entries; ///< most recently asked for first
    bool m_quit = false;
    std::thread m_thread;
};

} // namespace scp
