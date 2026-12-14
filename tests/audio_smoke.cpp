#include "audio_document.h"
#include <filesystem>
#include <fstream>
#include <iostream>

int wmain(int argc, wchar_t** argv) {
    if (argc < 4) {
        std::wcerr << L"usage: audio_smoke ffmpeg input output\n";
        return 2;
    }
    AudioDocument muteTest;
    muteTest.channels=2;muteTest.samples={.1f,.2f,.3f,.4f,.5f,.6f,.7f,.8f};muteTest.selStart=1;muteTest.selEnd=3;
    muteTest.silenceSelection();
    if(muteTest.samples[0]!=.1f||muteTest.samples[1]!=.2f||muteTest.samples[2]!=0||muteTest.samples[3]!=0||muteTest.samples[4]!=0||muteTest.samples[5]!=0||muteTest.samples[6]!=.7f||muteTest.samples[7]!=.8f||!muteTest.modified)return 7;
    if(!muteTest.undo()||muteTest.samples[2]!=.3f||muteTest.samples[5]!=.6f)return 8;
    AudioDocument doc;
    std::wstring error;
    if (!LoadAudioWithFFmpeg(argv[1], argv[2], doc, error)) {
        std::wcerr << L"load: " << error << L"\n";
        return 3;
    }
    if (doc.frames() == 0 || doc.channels != 2 || doc.sampleRate != 48000) return 4;
    doc.selStart = doc.frames() / 4;
    doc.selEnd = doc.frames() * 3 / 4;
    std::filesystem::path cancelledPath=std::filesystem::path(argv[3]).wstring()+L".cancel.flac";
    {std::ofstream sentinel(cancelledPath,std::ios::binary|std::ios::trunc);sentinel<<"original";}
    int lastProgress=-1;
    const bool unexpectedlySaved=SaveAudioWithFFmpeg(argv[1],cancelledPath.wstring(),doc,doc.selStart,doc.selEnd,error,
        [&](int progress,const std::wstring& status){if(progress<lastProgress)std::terminate();lastProgress=progress;return status!=L"Codificando audio…";});
    std::ifstream sentinel(cancelledPath,std::ios::binary);std::string preserved((std::istreambuf_iterator<char>(sentinel)),{});
    if(unexpectedlySaved||error!=L"Operación cancelada."||preserved!="original")return 6;
    sentinel.close();
    DeleteFileW(cancelledPath.c_str());
    error.clear();
    if (!SaveAudioWithFFmpeg(argv[1], argv[3], doc, doc.selStart, doc.selEnd, error)) {
        std::wcerr << L"save: " << error << L"\n";
        return 5;
    }
    std::wcout << L"ok frames=" << doc.frames() << L" selection=" << doc.selEnd - doc.selStart << L"\n";
    return 0;
}
