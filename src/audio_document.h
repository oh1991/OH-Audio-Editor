#pragma once
#include <windows.h>
#include <string>
#include <vector>
#include <mutex>
#include <functional>
#include <utility>

struct AudioWavePeak {
    float minimum = 0.0f;
    float maximum = 0.0f;
};

struct AudioDocument {
    std::vector<float> samples;
    int sampleRate = 48000;
    int channels = 2;
    std::wstring path;
    bool modified = false;
    size_t selStart = 0;
    size_t selEnd = 0;
    std::vector<float> clipboard;
    std::vector<std::vector<float>> undoStack;
    std::vector<std::vector<float>> redoStack;
    std::vector<std::vector<AudioWavePeak>> waveformPyramid;
    mutable std::mutex mutex;

    size_t frames() const { return channels ? samples.size() / static_cast<size_t>(channels) : 0; }
    void normalizeSelection();
    void clearSelection();
    bool hasSelection() const { return selEnd > selStart; }
    void snapshot();
    bool undo();
    bool redo();
    void selectAll();
    void eraseSelection();
    void copySelection();
    void cutSelection();
    void paste();
    void applyGain(float gain);
    void normalize();
    void reverse();
    void fade(bool in);
    void silenceSelection();
    std::pair<float, float> waveformRange(size_t startFrame, size_t endFrame) const;
    void invalidateWaveform();
};

using AudioProgressCallback = std::function<bool(int, const std::wstring&)>;

bool BuildWaveformPyramid(AudioDocument& doc, const AudioProgressCallback& progress,
                          int progressStart, int progressEnd, const wchar_t* status,
                          std::wstring& error);

bool LoadAudioWithFFmpeg(const std::wstring& ffmpeg, const std::wstring& input, AudioDocument& doc, std::wstring& error,
                         const AudioProgressCallback& progress = {});
bool SaveAudioWithFFmpeg(const std::wstring& ffmpeg, const std::wstring& output, const AudioDocument& doc,
                         size_t startFrame, size_t endFrame, std::wstring& error,
                         const AudioProgressCallback& progress = {}, const std::wstring& exportOptions = {});
bool WriteFloatWav(const std::wstring& path, const float* data, size_t frames, int channels, int sampleRate);
bool LoadPauseClip(const std::wstring&, const std::wstring&, size_t, std::vector<float>&, std::wstring&);
