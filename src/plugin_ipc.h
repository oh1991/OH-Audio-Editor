#pragma once

#include <windows.h>
#include <cstdint>
#include <string>

namespace PluginIpc {

constexpr std::uint32_t kMagic = 0x5049484f; // OHIP
constexpr std::uint32_t kVersion = 1;
constexpr std::uint32_t kChannels = 2;
constexpr std::uint32_t kCapacityFrames = 2048;
constexpr UINT kTransportMessage = WM_APP + 0x4A1;
constexpr LPARAM kTransportControl = 1 << 0;
constexpr LPARAM kTransportShift = 1 << 1;
constexpr LPARAM kTransportAlt = 1 << 2;
constexpr LPARAM kTransportRepeat = 1 << 3;

enum State : LONG {
    Launching = 0,
    Ready = 1,
    Editing = 2,
    Applying = 3,
    Completed = 4,
    Cancelled = 5,
    Failed = 6
};

struct SharedBlock {
    std::uint32_t magic;
    std::uint32_t version;
    std::uint32_t capacityFrames;
    std::uint32_t sampleRate;
    volatile LONG state;
    volatile LONG progress;
    volatile LONG requestSequence;
    volatile LONG responseSequence;
    volatile LONG frameCount;
    volatile LONG channels;
    float input[kCapacityFrames * kChannels];
    float output[kCapacityFrames * kChannels];
};

inline std::wstring MappingName(const std::wstring& session) { return L"Local\\OHAudioEditor.Plugin." + session; }
inline std::wstring RequestEventName(const std::wstring& session) { return MappingName(session) + L".Request"; }
inline std::wstring ResponseEventName(const std::wstring& session) { return MappingName(session) + L".Response"; }

}
