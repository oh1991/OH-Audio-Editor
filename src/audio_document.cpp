#include "audio_document.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <thread>

namespace {
std::wstring Quote(const std::wstring& value) {
    std::wstring result = L"\"";
    size_t backslashes = 0;
    for (wchar_t c : value) {
        if (c == L'\\') { ++backslashes; continue; }
        if (c == L'\"') {
            result.append(backslashes * 2 + 1, L'\\');
            result += L'\"';
        } else {
            result.append(backslashes, L'\\');
            result += c;
        }
        backslashes = 0;
    }
    result.append(backslashes * 2, L'\\');
    return result + L"\"";
}

bool Report(const AudioProgressCallback& progress, int percent, const wchar_t* status, std::wstring& error) {
    if (!progress || progress(std::clamp(percent, 0, 100), status)) return true;
    error = L"Operación cancelada.";
    return false;
}

struct PipedProcess {
    HANDLE stream = INVALID_HANDLE_VALUE;
    HANDLE errorRead = INVALID_HANDLE_VALUE;
    PROCESS_INFORMATION process{};
    HANDLE job = nullptr;
};

constexpr DWORD kPipedBufferSize = 1u << 20;

std::wstring SystemError(const wchar_t* action, DWORD code = GetLastError()) {
    wchar_t* message = nullptr;
    const DWORD count = FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM |
                                      FORMAT_MESSAGE_IGNORE_INSERTS, nullptr, code, 0,
                                      reinterpret_cast<wchar_t*>(&message), 0, nullptr);
    std::wstring result = action;
    if (count && message) {
        result += L" ";
        result.append(message, count);
        while (!result.empty() && (result.back() == L'\r' || result.back() == L'\n' || result.back() == L' ')) result.pop_back();
        LocalFree(message);
    }
    return result;
}

void CloseIfValid(HANDLE& handle) {
    if (handle && handle != INVALID_HANDLE_VALUE) CloseHandle(handle);
    handle = INVALID_HANDLE_VALUE;
}

void ClosePipedProcess(PipedProcess& child) {
    CloseIfValid(child.stream);
    CloseIfValid(child.errorRead);
    if (child.process.hThread) CloseHandle(child.process.hThread);
    if (child.process.hProcess) CloseHandle(child.process.hProcess);
    if (child.job) CloseHandle(child.job);
    child.process = {};
    child.job = nullptr;
}

void TerminatePipedProcess(PipedProcess& child) {
    if (child.process.hProcess) {
        if (!child.job || !TerminateJobObject(child.job, ERROR_CANCELLED))
            TerminateProcess(child.process.hProcess, ERROR_CANCELLED);
        WaitForSingleObject(child.process.hProcess, 3000);
    }
}

bool StartPipedProcess(const std::wstring& command, bool parentWrites, PipedProcess& child, std::wstring& error) {
    SECURITY_ATTRIBUTES security{sizeof(security), nullptr, TRUE};
    HANDLE pipeRead = INVALID_HANDLE_VALUE, pipeWrite = INVALID_HANDLE_VALUE;
    HANDLE errorPipeRead = INVALID_HANDLE_VALUE, errorPipeWrite = INVALID_HANDLE_VALUE;
    HANDLE nullHandle = INVALID_HANDLE_VALUE;
    if (!CreatePipe(&pipeRead, &pipeWrite, &security, kPipedBufferSize) ||
        !CreatePipe(&errorPipeRead, &errorPipeWrite, &security, kPipedBufferSize)) {
        error = SystemError(L"No se pudo preparar la comunicación con FFmpeg:");
        CloseIfValid(pipeRead); CloseIfValid(pipeWrite); CloseIfValid(errorPipeRead); CloseIfValid(errorPipeWrite);
        return false;
    }
    HANDLE parentStream = parentWrites ? pipeWrite : pipeRead;
    HANDLE childStream = parentWrites ? pipeRead : pipeWrite;
    if (!SetHandleInformation(parentStream, HANDLE_FLAG_INHERIT, 0) ||
        !SetHandleInformation(errorPipeRead, HANDLE_FLAG_INHERIT, 0)) {
        error = SystemError(L"No se pudo preparar la comunicación con FFmpeg:");
        CloseIfValid(pipeRead); CloseIfValid(pipeWrite); CloseIfValid(errorPipeRead); CloseIfValid(errorPipeWrite);
        return false;
    }
    nullHandle = CreateFileW(L"NUL", parentWrites ? GENERIC_WRITE : GENERIC_READ,
                             FILE_SHARE_READ | FILE_SHARE_WRITE, &security, OPEN_EXISTING,
                             FILE_ATTRIBUTE_NORMAL, nullptr);
    if (nullHandle == INVALID_HANDLE_VALUE) {
        error = SystemError(L"No se pudo iniciar FFmpeg:");
        CloseIfValid(pipeRead); CloseIfValid(pipeWrite); CloseIfValid(errorPipeRead); CloseIfValid(errorPipeWrite);
        return false;
    }

    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    startup.dwFlags = STARTF_USESHOWWINDOW | STARTF_USESTDHANDLES;
    startup.wShowWindow = SW_HIDE;
    startup.hStdInput = parentWrites ? childStream : nullHandle;
    startup.hStdOutput = parentWrites ? nullHandle : childStream;
    startup.hStdError = errorPipeWrite;
    std::vector<wchar_t> mutableCommand(command.begin(), command.end());
    mutableCommand.push_back(L'\0');
    PROCESS_INFORMATION process{};
    const BOOL created = CreateProcessW(nullptr, mutableCommand.data(), nullptr, nullptr, TRUE,
                                        CREATE_NO_WINDOW | CREATE_SUSPENDED, nullptr, nullptr, &startup, &process);
    const DWORD createError = created ? ERROR_SUCCESS : GetLastError();
    CloseIfValid(nullHandle);
    CloseIfValid(errorPipeWrite);
    if (!created) {
        error = SystemError(L"No se pudo iniciar FFmpeg:", createError);
        CloseIfValid(pipeRead); CloseIfValid(pipeWrite); CloseIfValid(errorPipeRead);
        return false;
    }

    if (parentWrites) {
        CloseIfValid(pipeRead);
        child.stream = pipeWrite;
        pipeWrite = INVALID_HANDLE_VALUE;
    } else {
        CloseIfValid(pipeWrite);
        child.stream = pipeRead;
        pipeRead = INVALID_HANDLE_VALUE;
    }
    child.errorRead = errorPipeRead;
    child.process = process;
    child.job = CreateJobObjectW(nullptr, nullptr);
    if (child.job) {
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
        limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        if (!SetInformationJobObject(child.job, JobObjectExtendedLimitInformation, &limits, sizeof(limits)) ||
            !AssignProcessToJobObject(child.job, child.process.hProcess)) {
            CloseHandle(child.job);
            child.job = nullptr;
        }
    }
    if (ResumeThread(child.process.hThread) == static_cast<DWORD>(-1)) {
        error = SystemError(L"No se pudo iniciar FFmpeg:");
        TerminateProcess(child.process.hProcess, ERROR_CANCELLED);
        WaitForSingleObject(child.process.hProcess, 3000);
        ClosePipedProcess(child);
        return false;
    }
    return true;
}

std::thread StartErrorReader(HANDLE handle, std::string& text) {
    return std::thread([handle, &text] {
        std::array<char, 4096> buffer{};
        for (;;) {
            DWORD read = 0;
            if (!ReadFile(handle, buffer.data(), static_cast<DWORD>(buffer.size()), &read, nullptr) || read == 0) break;
            constexpr size_t limit = 64u * 1024u;
            if (text.size() < limit) text.append(buffer.data(), std::min<size_t>(read, limit - text.size()));
        }
        CloseHandle(handle);
    });
}

std::wstring WidenProcessError(const std::string& text) {
    if (text.empty()) return {};
    int count = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()), nullptr, 0);
    UINT codePage = CP_UTF8;
    DWORD flags = MB_ERR_INVALID_CHARS;
    if (!count) { codePage = CP_ACP; flags = 0; count = MultiByteToWideChar(codePage, flags, text.data(), static_cast<int>(text.size()), nullptr, 0); }
    std::wstring result(static_cast<size_t>(std::max(0, count)), L'\0');
    if (count) MultiByteToWideChar(codePage, flags, text.data(), static_cast<int>(text.size()), result.data(), count);
    while (!result.empty() && (result.back() == L'\r' || result.back() == L'\n' || result.back() == L' ')) result.pop_back();
    return result;
}

std::wstring ElapsedStatus(const wchar_t* status, ULONGLONG started) {
    const ULONGLONG seconds = (GetTickCount64() - started) / 1000;
    wchar_t elapsed[48]{};
    swprintf_s(elapsed, L"%02llu:%02llu:%02llu transcurridos",
               static_cast<unsigned long long>(seconds / 3600),
               static_cast<unsigned long long>((seconds / 60) % 60),
               static_cast<unsigned long long>(seconds % 60));
    return std::wstring(status) + L"  " + elapsed;
}

std::filesystem::path StagedOutput(const std::filesystem::path& output) {
    const std::wstring filename=output.stem().wstring()+L".ohpart-"+std::to_wstring(GetTickCount64())+output.extension().wstring();
    return output.parent_path()/filename;
}

bool CommitOutput(const std::filesystem::path& staged,const std::filesystem::path& output,std::wstring& error) {
    if(MoveFileExW(staged.c_str(),output.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH))return true;
    error=L"No se pudo reemplazar el archivo de destino.";DeleteFileW(staged.c_str());return false;
}

std::pair<size_t, size_t> Range(const AudioDocument& doc) {
    if (doc.hasSelection()) return {doc.selStart, doc.selEnd};
    return {0, doc.frames()};
}

constexpr int kVoxStep[49] = {16,17,19,21,23,25,28,31,34,37,41,45,50,55,60,66,73,80,88,97,107,118,130,143,157,173,190,209,230,253,279,307,337,371,408,449,494,544,598,658,724,796,876,963,1060,1166,1282,1411,1552};
constexpr int kVoxIndex[8] = {-1,-1,-1,-1,2,4,6,8};

int DecodeVoxNibble(int code, int& predictor, int& index) {
    const int step = kVoxStep[index]; int delta = step >> 3;
    if (code & 4) delta += step; if (code & 2) delta += step >> 1; if (code & 1) delta += step >> 2;
    predictor += (code & 8) ? -delta : delta; predictor = std::clamp(predictor, -2048, 2047);
    index = std::clamp(index + kVoxIndex[code & 7], 0, 48); return predictor << 4;
}

int EncodeVoxNibble(int sample, int& predictor, int& index) {
    sample >>= 4; int diff = sample - predictor, code = 0; if (diff < 0) { code = 8; diff = -diff; }
    const int step = kVoxStep[index]; int delta = step >> 3;
    if (diff >= step) { code |= 4; diff -= step; delta += step; }
    if (diff >= (step >> 1)) { code |= 2; diff -= step >> 1; delta += step >> 1; }
    if (diff >= (step >> 2)) { code |= 1; delta += step >> 2; }
    predictor += (code & 8) ? -delta : delta; predictor = std::clamp(predictor, -2048, 2047);
    index = std::clamp(index + kVoxIndex[code & 7], 0, 48); return code;
}

bool LoadVox(const std::wstring& path, AudioDocument& doc, std::wstring& error, const AudioProgressCallback& progress) {
    std::ifstream in(std::filesystem::path(path), std::ios::binary | std::ios::ate); if (!in) { error=L"No se pudo abrir VOX."; return false; }
    size_t bytes=static_cast<size_t>(in.tellg());in.seekg(0);std::vector<uint8_t> packed(bytes);in.read(reinterpret_cast<char*>(packed.data()),static_cast<std::streamsize>(bytes));
    std::vector<float> mono;mono.reserve(bytes*2);int pred=0,index=0;for(size_t i=0;i<packed.size();++i){uint8_t b=packed[i];mono.push_back(DecodeVoxNibble(b&15,pred,index)/32768.f);mono.push_back(DecodeVoxNibble(b>>4,pred,index)/32768.f);if((i&0x3fff)==0&&!Report(progress,10+static_cast<int>(30.0*i/std::max<size_t>(1,packed.size())),L"Decodificando VOX…",error))return false;}
    const size_t outFrames=mono.size()*6;doc.samples.resize(outFrames*2);for(size_t f=0;f<outFrames;++f){double p=f/6.0;size_t a=std::min((size_t)p,mono.size()-1),b=std::min(a+1,mono.size()-1);float v=mono[a]*(1.f-(float)(p-a))+mono[b]*(float)(p-a);doc.samples[f*2]=doc.samples[f*2+1]=v;if((f&0x3fff)==0&&!Report(progress,40+static_cast<int>(55.0*f/std::max<size_t>(1,outFrames)),L"Convirtiendo VOX…",error))return false;}
    doc.sampleRate=48000;doc.channels=2;doc.path=path;doc.modified=false;doc.clearSelection();doc.undoStack.clear();doc.redoStack.clear();return true;
}

bool SaveVox(const std::wstring& path,const AudioDocument& doc,size_t a,size_t b,const AudioProgressCallback& progress,std::wstring& error) {
    std::ofstream out(std::filesystem::path(path),std::ios::binary);if(!out)return false;int pred=0,index=0;bool low=true;uint8_t packed=0;
    for(size_t f=a;f<b;f+=6){float v=0;for(int c=0;c<doc.channels;++c)v+=doc.samples[f*doc.channels+c];v/=doc.channels;int code=EncodeVoxNibble((int)std::clamp(v*32767.f,-32768.f,32767.f),pred,index);if(low){packed=(uint8_t)code;low=false;}else{packed|=(uint8_t)(code<<4);out.put((char)packed);low=true;}if(((f-a)&0xffff)==0&&!Report(progress,5+static_cast<int>(90.0*(f-a)/std::max<size_t>(1,b-a)),L"Codificando VOX…",error)){out.close();DeleteFileW(path.c_str());return false;}}
    if(!low)out.put((char)packed);return static_cast<bool>(out);
}

bool ReadRssEnclosure(const std::wstring& path, std::wstring& source, std::wstring& error) {
    std::ifstream in(std::filesystem::path(path),std::ios::binary|std::ios::ate);if(!in){error=L"No se pudo abrir el RSS.";return false;}size_t n=(size_t)in.tellg();in.seekg(0);std::vector<char> bytes(n);in.read(bytes.data(),(std::streamsize)n);std::wstring text;
    if(n>=2&&(uint8_t)bytes[0]==0xff&&(uint8_t)bytes[1]==0xfe)text.assign(reinterpret_cast<const wchar_t*>(bytes.data()+2),(n-2)/2);
    else {size_t off=n>=3&&(uint8_t)bytes[0]==0xef&&(uint8_t)bytes[1]==0xbb&&(uint8_t)bytes[2]==0xbf?3:0;int count=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,bytes.data()+off,(int)(n-off),nullptr,0);UINT cp=CP_UTF8;if(!count){cp=1252;count=MultiByteToWideChar(cp,0,bytes.data()+off,(int)(n-off),nullptr,0);}text.resize(count);MultiByteToWideChar(cp,0,bytes.data()+off,(int)(n-off),text.data(),count);}
    size_t tag=text.find(L"<enclosure");if(tag==std::wstring::npos)tag=text.find(L"<media:content");size_t key=tag==std::wstring::npos?std::wstring::npos:text.find(L"url",tag);size_t eq=key==std::wstring::npos?key:text.find(L'=',key);if(eq==std::wstring::npos){error=L"El RSS no contiene un enclosure de audio.";return false;}size_t q=text.find_first_of(L"\"'",eq+1);if(q==std::wstring::npos){error=L"URL inválida en RSS.";return false;}size_t end=text.find(text[q],q+1);if(end==std::wstring::npos){error=L"URL inválida en RSS.";return false;}source=text.substr(q+1,end-q-1);for(size_t p;(p=source.find(L"&amp;"))!=std::wstring::npos;)source.replace(p,5,L"&");
    if(source.find(L"://")==std::wstring::npos)source=(std::filesystem::path(path).parent_path()/source).lexically_normal().wstring();return true;
}

bool DecodeWithFFmpeg(const std::wstring& ffmpeg, const std::wstring& source, std::vector<float>& decoded,
                      std::wstring& error, const AudioProgressCallback& progress, size_t maxFrames = 0) {
    std::vector<char> buffer;
    try {
        buffer.resize(1u << 20);
    } catch (...) {
        error = L"No hay memoria suficiente para decodificar el audio.";
        return false;
    }
    const std::wstring command = Quote(ffmpeg) + L" -hide_banner -loglevel error -y -i " + Quote(source) +
        (maxFrames ? L" -af aresample=48000,atrim=end_sample=" + std::to_wstring(maxFrames) : std::wstring{}) +
        L" -vn -ac 2 -ar 48000 -f f32le pipe:1";
    PipedProcess child;
    if (!StartPipedProcess(command, false, child, error)) return false;

    std::string processError;
    std::thread errorReader;
    try {
        processError.reserve(64u * 1024u);
        errorReader = StartErrorReader(child.errorRead, processError);
        child.errorRead = INVALID_HANDLE_VALUE;
    } catch (...) {
        TerminatePipedProcess(child);
        ClosePipedProcess(child);
        error = L"No se pudo leer la salida de FFmpeg.";
        return false;
    }

    std::array<char, sizeof(float)> remainder{};
    size_t remainderBytes = 0;
    const ULONGLONG started = GetTickCount64();
    ULONGLONG lastReport = 0;
    bool cancelled = false, readFailed = false, allocationFailed = false;
    DWORD exitCode = ERROR_GEN_FAILURE;
    for (;;) {
        DWORD available = 0;
        if (!PeekNamedPipe(child.stream, nullptr, 0, nullptr, &available, nullptr)) {
            const DWORD pipeError = GetLastError();
            if (pipeError == ERROR_BROKEN_PIPE) break;
            readFailed = true;
            break;
        }
        if (available) {
            DWORD received = 0;
            const DWORD request = std::min<DWORD>(available, static_cast<DWORD>(buffer.size()));
            if (!ReadFile(child.stream, buffer.data(), request, &received, nullptr) || received == 0) {
                if (GetLastError() != ERROR_BROKEN_PIPE) readFailed = true;
                break;
            }
            size_t offset = 0;
            try {
                if (remainderBytes) {
                    const size_t need = sizeof(float) - remainderBytes;
                    const size_t take = std::min<size_t>(need, received);
                    std::memcpy(remainder.data() + remainderBytes, buffer.data(), take);
                    remainderBytes += take;
                    offset += take;
                    if (remainderBytes == sizeof(float)) {
                        const size_t oldSize = decoded.size();
                        decoded.resize(oldSize + 1);
                        std::memcpy(decoded.data() + oldSize, remainder.data(), sizeof(float));
                        remainderBytes = 0;
                    }
                }
                if (offset < received) {
                    const size_t completeBytes = (static_cast<size_t>(received) - offset) / sizeof(float) * sizeof(float);
                    if (completeBytes) {
                        const size_t oldSize = decoded.size();
                        decoded.resize(oldSize + completeBytes / sizeof(float));
                        std::memcpy(decoded.data() + oldSize, buffer.data() + offset, completeBytes);
                        offset += completeBytes;
                    }
                    remainderBytes = static_cast<size_t>(received) - offset;
                    if (remainderBytes) std::memcpy(remainder.data(), buffer.data() + offset, remainderBytes);
                }
            } catch (...) {
                allocationFailed = true;
                break;
            }
        } else if (WaitForSingleObject(child.process.hProcess, 0) == WAIT_OBJECT_0) {
            if (!GetExitCodeProcess(child.process.hProcess, &exitCode)) exitCode = ERROR_GEN_FAILURE;
            break;
        }

        const ULONGLONG now = GetTickCount64();
        if (now - lastReport >= 200) {
            const int span = std::max(1, 82 - 5);
            const int pulse = std::min(span - 1, static_cast<int>((now - started) / 120));
            if (!Report(progress, 5 + pulse, ElapsedStatus(L"Decodificando audio…", started).c_str(), error)) {
                cancelled = true;
                break;
            }
            lastReport = now;
        }
        if (!available) WaitForSingleObject(child.process.hProcess, 1);
    }

    if (cancelled || readFailed || allocationFailed) TerminatePipedProcess(child);
    CloseIfValid(child.stream);
    child.stream = INVALID_HANDLE_VALUE;
    WaitForSingleObject(child.process.hProcess, 3000);
    if (!GetExitCodeProcess(child.process.hProcess, &exitCode)) exitCode = ERROR_GEN_FAILURE;
    if (errorReader.joinable()) errorReader.join();
    ClosePipedProcess(child);

    if (cancelled) return false;
    if (allocationFailed) { error = L"No hay memoria suficiente para cargar este audio."; return false; }
    if (readFailed) { error = L"No se pudo leer el audio que FFmpeg estaba decodificando."; return false; }
    if (remainderBytes || decoded.empty() || decoded.size() % 2 != 0) {
        error = L"FFmpeg produjo audio incompleto o vacío.";
        return false;
    }
    if (exitCode != 0) {
        error = WidenProcessError(processError);
        if (error.empty()) error = L"FFmpeg no pudo decodificar el archivo.";
        return false;
    }
    return true;
}

bool EncodeFromMemory(const std::wstring& ffmpeg, const std::wstring& output, const float* samples,
                     size_t byteCount, int sampleRate, int channels, const std::wstring& options,
                     std::wstring& error, const AudioProgressCallback& progress,
                     int progressStart, int progressEnd) {
    const std::wstring command = Quote(ffmpeg) + L" -hide_banner -loglevel error -y -f f32le -ar " +
        std::to_wstring(sampleRate) + L" -ac " + std::to_wstring(channels) + L" -i pipe:0 -vn" +
        options + L" " + Quote(output);
    PipedProcess child;
    if (!StartPipedProcess(command, true, child, error)) return false;

    std::string processError;
    std::thread errorReader;
    try {
        processError.reserve(64u * 1024u);
        errorReader = StartErrorReader(child.errorRead, processError);
        child.errorRead = INVALID_HANDLE_VALUE;
    } catch (...) {
        TerminatePipedProcess(child);
        ClosePipedProcess(child);
        error = L"No se pudo leer la salida de FFmpeg.";
        return false;
    }

    std::atomic<size_t> bytesWritten{0};
    std::atomic<bool> writeFailed{false};
    std::thread writer;
    try {
        writer = std::thread([stream = child.stream, data = reinterpret_cast<const char*>(samples), byteCount,
                              &bytesWritten, &writeFailed] {
            constexpr size_t chunkSize = 1u << 20;
            size_t done = 0;
            while (done < byteCount) {
                const DWORD request = static_cast<DWORD>(std::min(chunkSize, byteCount - done));
                DWORD written = 0;
                if (!WriteFile(stream, data + done, request, &written, nullptr) || written == 0) {
                    writeFailed.store(true, std::memory_order_relaxed);
                    break;
                }
                done += written;
                bytesWritten.store(done, std::memory_order_relaxed);
            }
            CloseHandle(stream);
        });
        child.stream = INVALID_HANDLE_VALUE;
    } catch (...) {
        TerminatePipedProcess(child);
        ClosePipedProcess(child);
        if (errorReader.joinable()) errorReader.join();
        error = L"No se pudo preparar la exportación de audio.";
        return false;
    }

    const ULONGLONG started = GetTickCount64();
    ULONGLONG lastReport = 0;
    bool cancelled = !Report(progress, progressStart, L"Codificando audio…", error), waitFailed = false;
    DWORD exitCode = ERROR_GEN_FAILURE;
    while (!cancelled) {
        const DWORD wait = WaitForSingleObject(child.process.hProcess, 35);
        if (wait == WAIT_OBJECT_0) break;
        if (wait == WAIT_FAILED) { waitFailed = true; break; }

        const ULONGLONG now = GetTickCount64();
        if (now - lastReport >= 200) {
            const size_t done = std::min(byteCount, bytesWritten.load(std::memory_order_relaxed));
            const int span = std::max(1, progressEnd - progressStart - 1);
            const int percent = progressStart + static_cast<int>(span * (static_cast<double>(done) / std::max<size_t>(1, byteCount)));
            const wchar_t* status = done >= byteCount ? L"Finalizando codificación…" : L"Codificando audio…";
            if (!Report(progress, percent, ElapsedStatus(status, started).c_str(), error)) {
                cancelled = true;
                break;
            }
            lastReport = now;
        }
    }

    if (cancelled || waitFailed) TerminatePipedProcess(child);
    if (writer.joinable()) writer.join();
    const size_t written = bytesWritten.load(std::memory_order_relaxed);
    if (!GetExitCodeProcess(child.process.hProcess, &exitCode)) exitCode = ERROR_GEN_FAILURE;
    if (errorReader.joinable()) errorReader.join();
    ClosePipedProcess(child);

    if (cancelled) return false;
    if (waitFailed) { error = L"Se interrumpió la comunicación con FFmpeg."; return false; }
    if (written != byteCount || writeFailed.load(std::memory_order_relaxed)) {
        error = WidenProcessError(processError);
        if (error.empty()) error = L"FFmpeg dejó de recibir el audio antes de completar la exportación.";
        return false;
    }
    if (exitCode != 0) {
        error = WidenProcessError(processError);
        if (error.empty()) error = L"FFmpeg no pudo codificar el archivo.";
        return false;
    }
    return true;
}
}

void AudioDocument::normalizeSelection() {
    const size_t count = frames();
    selStart = std::min(selStart, count);
    selEnd = std::min(selEnd, count);
    if (selStart > selEnd) std::swap(selStart, selEnd);
}

void AudioDocument::clearSelection() { selStart = selEnd = 0; }

void AudioDocument::snapshot() {
    if (undoStack.size() >= 20) undoStack.erase(undoStack.begin());
    undoStack.push_back(samples);
    redoStack.clear();
}

bool AudioDocument::undo() {
    if (undoStack.empty()) return false;
    redoStack.push_back(std::move(samples));
    samples = std::move(undoStack.back());
    undoStack.pop_back();
    invalidateWaveform(); normalizeSelection(); modified = true; return true;
}

bool AudioDocument::redo() {
    if (redoStack.empty()) return false;
    undoStack.push_back(std::move(samples));
    samples = std::move(redoStack.back());
    redoStack.pop_back();
    invalidateWaveform(); normalizeSelection(); modified = true; return true;
}

void AudioDocument::selectAll() { selStart = 0; selEnd = frames(); }

void AudioDocument::copySelection() {
    if (!hasSelection()) return;
    clipboard.assign(samples.begin() + static_cast<ptrdiff_t>(selStart * channels),
                     samples.begin() + static_cast<ptrdiff_t>(selEnd * channels));
}

void AudioDocument::eraseSelection() {
    if (!hasSelection()) return;
    snapshot();
    samples.erase(samples.begin() + static_cast<ptrdiff_t>(selStart * channels),
                  samples.begin() + static_cast<ptrdiff_t>(selEnd * channels));
    invalidateWaveform(); selEnd = selStart; modified = true;
}

void AudioDocument::cutSelection() { copySelection(); eraseSelection(); }

void AudioDocument::paste() {
    if (clipboard.empty()) return;
    snapshot();
    if (hasSelection()) {
        samples.erase(samples.begin() + static_cast<ptrdiff_t>(selStart * channels),
                      samples.begin() + static_cast<ptrdiff_t>(selEnd * channels));
    }
    const size_t at = std::min(selStart * static_cast<size_t>(channels), samples.size());
    samples.insert(samples.begin() + static_cast<ptrdiff_t>(at), clipboard.begin(), clipboard.end());
    invalidateWaveform();
    selStart = at / channels;
    selEnd = selStart + clipboard.size() / channels;
    modified = true;
}

void AudioDocument::applyGain(float gain) {
    auto [a, b] = Range(*this); if (b <= a) return; snapshot();
    for (size_t i = a * channels; i < b * channels; ++i) samples[i] = std::clamp(samples[i] * gain, -1.0f, 1.0f);
    invalidateWaveform(); modified = true;
}

void AudioDocument::normalize() {
    auto [a, b] = Range(*this); if (b <= a) return;
    float peak = 0.0f;
    for (size_t i = a * channels; i < b * channels; ++i) peak = std::max(peak, std::abs(samples[i]));
    if (peak > 0.000001f) applyGain(0.98f / peak);
}

void AudioDocument::reverse() {
    auto [a, b] = Range(*this); if (b <= a) return; snapshot();
    for (size_t left = a, right = b - 1; left < right; ++left, --right)
        for (int c = 0; c < channels; ++c) std::swap(samples[left * channels + c], samples[right * channels + c]);
    invalidateWaveform(); modified = true;
}

void AudioDocument::fade(bool fadeIn) {
    auto [a, b] = Range(*this); if (b <= a) return; snapshot();
    const double length = static_cast<double>(b - a);
    for (size_t f = a; f < b; ++f) {
        const float g = static_cast<float>((fadeIn ? f - a : b - 1 - f) / length);
        for (int c = 0; c < channels; ++c) samples[f * channels + c] *= g;
    }
    invalidateWaveform(); modified = true;
}

void AudioDocument::silenceSelection() {
    normalizeSelection();
    if (!hasSelection()) return;
    snapshot();
    std::fill(samples.begin() + static_cast<ptrdiff_t>(selStart * channels),
              samples.begin() + static_cast<ptrdiff_t>(selEnd * channels), 0.0f);
    invalidateWaveform(); modified = true;
}

void AudioDocument::invalidateWaveform() { waveformPyramid.clear(); }

std::pair<float, float> AudioDocument::waveformRange(size_t startFrame, size_t endFrame) const {
    const size_t count = frames();
    startFrame = std::min(startFrame, count);
    endFrame = std::min(endFrame, count);
    if (endFrame <= startFrame) return {0.0f, 0.0f};

    float minimum = 0.0f, maximum = 0.0f;
    auto includeFrames = [&](size_t first, size_t last) {
        for (size_t frame = first; frame < last; ++frame) {
            float value = 0.0f;
            for (int channel = 0; channel < channels; ++channel)
                value += samples[frame * static_cast<size_t>(channels) + static_cast<size_t>(channel)];
            value /= static_cast<float>(channels);
            minimum = std::min(minimum, value);
            maximum = std::max(maximum, value);
        }
    };

    constexpr size_t blockFrames = 1024;
    if (waveformPyramid.empty() || channels <= 0) {
        includeFrames(startFrame, endFrame);
        return {minimum, maximum};
    }

    const size_t interiorStart = ((startFrame + blockFrames - 1) / blockFrames) * blockFrames;
    const size_t interiorEnd = (endFrame / blockFrames) * blockFrames;
    if (interiorStart >= interiorEnd) {
        includeFrames(startFrame, endFrame);
        return {minimum, maximum};
    }
    includeFrames(startFrame, interiorStart);

    const size_t firstBlock = interiorStart / blockFrames;
    const size_t endBlock = interiorEnd / blockFrames;
    for (size_t block = firstBlock; block < endBlock;) {
        size_t level = 0, span = 1;
        while (level + 1 < waveformPyramid.size() && span <= (endBlock - block) / 2 &&
               block % (span * 2) == 0) {
            span *= 2;
            ++level;
        }
        const AudioWavePeak peak = waveformPyramid[level][block / span];
        minimum = std::min(minimum, peak.minimum);
        maximum = std::max(maximum, peak.maximum);
        block += span;
    }
    includeFrames(interiorEnd, endFrame);
    return {minimum, maximum};
}

bool BuildWaveformPyramid(AudioDocument& doc, const AudioProgressCallback& progress,
                          int progressStart, int progressEnd, const wchar_t* status,
                          std::wstring& error) {
    doc.invalidateWaveform();
    const size_t frameCount = doc.frames();
    if (!frameCount || doc.channels <= 0) return Report(progress, progressEnd, status, error);
    constexpr size_t blockFrames = 1024;
    constexpr size_t reportFrames = 1u << 20;
    try {
        const size_t blockCount = (frameCount + blockFrames - 1) / blockFrames;
        std::vector<AudioWavePeak> first;
        first.reserve(blockCount);
        AudioWavePeak peak{};
        size_t inBlock = 0;
        for (size_t frame = 0; frame < frameCount; ++frame) {
            float value = 0.0f;
            for (int channel = 0; channel < doc.channels; ++channel)
                value += doc.samples[frame * static_cast<size_t>(doc.channels) + static_cast<size_t>(channel)];
            value /= static_cast<float>(doc.channels);
            peak.minimum = std::min(peak.minimum, value);
            peak.maximum = std::max(peak.maximum, value);
            if (++inBlock == blockFrames || frame + 1 == frameCount) {
                first.push_back(peak);
                peak = {};
                inBlock = 0;
            }
            if ((frame + 1) % reportFrames == 0) {
                const int percent = progressStart + static_cast<int>((progressEnd - progressStart) *
                    static_cast<double>(frame + 1) / static_cast<double>(frameCount));
                if (!Report(progress, percent, status, error)) return false;
            }
        }
        doc.waveformPyramid.push_back(std::move(first));
        while (doc.waveformPyramid.back().size() > 1) {
            const auto& previous = doc.waveformPyramid.back();
            std::vector<AudioWavePeak> next;
            next.reserve((previous.size() + 1) / 2);
            for (size_t index = 0; index < previous.size(); index += 2) {
                AudioWavePeak combined = previous[index];
                if (index + 1 < previous.size()) {
                    combined.minimum = std::min(combined.minimum, previous[index + 1].minimum);
                    combined.maximum = std::max(combined.maximum, previous[index + 1].maximum);
                }
                next.push_back(combined);
            }
            doc.waveformPyramid.push_back(std::move(next));
        }
    } catch (...) {
        doc.invalidateWaveform();
        error = L"No hay memoria suficiente para preparar la forma de onda.";
        return false;
    }
    return Report(progress, progressEnd, status, error);
}

bool WriteFloatWavProgress(const std::wstring& path,const float* data,size_t frames,int channels,int sampleRate,
                           const AudioProgressCallback& progress,int progressStart,int progressEnd,
                           const wchar_t* status,std::wstring& error) {
    std::ofstream out(std::filesystem::path(path), std::ios::binary);
    if (!out) return false;
    const uint64_t bytes64 = frames * channels * sizeof(float);
    if (bytes64 > 0xffffffffu - 64) return false;
    const uint32_t bytes = static_cast<uint32_t>(bytes64), riff = bytes + 36, fmtSize = 16;
    const uint16_t format = 3, ch = static_cast<uint16_t>(channels), bits = 32;
    const uint32_t rate = static_cast<uint32_t>(sampleRate), byteRate = rate * ch * 4;
    const uint16_t align = ch * 4;
    out.write("RIFF", 4); out.write(reinterpret_cast<const char*>(&riff), 4); out.write("WAVEfmt ", 8);
    out.write(reinterpret_cast<const char*>(&fmtSize), 4); out.write(reinterpret_cast<const char*>(&format), 2);
    out.write(reinterpret_cast<const char*>(&ch), 2); out.write(reinterpret_cast<const char*>(&rate), 4);
    out.write(reinterpret_cast<const char*>(&byteRate), 4); out.write(reinterpret_cast<const char*>(&align), 2);
    out.write(reinterpret_cast<const char*>(&bits), 2); out.write("data", 4); out.write(reinterpret_cast<const char*>(&bytes), 4);
    const char* source=reinterpret_cast<const char*>(data);constexpr size_t chunk=4u*1024u*1024u;size_t done=0;while(done<bytes){size_t count=std::min(chunk,static_cast<size_t>(bytes)-done);out.write(source+done,static_cast<std::streamsize>(count));done+=count;const int percent=progressStart+static_cast<int>((progressEnd-progressStart)*done/std::max<size_t>(1,bytes));if(!Report(progress,percent,status,error)){out.close();DeleteFileW(path.c_str());return false;}}
    return static_cast<bool>(out);
}

bool WriteFloatWav(const std::wstring& path, const float* data, size_t frames, int channels, int sampleRate) {
    std::wstring error;return WriteFloatWavProgress(path,data,frames,channels,sampleRate,{},0,100,L"Escribiendo WAV…",error);
}

bool LoadAudioWithFFmpeg(const std::wstring& ffmpeg, const std::wstring& input, AudioDocument& doc, std::wstring& error,
                         const AudioProgressCallback& progress) {
    if (!Report(progress, 2, L"Preparando apertura…", error)) return false;
    std::wstring ext = std::filesystem::path(input).extension().wstring();
    std::transform(ext.begin(), ext.end(), ext.begin(), ::towlower);
    if (ext == L".raw") {
        std::ifstream raw(std::filesystem::path(input), std::ios::binary | std::ios::ate);
        if (!raw) { error = L"No se pudo abrir el archivo RAW."; return false; }
        const size_t bytes = static_cast<size_t>(raw.tellg()); raw.seekg(0);
        if (bytes < sizeof(float) * 2 || bytes % (sizeof(float) * 2)) {
            error = L"RAW debe contener PCM float32 little-endian, 48 kHz, estéreo."; return false;
        }
        std::vector<float> decoded;
        try { decoded.resize(bytes / sizeof(float)); }
        catch (...) { error = L"No hay memoria suficiente para cargar este audio."; return false; }
        constexpr size_t chunk=4u*1024u*1024u;size_t done=0;while(done<bytes){size_t count=std::min(chunk,bytes-done);raw.read(reinterpret_cast<char*>(decoded.data())+done,static_cast<std::streamsize>(count));if(!raw){error=L"No se pudo leer el archivo RAW completo.";return false;}done+=count;if(!Report(progress,5+static_cast<int>(83.0*done/std::max<size_t>(1,bytes)),L"Leyendo audio RAW…",error))return false;}
        doc.samples = std::move(decoded); doc.sampleRate = 48000; doc.channels = 2;
        doc.path = input; doc.modified = false; doc.clearSelection(); doc.undoStack.clear(); doc.redoStack.clear();
        if(!BuildWaveformPyramid(doc,progress,88,99,L"Preparando forma de onda…",error))return false;
        return Report(progress,100,L"Audio abierto.",error);
    }
    if (ext == L".vox") {
        if(!LoadVox(input,doc,error,progress))return false;
        if(!BuildWaveformPyramid(doc,progress,95,99,L"Preparando forma de onda…",error))return false;
        return Report(progress,100,L"Audio abierto.",error);
    }
    std::wstring source=input;
    if (ext == L".rss" && !ReadRssEnclosure(input, source, error)) return false;
    std::vector<float> decoded;
    if(!DecodeWithFFmpeg(ffmpeg,source,decoded,error,progress))return false;
    doc.samples = std::move(decoded); doc.sampleRate = 48000; doc.channels = 2; doc.path = input; doc.modified = false;
    doc.clearSelection(); doc.undoStack.clear(); doc.redoStack.clear();
    if(!BuildWaveformPyramid(doc,progress,82,99,L"Preparando forma de onda…",error))return false;
    return Report(progress,100,L"Audio abierto.",error);
}

bool SaveAudioWithFFmpeg(const std::wstring& ffmpeg, const std::wstring& output, const AudioDocument& doc,
                         size_t startFrame, size_t endFrame, std::wstring& error, const AudioProgressCallback& progress,
                         const std::wstring& exportOptions) {
    if (!Report(progress,2,L"Preparando guardado…",error)) return false;
    startFrame = std::min(startFrame, doc.frames()); endFrame = std::min(endFrame, doc.frames());
    if (endFrame <= startFrame) { error = L"La selección está vacía."; return false; }
    std::wstring ext = std::filesystem::path(output).extension().wstring();
    std::transform(ext.begin(), ext.end(), ext.begin(), ::towlower);
    const std::filesystem::path staged=StagedOutput(output);
    if (ext == L".raw") {
        std::ofstream out(staged, std::ios::binary);
        const char* data=reinterpret_cast<const char*>(doc.samples.data()+startFrame*doc.channels);const size_t bytes=(endFrame-startFrame)*doc.channels*sizeof(float);constexpr size_t chunk=4u*1024u*1024u;for(size_t done=0;done<bytes;){size_t count=std::min(chunk,bytes-done);out.write(data+done,static_cast<std::streamsize>(count));done+=count;if(!Report(progress,5+static_cast<int>(90.0*done/std::max<size_t>(1,bytes)),L"Guardando audio RAW…",error)){out.close();DeleteFileW(staged.c_str());return false;}}
        if(!out){error=L"No se pudo escribir el archivo RAW.";out.close();DeleteFileW(staged.c_str());return false;}out.close();if(!Report(progress,99,L"Finalizando guardado…",error)){DeleteFileW(staged.c_str());return false;}if(!CommitOutput(staged,output,error))return false;return Report(progress,100,L"Audio guardado.",error);
    }
    if (ext == L".vox") {
        if (!SaveVox(staged.wstring(), doc, startFrame, endFrame,progress,error)) { if(error.empty())error=L"No se pudo escribir el archivo VOX."; return false; }
        if(!CommitOutput(staged,output,error))return false;return Report(progress,100,L"Audio guardado.",error);
    }
    if (ext == L".rss") {
        std::filesystem::path rss(output), media=rss.parent_path()/(rss.stem().wstring()+L".mp3");
        const std::filesystem::path stagedRss=StagedOutput(rss),stagedMedia=StagedOutput(media);
        if(!SaveAudioWithFFmpeg(ffmpeg,stagedMedia.wstring(),doc,startFrame,endFrame,error,progress,exportOptions))return false;
        std::ofstream xml(stagedRss,std::ios::binary);if(!xml){error=L"No se pudo escribir el RSS.";DeleteFileW(stagedMedia.c_str());return false;}
        std::wstring wideName=media.filename().wstring();int utfBytes=WideCharToMultiByte(CP_UTF8,0,wideName.data(),(int)wideName.size(),nullptr,0,nullptr,nullptr);std::string name(utfBytes,'\0');WideCharToMultiByte(CP_UTF8,0,wideName.data(),(int)wideName.size(),name.data(),utfBytes,nullptr,nullptr);
        std::string body="<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<rss version=\"2.0\"><channel><title>Audio export</title><item><title>Audio</title><enclosure url=\""+name+"\" type=\"audio/mpeg\"/></item></channel></rss>\n";xml.write(body.data(),(std::streamsize)body.size());xml.close();if(!xml){error=L"No se pudo escribir el RSS.";DeleteFileW(stagedRss.c_str());DeleteFileW(stagedMedia.c_str());return false;}if(!CommitOutput(stagedMedia,media,error)){DeleteFileW(stagedRss.c_str());return false;}return CommitOutput(stagedRss,rss,error);
    }
    if (!Report(progress,5,L"Preparando exportación…",error))return false;
    std::wstring opts;
    if (ext == L".mp3") opts = L" -c:a libmp3lame -q:a 2";
    else if (ext == L".m4a" || ext == L".m4b" || ext == L".mp4" || ext == L".aac") opts = L" -c:a aac -b:a 256k";
    else if (ext == L".wma") opts = L" -c:a wmav2 -b:a 192k";
    else if (ext == L".ogg") opts = L" -c:a libvorbis -q:a 6";
    else if (ext == L".opus") opts = L" -c:a libopus -b:a 160k";
    else if (ext == L".flac") opts = L" -c:a flac -compression_level 8";
    else if (ext == L".gsm") opts = L" -ar 8000 -ac 1 -c:a gsm";
    else if (ext == L".amr") opts = L" -ar 8000 -ac 1 -c:a libopencore_amrnb -b:a 12.2k";
    if(!exportOptions.empty()) opts=exportOptions;
    const size_t byteCount = (endFrame - startFrame) * static_cast<size_t>(doc.channels) * sizeof(float);
    const float* source = doc.samples.data() + startFrame * static_cast<size_t>(doc.channels);
    const bool ok = EncodeFromMemory(ffmpeg,staged.wstring(),source,byteCount,doc.sampleRate,doc.channels,opts,error,progress,15,98);
    if (!ok) { DeleteFileW(staged.c_str()); return false; }
    if(!Report(progress,99,L"Finalizando guardado…",error)){DeleteFileW(staged.c_str());return false;}if(!CommitOutput(staged,output,error))return false;return Report(progress,100,L"Audio guardado.",error);
}

bool LoadPauseClip(const std::wstring& ffmpeg, const std::wstring& path, size_t frames,
                   std::vector<float>& clip, std::wstring& error) {
    return frames && DecodeWithFFmpeg(ffmpeg, path, clip, error, {}, frames);
}
