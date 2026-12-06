#pragma once
// The plugin's parameters: one table for the host (CLAP params), the state and the editor.
//
// Knob-like parameters store their knob position (0..1), so host automation moves them the way
// the knob does; ToUnits() turns a position into seconds, Hz, ... Volume is in dB, Pan in -1..1,
// the switches are choice indexes.

#include <clap/clap.h>

#include <cstdint>
#include <string>

namespace scp
{

enum ParamId : clap_id
{
    kParamVolume = 0,
    kParamPan,
    kParamEnvMode,
    kParamAttack,
    kParamDecay,
    kParamSustain,
    kParamRelease,
    kParamFilterType,
    kParamCutoff,
    kParamResonance,
    kParamChorusRate,
    kParamChorusDepth,
    kParamChorusMix,
    kParamDelayTime,
    kParamDelayFeedback,
    kParamDelayMix,
    kParamReverbSize,
    kParamReverbTone,
    kParamReverbMix,
    kParamVelCurve, ///< added later: ids are stable, so new parameters go at the end
    kParamPlayMode,
    kParamCount
};

enum class Unit : uint8_t
{
    Decibels, ///< plain dB, min = silence
    Pan,      ///< -1 left .. +1 right
    Choice,   ///< index into choices
    Seconds,  ///< position, exponential lo..hi
    Hertz,    ///< position, exponential lo..hi
    Percent,  ///< position shown as 0..100 %
    Curve,    ///< -1 soft .. 0 linear .. +1 hard
};

struct ParamSpec
{
    ParamId id;
    const char* key;    ///< state key: stable, never rename
    const char* name;   ///< shown by hosts and the editor
    const char* module; ///< CLAP module path ("Filter", "Effects/Delay")
    double min, max, def;
    Unit unit;
    double lo = 0, hi = 0;             ///< Seconds/Hertz: what positions 0 and 1 mean
    const char* const* choices = nullptr; ///< Choice: max + 1 names
};

constexpr double kVolumeMinDb = -60.0;
constexpr double kVolumeMaxDb = 12.0;

enum EnvMode : int { kEnvOwn = 0, kEnvCustom = 1 };
enum FilterType : int { kFilterOff = 0, kFilterLowpass, kFilterHighpass, kFilterBandpass };
enum PlayMode : int { kPlayPoly = 0, kPlayMono = 1 };

/// A note's velocity (0..1] through the velocity curve (kParamVelCurve's value).
float CurveVelocity(float velocity, double curve);

const ParamSpec& Param(clap_id id);  ///< id must be < kParamCount
const ParamSpec* FindParam(const std::string& key);
double ClampParam(clap_id id, double value);
/// Seconds or Hz for exponential positions, the value itself otherwise.
double ToUnits(clap_id id, double value);
/// The inverse of ToUnits.
double FromUnits(clap_id id, double units);
std::string FormatParam(clap_id id, double value);
bool ParseParam(clap_id id, const char* text, double& value);

/// The volume fader's taper: travel position 0..1 <-> dB, more travel near 0 dB.
float PosOfDb(float db);
float DbOfPos(float pos);
/// The value a MIDI controller (0..127) sets a parameter to: the whole range the way the editor's
/// control moves through it; 64 is the middle of a two-sided one (pan, velocity curve).
double ParamFromCc(clap_id id, int ccValue);
/// The travel position 0..1 of a value the way the editor's control shows it (the fader's taper for
/// the volume), and back.
float ParamPos(clap_id id, double value);
double ParamAtPos(clap_id id, float pos);

/// How a learnt MIDI controller sends its moves. MIDI does not say: the user chooses.
enum class CcMode : uint8_t
{
    Absolute,   ///< the position, 0..127 (knobs, faders, pedals)
    Relative,   ///< endless encoders, steps: 1.. up, 127.. down (two's complement; 65.. down = signed bit)
    Relative64, ///< endless encoders, 64 = no change: 65.. up, 63.. down
};
constexpr int kCcModeCount = 3;
/// State and settings names: "absolute", "relative", "relative64".
const char* CcModeKey(CcMode mode);
CcMode CcModeFromKey(const std::string& key);
/// The steps a relative controller value means (+ up, - down).
int CcSteps(CcMode mode, int ccValue);

} // namespace scp
