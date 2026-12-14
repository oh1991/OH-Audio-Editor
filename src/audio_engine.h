#pragma once
#include "audio_document.h"
#include "studio_effects.h"
#include <windows.h>
#include <array>
#include <atomic>
#include <memory>
#include <string>

struct RealtimeEffects {
    Studio::Settings studio;
    std::atomic<bool> generalBypass{false};
    std::atomic<bool> eqBypass{false};
    std::atomic<bool> echoBypass{false};
    std::atomic<bool> reverbBypass{false};
    std::atomic<float> gain{1.0f};
    std::atomic<float> eqMaster{1.0f};
    std::array<std::atomic<float>, 10> eqBandDb{};
    std::atomic<float> speed{1.0f};
    std::atomic<float> pitch{0.0f};
    std::atomic<float> resampleRateHz{48000.0f};
    std::atomic<float> playbackRateHz{48000.0f};
    std::atomic<float> echoDelayMs{250.0f};
    std::atomic<float> echoFeedback{0.35f};
    std::atomic<float> echoMix{0.0f};
    std::atomic<float> reverbRoom{0.60f};
    std::atomic<float> reverbDamping{0.40f};
    std::atomic<float> reverbMix{0.0f};
};

class AudioEngine {
public:
    AudioEngine();
    ~AudioEngine();
    bool play(AudioDocument* document, size_t start, size_t end, HWND notify);
    void stop();
    void pause();
    void resume();
    void seek(size_t position, size_t end);
    bool attachPluginPreview(const std::wstring& sessionName);
    void detachPluginPreview(const std::wstring& sessionName = {});
    bool pluginPreviewActive() const;
    bool isPlaying() const { return playing_; }
    bool isPaused() const { return paused_; }
    size_t position() const { return static_cast<size_t>(position_.load()); }
    RealtimeEffects fx;
    // Called only by the low-latency device callback.
    void render(float* output, unsigned int frames);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
    AudioDocument* doc_ = nullptr;
    HWND notify_ = nullptr;
    std::atomic<bool> playing_{false};
    std::atomic<bool> paused_{false};
    std::atomic<double> position_{0};
    size_t end_ = 0;
};
