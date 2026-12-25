#pragma once
// The test signals. They are made with integers and sines, so they are the same everywhere; the
// recordings of the original in tests/original were made with them.

#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

using Audio = std::vector<std::vector<float>>; ///< channels

class NoiseSource
{
public:
    double Next() ///< -1 .. 1
    {
        m_state = m_state * 1664525u + 1013904223u;
        return double(int32_t(m_state)) / 2147483648.0;
    }

private:
    uint32_t m_state = 12345;
};

inline Audio MakeSignal(const std::string& name, double sampleRate, double seconds = 2)
{
    const double twoPi = 6.28318530717958647693;
    const size_t n = size_t(sampleRate * seconds);
    Audio a(2, std::vector<float>(n, 0.0f));
    NoiseSource noise;
    for (size_t i = size_t(sampleRate * 0.02); i < n; ++i)
    {
        const double t = double(i) / sampleRate;
        double l = 0, r = 0;
        if (name == "steps") // a sine at sixteen levels
        {
            static const double levels[16] = {-60, -48, -40, -34, -30, -26, -22, -18, -15, -12, -9, -6, -3, 0, -20, -60};
            l = r = std::sin(twoPi * 1000 * t) * std::pow(10.0, levels[size_t(t * 16 / seconds) & 15] / 20);
        }
        else if (name == "jumps") // -30 and -3 dB in turn
        {
            l = std::sin(twoPi * 440 * t) * (int(t * 5) % 2 ? 0.7 : 0.03);
            r = l * 0.8;
        }
        else // "drums": a kick, a snare and a hat, over two quiet tones
        {
            const int beat = int(t * 8);
            const double u = t - beat / 8.0, white = noise.Next(), white2 = noise.Next();
            double x = 0.25 * white * std::exp(-u * 60);
            if (beat % 4 == 0) x += 0.9 * std::sin(twoPi * (50 * u + 8 * (1 - std::exp(-u * 30)))) * std::exp(-u * 9);
            if (beat % 4 == 2) x += (0.9 * white2 + 0.4 * std::sin(twoPi * 190 * u)) * std::exp(-u * 16);
            l = x * 0.9 + 0.1 * std::sin(twoPi * 330 * t);
            r = x * 0.9 + 0.12 * std::sin(twoPi * 110 * t);
        }
        a[0][i] = float(l);
        a[1][i] = float(r);
    }
    return a;
}
