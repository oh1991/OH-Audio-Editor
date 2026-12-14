#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>

namespace SampleRateDsp {

inline float LinearSample(const float* samples, std::size_t frames, int channels,
                          int channel, double position) {
    if (!samples || frames == 0 || channels <= 0) return 0.0f;
    position = std::clamp(position, 0.0, static_cast<double>(frames - 1));
    const std::size_t left = static_cast<std::size_t>(position);
    const std::size_t right = std::min(left + 1, frames - 1);
    const float fraction = static_cast<float>(position - static_cast<double>(left));
    const float a = samples[left * static_cast<std::size_t>(channels) + channel];
    const float b = samples[right * static_cast<std::size_t>(channels) + channel];
    return a + (b - a) * fraction;
}

// Preview a target sampling rate while retaining the editor's 48 kHz timeline.
// The signal is sampled on the requested grid and linearly reconstructed at the
// output grid, so duration and pitch remain unchanged.
inline float VirtualResample(const float* samples, std::size_t frames, int channels,
                             int channel, double position, float targetRate,
                             float timelineRate = 48000.0f) {
    targetRate = std::clamp(targetRate, 8000.0f, 96000.0f);
    if (std::abs(targetRate - timelineRate) < 0.5f)
        return LinearSample(samples, frames, channels, channel, position);

    const double step = static_cast<double>(timelineRate) / targetRate;
    const double left = std::floor(position / step + 1.0e-9) * step;
    const double right = left + step;
    const float fraction = static_cast<float>(std::clamp((position - left) / step, 0.0, 1.0));
    const float a = LinearSample(samples, frames, channels, channel, left);
    const float b = LinearSample(samples, frames, channels, channel, right);
    return a + (b - a) * fraction;
}

} // namespace SampleRateDsp
