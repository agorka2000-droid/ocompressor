#include "comp_dsp.h"

#include <algorithm>
#include <cmath>

#if defined(__SSE2__) || defined(_M_X64) || defined(_M_IX86)
#include <emmintrin.h>
#define OCOMP_SSE 1
#endif

namespace ocomp
{

namespace
{
constexpr double kPi = 3.14159265358979323846;
constexpr double kDetectorOne = double(1 << 24);
constexpr double kDetectorMax = 4096; ///< +72 dB: keeps the sums far from the end of 64 bits

double Gain(double db) { return std::pow(10.0, db / 20.0); }
double Mix(double a, double b, double t) { return a + (b - a) * t; }

/// Denormals are zero while this lives.
class NoDenormals
{
public:
#if defined(OCOMP_SSE)
    NoDenormals() : m_old(_mm_getcsr()) { _mm_setcsr(m_old | 0x8040); }
    ~NoDenormals() { _mm_setcsr(m_old); }

private:
    unsigned m_old;
#elif defined(__aarch64__)
    NoDenormals()
    {
        __asm__ __volatile__("mrs %0, fpcr" : "=r"(m_old));
        const uint64_t on = m_old | (uint64_t(1) << 24);
        __asm__ __volatile__("msr fpcr, %0" : : "r"(on));
    }
    ~NoDenormals() { __asm__ __volatile__("msr fpcr, %0" : : "r"(m_old)); }

private:
    uint64_t m_old = 0;
#endif
};

void RaiseTo(std::atomic<float>& a, float v)
{
    float seen = a.load(std::memory_order_relaxed);
    while (v > seen && !a.compare_exchange_weak(seen, v, std::memory_order_relaxed)) {}
}
void LowerTo(std::atomic<float>& a, float v)
{
    float seen = a.load(std::memory_order_relaxed);
    while (v < seen && !a.compare_exchange_weak(seen, v, std::memory_order_relaxed)) {}
}

Biquad Normalized(double b0, double b1, double b2, double a0, double a1, double a2) { return {b0 / a0, b1 / a0, b2 / a0, a1 / a0, a2 / a0}; }
double InBand(double hz, double sampleRate) { return std::clamp(hz, 0.1, std::min(20000.0, sampleRate * 0.49)); }
} // namespace

// =====================================================================================
// curves and filters
// =====================================================================================

double CompressorCurve(double inDb, double threshold, double ratio, double knee)
{
    const double over = inDb - threshold;
    if (knee < 1) return over > 0 ? over / ratio - over : 0.0;
    const double f = std::clamp(over / knee, -1.0, 1.0) * kPi / 2;
    const double s = 0.5 + 0.5 * std::sin(f);
    const double c = 0.5 + 0.5 * std::cos(2 * f);
    return s * (over / ratio - over) - c * knee * 0.25 * (1 - 1 / ratio);
}

double GainDb(double level, double threshold, double ratio, double knee, double range)
{
    if (level <= threshold - 12) return 0;
    return std::min(0.0, CompressorCurve(level, threshold, ratio, knee) - CompressorCurve(level, threshold + range, ratio, knee));
}

Biquad DesignLowPass(double hz, double sr)
{
    const double c = 1 / std::tan(kPi * InBand(hz, sr) / sr), r = std::sqrt(2.0);
    return Normalized(1, 2, 1, 1 + r * c + c * c, 2 * (1 - c * c), 1 - r * c + c * c);
}

Biquad DesignHighPass(double hz, double sr)
{
    const double c = std::tan(kPi * InBand(hz, sr) / sr), r = std::sqrt(2.0);
    return Normalized(1, -2, 1, 1 + r * c + c * c, 2 * (c * c - 1), 1 - r * c + c * c);
}

Biquad DesignEqBand(int band, const EqBandSettings& s, double sr)
{
    const double a = std::pow(10.0, s.gainDb / 40), w = 2 * kPi * InBand(s.hz, sr) / sr, sn = std::sin(w), cs = std::cos(w);
    if (band == 1)
    {
        const double alpha = sn / (2 * std::max(s.q, 0.01));
        return Normalized(1 + alpha * a, -2 * cs, 1 - alpha * a, 1 + alpha / a, -2 * cs, 1 - alpha / a);
    }
    const double beta = std::sqrt(a * a + 1 - (a - 1) * (a - 1)) * sn; // a shelf of slope 1
    const double p = a + 1, m = a - 1;
    if (band == 0)
        return Normalized(a * (p - m * cs + beta), 2 * a * (m - p * cs), a * (p - m * cs - beta), p + m * cs + beta, -2 * (m + p * cs), p + m * cs - beta);
    return Normalized(a * (p + m * cs + beta), -2 * a * (m + p * cs), a * (p + m * cs - beta), p - m * cs + beta, 2 * (m - p * cs), p - m * cs - beta);
}

double Magnitude(const Biquad& b, double hz, double sr)
{
    const double w = 2 * kPi * hz / sr, c1 = std::cos(w), s1 = std::sin(w), c2 = std::cos(2 * w), s2 = std::sin(2 * w);
    const double nr = b.b0 + b.b1 * c1 + b.b2 * c2, ni = b.b1 * s1 + b.b2 * s2;
    const double dr = 1 + b.a1 * c1 + b.a2 * c2, di = b.a1 * s1 + b.a2 * s2;
    return std::sqrt((nr * nr + ni * ni) / (dr * dr + di * di));
}

// =====================================================================================
// the shapers
// =====================================================================================

const char* DriveTypeName(int type)
{
    static const char* const names[kDriveTypes] = {"Valve",       "Valve Square", "Sigmoid",        "Half Drive", "Extreme",    "Cubic",      "Soft Clip",
                                                   "Crunch",      "Shaper",       "Valve Slight",   "Valve Half", "Valve Clipback", "Tunnel", "Tunnel Sat",
                                                   "Compressor",  "Bright Clip",  "DI",             "Spring",     "Hysteresis", "Real Valve"};
    return type >= 0 && type < kDriveTypes ? names[type] : "";
}

Compressor::ShaperState Compressor::FreshShaper(int type)
{
    ShaperState s;
    if (type == 14) s.x = 1; // its gain
    return s;
}

double Compressor::Shape(int type, ShaperState& s, double v)
{
    switch (type)
    {
    case 0: return std::atan(v) / std::atan(1.0);
    case 1:
        if (v < 0) v = std::atan(v * 16) / 16;
        s.old = s.old * 0.99 + v * 0.01;
        v -= s.old;
        if (v > 0) v = std::atan(v * 16) / 16;
        return std::atan(v * 0.25) * 4;
    case 2: return 2 / (1 + std::exp(v * 2)) - 1;
    case 3: return std::atan(v) * 0.4 + (v > 0 ? 0.8 * v * std::exp(-(v * v * v * v)) : 0.0);
    case 4:
    {
        const double x = std::fabs(v) < 0.02 ? 0.0 : std::clamp(v * 10, -1.0, 1.0);
        return std::clamp(x - v / 4, -1.0, 1.0);
    }
    case 5: return std::atan(v * v * v * 32 + v / 16) / (kPi / 2);
    case 6:
    {
        const double p = std::max(std::fabs(v) - 0.2, 0.0), e = std::exp(-p * p / 0.6);
        return std::atan((v * (e + 0.5) + (v > 0 ? 1 : -1) * (1 - e)) * 0.3) * 1.75;
    }
    case 7: return v + std::atan(v) / 3;
    case 8: return v + std::atan((v - 0.3) * 100) + kPi / 2 - 0.03332;
    case 9: return std::atan(v * 0.2) / 0.2;
    case 10: return v < 0 ? std::atan(v * 0.2) / 0.2 : v;
    case 11: return std::sin(std::atan(v) * 1.4) * 0.7;
    case 12:
    {
        const double y = std::clamp(s.value + v - s.old, -1.0, 1.0);
        s.old = v;
        s.value = y * 0.99;
        return y;
    }
    case 13:
    {
        double y = s.value + v - s.old;
        s.old = v;
        if (y > 0.5) y = 0.5 + (y - 0.5) * 0.3;
        if (y < -0.5) y = -0.5 + (y + 0.5) * 0.3;
        s.value = std::clamp(y, -0.5, 0.5) * 0.99;
        return y;
    }
    case 14:
    {
        v *= s.x;
        s.x = std::clamp(s.x * (1.4 - std::fabs(v)), 0.1, 1.0);
        v = std::clamp(v, -1.0, 1.0);
        s.average = s.average * 0.999 + v * 0.001;
        return v - s.average;
    }
    case 15:
    {
        const double cut = std::clamp(v, -0.9, 0.9) - v;
        s.value = s.value * 0.5 + cut - s.old;
        s.old = cut;
        return s.value * 0.7 + v;
    }
    case 16:
    {
        s.x = std::clamp(s.x + v / 16, -1.0, 1.0);
        v = (s.x - s.old * 0.93) * 2;
        s.old = s.x;
        s.average = s.average * 0.999 + v * 0.001;
        return v - s.average;
    }
    case 17:
    {
        const double pull = (v - s.x) * 0.9 - s.x * 0.3 - s.x * std::fabs(s.x) * 0.5;
        s.dx += pull;
        s.dx /= 1 + s.dx * s.dx * 4;
        s.x += s.dx;
        s.dx *= 0.4;
        return s.x;
    }
    case 18:
    {
        if (v >= 0.2) s.value = 1;
        if (v <= -0.2) s.value = -1;
        const double y = s.value - s.average;
        s.average = s.value * 0.002 + s.average * 0.998;
        return y;
    }
    case 19:
    {
        s.x += v - s.old;
        s.old = v;
        s.average = s.average * 0.998 + std::fabs(s.x) * 0.002;
        s.x *= 0.995;
        const double y = std::atan(s.x + s.average);
        s.ramp = y * 0.001 + s.ramp * 0.999;
        return (y - s.ramp) * 0.5;
    }
    default: return v;
    }
}

double Compressor::Limit(Limiter kind, double v)
{
    switch (kind)
    {
    case Limiter::Off: break;
    case Limiter::Clip: return std::clamp(v, -0.9999, 0.9999);
    case Limiter::Sine: return std::sin(v) * 0.9998;
    case Limiter::Soft:
        if (v > 0.296) return std::atan((v - 0.296) * 2.27) / 2.27 + 0.296;
        if (v < -0.296) return std::atan((v + 0.296) * 2.27) / 2.27 - 0.296;
        break;
    }
    return v;
}

void Compressor::SwitchDrive(Drive& d, bool on, bool jump)
{
    if (jump || d.amount.Idle(0))
    {
        d.type = d.oldType = m_target.driveType;
        d.typeFade.Jump(1);
        for (size_t ch = 0; ch < 2; ++ch)
        {
            d.state[ch] = FreshShaper(d.type);
            d.tone[ch] = {};
        }
    }
    if (jump) d.amount.Jump(on ? 1 : 0);
    else d.amount.To(on ? 1 : 0, m_fade);
}

/// Starts the cross-fade to another drive type or limiter. One that changes during a cross-fade
/// waits for its end, and Process() comes back here.
void Compressor::TakeSwitches()
{
    m_waiting = false;
    for (Drive* d : {&m_before, &m_after})
    {
        if (d->type == m_target.driveType) continue;
        if (d->amount.Idle(0))
        {
            d->type = d->oldType = m_target.driveType;
            continue;
        }
        if (!d->typeFade.Idle(1))
        {
            m_waiting = true;
            continue;
        }
        d->oldType = d->type;
        d->oldState = d->state;
        d->type = m_target.driveType;
        for (auto& s : d->state) s = FreshShaper(d->type);
        d->typeFade.Jump(0);
        d->typeFade.To(1, m_fade);
    }
    if (m_limiter == m_target.limiter) return;
    if (!m_limitFade.Idle(1))
    {
        m_waiting = true;
        return;
    }
    m_oldLimiter = m_limiter;
    m_limiter = m_target.limiter;
    m_limitFade.Jump(0);
    m_limitFade.To(1, m_fade);
}

double Compressor::RunDrive(Drive& d, int ch, double x, double toneAmount, double typeFade)
{
    const size_t c = size_t(ch);
    double y = Shape(d.type, d.state[c], x);
    if (typeFade < 1) y = Mix(Shape(d.oldType, d.oldState[c], x), y, typeFade);
    const double filtered = d.tone[c].Run(m_tone, y); // always running, so that switching it on starts from its present state
    return Mix(y, filtered, toneAmount);
}

// =====================================================================================
// settings
// =====================================================================================

int Compressor::Oversize(double sampleRate) { return std::clamp(int(std::lround(sampleRate / 44100.0)), 1, 16); }

void Compressor::Prepare(double sampleRate)
{
    m_sampleRate = sampleRate;
    m_over = Oversize(sampleRate);
    m_fade = std::max(1, int(sampleRate * 0.008));
    uint32_t size = 1;
    while (size < uint32_t((kSlowRms + 1) * m_over)) size *= 2;
    m_mask = size - 1;
    for (auto* rings : {&m_band, &m_low, &m_raw})
        for (auto& ring : *rings) ring.assign(size, 0.0);
    m_det.assign(size, 0);
    m_fastSquares.assign(size, 0);
    m_slowSquares.assign(size, 0);
    m_smoothing = DesignLowPass(500, sampleRate);
    Reset();
}

void Compressor::Reset()
{
    for (auto* rings : {&m_band, &m_low, &m_raw})
        for (auto& ring : *rings) std::fill(ring.begin(), ring.end(), 0.0);
    for (auto* ring : {&m_det, &m_fastSquares, &m_slowSquares}) std::fill(ring->begin(), ring->end(), int64_t(0));
    m_pos = 0;
    m_detSum = m_fastSum = m_slowSum = 0;
    m_detOld = 0;
    m_lowState = m_highState = {};
    m_audioEqState = m_detectorEqState = {};
    m_smoothState = {1, 1, 1, 1};
    m_gain = 1;
    m_midi = m_midiTarget = 0;
    m_historyCount = 0;
    m_historyLevel = -140;
    m_historyGain = 1;
    m_fresh = true;
}

void Compressor::NoteOn(int note)
{
    if (m_target.midiNote < 0 || note == m_target.midiNote) m_midiTarget = 1;
}

void Compressor::NoteOff(int note)
{
    if (m_target.midiNote < 0 || note == m_target.midiNote) m_midiTarget = 0;
}

void Compressor::SetTarget(const Settings& s)
{
    const bool jump = m_fresh;
    if (!jump && s == m_target) return;
    m_fresh = false;
    m_target = s;
    auto set = [&](Glide& g, double v) { jump ? g.Jump(v) : g.To(v, m_fade); };
    set(m_input, Gain(s.inputDb));
    set(m_output, Gain(s.outputDb));
    set(m_dry, Gain(s.dryDb));
    set(m_width, s.width);
    set(m_threshold, s.thresholdDb);
    set(m_slope, 1 / std::max(s.ratio, 1.0));
    set(m_knee, s.kneeDb);
    set(m_range, s.rangeDb);
    set(m_detTone, s.detectorTone);
    set(m_audioMix, std::min((1 - s.midiMix) * 2, 1.0));
    set(m_midiMix, std::min(s.midiMix * 2, 1.0));
    set(m_peak, s.peak ? 1 : 0);
    set(m_smooth, s.smooth ? 1 : 0);
    set(m_bypass, s.bypass ? 1 : 0);

    // what was off starts with the present settings and empty filters
    const bool splitWasOff = m_split.Idle(0), eqWasOff = m_eqAudio.Idle(0) && m_eqDetector.Idle(0);
    const bool driveWasOff = m_before.amount.Idle(0) && m_after.amount.Idle(0);
    if (jump || splitWasOff)
    {
        m_lowState = m_highState = {};
        if (s.crossoverHz > 0) m_crossLog = std::log(s.crossoverHz);
    }
    if (m_eqAudio.Idle(0)) m_audioEqState = {};
    if (m_eqDetector.Idle(0)) m_detectorEqState = {};
    if (jump || eqWasOff)
        for (size_t b = 0; b < size_t(kEqBands); ++b) m_eqNow[b] = {std::log(s.eq[b].hz), s.eq[b].gainDb, std::log(s.eq[b].q)};
    if ((jump || driveWasOff || m_toneOn.Idle(0)) && s.driveToneHz > 0) m_toneLog = std::log(s.driveToneHz);
    set(m_split, s.crossoverHz > 0 ? 1 : 0);
    set(m_eqAudio, s.eqMode == EqMode::Audio ? 1 : 0);
    set(m_eqDetector, s.eqMode == EqMode::Detector ? 1 : 0);
    if (jump || driveWasOff)
    {
        m_driveGain.Jump(s.drive);
        m_driveMix.Jump(s.driveMix);
        m_toneOn.Jump(s.driveToneHz > 0 ? 1 : 0);
    }
    else
    {
        set(m_driveGain, s.drive);
        set(m_driveMix, s.driveMix);
        set(m_toneOn, s.driveToneHz > 0 ? 1 : 0);
    }
    SwitchDrive(m_before, s.driveMode == DriveMode::Before, jump);
    SwitchDrive(m_after, s.driveMode == DriveMode::After, jump);
    if (jump)
    {
        m_limiter = m_oldLimiter = s.limiter;
        m_limitFade.Jump(1);
    }
    TakeSwitches();
    UpdateFilters(true);

    auto samples = [&](double ms) { return std::nearbyint(ms / 1000 * m_sampleRate) + 1; };
    m_attack = samples(s.attackMs);
    m_release = samples(s.releaseMs);
    m_midiUp = 1 / samples(s.midiAttackMs);
    m_midiDown = 1 / samples(s.midiReleaseMs);
}

/// Moves the filters a step towards their settings. `design`: compute them even if nothing moves.
void Compressor::UpdateFilters(bool design)
{
    const double k = 1 - std::exp(-double(kFilterStep) / (m_sampleRate * 0.006));
    bool moving = false;
    auto step = [&](double& now, double target, double tolerance) {
        if (now == target) return;
        now += (target - now) * k;
        if (std::fabs(now - target) < tolerance) now = target;
        else moving = true;
        design = true;
    };
    if (m_target.crossoverHz > 0) step(m_crossLog, std::log(m_target.crossoverHz), 1e-4);
    if (m_target.driveToneHz > 0) step(m_toneLog, std::log(m_target.driveToneHz), 1e-4);
    for (size_t b = 0; b < size_t(kEqBands); ++b)
    {
        step(m_eqNow[b].logHz, std::log(m_target.eq[b].hz), 1e-4);
        step(m_eqNow[b].gainDb, m_target.eq[b].gainDb, 1e-3);
        step(m_eqNow[b].logQ, std::log(m_target.eq[b].q), 1e-4);
    }
    m_filtersMoving = moving;
    if (!design) return;
    m_lowPass = DesignLowPass(std::exp(m_crossLog), m_sampleRate);
    m_highPass = DesignHighPass(std::exp(m_crossLog), m_sampleRate);
    m_tone = DesignLowPass(std::exp(m_toneLog), m_sampleRate);
    for (int b = 0; b < kEqBands; ++b)
    {
        const EqNow& e = m_eqNow[size_t(b)];
        m_eq[size_t(b)] = DesignEqBand(b, {std::exp(e.logHz), e.gainDb, std::exp(e.logQ)}, m_sampleRate);
    }
}

// =====================================================================================
// audio
// =====================================================================================

void Compressor::Process(const float* const* in, float* const* out, int channels, uint32_t frames, float* const* eqOut)
{
    const NoDenormals guard;
    const uint32_t over = uint32_t(m_over), latency = kLatency * over;
    const uint32_t historyStep = HistoryStep(m_sampleRate);
    float inPeak[2] = {}, outPeak[2] = {}, detPeak = 0, minGain = 1;

    for (uint32_t i = 0; i < frames; ++i, ++m_pos)
    {
        if (m_waiting) TakeSwitches();
        if (m_filtersMoving && ++m_filterWait >= kFilterStep)
        {
            m_filterWait = 0;
            UpdateFilters(false);
        }
        const double input = m_input.Next(), width = m_width.Next(), split = m_split.Next();
        const double eqAudio = m_eqAudio.Next(), eqDetector = m_eqDetector.Next();
        const double before = m_before.amount.Next(), after = m_after.amount.Next();
        const double beforeFade = m_before.typeFade.Next(), afterFade = m_after.typeFade.Next();
        const double driveGain = m_driveGain.Next(), driveMix = m_driveMix.Next(), toneOn = m_toneOn.Next();
        const uint32_t at = m_pos & m_mask, late = (m_pos - latency) & m_mask;

        // ---- up to the compressor
        double y[2] = {};
        for (int ch = 0; ch < channels; ++ch)
        {
            const size_t c = size_t(ch);
            double x = in[ch][i];
            if (!std::isfinite(x)) x = 0;
            x = std::clamp(x, -1e6, 1e6);
            m_raw[c][at] = x;
            double v = x * input;
            inPeak[ch] = std::max(inPeak[ch], float(std::fabs(v)));
            if (before > 0) // the share without drive is the input before its gain, as in the original
                v = Mix(v, Mix(x, RunDrive(m_before, ch, v * driveGain, toneOn, beforeFade), driveMix), before);
            if (eqAudio > 0)
            {
                double e = v;
                for (size_t b = 0; b < size_t(kEqBands); ++b) e = m_audioEqState[c][b].Run(m_eq[b], e);
                v = Mix(v, e, eqAudio);
            }
            if (eqOut) eqOut[ch][i] = float(v);
            y[ch] = v;
        }
        if (channels == 2)
        {
            const double l = y[0], r = y[1];
            y[0] = (l * (1 + width) + r * (1 - width)) * 0.5;
            y[1] = (r * (1 + width) + l * (1 - width)) * 0.5;
        }

        // ---- the detector
        double heard = 0;
        for (int ch = 0; ch < channels; ++ch)
        {
            const size_t c = size_t(ch);
            double band = y[ch], low = 0;
            if (split > 0)
            {
                low = m_lowState[c][1].Run(m_lowPass, m_lowState[c][0].Run(m_lowPass, y[ch])) * split;
                band = Mix(y[ch], m_highState[c][1].Run(m_highPass, m_highState[c][0].Run(m_highPass, y[ch])), split);
            }
            m_band[c][at] = band;
            m_low[c][at] = low;
            if (eqDetector > 0)
            {
                double e = band;
                for (size_t b = 0; b < size_t(kEqBands); ++b) e = m_detectorEqState[c][b].Run(m_eq[b], e);
                band = Mix(band, e, eqDetector);
            }
            heard += band;
        }
        const double slope = (heard - m_detOld) * over;
        m_detOld = heard;
        heard = Mix(heard, slope * 10, m_detTone.Next());
        heard = std::clamp(heard, -kDetectorMax, kDetectorMax);

        const int64_t sample = std::llrint(heard * kDetectorOne);
        m_det[at] = sample;
        m_detSum += sample - m_det[(m_pos - kSlowWindow * over) & m_mask];
        const double slow = double(m_detSum) / kDetectorOne / (kSlowWindow * over);
        const double fast = double(m_det[(m_pos - kSlowWindow / 2 * over) & m_mask]) / kDetectorOne;
        m_slowSquares[at] = std::llrint(slow * slow * kDetectorOne);
        m_fastSquares[at] = std::llrint(fast * fast * kDetectorOne);
        m_fastSum += m_fastSquares[at] - m_fastSquares[(m_pos - kFastRms * over) & m_mask];
        m_slowSum += m_slowSquares[at] - m_slowSquares[(m_pos - kSlowRms * over) & m_mask];

        const double peakOn = m_peak.Next();
        double level = 0;
        if (peakOn < 1)
            level = std::sqrt(double(m_fastSum) / kDetectorOne / (kFastRms * over)) + std::sqrt(double(m_slowSum) / kDetectorOne / (kSlowRms * 2 * over));
        if (peakOn > 0)
        {
            int64_t peak = std::abs(sample);
            for (uint32_t k = 1; k <= 3; ++k) peak = std::max(peak, std::abs(m_det[(m_pos - kPeakStep * k * over) & m_mask]));
            level = Mix(level, double(peak) / kDetectorOne, peakOn);
        }
        if (m_midi < m_midiTarget) m_midi = std::min(m_midi + m_midiUp, 1.0);
        else if (m_midi > m_midiTarget) m_midi = std::max(m_midi - m_midiDown, 0.0);
        const double midi2 = m_midi * m_midi;
        level = level * m_audioMix.Next() + midi2 * midi2 * m_midiMix.Next();
        const double levelDb = level > 1e-6 ? 20 * std::log10(level) : -140.0;
        detPeak = std::max(detPeak, float(level));

        // ---- the gain
        const double wanted = std::pow(10.0, GainDb(levelDb, m_threshold.Next(), 1 / m_slope.Next(), m_knee.Next(), m_range.Next()) / 20);
        if (m_gain < wanted) m_gain = m_target.linear ? std::min(m_gain + 0.2 / m_release, wanted) : m_gain + (wanted - m_gain) / m_release;
        else m_gain = m_target.linear ? std::max(m_gain - 0.2 / m_attack, wanted) : m_gain + (wanted - m_gain) / m_attack;
        const double gain = Mix(m_gain, m_smoothState.Run(m_smoothing, m_gain), m_smooth.Next());
        minGain = std::min(minGain, float(gain));

        // ---- the way out
        const double output = m_output.Next(), dry = m_dry.Next(), limitFade = m_limitFade.Next(), bypass = m_bypass.Next();
        for (int ch = 0; ch < channels; ++ch)
        {
            const size_t c = size_t(ch);
            double v = m_band[c][late] * gain * output + m_low[c][late];
            if (after > 0) v = Mix(v, Mix(v, RunDrive(m_after, ch, v * driveGain, toneOn, afterFade), driveMix), after);
            const double limited = Limit(m_limiter, v);
            v = limitFade < 1 ? Mix(Limit(m_oldLimiter, v), limited, limitFade) : limited;
            v += m_raw[c][late] * dry;
            v = Mix(v, m_raw[c][late], bypass);
            outPeak[ch] = std::max(outPeak[ch], float(std::fabs(v)));
            out[ch][i] = float(v);
        }

        // ---- the history the editor draws: the loudest moment of each step
        if (levelDb > m_historyLevel)
        {
            m_historyLevel = levelDb;
            m_historyGain = gain * output;
        }
        if (++m_historyCount >= historyStep)
        {
            const uint32_t w = m_monitor.written.load(std::memory_order_relaxed);
            auto& moment = m_monitor.history[w % Monitor::kHistory];
            moment.inDb.store(float(m_historyLevel), std::memory_order_relaxed);
            moment.outDb.store(float(m_historyLevel + 20 * std::log10(std::max(m_historyGain, 1e-7))), std::memory_order_relaxed);
            m_monitor.written.store(w + 1, std::memory_order_release);
            m_historyCount = 0;
            m_historyLevel = -140;
            m_historyGain = 1;
        }
    }

    for (size_t ch = 0; ch < 2; ++ch)
    {
        const size_t from = channels == 1 ? 0 : ch;
        RaiseTo(m_monitor.in[ch], inPeak[from]);
        RaiseTo(m_monitor.out[ch], outPeak[from]);
    }
    RaiseTo(m_monitor.detector, detPeak);
    LowerTo(m_monitor.gain, minGain);
}

} // namespace ocomp
