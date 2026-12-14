#include "audio_document.h"
#include "audio_export_profiles.h"
#include <cmath>
#include <filesystem>
#include <iostream>

int wmain(int argc,wchar_t** argv){
    if(argc!=3)return 2;
    AudioDocument doc;doc.samples.resize(48000*2);
    for(size_t i=0;i<48000;++i){doc.samples[i*2]=.35f*static_cast<float>(std::sin(i*440.0*6.283185307/48000));doc.samples[i*2+1]=.2f*static_cast<float>(std::sin(i*660.0*6.283185307/48000));}
    std::filesystem::create_directories(argv[2]);size_t passed=0;
    for(const wchar_t* ext:{L".wav",L".mp3",L".flac",L".ogg",L".opus",L".m4a",L".m4b",L".mp4",L".aac",L".wma",L".gsm",L".vox",L".raw",L".rss",L".amr"}){
        const auto profiles=AudioExportProfiles(ext);
        for(size_t i=0;i<profiles.size();++i){
            const auto output=std::filesystem::path(argv[2])/(std::wstring(L"profile-")+std::wstring(ext+1)+L"-"+std::to_wstring(i)+ext);std::wstring error;
            if(!SaveAudioWithFFmpeg(argv[1],output.wstring(),doc,0,doc.frames(),error,{},profiles[i].options)){std::wcerr<<ext<<L" profile "<<i<<L": "<<error<<L"\n";return 3;}
            if(!std::filesystem::exists(output)||std::filesystem::file_size(output)==0)return 4;
            ++passed;
        }
    }
    std::wcout<<L"export_profiles_passed="<<passed<<L"\n";return 0;
}
