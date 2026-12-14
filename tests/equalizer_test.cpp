#include "equalizer_dsp.h"
#include <array>
#include <cmath>
#include <iostream>

namespace {
constexpr int Rate = 48000;
constexpr double Pi = 3.14159265358979323846;

struct Result { double inputRms{}, outputRms{}, maxError{}; };

Result Run(const std::array<float, EQ_BAND_COUNT>& gains, float master) {
    TenBandEqualizer equalizer;
    equalizer.reset(gains, master, Rate);
    double inputEnergy = 0.0, outputEnergy = 0.0, maxError = 0.0;
    size_t measured = 0;
    for (int frame = 0; frame < Rate * 2; ++frame) {
        const float input = static_cast<float>(0.1 * std::sin(2.0 * Pi * 1000.0 * frame / Rate));
        const float left = equalizer.process(input, 0, master);
        equalizer.process(input, 1, master);
        if (frame >= Rate) {
            inputEnergy += input * input;
            outputEnergy += left * left;
            maxError = std::max(maxError, std::abs(static_cast<double>(left - input)));
            ++measured;
        }
    }
    return {std::sqrt(inputEnergy / measured), std::sqrt(outputEnergy / measured), maxError};
}
}

int main() {
    std::array<float, EQ_BAND_COUNT> flat{};
    auto boost = flat;
    boost[5] = 12.0f;
    const Result flatResult = Run(flat, 1.0f);
    const Result dryResult = Run(boost, 0.0f);
    const Result boostResult = Run(boost, 1.0f);
    const double ratio = boostResult.outputRms / boostResult.inputRms;
    const bool ok = flatResult.maxError < 0.00001 && dryResult.maxError < 0.00001 && ratio > 2.5 && ratio < 5.0;
    std::cout << "flat_error=" << flatResult.maxError << " dry_error=" << dryResult.maxError << " boost_ratio=" << ratio << '\n';
    return ok ? 0 : 1;
}
