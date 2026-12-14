#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>

inline constexpr int EQ_BAND_COUNT = 10;
inline constexpr float EQ_FREQUENCIES[EQ_BAND_COUNT] = {
    31.0f, 62.0f, 125.0f, 250.0f, 500.0f,
    1000.0f, 2000.0f, 4000.0f, 8000.0f, 16000.0f
};

class TenBandEqualizer {
    static constexpr int MaxChannels = 8;
    static constexpr double Pi = 3.14159265358979323846;

    struct Filter {
        double b0 = 1.0, b1 = 0.0, b2 = 0.0, a1 = 0.0, a2 = 0.0;
        std::array<double, MaxChannels> z1{}, z2{};

        float run(float input, int channel) {
            channel = std::clamp(channel, 0, MaxChannels - 1);
            const double output = b0 * input + z1[channel];
            z1[channel] = b1 * input - a1 * output + z2[channel];
            z2[channel] = b2 * input - a2 * output;
            return static_cast<float>(output);
        }

        void clear() { z1.fill(0.0); z2.fill(0.0); }

        void coefficients(double sampleRate, double frequency, double gainDb) {
            frequency = std::clamp(frequency, 20.0, sampleRate * 0.45);
            const double amplitude = std::pow(10.0, gainDb / 40.0);
            const double omega = 2.0 * Pi * frequency / sampleRate;
            const double alpha = std::sin(omega) / (2.0 * 1.05);
            const double cosine = std::cos(omega);
            const double a0 = 1.0 + alpha / amplitude;
            b0 = (1.0 + alpha * amplitude) / a0;
            b1 = (-2.0 * cosine) / a0;
            b2 = (1.0 - alpha * amplitude) / a0;
            a1 = (-2.0 * cosine) / a0;
            a2 = (1.0 - alpha / amplitude) / a0;
        }
    };

    std::array<Filter, EQ_BAND_COUNT> filters_{};
    std::array<double, EQ_BAND_COUNT> currentGain_{};
    double currentMix_ = 1.0;
    double targetMix_ = 1.0;
    double mixStep_ = 0.0;

public:
    void reset(const std::array<float, EQ_BAND_COUNT>& gains, float mix, int sampleRate) {
        currentMix_ = targetMix_ = std::clamp<double>(mix, 0.0, 1.0);
        mixStep_ = 0.0;
        for (int band = 0; band < EQ_BAND_COUNT; ++band) {
            currentGain_[band] = std::clamp<double>(gains[band], -12.0, 12.0);
            filters_[band].coefficients(std::max(1, sampleRate), EQ_FREQUENCIES[band], currentGain_[band]);
            filters_[band].clear();
        }
    }

    void prepare(const std::array<float, EQ_BAND_COUNT>& gains, float mix, int sampleRate, size_t frames, bool smooth) {
        targetMix_ = std::clamp<double>(mix, 0.0, 1.0);
        mixStep_ = frames ? (targetMix_ - currentMix_) / static_cast<double>(frames) : 0.0;
        for (int band = 0; band < EQ_BAND_COUNT; ++band) {
            const double target = std::clamp<double>(gains[band], -12.0, 12.0);
            currentGain_[band] = smooth ? currentGain_[band] + (target - currentGain_[band]) * 0.45 : target;
            filters_[band].coefficients(std::max(1, sampleRate), EQ_FREQUENCIES[band], currentGain_[band]);
        }
    }

    float nextMix() {
        currentMix_ = std::clamp(currentMix_ + mixStep_, 0.0, 1.0);
        return static_cast<float>(currentMix_);
    }

    void finishBlock() { currentMix_ = targetMix_; }

    float process(float input, int channel, float wet) {
        float filtered = input;
        for (auto& filter : filters_) filtered = filter.run(filtered, channel);
        wet = std::clamp(wet, 0.0f, 1.0f);
        return input * (1.0f - wet) + filtered * wet;
    }
};
