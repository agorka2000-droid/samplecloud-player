#pragma once
// FxChain: what the player does to sfizz's stereo output, in this order: filter, chorus, delay,
// reverb, pan, volume, then the level meter. Like the sample.cloud web keyboard.
//
// Prepare() allocates (main thread, plugin inactive); Process() is real-time safe. Every setting
// is smoothed, so knobs and automation never click.

#include <cstddef>
#include <cstdint>
#include <vector>

namespace scp
{

struct FxSettings
{
    float gain = 1.0f; ///< linear
    float pan = 0.0f;  ///< -1 left .. +1 right (balance)

    int filterType = 0; ///< FilterType
    float cutoffHz = 20000.0f;
    float resonance = 0.2f; ///< 0..1

    float chorusHz = 0.4f;
    float chorusDepth = 0.5f; ///< 0..1
    float chorusMix = 0.0f;   ///< 0 dry .. 0.5 both .. 1 wet

    float delaySec = 0.3f;
    float delayFeedback = 0.3f; ///< 0..0.9
    float delayMix = 0.0f;

    float reverbSize = 0.45f; ///< 0..1
    float reverbTone = 0.7f;  ///< 0 dark .. 1 bright
    float reverbMix = 0.0f;
};

class FxChain
{
public:
    void Prepare(double sampleRate);
    /// Clears every tail (delay lines, reverb).
    void Reset();
    void Process(float* left, float* right, uint32_t frames, const FxSettings& s);

    /// Peak level of the last Process() call, per channel (after volume).
    float PeakLeft() const { return m_peak[0]; }
    float PeakRight() const { return m_peak[1]; }

private:
    struct Smoothed
    {
        float value = 0, coef = 1;
        void Init(float v) { value = v; }
        float Next(float target) { return value += (target - value) * coef; }
    };

    struct Comb
    {
        std::vector<float> buf;
        size_t idx = 0;
        float store = 0;
        float Process(float in, float feedback, float damp);
    };
    struct Allpass
    {
        std::vector<float> buf;
        size_t idx = 0;
        float Process(float in);
    };

    void ProcessFilter(float* l, float* r, uint32_t n, const FxSettings& s);
    void ProcessChorus(float* l, float* r, uint32_t n, const FxSettings& s);
    void ProcessDelay(float* l, float* r, uint32_t n, const FxSettings& s);
    void ProcessReverb(float* l, float* r, uint32_t n, const FxSettings& s);
    static float ReadFrac(const std::vector<float>& buf, size_t mask, size_t write, float delay);

    double m_sr = 48000.0;
    bool m_prepared = false;

    // filter: TPT state-variable filter
    Smoothed m_filterAmount, m_cutoffLog2, m_q;
    float m_ic1[2] = {}, m_ic2[2] = {};
    int m_lastFilterType = 0;

    // chorus
    std::vector<float> m_chorusBuf[2];
    size_t m_chorusMask = 0, m_chorusWrite = 0;
    double m_chorusPhase = 0;
    Smoothed m_chorusMix, m_chorusDepth;
    bool m_chorusClean = true;

    // delay
    std::vector<float> m_delayBuf[2];
    size_t m_delayMask = 0, m_delayWrite = 0;
    Smoothed m_delayMix, m_delaySamples, m_delayFeedback;
    float m_delayLp[2] = {};
    bool m_delayClean = true;

    // reverb: Freeverb (Jezar at Dreampoint, public domain)
    Comb m_combs[2][8];
    Allpass m_allpasses[2][4];
    Smoothed m_reverbMix, m_reverbFeedback, m_reverbDamp;
    bool m_reverbClean = true;

    Smoothed m_gainL, m_gainR;
    float m_peak[2] = {};
};

} // namespace scp
