#include "audio_document.h"
#include <cstdio>
#include <iostream>
int wmain(int argc, wchar_t** argv) {
    fwprintf(stderr, L"probe: begin\\n"); fflush(stderr);
    if(argc<3) return 2;
    AudioDocument doc;
    std::wstring error;
    fwprintf(stderr, L"probe: loading\\n"); fflush(stderr);
    if(!LoadAudioWithFFmpeg(argv[1],argv[2],doc,error)){fwprintf(stderr,L"probe: load failed: %ls\\n",error.c_str());return 3;}
    fwprintf(stderr,L"probe: loaded frames=%llu levels=%llu\\n",(unsigned long long)doc.frames(),(unsigned long long)doc.waveformPyramid.size()); fflush(stderr);
    return 0;
}
