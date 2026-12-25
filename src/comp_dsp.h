#pragma once
// The compressor. The order of things is the original's:
//
//   input gain -> drive (before) -> EQ (audio) -> width -> crossover -> gain computer -> output gain
//   -> + the band under the crossover -> drive (after) -> limiter -> + dry
//
// The detector hears the band that is compressed, through the EQ (in "detector" mode) and the tone
// control, or MIDI notes. The audio is delayed by Latency(), so the detector looks ahead.
//
// Times that the original counted in samples (its windows and the lookahead, made for 44.1 and
// 48 kHz) are multiplied by Oversize() at higher rates.

#include <array>
#include <atomic>
#include <cstdint>
#include <tuple>
#include <vector>

namespace ocomp
{

constexpr int kEqBands = 3; ///< low shelf, peak, high shelf
constexpr int kDriveTypes = 20;
constexpr double kInfiniteRatio = 1000.0;
constexpr int kMidiNoteC1 = 36;

enum class EqMode { Off = 0, Detector = 1, Audio = 2 };
enum class DriveMode { Off = 0, Before = 1, After = 2 };
enum class Limiter { Off = 0, Clip = 1, Sine = 2, Soft = 3 };

const char* DriveTypeName(int type);

struct EqBandSettings
{
    double hz = 1000, gainDb = 0, q = 1;
    bool operator==(const EqBandSettings& o) const { return hz == o.hz && gainDb == o.gainDb && q == o.q; }
};

struct Settings
{
    bool bypass = false;
    double inputDb = 0, outputDb = 0, dryDb = -40;
    double thresholdDb = 0, ratio = 1, kneeDb = 0, rangeDb = 60;
    double attackMs = 1, releaseMs = 100;
    bool linear = false; ///< the gain moves in a straight line, not exponentially
    bool peak = false;   ///< the detector: peak, not RMS
    bool smooth = false; ///< a 500 Hz low-pass on the gain
    double crossoverHz = 0; ///< only what is above it is compressed; 0: off
    double width = 1;
    EqMode eqMode = EqMode::Off;
    std::array<EqBandSettings, kEqBands> eq;
    DriveMode driveMode = DriveMode::Off;
    int driveType = 0;
    double drive = 1, driveToneHz = 0, driveMix = 1; ///< tone 0: off
    Limiter limiter = Limiter::Off;
    double detectorTone = 0; ///< 0: the signal, 1: its slope, which is louder the higher it is
    double midiMix = 0;      ///< 0: audio, 0.5: both, 1: MIDI
    double midiAttackMs = 0, midiReleaseMs = 0;
    int midiNote = -1; ///< -1: any

    bool operator==(const Settings& o) const
    {
        auto all = [](const Settings& s) {
            return std::tie(s.bypass, s.inputDb, s.outputDb, s.dryDb, s.thresholdDb, s.ratio, s.kneeDb, s.rangeDb, s.attackMs, s.releaseMs, s.linear,
                            s.peak, s.smooth, s.crossoverHz, s.width, s.eqMode, s.driveMode, s.driveType, s.drive, s.driveToneHz, s.driveMix, s.limiter,
                            s.detectorTone, s.midiMix, s.midiAttackMs, s.midiReleaseMs, s.midiNote);
        };
        return all(*this) == all(o) && eq == o.eq;
    }
};

/// The change of level in dB for a level in dB: 0 under the threshold, negative over it.
double CompressorCurve(double inDb, double thresholdDb, double ratio, double kneeDb);
/// The gain in dB (0 or less) for a detected level: the curve, taken back over threshold + range.
double GainDb(double levelDb, double thresholdDb, double ratio, double kneeDb, double rangeDb);

struct Biquad
{
    double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;
};
Biquad DesignLowPass(double hz, double sampleRate);
Biquad DesignHighPass(double hz, double sampleRate);
/// Band 0: low shelf, 1: peak, 2: high shelf.
Biquad DesignEqBand(int band, const EqBandSettings& s, double sampleRate);
double Magnitude(const Biquad& b, double hz, double sampleRate);

/// What the audio thread shows the editor.
struct Monitor
{
    static constexpr uint32_t kHistory = 1024;
    struct Moment
    {
        std::atomic<float> inDb{-140}, outDb{-140};
    };
    std::array<Moment, kHistory> history; ///< one every HistoryStep() samples
    std::atomic<uint32_t> written{0};
    std::array<std::atomic<float>, 2> in{}, out{}; ///< peaks since they were last taken
    std::atomic<float> detector{0};                ///< the loudest detected level since then, not in dB
    std::atomic<float> gain{1};                    ///< the lowest gain since then
};

class Compressor
{
public:
    /// Allocates; not for the audio thread.
    void Prepare(double sampleRate);
    /// Silence in all memories; the next SetTarget applies at once.
    void Reset();
    /// Cheap when nothing changed. Changes glide, switches cross-fade.
    void SetTarget(const Settings& s);
    /// Up to any number of samples, 1 or 2 channels, in place or not.
    /// `eqOut`, if given, gets the signal after the audio EQ, for the spectrum.
    void Process(const float* const* in, float* const* out, int channels, uint32_t frames, float* const* eqOut = nullptr);
    void NoteOn(int note);
    void NoteOff(int note);
    void AllNotesOff() { m_midiTarget = 0; }

    Monitor& Watch() { return m_monitor; }
    uint32_t Latency() const { return LatencyFor(m_sampleRate); }

    static int Oversize(double sampleRate);
    static uint32_t LatencyFor(double sampleRate) { return uint32_t(kLatency * Oversize(sampleRate)); }
    static uint32_t HistoryStep(double sampleRate) { return uint32_t(256 * Oversize(sampleRate)); }

private:
    // in samples at 44.1 / 48 kHz
    static constexpr int kLatency = 120;
    static constexpr int kSlowWindow = 120; ///< the moving average that separates the lows
    static constexpr int kFastRms = 128, kSlowRms = 1024;
    static constexpr int kPeakStep = 60;

    /// Moves to its target in a straight line.
    struct Glide
    {
        double now = 0, target = 0, step = 0;
        int left = 0;
        void Jump(double v) { now = target = v, left = 0; }
        void To(double v, int samples)
        {
            if (v == target) return;
            target = v;
            left = samples;
            step = (v - now) / samples;
        }
        double Next()
        {
            if (left > 0) now = --left ? now + step : target;
            return now;
        }
        bool Idle(double v) const { return left == 0 && now == v; }
    };

    struct FilterState
    {
        double x1 = 0, x2 = 0, y1 = 0, y2 = 0;
        double Run(const Biquad& c, double x)
        {
            const double y = c.b0 * x + c.b1 * x1 + c.b2 * x2 - c.a1 * y1 - c.a2 * y2;
            x2 = x1, x1 = x, y2 = y1, y1 = y;
            return y;
        }
    };

    /// The memory of the shapers that have one.
    struct ShaperState
    {
        double value = 0, old = 0, ramp = 0, x = 0, dx = 0, average = 0;
    };
    static ShaperState FreshShaper(int type);
    static double Shape(int type, ShaperState& s, double v);

    /// The drive before or after the compressor.
    struct Drive
    {
        Glide amount; ///< 0: the stage is off
        int type = 0, oldType = 0;
        Glide typeFade; ///< 1: the new type alone
        std::array<ShaperState, 2> state, oldState;
        std::array<FilterState, 2> tone;
    };
    double RunDrive(Drive& d, int ch, double x, double toneAmount, double typeFade);
    void SwitchDrive(Drive& d, bool on, bool jump);
    void TakeSwitches();

    static double Limit(Limiter kind, double v);
    void UpdateFilters(bool jump);

    double m_sampleRate = 44100;
    int m_over = 1;
    int m_fade = 256;    ///< samples a switch takes to cross-fade
    bool m_fresh = true; ///< the next target applies at once
    bool m_waiting = false; ///< a switch waits for the end of a cross-fade
    Settings m_target;

    // levels and switches on their way
    Glide m_input, m_output, m_dry, m_width, m_driveGain, m_driveMix, m_toneOn, m_detTone, m_audioMix, m_midiMix;
    Glide m_threshold, m_slope, m_knee, m_range;
    Glide m_split, m_eqAudio, m_eqDetector, m_peak, m_smooth, m_limitFade, m_bypass;
    Limiter m_limiter = Limiter::Off, m_oldLimiter = Limiter::Off;
    Drive m_before, m_after;

    // filters: their settings glide in steps of kFilterStep samples
    static constexpr int kFilterStep = 16;
    int m_filterWait = 0;
    bool m_filtersMoving = false;
    double m_crossLog = 0, m_toneLog = 0;
    struct EqNow
    {
        double logHz = 0, gainDb = 0, logQ = 0;
    };
    std::array<EqNow, kEqBands> m_eqNow;
    Biquad m_lowPass, m_highPass, m_tone, m_smoothing;
    std::array<Biquad, kEqBands> m_eq;
    std::array<std::array<FilterState, 2>, 2> m_lowState, m_highState; ///< channel, stage
    std::array<std::array<FilterState, kEqBands>, 2> m_audioEqState, m_detectorEqState;
    FilterState m_smoothState;

    // delays, a power of two long
    uint32_t m_mask = 0, m_pos = 0;
    std::array<std::vector<double>, 2> m_band, m_low, m_raw;
    // the detector counts in integers of 1/2^24, so its running sums never drift
    std::vector<int64_t> m_det, m_fastSquares, m_slowSquares;
    int64_t m_detSum = 0, m_fastSum = 0, m_slowSum = 0;
    double m_detOld = 0;

    double m_gain = 1;
    double m_attack = 1, m_release = 1; ///< samples
    double m_midi = 0, m_midiTarget = 0, m_midiUp = 1, m_midiDown = 1;

    Monitor m_monitor;
    uint32_t m_historyCount = 0;
    double m_historyLevel = -140, m_historyGain = 1;
};

} // namespace ocomp
