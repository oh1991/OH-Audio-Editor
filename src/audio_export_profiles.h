#pragma once
#include <string>
#include <vector>

struct AudioExportProfile {
    std::wstring label;
    std::wstring options;
};

inline std::vector<AudioExportProfile> AudioExportProfiles(const std::wstring& ext) {
    if(ext==L".wav") return {
        {L"PCM 16 bits · 48 000 Hz · estéreo",L" -c:a pcm_s16le -ar 48000 -ac 2"},
        {L"PCM 16 bits · 44 100 Hz · estéreo",L" -c:a pcm_s16le -ar 44100 -ac 2"},
        {L"PCM 24 bits · 48 000 Hz · estéreo",L" -c:a pcm_s24le -ar 48000 -ac 2"},
        {L"Float 32 bits · 48 000 Hz · estéreo",L" -c:a pcm_f32le -ar 48000 -ac 2"},
        {L"PCM 16 bits · 48 000 Hz · mono",L" -c:a pcm_s16le -ar 48000 -ac 1"}};
    if(ext==L".flac") return {
        {L"Sin pérdida · 16 bits · 48 000 Hz · estéreo",L" -c:a flac -compression_level 8 -sample_fmt s16 -ar 48000 -ac 2"},
        {L"Sin pérdida · 24 bits · 48 000 Hz · estéreo",L" -c:a flac -compression_level 8 -sample_fmt s32 -ar 48000 -ac 2"},
        {L"Sin pérdida · 16 bits · 44 100 Hz · estéreo",L" -c:a flac -compression_level 8 -sample_fmt s16 -ar 44100 -ac 2"},
        {L"Sin pérdida · 16 bits · 48 000 Hz · mono",L" -c:a flac -compression_level 8 -sample_fmt s16 -ar 48000 -ac 1"}};
    if(ext==L".raw") return {{L"Float 32 bits LE · 48 000 Hz · estéreo",L""}};
    if(ext==L".vox") return {{L"ADPCM Dialogic · 8 000 Hz · mono",L""}};
    if(ext==L".gsm") return {{L"GSM · 13 kb/s · 8 000 Hz · mono",L" -ar 8000 -ac 1 -c:a gsm"}};
    if(ext==L".amr") return {{L"AMR-NB · 12,2 kb/s · 8 000 Hz · mono",L" -ar 8000 -ac 1 -c:a libopencore_amrnb -b:a 12.2k"}};
    std::wstring codec;
    int standard=256;
    if(ext==L".mp3"||ext==L".rss") {codec=L"libmp3lame";standard=192;}
    else if(ext==L".ogg") {codec=L"libvorbis";standard=192;}
    else if(ext==L".opus") {codec=L"libopus";standard=160;}
    else if(ext==L".wma") {codec=L"wmav2";standard=192;}
    else codec=L"aac";
    std::vector<AudioExportProfile> profiles;
    if(ext==L".mp3"||ext==L".rss") profiles.push_back({L"VBR calidad alta (V2) · 48 000 Hz · estéreo",L" -c:a libmp3lame -q:a 2 -ar 48000 -ac 2"});
    for(int rate:{standard,128,256,320}) {
        if(rate==320&&(ext==L".wma"||ext==L".ogg")) continue;
        const auto bitrate=std::to_wstring(rate);
        if(!profiles.empty()&&profiles.front().label==bitrate+L" kb/s · 48 000 Hz · estéreo") continue;
        profiles.push_back({bitrate+L" kb/s · 48 000 Hz · estéreo",L" -c:a "+codec+L" -b:a "+bitrate+L"k -ar 48000 -ac 2"});
    }
    profiles.push_back({L"64 kb/s · 48 000 Hz · mono",L" -c:a "+codec+L" -b:a 64k -ar 48000 -ac 1"});
    return profiles;
}
