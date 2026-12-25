#pragma once
// The parameters of OCompressor.
//
// The ids are the parameter indexes of the original VST2 plug-in, so its presets (39 floats, 0..1)
// map one to one. Host values are in friendlier units where the scale is linear (dB, percent) and
// steps where it is a switch; ToNorm / FromNorm convert between them and the original 0..1 values.

#include "comp_dsp.h"

#include <cstdint>
#include <string>

namespace ocomp
{

constexpr int kLegacyParams = 39;

enum ParamId : uint32_t
{
    // 0, 1 and 8 were unused in the original; 18 and 24, the Q of the shelves, did nothing
    kParamBypass = 2,
    kParamRatio = 3,
    kParamAttack = 4,
    kParamRelease = 5,
    kParamThreshold = 6,
    kParamEnvelope = 7,
    kParamOutput = 9,
    kParamCrossover = 10,
    kParamDetector = 11,
    kParamSmooth = 12,
    kParamKnee = 13,
    kParamRange = 14,
    kParamEqMode = 15,
    kParamEqFirst = 16, ///< three bands of frequency, gain, Q
    kParamInput = 25,
    kParamDriveMode = 26,
    kParamDrive = 27,
    kParamDriveType = 28,
    kParamDriveTone = 29,
    kParamDriveMix = 30,
    kParamLimiter = 31,
    kParamMidiMix = 32,
    kParamDetectorTone = 33,
    kParamMidiAttack = 34,
    kParamMidiRelease = 35,
    kParamMidiNote = 36,
    kParamWidth = 37,
    kParamDry = 38,
};

constexpr uint32_t EqParam(int band, int field) { return uint32_t(kParamEqFirst + band * 3 + field); } ///< field: 0 frequency, 1 gain, 2 Q

struct ParamRange
{
    double min, max, def;
    bool stepped;
};
bool IsParam(uint32_t id);
ParamRange RangeOf(uint32_t id);

/// Clamped to the range and rounded if stepped; the default for a value that is not finite.
double ClampParam(uint32_t id, double value);
double DefaultOf(uint32_t id);

/// Host value <-> the original's 0..1 value.
double ToNorm(uint32_t id, double value);
double FromNorm(uint32_t id, double norm);

/// Host parameters by index.
constexpr int kHostParams = kLegacyParams - 5;
uint32_t HostParamId(int index);

std::string ParamName(uint32_t id);   ///< "Threshold"
std::string ParamModule(uint32_t id); ///< "Drive"

std::string ParamText(uint32_t id, double value);
bool ParamFromText(uint32_t id, const char* text, double* value);

/// The names of a switch's positions; nullptr past the last one.
const char* StepName(uint32_t id, int step);

/// A frequency for people: "82.4 Hz", "440 Hz", "1.25 kHz".
std::string FreqText(double hz);

// ---- the original's scales; x is a parameter's 0..1 value
double RatioOf(double x);        ///< 1 .. 20, and kInfiniteRatio at the end
double AttackMs(double x);       ///< 0 .. 200
double ReleaseMs(double x);      ///< 10 .. 5000
double CrossoverHz(double x);    ///< 0 (off), then 20 .. 8069
double EqHz(double x);           ///< 20 .. 19950, 30 at 0
double EqPosition(double hz);
double EqQ(double x);            ///< 0.2 .. 19.2
double DriveGain(double x);      ///< 1 .. 11
double DriveToneHz(double x);    ///< 2000 .. 23000, 0 (off) from 0.98
double MidiAttackMs(double x);   ///< 0 .. 500
double MidiReleaseMs(double x);  ///< 0 .. 2000

/// Everything the compressor needs from host values; `value(id)` gives one.
template <class F> Settings MakeSettings(F&& value)
{
    Settings s;
    s.bypass = value(kParamBypass) > 0.5;
    s.ratio = RatioOf(value(kParamRatio));
    s.attackMs = AttackMs(value(kParamAttack));
    s.releaseMs = ReleaseMs(value(kParamRelease));
    s.thresholdDb = value(kParamThreshold);
    s.linear = value(kParamEnvelope) > 0.5;
    s.outputDb = value(kParamOutput);
    s.crossoverHz = CrossoverHz(value(kParamCrossover));
    s.peak = value(kParamDetector) > 0.5;
    s.smooth = value(kParamSmooth) > 0.5;
    s.kneeDb = value(kParamKnee);
    s.rangeDb = value(kParamRange);
    s.eqMode = EqMode(int(value(kParamEqMode)));
    for (int b = 0; b < kEqBands; ++b)
        s.eq[size_t(b)] = {EqHz(value(EqParam(b, 0))), value(EqParam(b, 1)), EqQ(value(EqParam(b, 2)))};
    s.inputDb = value(kParamInput);
    s.driveMode = DriveMode(int(value(kParamDriveMode)));
    s.drive = DriveGain(value(kParamDrive));
    s.driveType = int(value(kParamDriveType));
    s.driveToneHz = DriveToneHz(value(kParamDriveTone));
    s.driveMix = value(kParamDriveMix) / 100.0;
    s.limiter = Limiter(int(value(kParamLimiter)));
    s.midiMix = value(kParamMidiMix) / 100.0;
    s.detectorTone = value(kParamDetectorTone) / 100.0;
    s.midiAttackMs = MidiAttackMs(value(kParamMidiAttack));
    s.midiReleaseMs = MidiReleaseMs(value(kParamMidiRelease));
    s.midiNote = value(kParamMidiNote) > 0.5 ? kMidiNoteC1 : -1;
    s.width = value(kParamWidth) / 100.0;
    s.dryDb = value(kParamDry);
    return s;
}

} // namespace ocomp
