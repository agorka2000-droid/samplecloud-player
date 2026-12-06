#include "params.h"

#include <algorithm>
#include <array>
#include <clocale>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace scp
{

namespace
{
const char* const kEnvModes[] = {"Own", "Custom"};
const char* const kFilterTypes[] = {"Off", "Low pass", "High pass", "Band pass"};
const char* const kPlayModes[] = {"Poly", "Mono"};

// Positions of the defaults: the web keyboard's (sample.cloud/keyboard), except that every effect
// starts dry, so a project saved before the effects existed sounds the same.
double Pos(double lo, double hi, double v) { return std::log(v / lo) / std::log(hi / lo); }

const std::array<ParamSpec, kParamCount>& Table()
{
    static const std::array<ParamSpec, kParamCount> t = {{
        {kParamVolume, "volume", "Volume", "", kVolumeMinDb, kVolumeMaxDb, 0.0, Unit::Decibels},
        {kParamPan, "pan", "Pan", "", -1.0, 1.0, 0.0, Unit::Pan},
        {kParamEnvMode, "env_mode", "Envelope", "Envelope", 0, 1, kEnvOwn, Unit::Choice, 0, 0, kEnvModes},
        {kParamAttack, "env_attack", "Attack", "Envelope", 0, 1, Pos(0.001, 10.0, 0.002), Unit::Seconds, 0.001, 10.0},
        {kParamDecay, "env_decay", "Decay", "Envelope", 0, 1, Pos(0.005, 20.0, 0.6), Unit::Seconds, 0.005, 20.0},
        {kParamSustain, "env_sustain", "Sustain", "Envelope", 0, 1, 1.0, Unit::Percent},
        {kParamRelease, "env_release", "Release", "Envelope", 0, 1, Pos(0.005, 20.0, 0.4), Unit::Seconds, 0.005, 20.0},
        {kParamFilterType, "filter_type", "Filter", "Filter", 0, 3, kFilterOff, Unit::Choice, 0, 0, kFilterTypes},
        {kParamCutoff, "filter_cutoff", "Cutoff", "Filter", 0, 1, 1.0, Unit::Hertz, 20.0, 20000.0},
        {kParamResonance, "filter_resonance", "Resonance", "Filter", 0, 1, 0.2, Unit::Percent},
        {kParamChorusRate, "chorus_rate", "Chorus rate", "Effects/Chorus", 0, 1, 0.45, Unit::Hertz, 0.05, 5.0},
        {kParamChorusDepth, "chorus_depth", "Chorus depth", "Effects/Chorus", 0, 1, 0.5, Unit::Percent},
        {kParamChorusMix, "chorus_mix", "Chorus mix", "Effects/Chorus", 0, 1, 0.0, Unit::Percent},
        {kParamDelayTime, "delay_time", "Delay time", "Effects/Delay", 0, 1, 0.62, Unit::Seconds, 0.02, 1.5},
        {kParamDelayFeedback, "delay_feedback", "Delay feedback", "Effects/Delay", 0, 1, 0.35, Unit::Percent},
        {kParamDelayMix, "delay_mix", "Delay mix", "Effects/Delay", 0, 1, 0.0, Unit::Percent},
        {kParamReverbSize, "reverb_size", "Reverb size", "Effects/Reverb", 0, 1, 0.45, Unit::Percent},
        {kParamReverbTone, "reverb_tone", "Reverb tone", "Effects/Reverb", 0, 1, 0.7, Unit::Percent},
        {kParamReverbMix, "reverb_mix", "Reverb mix", "Effects/Reverb", 0, 1, 0.0, Unit::Percent},
        {kParamVelCurve, "velocity_curve", "Velocity curve", "Play", -1, 1, 0.0, Unit::Curve},
        {kParamPlayMode, "play_mode", "Mode", "Play", 0, 1, kPlayPoly, Unit::Choice, 0, 0, kPlayModes},
    }};
    return t;
}

// fader taper: more travel near 0 dB, the bottom is silence
struct TaperPoint
{
    float db, pos;
};
constexpr TaperPoint kTaper[] = {{-60, 0.0f}, {-40, 0.12f}, {-24, 0.3f}, {-12, 0.5f}, {-6, 0.62f}, {0, 0.78f}, {6, 0.9f}, {12, 1.0f}};
constexpr int kTaperN = int(sizeof(kTaper) / sizeof(kTaper[0]));

std::string Printf(const char* fmt, double v)
{
    char buf[64];
    std::snprintf(buf, sizeof buf, fmt, v);
    return buf;
}

// Locale-independent: hosts may set a locale with ',' as the decimal separator.
bool ReadNumber(const char* text, double& out, const char** end)
{
    std::string s;
    const char* p = text;
    while (*p == ' ' || *p == '\t') ++p;
    while (*p && (std::strchr("+-0123456789.,eE", *p) != nullptr)) s += (*p == ',' ? '.' : *p), ++p;
    if (s.empty()) return false;
    char* e = nullptr;
    // strtod honours the C locale's separator: swap '.' for it.
    const char point = *std::localeconv()->decimal_point;
    for (char& c : s)
        if (c == '.') c = point;
    out = std::strtod(s.c_str(), &e);
    if (e == s.c_str()) return false;
    *end = p;
    return true;
}
} // namespace

const ParamSpec& Param(clap_id id) { return Table()[id < kParamCount ? id : 0]; }

float CurveVelocity(float velocity, double curve)
{
    // a power curve: soft (-1) plays v^(1/3), lifting soft hits; hard (+1) plays v^3
    velocity = std::clamp(velocity, 0.0f, 1.0f);
    if (velocity <= 0.0f || std::fabs(curve) < 1e-3) return velocity;
    return std::max(1.0f / 254.0f, float(std::pow(double(velocity), std::pow(3.0, std::clamp(curve, -1.0, 1.0)))));
}

const ParamSpec* FindParam(const std::string& key)
{
    for (const auto& p : Table())
        if (key == p.key) return &p;
    return nullptr;
}

double ClampParam(clap_id id, double value)
{
    const ParamSpec& p = Param(id);
    if (!std::isfinite(value)) return p.def;
    value = std::clamp(value, p.min, p.max);
    if (p.unit == Unit::Choice) value = std::round(value);
    return value;
}

double ToUnits(clap_id id, double value)
{
    const ParamSpec& p = Param(id);
    if (p.unit == Unit::Seconds || p.unit == Unit::Hertz) return p.lo * std::pow(p.hi / p.lo, std::clamp(value, 0.0, 1.0));
    return value;
}

double FromUnits(clap_id id, double units)
{
    const ParamSpec& p = Param(id);
    if (p.unit == Unit::Seconds || p.unit == Unit::Hertz)
        return std::clamp(std::log(std::max(units, 1e-9) / p.lo) / std::log(p.hi / p.lo), 0.0, 1.0);
    return units;
}

std::string FormatParam(clap_id id, double value)
{
    const ParamSpec& p = Param(id);
    switch (p.unit)
    {
    case Unit::Decibels: return value <= p.min + 1e-6 ? "-inf dB" : Printf("%.1f dB", value);
    case Unit::Pan:
        if (std::fabs(value) < 0.005) return "C";
        return Printf(value < 0 ? "L%.0f" : "R%.0f", std::fabs(value) * 100.0);
    case Unit::Choice: return p.choices[int(ClampParam(id, value))];
    case Unit::Seconds:
    {
        const double s = ToUnits(id, value);
        return s < 1.0 ? Printf("%.0f ms", s * 1000.0) : Printf("%.2f s", s);
    }
    case Unit::Hertz:
    {
        const double hz = ToUnits(id, value);
        if (hz < 10.0) return Printf("%.2f Hz", hz);
        if (hz < 1000.0) return Printf("%.0f Hz", hz);
        return Printf(hz < 10000.0 ? "%.2f kHz" : "%.1f kHz", hz / 1000.0);
    }
    case Unit::Percent: return Printf("%.0f%%", value * 100.0);
    case Unit::Curve:
        if (std::fabs(value) < 0.005) return "Linear";
        return Printf(value < 0 ? "Soft %.0f%%" : "Hard %.0f%%", std::fabs(value) * 100.0);
    }
    return Printf("%g", value);
}

bool ParseParam(clap_id id, const char* text, double& value)
{
    if (!text || id >= kParamCount) return false;
    const ParamSpec& p = Param(id);
    if (p.unit == Unit::Choice)
    {
        for (int i = 0; i <= int(p.max); ++i)
            if (!std::strcmp(text, p.choices[i]))
            {
                value = i;
                return true;
            }
    }
    if (p.unit == Unit::Curve)
    {
        if (!std::strncmp(text, "Linear", 6))
        {
            value = 0;
            return true;
        }
        const bool soft = !std::strncmp(text, "Soft", 4), hard = !std::strncmp(text, "Hard", 4);
        if (soft || hard)
        {
            double n = 0;
            const char* end = nullptr;
            if (!ReadNumber(text + 4, n, &end)) return false;
            value = ClampParam(id, (soft ? -n : n) / 100.0);
            return true;
        }
    }
    if (p.unit == Unit::Decibels && std::strstr(text, "inf"))
    {
        value = p.min;
        return true;
    }
    if (p.unit == Unit::Pan)
    {
        if (text[0] == 'C' && text[1] == 0)
        {
            value = 0;
            return true;
        }
        if (text[0] == 'L' || text[0] == 'R')
        {
            double n = 0;
            const char* end = nullptr;
            if (!ReadNumber(text + 1, n, &end)) return false;
            value = ClampParam(id, (text[0] == 'L' ? -n : n) / 100.0);
            return true;
        }
    }
    double n = 0;
    const char* end = nullptr;
    if (!ReadNumber(text, n, &end)) return false;
    while (*end == ' ') ++end;
    switch (p.unit)
    {
    case Unit::Seconds:
        if (!std::strncmp(end, "ms", 2)) n /= 1000.0;
        value = FromUnits(id, n);
        return true;
    case Unit::Hertz:
        if (*end == 'k' || *end == 'K') n *= 1000.0;
        value = FromUnits(id, n);
        return true;
    case Unit::Percent: value = ClampParam(id, n / 100.0); return true;
    case Unit::Curve: value = ClampParam(id, std::fabs(n) > 1.0 ? n / 100.0 : n); return true;
    default: value = ClampParam(id, n); return true;
    }
}

float PosOfDb(float db)
{
    if (db <= kTaper[0].db) return 0.0f;
    for (int i = 1; i < kTaperN; ++i)
        if (db <= kTaper[i].db)
            return kTaper[i - 1].pos + (kTaper[i].pos - kTaper[i - 1].pos) * (db - kTaper[i - 1].db) / (kTaper[i].db - kTaper[i - 1].db);
    return 1.0f;
}

float DbOfPos(float pos)
{
    if (pos <= 0.0f) return kTaper[0].db;
    for (int i = 1; i < kTaperN; ++i)
        if (pos <= kTaper[i].pos)
            return kTaper[i - 1].db + (kTaper[i].db - kTaper[i - 1].db) * (pos - kTaper[i - 1].pos) / (kTaper[i].pos - kTaper[i - 1].pos);
    return kTaper[kTaperN - 1].db;
}

float ParamPos(clap_id id, double value)
{
    const ParamSpec& p = Param(id);
    if (p.unit == Unit::Decibels) return PosOfDb(float(value));
    return float(std::clamp((value - p.min) / (p.max - p.min), 0.0, 1.0));
}

double ParamAtPos(clap_id id, float pos)
{
    const ParamSpec& p = Param(id);
    pos = std::clamp(pos, 0.0f, 1.0f);
    if (p.unit == Unit::Decibels) return DbOfPos(pos);
    return p.min + double(pos) * (p.max - p.min);
}

const char* CcModeKey(CcMode mode)
{
    switch (mode)
    {
    case CcMode::Relative: return "relative";
    case CcMode::Relative64: return "relative64";
    default: return "absolute";
    }
}

CcMode CcModeFromKey(const std::string& key)
{
    if (key == "relative") return CcMode::Relative;
    if (key == "relative64") return CcMode::Relative64;
    return CcMode::Absolute;
}

int CcSteps(CcMode mode, int v)
{
    v = std::clamp(v, 0, 127);
    if (mode == CcMode::Relative64) return v - 64;
    if (v == 0 || v == 64) return 0;
    if (v < 64) return v;
    return v >= 96 ? v - 128 : -(v - 64); // two's complement (127 = -1), or a sign bit (65 = -1)
}

double ParamFromCc(clap_id id, int ccValue)
{
    const ParamSpec& p = Param(id);
    const double n = std::clamp(ccValue, 0, 127) / 127.0;
    switch (p.unit)
    {
    case Unit::Decibels: return DbOfPos(float(n));
    case Unit::Choice: return std::round(p.min + n * (p.max - p.min));
    default: break;
    }
    if (p.min < 0 && p.max > 0) // two-sided: 64 is the middle
        return ccValue <= 64 ? p.min * (1.0 - ccValue / 64.0) : p.max * (ccValue - 64) / 63.0;
    return p.min + n * (p.max - p.min);
}

} // namespace scp
