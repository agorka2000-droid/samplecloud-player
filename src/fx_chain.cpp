#include "fx_chain.h"

#include "params.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <initializer_list>

#if defined(_M_X64) || defined(_M_IX86) || defined(__SSE__)
#include <xmmintrin.h>
#define SCP_HAS_SSE 1
#endif

namespace scp
{

namespace
{
constexpr double kPi = 3.14159265358979323846;
constexpr float kAntiDenormal = 1e-18f;

// Freeverb tuning at 44.1 kHz.
constexpr int kCombTuning[8] = {1116, 1188, 1277, 1356, 1422, 1491, 1557, 1617};
constexpr int kAllpassTuning[4] = {556, 441, 341, 225};
constexpr int kStereoSpread = 23;

size_t NextPow2(size_t n)
{
    size_t p = 1;
    while (p < n) p <<= 1;
    return p;
}

float SmoothCoef(double seconds, double sr) { return float(1.0 - std::exp(-1.0 / (seconds * sr))); }

/// 0 dry only, 0.5 both at full level, 1 wet only.
inline void MixGains(float mix, float& dry, float& wet)
{
    dry = std::min(1.0f, 2.0f * (1.0f - mix));
    wet = std::min(1.0f, 2.0f * mix);
}

/// Flush denormals to zero while the chain runs (x86); restores the caller's mode.
struct ScopedFlushDenormals
{
#if SCP_HAS_SSE
    unsigned int saved = _mm_getcsr();
    ScopedFlushDenormals() { _mm_setcsr(saved | 0x8040); }
    ~ScopedFlushDenormals() { _mm_setcsr(saved); }
#endif
};
} // namespace

// ---- setup -----------------------------------------------------------------------------------

void FxChain::Prepare(double sampleRate)
{
    m_sr = sampleRate > 0 ? sampleRate : 48000.0;

    m_chorusMask = NextPow2(size_t(0.05 * m_sr)) - 1;
    m_delayMask = NextPow2(size_t(1.6 * m_sr)) - 1;
    for (int c = 0; c < 2; ++c)
    {
        m_chorusBuf[c].assign(m_chorusMask + 1, 0.0f);
        m_delayBuf[c].assign(m_delayMask + 1, 0.0f);
        const double k = m_sr / 44100.0;
        for (int i = 0; i < 8; ++i) m_combs[c][i].buf.assign(size_t((kCombTuning[i] + c * kStereoSpread) * k) + 1, 0.0f);
        for (int i = 0; i < 4; ++i) m_allpasses[c][i].buf.assign(size_t((kAllpassTuning[i] + c * kStereoSpread) * k) + 1, 0.0f);
    }

    const float fast = SmoothCoef(0.015, m_sr), slow = SmoothCoef(0.08, m_sr);
    for (Smoothed* s : {&m_filterAmount, &m_cutoffLog2, &m_q, &m_chorusMix, &m_chorusDepth, &m_delayMix, &m_delayFeedback, &m_reverbMix,
                        &m_reverbFeedback, &m_reverbDamp, &m_gainL, &m_gainR})
        s->coef = fast;
    m_delaySamples.coef = slow; // a changing delay time glides like tape instead of crackling
    m_prepared = true;
    Reset();
}

void FxChain::Reset()
{
    if (!m_prepared) return;
    for (int c = 0; c < 2; ++c)
    {
        std::fill(m_chorusBuf[c].begin(), m_chorusBuf[c].end(), 0.0f);
        std::fill(m_delayBuf[c].begin(), m_delayBuf[c].end(), 0.0f);
        for (auto& comb : m_combs[c])
        {
            std::fill(comb.buf.begin(), comb.buf.end(), 0.0f);
            comb.store = 0;
        }
        for (auto& ap : m_allpasses[c]) std::fill(ap.buf.begin(), ap.buf.end(), 0.0f);
        m_ic1[c] = m_ic2[c] = 0;
        m_delayLp[c] = 0;
    }
    m_chorusClean = m_delayClean = m_reverbClean = true;
    m_filterAmount.Init(0);
    m_cutoffLog2.Init(std::log2(20000.0f));
    m_q.Init(0.707f);
    m_chorusMix.Init(0);
    m_chorusDepth.Init(0.5f);
    m_delayMix.Init(0);
    m_delayFeedback.Init(0);
    m_delaySamples.Init(float(0.3 * m_sr));
    m_reverbMix.Init(0);
    m_reverbFeedback.Init(0.8f);
    m_reverbDamp.Init(0.2f);
    m_gainL.Init(-1.0f); // set from the first block's settings
    m_gainR.Init(-1.0f);
    m_peak[0] = m_peak[1] = 0;
}

// ---- processing ------------------------------------------------------------------------------

void FxChain::Process(float* l, float* r, uint32_t n, const FxSettings& s)
{
    if (!m_prepared || n == 0) return;
    ScopedFlushDenormals ftz;

    ProcessFilter(l, r, n, s);
    ProcessChorus(l, r, n, s);
    ProcessDelay(l, r, n, s);
    ProcessReverb(l, r, n, s);

    // balance, then volume
    const float pan = std::clamp(s.pan, -1.0f, 1.0f);
    const float targetL = s.gain * (pan > 0 ? 1.0f - pan : 1.0f);
    const float targetR = s.gain * (pan < 0 ? 1.0f + pan : 1.0f);
    // a straight ramp over the block: smooth, and exactly at the new level when the block ends
    if (m_gainL.value < 0) m_gainL.Init(targetL), m_gainR.Init(targetR);
    const float stepL = (targetL - m_gainL.value) / float(n), stepR = (targetR - m_gainR.value) / float(n);
    float gl = m_gainL.value, gr = m_gainR.value;
    float peakL = 0, peakR = 0;
    for (uint32_t i = 0; i < n; ++i)
    {
        gl += stepL;
        gr += stepR;
        l[i] *= gl;
        r[i] *= gr;
        peakL = std::max(peakL, std::fabs(l[i]));
        peakR = std::max(peakR, std::fabs(r[i]));
    }
    m_gainL.Init(targetL);
    m_gainR.Init(targetR);
    m_peak[0] = peakL;
    m_peak[1] = peakR;
}

void FxChain::ProcessFilter(float* l, float* r, uint32_t n, const FxSettings& s)
{
    const bool on = s.filterType != kFilterOff;
    if (on && m_filterAmount.value < 1e-4f)
    {
        // starting from off: fresh state at the target cutoff, no sweep from the last one
        m_ic1[0] = m_ic1[1] = m_ic2[0] = m_ic2[1] = 0;
        m_cutoffLog2.Init(std::log2(std::max(s.cutoffHz, 10.0f)));
    }
    if (!on && m_filterAmount.value < 1e-4f) return;
    if (on) m_lastFilterType = s.filterType; // when fading out, keep the last type
    const int type = m_lastFilterType;

    const float maxHz = float(m_sr * 0.45);
    const float targetLog2 = std::log2(std::clamp(s.cutoffHz, 10.0f, maxHz));
    const float res = std::clamp(s.resonance, 0.0f, 1.0f);
    // low and high pass: the resonance peak grows to about +20 dB; band pass: narrower band
    const float targetQ = type == kFilterBandpass ? 0.4f + 14.0f * res : 0.707f * std::pow(10.0f, res * 1.2f);

    float g = 0, k = 0, a1 = 0, a2 = 0, a3 = 0;
    for (uint32_t i = 0; i < n; ++i)
    {
        const float amount = m_filterAmount.Next(on ? 1.0f : 0.0f);
        const float log2Hz = m_cutoffLog2.Next(targetLog2);
        const float q = m_q.Next(targetQ);
        if ((i & 7) == 0)
        {
            g = float(std::tan(kPi * std::exp2(log2Hz) / m_sr));
            k = 1.0f / q;
            a1 = 1.0f / (1.0f + g * (g + k));
            a2 = g * a1;
            a3 = g * a2;
        }
        float* io[2] = {l + i, r + i};
        for (int c = 0; c < 2; ++c)
        {
            const float v0 = *io[c];
            const float v3 = v0 - m_ic2[c];
            const float v1 = a1 * m_ic1[c] + a2 * v3;
            const float v2 = m_ic2[c] + a2 * m_ic1[c] + a3 * v3;
            m_ic1[c] = 2.0f * v1 - m_ic1[c];
            m_ic2[c] = 2.0f * v2 - m_ic2[c];
            float y;
            switch (type)
            {
            case kFilterHighpass: y = v0 - k * v1 - v2; break;
            case kFilterBandpass: y = k * v1; break; // unity gain at the center
            default: y = v2; break;
            }
            *io[c] = v0 + (y - v0) * amount;
        }
    }
}

float FxChain::ReadFrac(const std::vector<float>& buf, size_t mask, size_t write, float delay)
{
    const float pos = float(write) - delay;
    const float fl = std::floor(pos);
    const float frac = pos - fl;
    const size_t i0 = size_t(int64_t(fl)) & mask;
    const size_t i1 = (i0 + 1) & mask;
    return buf[i0] + (buf[i1] - buf[i0]) * frac;
}

void FxChain::ProcessChorus(float* l, float* r, uint32_t n, const FxSettings& s)
{
    const float targetMix = std::clamp(s.chorusMix, 0.0f, 1.0f);
    if (targetMix <= 0 && m_chorusMix.value < 1e-4f)
    {
        if (!m_chorusClean)
        {
            std::fill(m_chorusBuf[0].begin(), m_chorusBuf[0].end(), 0.0f);
            std::fill(m_chorusBuf[1].begin(), m_chorusBuf[1].end(), 0.0f);
            m_chorusClean = true;
        }
        m_chorusMix.Init(0);
        return;
    }
    m_chorusClean = false;
    const double inc = std::clamp(double(s.chorusHz), 0.01, 20.0) / m_sr;
    const float baseMs = 10.0f;
    for (uint32_t i = 0; i < n; ++i)
    {
        float dry, wet;
        MixGains(m_chorusMix.Next(targetMix), dry, wet);
        const float depthMs = 6.5f * m_chorusDepth.Next(std::clamp(s.chorusDepth, 0.0f, 1.0f));
        m_chorusBuf[0][m_chorusWrite] = l[i];
        m_chorusBuf[1][m_chorusWrite] = r[i];
        float* io[2] = {l + i, r + i};
        for (int c = 0; c < 2; ++c)
        {
            const double phase = m_chorusPhase + (c ? 0.25 : 0.0); // a quarter turn apart: wide
            const float lfo = 0.5f + 0.5f * float(std::sin(2.0 * kPi * phase));
            const float delay = float((baseMs + depthMs * lfo) * 0.001 * m_sr);
            const float w = ReadFrac(m_chorusBuf[c], m_chorusMask, m_chorusWrite, delay);
            *io[c] = *io[c] * dry + w * wet;
        }
        m_chorusWrite = (m_chorusWrite + 1) & m_chorusMask;
        m_chorusPhase += inc;
        if (m_chorusPhase >= 1.0) m_chorusPhase -= 1.0;
    }
}

void FxChain::ProcessDelay(float* l, float* r, uint32_t n, const FxSettings& s)
{
    const float targetMix = std::clamp(s.delayMix, 0.0f, 1.0f);
    const float targetSamples = float(std::clamp(double(s.delaySec), 0.001, 1.5) * m_sr);
    if (targetMix <= 0 && m_delayMix.value < 1e-4f)
    {
        if (!m_delayClean)
        {
            std::fill(m_delayBuf[0].begin(), m_delayBuf[0].end(), 0.0f);
            std::fill(m_delayBuf[1].begin(), m_delayBuf[1].end(), 0.0f);
            m_delayLp[0] = m_delayLp[1] = 0;
            m_delayClean = true;
        }
        m_delayMix.Init(0);
        m_delaySamples.Init(targetSamples); // the next start uses the knob's time at once
        return;
    }
    m_delayClean = false;
    const float targetFb = std::clamp(s.delayFeedback, 0.0f, 0.9f);
    const float lpCoef = float(1.0 - std::exp(-2.0 * kPi * 6000.0 / m_sr)); // darker repeats
    for (uint32_t i = 0; i < n; ++i)
    {
        float dry, wet;
        MixGains(m_delayMix.Next(targetMix), dry, wet);
        const float d = m_delaySamples.Next(targetSamples);
        const float fb = m_delayFeedback.Next(targetFb);
        float* io[2] = {l + i, r + i};
        for (int c = 0; c < 2; ++c)
        {
            const float echo = ReadFrac(m_delayBuf[c], m_delayMask, m_delayWrite, d);
            m_delayLp[c] += (echo - m_delayLp[c]) * lpCoef;
            m_delayBuf[c][m_delayWrite] = *io[c] + m_delayLp[c] * fb + kAntiDenormal;
            *io[c] = *io[c] * dry + echo * wet;
        }
        m_delayWrite = (m_delayWrite + 1) & m_delayMask;
    }
}

float FxChain::Comb::Process(float in, float feedback, float damp)
{
    const float out = buf[idx];
    store = out * (1.0f - damp) + store * damp;
    buf[idx] = in + store * feedback;
    if (++idx >= buf.size()) idx = 0;
    return out;
}

float FxChain::Allpass::Process(float in)
{
    const float b = buf[idx];
    buf[idx] = in + b * 0.5f;
    if (++idx >= buf.size()) idx = 0;
    return b - in;
}

void FxChain::ProcessReverb(float* l, float* r, uint32_t n, const FxSettings& s)
{
    const float targetMix = std::clamp(s.reverbMix, 0.0f, 1.0f);
    if (targetMix <= 0 && m_reverbMix.value < 1e-4f)
    {
        if (!m_reverbClean)
        {
            for (int c = 0; c < 2; ++c)
            {
                for (auto& comb : m_combs[c])
                {
                    std::fill(comb.buf.begin(), comb.buf.end(), 0.0f);
                    comb.store = 0;
                }
                for (auto& ap : m_allpasses[c]) std::fill(ap.buf.begin(), ap.buf.end(), 0.0f);
            }
            m_reverbClean = true;
        }
        m_reverbMix.Init(0);
        return;
    }
    m_reverbClean = false;
    const float targetFb = 0.7f + 0.28f * std::clamp(s.reverbSize, 0.0f, 1.0f);
    const float targetDamp = 0.05f + 0.6f * (1.0f - std::clamp(s.reverbTone, 0.0f, 1.0f));
    // Freeverb's own wet gain (3.0) builds a tail far louder than the note with 8 combs summed;
    // a quarter of it keeps a long tail at mix 0.5 under the dry level
    constexpr float kInputGain = 0.015f, kWetGain = 0.75f;
    for (uint32_t i = 0; i < n; ++i)
    {
        float dry, wet;
        MixGains(m_reverbMix.Next(targetMix), dry, wet);
        const float fb = m_reverbFeedback.Next(targetFb);
        const float damp = m_reverbDamp.Next(targetDamp);
        const float in = (l[i] + r[i]) * kInputGain + kAntiDenormal;
        float out[2];
        for (int c = 0; c < 2; ++c)
        {
            float acc = 0;
            for (auto& comb : m_combs[c]) acc += comb.Process(in, fb, damp);
            for (auto& ap : m_allpasses[c]) acc = ap.Process(acc);
            out[c] = acc * kWetGain;
        }
        l[i] = l[i] * dry + out[0] * wet;
        r[i] = r[i] * dry + out[1] * wet;
    }
}

} // namespace scp
