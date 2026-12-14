#include "audio_engine.h"
#include <cmath>
#include <iostream>
#include <thread>

int wmain() {
    AudioDocument doc;
    doc.samples.resize(48000 * 2);
    for (size_t frame = 0; frame < 48000; ++frame) {
        const float sample = static_cast<float>(0.02 * std::sin(6.283185307179586 * 440.0 * frame / 48000.0));
        doc.samples[frame * 2] = sample;
        doc.samples[frame * 2 + 1] = sample;
    }

    AudioEngine engine;
    engine.fx.echoMix = 0.35f;
    engine.fx.reverbMix = 0.25f;
    engine.fx.eqMaster = 0.75f;
    engine.fx.eqBandDb[5] = 6.0f;
    int failures = 0;
    for (int iteration = 0; iteration < 100; ++iteration) {
        engine.fx.echoBypass = iteration % 3 == 0;
        engine.fx.reverbBypass = iteration % 4 == 0;
        engine.fx.eqBypass = iteration % 5 == 0;
        if (!engine.play(&doc, 0, doc.frames(), nullptr)) {
            ++failures;
            continue;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(40));
        if (engine.position() < 256) ++failures;
        engine.stop();
    }
    if (engine.play(&doc, 0, doc.frames(), nullptr)) {
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
        engine.fx.echoBypass = !engine.fx.echoBypass.load();
        engine.fx.reverbBypass = !engine.fx.reverbBypass.load();
        engine.pause();
        engine.seek(24000, doc.frames());
        if (engine.position() != 24000) ++failures;
        engine.resume();
        std::this_thread::sleep_for(std::chrono::milliseconds(40));
        if (engine.position() <= 24000) ++failures;
        engine.stop();
    } else ++failures;
    std::wcout << L"playback_starts=100 failures=" << failures << L"\n";
    return failures == 0 ? 0 : 1;
}
