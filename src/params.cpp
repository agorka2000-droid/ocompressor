#include "params.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace ocomp
{

namespace
{
constexpr double kInfiniteFrom = 0.99; ///< the ratio's end of the scale
constexpr double kToneOff = 0.98;      ///< the drive's tone filter is off from here
constexpr double kEqMinHz = 30.0;
const double kEqLowest = std::log(20.0 / kEqMinHz) / 6.5; ///< some presets of the original lie below its 0

struct ParamDef
{
    uint32_t id;
    const char* name;
    const char* module;
    ParamRange range;
};

const ParamDef kDefs[] = {
    {kParamBypass, "Bypass", "", {0, 1, 0, true}},
    {kParamInput, "Input Gain", "", {-40, 40, 0, false}},
    {kParamThreshold, "Threshold", "Compressor", {-54, 6, -18, false}},
    {kParamRatio, "Ratio", "Compressor", {0, 1, 0.3162, false}},
    {kParamKnee, "Knee", "Compressor", {0, 12, 6, false}},
    {kParamAttack, "Attack", "Compressor", {0, 1, 0.3, false}},
    {kParamRelease, "Release", "Compressor", {0, 1, 0.3, false}},
    {kParamRange, "Range", "Compressor", {0, 60, 60, false}},
    {kParamEnvelope, "Envelope", "Compressor", {0, 1, 0, true}},
    {kParamSmooth, "Smooth", "Compressor", {0, 1, 1, true}},
    {kParamOutput, "Output Gain", "", {-40, 40, 0, false}},
    {kParamDry, "Dry Gain", "", {-40, 40, -40, false}},
    {kParamWidth, "Stereo Width", "", {0, 100, 100, false}},
    {kParamCrossover, "Crossover", "", {0, 1, 0, false}},
    {kParamDetector, "Detector", "Detector", {0, 1, 0, true}},
    {kParamDetectorTone, "Detector Tone", "Detector", {0, 100, 0, false}},
    {kParamMidiMix, "Audio / MIDI", "Detector", {0, 100, 0, false}},
    {kParamMidiAttack, "MIDI Attack", "Detector", {0, 1, 0.1, false}},
    {kParamMidiRelease, "MIDI Release", "Detector", {0, 1, 0.3, false}},
    {kParamMidiNote, "MIDI Note", "Detector", {0, 1, 0, true}},
    {kParamEqMode, "EQ", "EQ", {0, 2, 0, true}},
    {EqParam(0, 0), "EQ Low Freq", "EQ", {kEqLowest, 1, 0.2, false}},
    {EqParam(0, 1), "EQ Low Gain", "EQ", {-18, 18, 0, false}},
    {EqParam(1, 0), "EQ Mid Freq", "EQ", {kEqLowest, 1, 0.54, false}},
    {EqParam(1, 1), "EQ Mid Gain", "EQ", {-18, 18, 0, false}},
    {EqParam(1, 2), "EQ Mid Q", "EQ", {0, 1, 0.2, false}},
    {EqParam(2, 0), "EQ High Freq", "EQ", {kEqLowest, 1, 0.8, false}},
    {EqParam(2, 1), "EQ High Gain", "EQ", {-18, 18, 0, false}},
    {kParamDriveMode, "Drive", "Drive", {0, 2, 0, true}},
    {kParamDriveType, "Drive Type", "Drive", {0, kDriveTypes - 1, 0, true}},
    {kParamDrive, "Drive Amount", "Drive", {0, 1, 0.1, false}},
    {kParamDriveTone, "Drive Tone", "Drive", {0, 1, 1, false}},
    {kParamDriveMix, "Drive Mix", "Drive", {0, 100, 100, false}},
    {kParamLimiter, "Limiter", "", {0, 3, 0, true}},
};
static_assert(sizeof kDefs / sizeof kDefs[0] == size_t(kHostParams));

const ParamDef* Find(uint32_t id)
{
    for (const auto& d : kDefs)
        if (d.id == id) return &d;
    return nullptr;
}

std::string Format(const char* f, double v)
{
    char b[64];
    std::snprintf(b, sizeof b, f, v);
    return b;
}

/// "+3.0 dB", "0.0 dB", "-3.0 dB"
std::string Decibels(double v, bool sign = true)
{
    if (std::fabs(v) < 0.05) v = 0;
    return Format(v == 0 || !sign ? "%.1f dB" : "%+.1f dB", v);
}

std::string TimeText(double ms) { return Format(ms < 9.95 ? "%.2f ms" : ms < 99.5 ? "%.1f ms" : "%.0f ms", ms); }

/// The x in 0..1 where a rising function reaches v.
template <class F> double Solve(F f, double v)
{
    double lo = 0, hi = 1;
    for (int i = 0; i < 50; ++i)
    {
        const double mid = (lo + hi) / 2;
        (f(mid) < v ? lo : hi) = mid;
    }
    return hi;
}

bool SameWord(const char* text, const char* word)
{
    for (; *word; ++text, ++word)
        if (std::tolower(static_cast<unsigned char>(*text)) != std::tolower(static_cast<unsigned char>(*word))) return false;
    return true;
}
} // namespace

double RatioOf(double x) { return x >= kInfiniteFrom ? kInfiniteRatio : 20.0 * x * x + 1.0; }
double AttackMs(double x) { return x * x * (0.9 * x + 0.1) * 200.0; }
double ReleaseMs(double x) { return x * x * (0.9 * x + 0.1) * 4990.0 + 10.0; }
double CrossoverHz(double x) { return x <= 0 ? 0.0 : 20.0 * std::exp(6.0 * x); }
double EqHz(double x) { return kEqMinHz * std::exp(6.5 * x); }
double EqPosition(double hz) { return std::log(hz / kEqMinHz) / 6.5; }
double EqQ(double x) { return 0.2 + 19.0 * x * x; }
double DriveGain(double x) { return 10.0 * x + 1.0; }
double DriveToneHz(double x) { return x >= kToneOff ? 0.0 : 2000.0 * std::exp(2.5 * x); }
double MidiAttackMs(double x) { return x * x * 500.0; }
double MidiReleaseMs(double x) { return x * x * 2000.0; }

bool IsParam(uint32_t id) { return Find(id) != nullptr; }

ParamRange RangeOf(uint32_t id)
{
    const ParamDef* d = Find(id);
    return d ? d->range : ParamRange{0, 1, 0, false};
}

double ClampParam(uint32_t id, double v)
{
    const ParamRange r = RangeOf(id);
    if (!std::isfinite(v)) return r.def;
    v = std::clamp(v, r.min, r.max);
    return r.stepped ? std::round(v) : v;
}

double DefaultOf(uint32_t id) { return RangeOf(id).def; }

namespace
{
/// Parameters whose host value is the original's 0..1 value itself.
bool IsRaw(uint32_t id)
{
    const ParamRange r = RangeOf(id);
    return !r.stepped && r.max == 1;
}
} // namespace

double ToNorm(uint32_t id, double v)
{
    v = ClampParam(id, v);
    if (IsRaw(id)) return v;
    const ParamRange r = RangeOf(id);
    return (v - r.min) / (r.max - r.min);
}

double FromNorm(uint32_t id, double n)
{
    if (!std::isfinite(n)) return DefaultOf(id);
    if (IsRaw(id)) return ClampParam(id, n);
    n = std::clamp(n, 0.0, 1.0);
    switch (id) // the original's own borders between the positions
    {
    case kParamEqMode: return n > 0.8 ? 2 : n > 0.2 ? 1 : 0;
    case kParamDriveMode: return n > 0.7 ? 2 : n > 0.3 ? 1 : 0;
    case kParamLimiter: return std::nearbyint(n * 3.0);
    case kParamDriveType: return std::nearbyint(n * (kDriveTypes - 1));
    default: break;
    }
    const ParamRange r = RangeOf(id);
    if (r.stepped) return n > 0.5 ? 1 : 0;
    return ClampParam(id, r.min + n * (r.max - r.min));
}

uint32_t HostParamId(int index) { return kDefs[std::clamp(index, 0, kHostParams - 1)].id; }

std::string ParamName(uint32_t id)
{
    const ParamDef* d = Find(id);
    return d ? d->name : "";
}

std::string ParamModule(uint32_t id)
{
    const ParamDef* d = Find(id);
    return d ? d->module : "";
}

const char* StepName(uint32_t id, int step)
{
    static const char* const onOff[] = {"Off", "On"};
    static const char* const envelope[] = {"Exponential", "Linear"};
    static const char* const detector[] = {"RMS", "Peak"};
    static const char* const eq[] = {"Off", "Detector", "Audio"};
    static const char* const drive[] = {"Off", "Before", "After"};
    static const char* const limiter[] = {"Off", "Clip", "Sine", "Soft"};
    static const char* const note[] = {"Any", "C1"};
    if (step < 0) return nullptr;
    switch (id)
    {
    case kParamBypass:
    case kParamSmooth: return step < 2 ? onOff[step] : nullptr;
    case kParamEnvelope: return step < 2 ? envelope[step] : nullptr;
    case kParamDetector: return step < 2 ? detector[step] : nullptr;
    case kParamMidiNote: return step < 2 ? note[step] : nullptr;
    case kParamEqMode: return step < 3 ? eq[step] : nullptr;
    case kParamDriveMode: return step < 3 ? drive[step] : nullptr;
    case kParamLimiter: return step < 4 ? limiter[step] : nullptr;
    case kParamDriveType: return step < kDriveTypes ? DriveTypeName(step) : nullptr;
    default: return nullptr;
    }
}

std::string FreqText(double hz)
{
    if (hz < 99.95) return Format("%.1f Hz", hz);
    if (hz < 999.5) return Format("%.0f Hz", hz);
    return Format(hz < 9995 ? "%.2f kHz" : "%.1f kHz", hz / 1000.0);
}

std::string ParamText(uint32_t id, double v)
{
    v = ClampParam(id, v);
    if (const char* step = StepName(id, int(v))) return step;
    switch (id)
    {
    case kParamRatio: return v >= kInfiniteFrom ? "1:inf" : Format("1:%.1f", RatioOf(v));
    case kParamAttack: return TimeText(AttackMs(v));
    case kParamRelease: return TimeText(ReleaseMs(v));
    case kParamMidiAttack: return TimeText(MidiAttackMs(v));
    case kParamMidiRelease: return TimeText(MidiReleaseMs(v));
    case kParamKnee: return v < 1 ? "Hard" : Decibels(v, false); // under 1 dB the curve has a corner
    case kParamRange: return Decibels(v, false);
    case kParamCrossover: return v <= 0 ? "Off" : FreqText(CrossoverHz(v));
    case kParamDriveTone: return v >= kToneOff ? "Off" : FreqText(DriveToneHz(v));
    case kParamDrive: return Decibels(20.0 * std::log10(DriveGain(v)));
    case kParamDriveMix:
    case kParamDetectorTone:
    case kParamMidiMix:
    case kParamWidth: return Format("%.0f %%", v);
    default: break;
    }
    if (id >= kParamEqFirst && id < kParamInput)
    {
        const int field = int(id - kParamEqFirst) % 3;
        if (field == 0) return FreqText(EqHz(v));
        if (field == 2) return Format("%.2f", EqQ(v));
    }
    return Decibels(v);
}

bool ParamFromText(uint32_t id, const char* text, double* out)
{
    if (!text || !IsParam(id)) return false;
    while (std::isspace(static_cast<unsigned char>(*text))) ++text;
    if (StepName(id, 0))
    {
        int best = -1; // the longest name that fits: "ValveHalf", not "Valve"
        for (int i = 0; const char* name = StepName(id, i); ++i)
            if (SameWord(text, name) && (best < 0 || std::strlen(name) > std::strlen(StepName(id, best)))) best = i;
        if (best >= 0) return *out = best, true;
    }
    if (SameWord(text, "off") || SameWord(text, "hard"))
    {
        if (id == kParamCrossover || id == kParamKnee) return *out = 0, true;
        if (id == kParamDriveTone) return *out = 1, true;
    }
    if (id == kParamRatio)
    {
        if (SameWord(text, "1:")) text += 2;
        if (SameWord(text, "inf")) return *out = 1, true;
    }
    char* end = nullptr;
    double v = std::strtod(text, &end);
    if (end == text || !std::isfinite(v)) return false;
    while (std::isspace(static_cast<unsigned char>(*end))) ++end;
    const bool kilo = *end == 'k' || *end == 'K';
    const bool seconds = *end == 's' || *end == 'S';
    const bool isFreq = id == kParamCrossover || id == kParamDriveTone || (id >= kParamEqFirst && id < kParamInput && (id - kParamEqFirst) % 3 == 0);
    if (isFreq)
    {
        if (kilo) v *= 1000;
        if (v <= 0) return false;
    }
    switch (id)
    {
    case kParamRatio: v = v > 21 ? 1 : std::min(Solve(RatioOf, v), kInfiniteFrom - 1e-9); break;
    case kParamAttack: v = Solve(AttackMs, seconds ? v * 1000 : v); break;
    case kParamRelease: v = Solve(ReleaseMs, seconds ? v * 1000 : v); break;
    case kParamMidiAttack: v = Solve(MidiAttackMs, seconds ? v * 1000 : v); break;
    case kParamMidiRelease: v = Solve(MidiReleaseMs, seconds ? v * 1000 : v); break;
    case kParamCrossover: v = std::max(std::log(v / 20.0) / 6.0, 1e-6); break;
    case kParamDriveTone: v = std::min(std::log(v / 2000.0) / 2.5, kToneOff - 1e-9); break;
    case kParamDrive: v = (std::pow(10.0, v / 20.0) - 1.0) / 10.0; break;
    default:
        if (isFreq) v = EqPosition(v);
        else if (id >= kParamEqFirst && id < kParamInput && (id - kParamEqFirst) % 3 == 2) v = std::sqrt(std::max(v - 0.2, 0.0) / 19.0);
        break;
    }
    *out = ClampParam(id, v);
    return true;
}

} // namespace ocomp
