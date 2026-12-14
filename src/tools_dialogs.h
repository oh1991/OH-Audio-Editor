#pragma once

#include <windows.h>
#include <functional>
#include <string>
#include "audio_document.h"

struct ToolDialogsContext {
    HWND owner{};
    HINSTANCE instance{};
    HFONT font{};
    std::wstring ffmpeg;
    std::wstring pluginWorker;
    std::wstring ini;
    AudioDocument* document{};
    std::function<void()> stopPlayback;
    std::function<void()> documentChanged;
    std::function<bool(const std::wstring&)> attachPluginPreview;
    std::function<void(const std::wstring&)> detachPluginPreview;
    std::function<bool(MSG&)> translateAccelerator;
    std::function<int(const wchar_t*,const wchar_t*,bool)> alert;
    std::function<bool(const wchar_t*,RECT&,int,int)> loadGeometry;
    std::function<void(const wchar_t*,HWND)> saveGeometry;
    std::function<bool(const wchar_t*)> geometryMaximized;
};

void ShowBatchConversionDialog(const ToolDialogsContext& context);
void ShowMetadataDialog(const ToolDialogsContext& context);
void ShowPluginManagerDialog(const ToolDialogsContext& context);
