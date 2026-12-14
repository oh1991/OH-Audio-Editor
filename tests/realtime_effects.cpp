#include "SoundTouch.h"
#include "sample_rate_dsp.h"
#include <algorithm>
#include <cmath>
#include <iostream>
#include <vector>

namespace {
constexpr unsigned kRate = 48000;
constexpr double kPi = 3.14159265358979323846;

std::vector<float> Process(float tempo, float pitch, float rate = 1.0f) {
    soundtouch::SoundTouch processor;
    processor.setSampleRate(kRate);
    processor.setChannels(2);
    processor.setTempo(tempo);
    processor.setPitchSemiTones(pitch);
    processor.setRate(rate);
    processor.setSetting(SETTING_USE_QUICKSEEK, 1);
    processor.setSetting(SETTING_SEQUENCE_MS, 24);
    processor.setSetting(SETTING_SEEKWINDOW_MS, 10);
    processor.setSetting(SETTING_OVERLAP_MS, 6);

    std::vector<float> input(kRate * 2 * 2);
    for (unsigned frame = 0; frame < kRate * 2; ++frame) {
        const float sample = static_cast<float>(0.4 * std::sin(2.0 * kPi * 440.0 * frame / kRate));
        input[frame * 2] = input[frame * 2 + 1] = sample;
    }
    processor.putSamples(input.data(), kRate * 2);
    processor.flush();
    std::vector<float> output;
    std::vector<float> chunk(4096 * 2);
    for (;;) {
        const unsigned received = processor.receiveSamples(chunk.data(), 4096);
        if (!received) break;
        output.insert(output.end(), chunk.begin(), chunk.begin() + static_cast<ptrdiff_t>(received * 2));
    }
    return output;
}

double EstimateFrequency(const std::vector<float>& samples) {
    const size_t frames = samples.size() / 2;
    const size_t begin = std::min<size_t>(kRate / 4, frames);
    const size_t end = frames > kRate / 4 ? frames - kRate / 4 : frames;
    size_t crossings = 0;
    for (size_t frame = begin + 1; frame < end; ++frame)
        if (samples[(frame - 1) * 2] <= 0.0f && samples[frame * 2] > 0.0f) ++crossings;
    return end > begin ? crossings * static_cast<double>(kRate) / (end - begin) : 0.0;
}
}

int main() {
    const auto speedOnly = Process(2.0f, 0.0f);
    const auto pitchOnly = Process(1.0f, 12.0f);
    const auto playbackRateOnly = Process(1.0f, 0.0f, 2.0f);
    const double speedSeconds = speedOnly.size() / 2.0 / kRate;
    const double pitchSeconds = pitchOnly.size() / 2.0 / kRate;
    const double speedHz = EstimateFrequency(speedOnly);
    const double pitchHz = EstimateFrequency(pitchOnly);
    const double playbackRateSeconds = playbackRateOnly.size() / 2.0 / kRate;
    const double playbackRateHz = EstimateFrequency(playbackRateOnly);
    const std::vector<float> resampleInput{0.0f,0.0f,1.0f,1.0f,-1.0f,-1.0f,0.5f,0.5f};
    const float identity = SampleRateDsp::VirtualResample(resampleInput.data(),4,2,0,2.0,48000.0f);
    const float reduced = SampleRateDsp::VirtualResample(resampleInput.data(),4,2,0,2.0,8000.0f);
    const bool ok = speedSeconds > 0.90 && speedSeconds < 1.10 &&
                    pitchSeconds > 1.90 && pitchSeconds < 2.10 &&
                    speedHz > 410.0 && speedHz < 470.0 &&
                    pitchHz > 820.0 && pitchHz < 940.0 &&
                    playbackRateSeconds > 0.90 && playbackRateSeconds < 1.10 &&
                    playbackRateHz > 820.0 && playbackRateHz < 940.0 &&
                    std::abs(identity + 1.0f) < 0.001f && std::abs(reduced-identity) > 0.1f;
    std::cout << "speed_seconds=" << speedSeconds << " speed_hz=" << speedHz
              << " pitch_seconds=" << pitchSeconds << " pitch_hz=" << pitchHz
              << " playback_rate_seconds=" << playbackRateSeconds
              << " playback_rate_hz=" << playbackRateHz << '\n';
    return ok ? 0 : 1;
}
