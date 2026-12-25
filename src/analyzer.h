#pragma once
// What the audio thread shows the editor for the spectrum: the last samples after the equalizer.

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>

namespace ocomp
{

class Tap
{
public:
    static constexpr uint32_t kSize = 1u << 15; ///< samples kept per channel

    // audio thread
    void Write(const float* const* data, int channels, uint32_t frames)
    {
        const uint32_t w = m_write.load(std::memory_order_relaxed);
        for (int ch = 0; ch < 2; ++ch)
        {
            const float* src = data[std::min(ch, channels - 1)];
            for (uint32_t i = 0; i < frames; ++i) m_data[size_t(ch)][(w + i) & (kSize - 1)].store(src[i], std::memory_order_relaxed);
        }
        m_write.store(w + frames, std::memory_order_release);
    }

    // editor: the last n samples (a sample overwritten meanwhile only blurs one frame of the picture)
    void Read(int channel, float* out, uint32_t n) const
    {
        const uint32_t w = m_write.load(std::memory_order_acquire);
        for (uint32_t i = 0; i < n; ++i) out[i] = m_data[size_t(channel)][(w - n + i) & (kSize - 1)].load(std::memory_order_relaxed);
    }
    uint32_t Written() const { return m_write.load(std::memory_order_acquire); }

private:
    std::array<std::array<std::atomic<float>, kSize>, 2> m_data{};
    std::atomic<uint32_t> m_write{0};
};

} // namespace ocomp
