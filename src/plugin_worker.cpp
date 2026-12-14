#include <windows.h>
#include <objbase.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cwctype>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

#include "plugin_ipc.h"
#include "app_commands.h"
#include "resource.h"

#include "pluginterfaces/vst/ivstaudioprocessor.h"
#include "pluginterfaces/vst/ivstcomponent.h"
#include "pluginterfaces/vst/ivsteditcontroller.h"
#include "pluginterfaces/vst/ivstprocesscontext.h"
#include "pluginterfaces/gui/iplugview.h"
#include "pluginterfaces/vst/vsttypes.h"
#include "public.sdk/source/vst/hosting/hostclasses.h"
#include "public.sdk/source/vst/hosting/module.h"
#include "public.sdk/source/vst/hosting/plugprovider.h"
#include "public.sdk/source/vst/hosting/processdata.h"

namespace {

HICON WorkerIcon(int size=0){return static_cast<HICON>(LoadImageW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(IDI_APP),IMAGE_ICON,size,size,size?0:LR_DEFAULTSIZE));}

std::wstring editorGeometryName;
std::wstring GeometryName(const std::wstring& path){uint64_t hash=1469598103934665603ULL;for(wchar_t c:path){hash^=static_cast<uint64_t>(towlower(c));hash*=1099511628211ULL;}wchar_t value[32];swprintf_s(value,L"%016llX",hash);return value;}
bool LoadEditorGeometry(RECT& rect){HKEY key{};if(RegOpenKeyExW(HKEY_CURRENT_USER,L"Software\\OH Audio Editor\\PluginWindows",0,KEY_QUERY_VALUE,&key)!=ERROR_SUCCESS)return false;wchar_t value[128]{};DWORD type=0,bytes=sizeof(value);LONG result=RegQueryValueExW(key,editorGeometryName.c_str(),nullptr,&type,reinterpret_cast<BYTE*>(value),&bytes);RegCloseKey(key);long l=0,t=0,r=0,b=0;if(result!=ERROR_SUCCESS||type!=REG_SZ||swscanf_s(value,L"%ld,%ld,%ld,%ld",&l,&t,&r,&b)!=4||r-l<160||b-t<80)return false;rect={l,t,r,b};return MonitorFromRect(&rect,MONITOR_DEFAULTTONULL)!=nullptr;}
void SaveEditorGeometry(HWND window){if(!window||!IsWindow(window)||editorGeometryName.empty())return;RECT rect{};if(!GetWindowRect(window,&rect))return;wchar_t value[128];swprintf_s(value,L"%ld,%ld,%ld,%ld",rect.left,rect.top,rect.right,rect.bottom);HKEY key{};DWORD disposition=0;if(RegCreateKeyExW(HKEY_CURRENT_USER,L"Software\\OH Audio Editor\\PluginWindows",0,nullptr,REG_OPTION_NON_VOLATILE,KEY_SET_VALUE,nullptr,&key,&disposition)==ERROR_SUCCESS){RegSetValueExW(key,editorGeometryName.c_str(),0,REG_SZ,reinterpret_cast<const BYTE*>(value),static_cast<DWORD>((wcslen(value)+1)*sizeof(wchar_t)));RegCloseKey(key);}}

std::string Utf8(const std::wstring& text) {
    if (text.empty()) return {};
    const int count=WideCharToMultiByte(CP_UTF8,0,text.c_str(),static_cast<int>(text.size()),nullptr,0,nullptr,nullptr);
    std::string value(static_cast<size_t>(count),'\0');
    WideCharToMultiByte(CP_UTF8,0,text.c_str(),static_cast<int>(text.size()),value.data(),count,nullptr,nullptr);
    return value;
}

std::string SafeValue(std::string value) {
    for(char& c:value) if(c=='\r'||c=='\n'||c=='\t') c=' ';
    return value;
}

bool WriteText(const std::wstring& path,const std::vector<std::pair<std::string,std::string>>& values) {
    std::ofstream out(std::filesystem::path(path),std::ios::binary|std::ios::trunc);
    if(!out)return false;
    for(const auto& [key,value]:values)out<<key<<'='<<SafeValue(value)<<'\n';
    return static_cast<bool>(out);
}

#pragma pack(push,1)
struct RawHeader {
    char magic[8];
    uint32_t version;
    uint32_t sampleRate;
    uint32_t channels;
    uint64_t frames;
};
#pragma pack(pop)

bool ReadRaw(const std::wstring& path,RawHeader& header,std::vector<float>& samples) {
    std::ifstream in(std::filesystem::path(path),std::ios::binary);
    if(!in)return false;
    in.read(reinterpret_cast<char*>(&header),sizeof(header));
    if(!in||memcmp(header.magic,"OHAUDRAW",8)!=0||header.version!=1||header.channels<1||header.channels>32||header.sampleRate<1000||header.sampleRate>768000)return false;
    if(header.frames>UINT64_MAX/header.channels||header.frames*header.channels>static_cast<uint64_t>(SIZE_MAX/sizeof(float)))return false;
    samples.resize(static_cast<size_t>(header.frames*header.channels));
    in.read(reinterpret_cast<char*>(samples.data()),static_cast<std::streamsize>(samples.size()*sizeof(float)));
    return static_cast<bool>(in);
}

bool WriteRaw(const std::wstring& path,const RawHeader& header,const std::vector<float>& samples) {
    std::ofstream out(std::filesystem::path(path),std::ios::binary|std::ios::trunc);
    if(!out)return false;
    out.write(reinterpret_cast<const char*>(&header),sizeof(header));
    out.write(reinterpret_cast<const char*>(samples.data()),static_cast<std::streamsize>(samples.size()*sizeof(float)));
    return static_cast<bool>(out);
}

using VstInt32=int32_t;
using VstIntPtr=intptr_t;
struct AEffect;
using AudioMasterCallback=VstIntPtr(__cdecl*)(AEffect*,VstInt32,VstInt32,VstIntPtr,void*,float);
using AEffectDispatcherProc=VstIntPtr(__cdecl*)(AEffect*,VstInt32,VstInt32,VstIntPtr,void*,float);
using AEffectProcessProc=void(__cdecl*)(AEffect*,float**,float**,VstInt32);
using AEffectSetParameterProc=void(__cdecl*)(AEffect*,VstInt32,float);
using AEffectGetParameterProc=float(__cdecl*)(AEffect*,VstInt32);
struct AEffect {
    VstInt32 magic;
    AEffectDispatcherProc dispatcher;
    AEffectProcessProc process;
    AEffectSetParameterProc setParameter;
    AEffectGetParameterProc getParameter;
    VstInt32 numPrograms,numParams,numInputs,numOutputs;
    VstInt32 flags;
    void* resvd1,*resvd2;
    VstInt32 initialDelay,realQualities,offQualities;
    float ioRatio;
    void* object,*user;
    VstInt32 uniqueID,version;
    AEffectProcessProc processReplacing,processDoubleReplacing;
    char future[56];
};
using VstMainProc=AEffect*(__cdecl*)(AudioMasterCallback);
constexpr VstInt32 kEffectMagic=0x56737450;
constexpr VstInt32 effOpen=0,effClose=1,effSetSampleRate=10,effSetBlockSize=11,effMainsChanged=12,effEditGetRect=13,effEditOpen=14,effEditClose=15,effEditIdle=19,effGetEffectName=45,effGetVendorString=47,effGetProductString=48;
constexpr VstInt32 audioMasterVersion=1,audioMasterIdle=3,audioMasterSizeWindow=15,audioMasterGetSampleRate=16,audioMasterGetBlockSize=17,audioMasterGetVendorString=32,audioMasterGetProductString=33,audioMasterGetVendorVersion=34,audioMasterCanDo=37,audioMasterUpdateDisplay=42;
constexpr int kSessionApply=7001,kSessionCancel=7002,kSessionFooter=48,kSessionResizeGrip=22,kSessionMinimumClientWidth=240;
constexpr UINT kVst2ResizeMessage=WM_APP+20;
double vst2Rate=48000.;VstInt32 vst2Block=512;
HWND vst2EditorWindow{};AEffect* vst2EditorEffect{};
volatile LONG sessionAction=0;
HWND sessionPluginContainer{};
HWND sessionMainWindow{};
bool vst2SessionEditorActive=false;

void LayoutSessionEditor(HWND window){
    RECT client{};GetClientRect(window,&client);
    const int width=std::max(1L,client.right-client.left);
    const int height=std::max(1L,client.bottom-client.top);
    const int pluginHeight=std::max(1,height-kSessionFooter);
    const int rightMargin=(GetWindowLongPtrW(window,GWL_STYLE)&WS_THICKFRAME)?kSessionResizeGrip+8:12;
    if(sessionPluginContainer)SetWindowPos(sessionPluginContainer,HWND_BOTTOM,0,0,width,pluginHeight,SWP_NOACTIVATE);
    if(HWND apply=GetDlgItem(window,kSessionApply))SetWindowPos(apply,HWND_TOP,std::max(12,width-rightMargin-196),pluginHeight+8,94,32,SWP_NOACTIVATE);
    if(HWND cancel=GetDlgItem(window,kSessionCancel))SetWindowPos(cancel,HWND_TOP,std::max(12,width-rightMargin-94),pluginHeight+8,94,32,SWP_NOACTIVATE);
    RECT footer{0,pluginHeight,width,height};InvalidateRect(window,&footer,TRUE);
}

void ResizeVst2EmbeddedEditor(){
    if(!sessionPluginContainer||!IsWindow(sessionPluginContainer))return;
    RECT client{};GetClientRect(sessionPluginContainer,&client);
    HWND largest{};long long largestArea=0;
    for(HWND child=GetWindow(sessionPluginContainer,GW_CHILD);child;child=GetWindow(child,GW_HWNDNEXT)){
        RECT rect{};if(!GetWindowRect(child,&rect))continue;
        const long long area=static_cast<long long>(std::max<LONG>(0,rect.right-rect.left))*std::max<LONG>(0,rect.bottom-rect.top);
        if(area>largestArea){largest=child;largestArea=area;}
    }
    if(largest)SetWindowPos(largest,nullptr,0,0,std::max<LONG>(1,client.right-client.left),std::max<LONG>(1,client.bottom-client.top),SWP_NOACTIVATE|SWP_NOZORDER);
    else SendMessageW(sessionPluginContainer,WM_SIZE,SIZE_RESTORED,MAKELPARAM(std::max<LONG>(1,client.right-client.left),std::max<LONG>(1,client.bottom-client.top)));
}

void PaintSessionResizeGrip(HWND window){
    PAINTSTRUCT paint{};HDC dc=BeginPaint(window,&paint);RECT client{};GetClientRect(window,&client);
    if(GetWindowLongPtrW(window,GWL_STYLE)&WS_THICKFRAME){
        HPEN pen=CreatePen(PS_SOLID,1,RGB(125,130,140));HGDIOBJ oldPen=SelectObject(dc,pen);
        for(int offset=5;offset<=17;offset+=4){MoveToEx(dc,client.right-offset,client.bottom-3,nullptr);LineTo(dc,client.right-3,client.bottom-offset);}
        SelectObject(dc,oldPen);DeleteObject(pen);
    }
    EndPaint(window,&paint);
}

LRESULT SessionResizeHitTest(HWND window,LPARAM position){
    const LRESULT nativeHit=DefWindowProcW(window,WM_NCHITTEST,0,position);
    if(nativeHit!=HTCLIENT||(GetWindowLongPtrW(window,GWL_STYLE)&WS_THICKFRAME)==0)return nativeHit;
    POINT point{static_cast<short>(LOWORD(position)),static_cast<short>(HIWORD(position))};ScreenToClient(window,&point);RECT client{};GetClientRect(window,&client);
    return point.x>=client.right-kSessionResizeGrip&&point.y>=client.bottom-kSessionResizeGrip?HTBOTTOMRIGHT:nativeHit;
}

void SetSessionMinimumTrackSize(HWND window,MINMAXINFO* limits){
    if(!limits)return;RECT minimum{0,0,kSessionMinimumClientWidth,kSessionFooter+120};
    AdjustWindowRectEx(&minimum,static_cast<DWORD>(GetWindowLongPtrW(window,GWL_STYLE)),GetMenu(window)!=nullptr,static_cast<DWORD>(GetWindowLongPtrW(window,GWL_EXSTYLE)));
    limits->ptMinTrackSize.x=std::max<LONG>(limits->ptMinTrackSize.x,minimum.right-minimum.left);
    limits->ptMinTrackSize.y=std::max<LONG>(limits->ptMinTrackSize.y,minimum.bottom-minimum.top);
}

bool ResizeVst2EditorHost(HWND window,int pluginWidth,int pluginHeight){
    if(!window||!IsWindow(window))return false;
    pluginWidth=std::clamp(pluginWidth,240,2400);
    pluginHeight=std::clamp(pluginHeight,120,1400);
    const DWORD style=static_cast<DWORD>(GetWindowLongPtrW(window,GWL_STYLE));
    const DWORD exStyle=static_cast<DWORD>(GetWindowLongPtrW(window,GWL_EXSTYLE));
    RECT outer{0,0,pluginWidth,pluginHeight+(vst2SessionEditorActive?kSessionFooter:0)};
    if(!AdjustWindowRectEx(&outer,style,GetMenu(window)!=nullptr,exStyle))return false;
    return SetWindowPos(window,nullptr,0,0,outer.right-outer.left,outer.bottom-outer.top,SWP_NOMOVE|SWP_NOZORDER|SWP_NOACTIVATE)!=FALSE;
}

VstIntPtr __cdecl AudioMaster(AEffect*,VstInt32 opcode,VstInt32 index,VstIntPtr value,void* ptr,float) {
    switch(opcode){
    case audioMasterVersion:return 2400;
    case audioMasterGetSampleRate:return static_cast<VstIntPtr>(vst2Rate);
    case audioMasterGetBlockSize:return vst2Block;
    case audioMasterSizeWindow:
        if(index>0&&value>0&&vst2EditorWindow&&IsWindow(vst2EditorWindow)){
            const WPARAM requestedWidth=static_cast<WPARAM>(index);
            const LPARAM requestedHeight=static_cast<LPARAM>(std::min<VstIntPtr>(value,INT_MAX));
            DWORD windowThread=GetWindowThreadProcessId(vst2EditorWindow,nullptr);
            if(windowThread==GetCurrentThreadId())SendMessageW(vst2EditorWindow,kVst2ResizeMessage,requestedWidth,requestedHeight);
            else PostMessageW(vst2EditorWindow,kVst2ResizeMessage,requestedWidth,requestedHeight);
            return 1;
        }
        return 0;
    case audioMasterGetVendorVersion:return 1100;
    case audioMasterGetVendorString:if(ptr){strcpy_s(static_cast<char*>(ptr),64,"OH Audio Editor");return 1;}return 0;
    case audioMasterGetProductString:if(ptr){strcpy_s(static_cast<char*>(ptr),64,"OH Audio Editor");return 1;}return 0;
    case audioMasterCanDo:if(ptr){const char* s=static_cast<const char*>(ptr);return strcmp(s,"sizeWindow")==0||strcmp(s,"sendVstTimeInfo")==0?1:0;}return 0;
    case audioMasterIdle:case audioMasterUpdateDisplay:return 1;
    default:return 0;
    }
}

LRESULT CALLBACK Vst2EditorProc(HWND window,UINT message,WPARAM wp,LPARAM lp) {
    if(message==kVst2ResizeMessage){return ResizeVst2EditorHost(window,static_cast<int>(wp),static_cast<int>(lp))?1:0;}
    if(message==WM_TIMER&&vst2EditorEffect){vst2EditorEffect->dispatcher(vst2EditorEffect,effEditIdle,0,0,nullptr,0);return 0;}
    if(message==WM_EXITSIZEMOVE){SaveEditorGeometry(window);return 0;}
    if(message==WM_CLOSE){SaveEditorGeometry(window);DestroyWindow(window);return 0;}
    if(message==WM_DESTROY){KillTimer(window,1);vst2EditorWindow=nullptr;return 0;}
    return DefWindowProcW(window,message,wp,lp);
}
void ShowVst2Editor(AEffect* effect,const std::wstring& pluginPath) {
    if(!effect||(effect->flags&1)==0)return;
    struct ERect{int16_t top,left,bottom,right;};ERect* rect=nullptr;
    if(effect->dispatcher(effect,effEditGetRect,0,0,&rect,0)==0||!rect)return;
    const int width=std::clamp<int>(rect->right-rect->left,240,2400),height=std::clamp<int>(rect->bottom-rect->top,120,1400);
    WNDCLASSEXW cls{sizeof(cls)};cls.lpfnWndProc=Vst2EditorProc;cls.hInstance=GetModuleHandleW(nullptr);cls.hIcon=WorkerIcon();cls.hIconSm=WorkerIcon(16);cls.hCursor=LoadCursorW(nullptr,IDC_ARROW);cls.hbrBackground=reinterpret_cast<HBRUSH>(COLOR_WINDOW+1);cls.lpszClassName=L"OHVst2EditorHost";RegisterClassExW(&cls);
    RECT outer{0,0,width,height};AdjustWindowRectEx(&outer,WS_OVERLAPPED|WS_CAPTION|WS_SYSMENU|WS_MINIMIZEBOX,FALSE,WS_EX_APPWINDOW);
    std::wstring title=std::filesystem::path(pluginPath).stem().wstring()+L" — cierra esta ventana para aplicar";
    editorGeometryName=GeometryName(pluginPath);RECT stored{};const bool restored=LoadEditorGeometry(stored);const int x=restored?stored.left:CW_USEDEFAULT,y=restored?stored.top:CW_USEDEFAULT;vst2EditorWindow=CreateWindowExW(WS_EX_APPWINDOW,cls.lpszClassName,title.c_str(),WS_OVERLAPPED|WS_CAPTION|WS_SYSMENU|WS_MINIMIZEBOX,x,y,outer.right-outer.left,outer.bottom-outer.top,nullptr,nullptr,cls.hInstance,nullptr);
    if(!vst2EditorWindow)return;vst2EditorEffect=effect;
    if(effect->dispatcher(effect,effEditOpen,0,0,vst2EditorWindow,0)==0){DestroyWindow(vst2EditorWindow);vst2EditorEffect=nullptr;return;}
    ShowWindow(vst2EditorWindow,SW_SHOW);UpdateWindow(vst2EditorWindow);SetTimer(vst2EditorWindow,1,30,nullptr);
    MSG msg{};while(IsWindow(vst2EditorWindow)&&GetMessageW(&msg,nullptr,0,0)>0){TranslateMessage(&msg);DispatchMessageW(&msg);}
    effect->dispatcher(effect,effEditClose,0,0,nullptr,0);vst2EditorEffect=nullptr;
}

struct LoadedVst2 {HMODULE module{};AEffect* effect{};};
LoadedVst2 LoadVst2(const std::wstring& path) {
    LoadedVst2 loaded;loaded.module=LoadLibraryExW(path.c_str(),nullptr,LOAD_WITH_ALTERED_SEARCH_PATH);if(!loaded.module)return loaded;
    auto entry=reinterpret_cast<VstMainProc>(GetProcAddress(loaded.module,"VSTPluginMain"));
    if(!entry)entry=reinterpret_cast<VstMainProc>(GetProcAddress(loaded.module,"main"));
    if(entry)loaded.effect=entry(AudioMaster);
    if(!loaded.effect||loaded.effect->magic!=kEffectMagic){loaded.effect=nullptr;FreeLibrary(loaded.module);loaded.module=nullptr;}
    return loaded;
}
void UnloadVst2(LoadedVst2& loaded,bool opened) {
    if(loaded.effect&&opened)loaded.effect->dispatcher(loaded.effect,effClose,0,0,nullptr,0);
    loaded.effect=nullptr;if(loaded.module)FreeLibrary(loaded.module);loaded.module=nullptr;
}
std::string Vst2String(AEffect* effect,VstInt32 opcode) {std::array<char,256> text{};if(effect->dispatcher(effect,opcode,0,0,text.data(),0)>0)return text.data();return {};}

bool ScanVst2(const std::wstring& path,std::vector<std::pair<std::string,std::string>>& values) {
    auto loaded=LoadVst2(path);if(!loaded.effect)return false;
    loaded.effect->dispatcher(loaded.effect,effOpen,0,0,nullptr,0);const bool opened=true;
    std::string name=Vst2String(loaded.effect,effGetEffectName);if(name.empty())name=Vst2String(loaded.effect,effGetProductString);
    values.push_back({"vst2","1"});values.push_back({"name",name});values.push_back({"vendor",Vst2String(loaded.effect,effGetVendorString)});
    values.push_back({"inputs",std::to_string(std::max(0,loaded.effect->numInputs))});values.push_back({"outputs",std::to_string(std::max(0,loaded.effect->numOutputs))});values.push_back({"editor",(loaded.effect->flags&1)?"1":"0"});
    UnloadVst2(loaded,opened);return true;
}

bool ScanVst3(const std::wstring& path,std::vector<std::pair<std::string,std::string>>& values) {
    std::string error;auto module=VST3::Hosting::Module::create(Utf8(path),error);if(!module)return false;
    auto factory=module->getFactory();bool found=false;
    for(const auto& info:factory.classInfos())if(info.category()==kVstAudioEffectClass){
        if(!found){values.push_back({"vst3","1"});values.push_back({"vst3_name",info.name()});values.push_back({"vst3_vendor",info.vendor()});}
        values.push_back({"class",info.ID().toString()+"|"+info.name()});found=true;
    }
    return found;
}

int Scan(const std::wstring& plugin,const std::wstring& result) {
    std::vector<std::pair<std::string,std::string>> values;bool v2=false,v3=false;
    try{v2=ScanVst2(plugin,values);}catch(...){v2=false;}
    try{v3=ScanVst3(plugin,values);}catch(...){v3=false;}
    values.insert(values.begin(),{"status",v2||v3?"ok":"unsupported"});
    values.push_back({"format",v2&&v3?"VST2 + VST3":v3?"VST3":v2?"VST2":"No compatible"});
    if(!v2&&!v3)values.push_back({"error","No expone una clase de efecto VST2 o VST3 compatible."});
    return WriteText(result,values)?(v2||v3?0:3):4;
}

int ProcessVst2(const std::wstring& plugin,const std::wstring& input,const std::wstring& output,bool showEditor=true) {
    RawHeader header{};std::vector<float> source;if(!ReadRaw(input,header,source))return 10;
    vst2Rate=header.sampleRate;auto loaded=LoadVst2(plugin);if(!loaded.effect)return 11;bool opened=false;
    loaded.effect->dispatcher(loaded.effect,effOpen,0,0,nullptr,0);opened=true;loaded.effect->dispatcher(loaded.effect,effSetSampleRate,0,0,nullptr,static_cast<float>(header.sampleRate));loaded.effect->dispatcher(loaded.effect,effSetBlockSize,0,vst2Block,nullptr,0);loaded.effect->dispatcher(loaded.effect,effMainsChanged,0,1,nullptr,0);
    if(showEditor)ShowVst2Editor(loaded.effect,plugin);
    const size_t channels=header.channels;std::vector<float> result(source.size(),0.f);const int inCount=std::max(1,loaded.effect->numInputs),outCount=std::max(1,loaded.effect->numOutputs);
    std::vector<std::vector<float>> in(static_cast<size_t>(inCount),std::vector<float>(static_cast<size_t>(vst2Block))),out(static_cast<size_t>(outCount),std::vector<float>(static_cast<size_t>(vst2Block)));
    std::vector<float*> inPtrs(in.size()),outPtrs(out.size());for(size_t i=0;i<in.size();++i)inPtrs[i]=in[i].data();for(size_t i=0;i<out.size();++i)outPtrs[i]=out[i].data();
    for(uint64_t base=0;base<header.frames;base+=static_cast<uint64_t>(vst2Block)){
        const int n=static_cast<int>(std::min<uint64_t>(vst2Block,header.frames-base));for(auto& channel:in)std::fill(channel.begin(),channel.end(),0.f);for(auto& channel:out)std::fill(channel.begin(),channel.end(),0.f);
        for(int c=0;c<inCount;++c)for(int i=0;i<n;++i)in[static_cast<size_t>(c)][static_cast<size_t>(i)]=source[static_cast<size_t>((base+static_cast<uint64_t>(i))*channels+static_cast<size_t>(std::min<int>(c,static_cast<int>(channels)-1)))];
        if(loaded.effect->processReplacing)loaded.effect->processReplacing(loaded.effect,inPtrs.data(),outPtrs.data(),n);else loaded.effect->process(loaded.effect,inPtrs.data(),outPtrs.data(),n);
        for(size_t c=0;c<channels;++c)for(int i=0;i<n;++i)result[static_cast<size_t>((base+static_cast<uint64_t>(i))*channels+c)]=out[std::min(c,out.size()-1)][static_cast<size_t>(i)];
    }
    loaded.effect->dispatcher(loaded.effect,effMainsChanged,0,0,nullptr,0);UnloadVst2(loaded,opened);return WriteRaw(output,header,result)?0:14;
}

Steinberg::IPlugView* vst3EditorView{};HWND vst3EditorWindow{};
LRESULT CALLBACK Vst3EditorProc(HWND window,UINT message,WPARAM wp,LPARAM lp) {
    if(message==WM_CREATE){SendMessageW(window,WM_SETICON,ICON_BIG,reinterpret_cast<LPARAM>(WorkerIcon()));SendMessageW(window,WM_SETICON,ICON_SMALL,reinterpret_cast<LPARAM>(WorkerIcon(16)));return 0;}
    if(message==WM_SIZE&&vst3EditorView){Steinberg::ViewRect size{0,0,static_cast<Steinberg::int32>(LOWORD(lp)),static_cast<Steinberg::int32>(HIWORD(lp))};vst3EditorView->onSize(&size);return 0;}
    if(message==WM_EXITSIZEMOVE){SaveEditorGeometry(window);return 0;}
    if(message==WM_CLOSE){SaveEditorGeometry(window);DestroyWindow(window);return 0;}
    if(message==WM_DESTROY){vst3EditorWindow=nullptr;return 0;}
    return DefWindowProcW(window,message,wp,lp);
}
void ShowVst3Editor(Steinberg::Vst::PlugProvider& provider,const std::wstring& pluginPath) {
    using namespace Steinberg;using namespace Steinberg::Vst;auto controller=provider.getControllerPtr();if(!controller)return;auto view=owned(controller->createView(ViewType::kEditor));if(!view)return;ViewRect size{};if(view->getSize(&size)!=kResultTrue)return;
    const int width=std::clamp<int>(size.right-size.left,240,2400),height=std::clamp<int>(size.bottom-size.top,120,1400);WNDCLASSEXW cls{sizeof(cls)};cls.lpfnWndProc=Vst3EditorProc;cls.hInstance=GetModuleHandleW(nullptr);cls.hCursor=LoadCursorW(nullptr,IDC_ARROW);cls.lpszClassName=L"OHVst3EditorHost";RegisterClassExW(&cls);DWORD style=WS_OVERLAPPED|WS_CAPTION|WS_SYSMENU|WS_MINIMIZEBOX;const bool resizable=view->canResize()==kResultTrue;if(resizable)style|=WS_THICKFRAME|WS_MAXIMIZEBOX;RECT outer{0,0,width,height};AdjustWindowRectEx(&outer,style,FALSE,WS_EX_APPWINDOW);editorGeometryName=GeometryName(pluginPath);RECT stored{};const bool restored=LoadEditorGeometry(stored);const int x=restored?stored.left:CW_USEDEFAULT,y=restored?stored.top:CW_USEDEFAULT,w=restored&&resizable?stored.right-stored.left:outer.right-outer.left,h=restored&&resizable?stored.bottom-stored.top:outer.bottom-outer.top;std::wstring title=std::filesystem::path(pluginPath).stem().wstring()+L" — cierra esta ventana para aplicar";vst3EditorWindow=CreateWindowExW(WS_EX_APPWINDOW,cls.lpszClassName,title.c_str(),style,x,y,w,h,nullptr,nullptr,cls.hInstance,nullptr);if(!vst3EditorWindow)return;vst3EditorView=view.get();if(view->attached(vst3EditorWindow,kPlatformTypeHWND)!=kResultTrue){DestroyWindow(vst3EditorWindow);vst3EditorView=nullptr;return;}ShowWindow(vst3EditorWindow,SW_SHOW);UpdateWindow(vst3EditorWindow);MSG msg{};while(IsWindow(vst3EditorWindow)&&GetMessageW(&msg,nullptr,0,0)>0){TranslateMessage(&msg);DispatchMessageW(&msg);}view->removed();vst3EditorView=nullptr;
}

int ProcessVst3(const std::wstring& plugin,const std::wstring& input,const std::wstring& output,bool showEditor=true) {
    using namespace Steinberg;using namespace Steinberg::Vst;
    RawHeader header{};std::vector<float> source;if(!ReadRaw(input,header,source))return 20;
    std::string error;auto module=VST3::Hosting::Module::create(Utf8(plugin),error);if(!module)return 21;auto factory=module->getFactory();
    auto host=owned(new HostApplication);PluginContextFactory::instance().setPluginContext(host.get());factory.setHostContext(host.get());
    int failure=22;for(const auto& info:factory.classInfos())if(info.category()==kVstAudioEffectClass){
        PlugProvider provider(factory,info,true);if(!provider.initialize()){failure=25;continue;}if(showEditor)ShowVst3Editor(provider,plugin);auto component=provider.getComponentPtr();FUnknownPtr<IAudioProcessor> processor(component.get());if(!component||!processor){failure=26;continue;}
        if(component->getBusCount(kAudio,kInput)<1||component->getBusCount(kAudio,kOutput)<1){failure=27;continue;}component->activateBus(kAudio,kInput,0,true);component->activateBus(kAudio,kOutput,0,true);
        constexpr int32 block=512;ProcessSetup setup{};setup.processMode=kOffline;setup.symbolicSampleSize=kSample32;setup.maxSamplesPerBlock=block;setup.sampleRate=header.sampleRate;
        if(processor->setupProcessing(setup)!=kResultOk||component->setActive(true)!=kResultOk){failure=28;continue;}processor->setProcessing(true);
        HostProcessData data;if(!data.prepare(*component,block,kSample32)){processor->setProcessing(false);component->setActive(false);failure=31;continue;}data.processMode=kOffline;data.symbolicSampleSize=kSample32;
        std::vector<float> result(source.size(),0.f);ProcessContext context{};context.sampleRate=header.sampleRate;context.tempo=120.;data.processContext=&context;
        bool success=true;for(uint64_t base=0;base<header.frames;base+=block){const int32 n=static_cast<int32>(std::min<uint64_t>(block,header.frames-base));data.numSamples=n;
            for(int32 bus=0;bus<data.numInputs;++bus)for(int32 c=0;c<data.inputs[bus].numChannels;++c){float* target=data.inputs[bus].channelBuffers32[c];std::fill(target,target+block,0.f);if(bus==0)for(int32 i=0;i<n;++i)target[i]=source[static_cast<size_t>((base+static_cast<uint64_t>(i))*header.channels+static_cast<uint32_t>(std::min<int32>(c,static_cast<int32>(header.channels)-1)))];}
            for(int32 bus=0;bus<data.numOutputs;++bus)for(int32 c=0;c<data.outputs[bus].numChannels;++c)std::fill(data.outputs[bus].channelBuffers32[c],data.outputs[bus].channelBuffers32[c]+block,0.f);
            if(processor->process(data)!=kResultOk){success=false;break;}if(data.numOutputs<1||data.outputs[0].numChannels<1){success=false;break;}
            for(uint32_t c=0;c<header.channels;++c)for(int32 i=0;i<n;++i)result[static_cast<size_t>((base+static_cast<uint64_t>(i))*header.channels+c)]=data.outputs[0].channelBuffers32[std::min<int32>(static_cast<int32>(c),data.outputs[0].numChannels-1)][i];
        }
        processor->setProcessing(false);component->setActive(false);PluginContextFactory::instance().setPluginContext(nullptr);if(success)return WriteRaw(output,header,result)?0:24;return 23;
    }
    PluginContextFactory::instance().setPluginContext(nullptr);return failure;
}

bool ForwardTransportKey(const MSG& message){
    static std::array<bool,256> interceptedKeys{};
    const bool keyDown=message.message==WM_KEYDOWN||message.message==WM_SYSKEYDOWN;
    const bool keyUp=message.message==WM_KEYUP||message.message==WM_SYSKEYUP;
    if((!keyDown&&!keyUp)||!sessionMainWindow||!IsWindow(sessionMainWindow))return false;
    const size_t key=static_cast<size_t>(message.wParam&0xff);
    if(keyUp&&interceptedKeys[key]){interceptedKeys[key]=false;return true;}
    const bool control=(GetKeyState(VK_CONTROL)&0x8000)!=0,shift=(GetKeyState(VK_SHIFT)&0x8000)!=0,alt=(GetKeyState(VK_MENU)&0x8000)!=0,repeat=keyDown&&(message.lParam&(1LL<<30))!=0;
    const std::uint8_t modifiers=static_cast<std::uint8_t>((control?ShortcutControl:0)|(shift?ShortcutShift:0)|(alt?ShortcutAlt:0));
    WORD command=AppShortcutCommand(static_cast<WORD>(message.wParam),modifiers);
    if(!command&&!control&&!alt){if(message.wParam==VK_SPACE)command=C_PLAY;else if(message.wParam==VK_ESCAPE)command=C_STOP;else if(message.wParam==VK_DELETE)command=C_DELETE;else if(message.wParam==L'U')command=C_PANEL_AUDIO_EFFECTS;else if(message.wParam==L'R')command=C_PANEL_REORDER;}
    if(command){if(keyDown){interceptedKeys[key]=true;if(!repeat)PostMessageW(sessionMainWindow,WM_COMMAND,MAKEWPARAM(command,0),0);}return true;}
    const bool panelKey=(message.wParam>=L'0'&&message.wParam<=L'9')||(message.wParam>=VK_NUMPAD0&&message.wParam<=VK_NUMPAD9);
    if(!control&&!alt&&panelKey){LPARAM flags=(shift?PluginIpc::kTransportShift:0)|(repeat?PluginIpc::kTransportRepeat:0);if(keyDown){interceptedKeys[key]=true;if(!repeat)PostMessageW(sessionMainWindow,PluginIpc::kTransportMessage,message.wParam,flags);}return true;}
    if(message.wParam==VK_LEFT||message.wParam==VK_RIGHT){LPARAM flags=(control?PluginIpc::kTransportControl:0)|(shift?PluginIpc::kTransportShift:0)|(alt?PluginIpc::kTransportAlt:0)|(repeat?PluginIpc::kTransportRepeat:0);if(keyDown){interceptedKeys[key]=true;PostMessageW(sessionMainWindow,PluginIpc::kTransportMessage,message.wParam,flags);}return true;}
    return false;
}

LRESULT CALLBACK Vst2SessionEditorProc(HWND window,UINT message,WPARAM wp,LPARAM lp) {
    if(message==kVst2ResizeMessage){return ResizeVst2EditorHost(window,static_cast<int>(wp),static_cast<int>(lp))?1:0;}
    if(message==WM_NCHITTEST)return SessionResizeHitTest(window,lp);
    if(message==WM_GETMINMAXINFO){SetSessionMinimumTrackSize(window,reinterpret_cast<MINMAXINFO*>(lp));return 0;}
    if(message==WM_SIZE){LayoutSessionEditor(window);ResizeVst2EmbeddedEditor();return 0;}
    if(message==WM_PAINT){PaintSessionResizeGrip(window);return 0;}
    if(message==WM_TIMER&&vst2EditorEffect){vst2EditorEffect->dispatcher(vst2EditorEffect,effEditIdle,0,0,nullptr,0);return 0;}
    if(message==WM_COMMAND&&(LOWORD(wp)==kSessionApply||LOWORD(wp)==kSessionCancel)){InterlockedExchange(&sessionAction,LOWORD(wp)==kSessionApply?1:2);SaveEditorGeometry(window);return 0;}
    if(message==WM_EXITSIZEMOVE){SaveEditorGeometry(window);return 0;}
    if(message==WM_CLOSE){InterlockedExchange(&sessionAction,2);SaveEditorGeometry(window);return 0;}
    if(message==WM_DESTROY){KillTimer(window,1);vst2EditorWindow=nullptr;return 0;}
    return DefWindowProcW(window,message,wp,lp);
}

bool ShowVst2SessionEditor(AEffect* effect,const std::wstring& pluginPath) {
    struct ERect{int16_t top,left,bottom,right;};
    ERect* rect=nullptr;
    const bool hasEditor=effect&&(effect->flags&1)!=0&&effect->dispatcher(effect,effEditGetRect,0,0,&rect,0)!=0&&rect;
    const int width=hasEditor?std::clamp<int>(rect->right-rect->left,300,2400):520;
    const int pluginHeight=hasEditor?std::clamp<int>(rect->bottom-rect->top,120,1400):150;
    WNDCLASSEXW cls{sizeof(cls)};cls.lpfnWndProc=Vst2SessionEditorProc;cls.hInstance=GetModuleHandleW(nullptr);cls.hIcon=WorkerIcon();cls.hIconSm=WorkerIcon(16);cls.hCursor=LoadCursorW(nullptr,IDC_ARROW);cls.hbrBackground=CreateSolidBrush(RGB(28,30,36));cls.lpszClassName=L"OHVst2RealtimeEditorHost";RegisterClassExW(&cls);
    const DWORD style=WS_OVERLAPPED|WS_CAPTION|WS_SYSMENU|WS_MINIMIZEBOX|WS_MAXIMIZEBOX|WS_THICKFRAME|WS_CLIPCHILDREN;
    RECT outer{0,0,width,pluginHeight+kSessionFooter};AdjustWindowRectEx(&outer,style,FALSE,WS_EX_APPWINDOW);
    editorGeometryName=GeometryName(pluginPath);RECT stored{};const bool restored=LoadEditorGeometry(stored);const int x=restored?stored.left:CW_USEDEFAULT,y=restored?stored.top:CW_USEDEFAULT;
    const int windowWidth=restored?std::clamp<int>(stored.right-stored.left,300,2600):outer.right-outer.left;
    const int windowHeight=restored?std::clamp<int>(stored.bottom-stored.top,200,1600):outer.bottom-outer.top;
    const std::wstring title=std::filesystem::path(pluginPath).stem().wstring()+L" — preescucha en tiempo real";
    InterlockedExchange(&sessionAction,0);vst2EditorWindow=CreateWindowExW(WS_EX_APPWINDOW,cls.lpszClassName,title.c_str(),style,x,y,windowWidth,windowHeight,nullptr,nullptr,cls.hInstance,nullptr);
    if(!vst2EditorWindow)return false;
    sessionPluginContainer=CreateWindowExW(0,L"STATIC",hasEditor?L"":L"Este complemento no ofrece una interfaz gráfica.",WS_CHILD|WS_VISIBLE|WS_CLIPCHILDREN|WS_CLIPSIBLINGS|SS_CENTER,0,0,1,1,vst2EditorWindow,nullptr,cls.hInstance,nullptr);
    CreateWindowW(L"BUTTON",L"&Aplicar",WS_CHILD|WS_VISIBLE|WS_CLIPSIBLINGS|WS_TABSTOP|BS_DEFPUSHBUTTON,0,0,94,32,vst2EditorWindow,reinterpret_cast<HMENU>(static_cast<INT_PTR>(kSessionApply)),cls.hInstance,nullptr);
    CreateWindowW(L"BUTTON",L"&Cancelar",WS_CHILD|WS_VISIBLE|WS_CLIPSIBLINGS|WS_TABSTOP,0,0,94,32,vst2EditorWindow,reinterpret_cast<HMENU>(static_cast<INT_PTR>(kSessionCancel)),cls.hInstance,nullptr);
    vst2EditorEffect=effect;vst2SessionEditorActive=true;LayoutSessionEditor(vst2EditorWindow);
    if(hasEditor&&effect->dispatcher(effect,effEditOpen,0,0,sessionPluginContainer,0)==0){vst2SessionEditorActive=false;DestroyWindow(vst2EditorWindow);vst2EditorEffect=nullptr;sessionPluginContainer=nullptr;return false;}
    if(hasEditor&&!restored){ERect* openedRect=nullptr;if(effect->dispatcher(effect,effEditGetRect,0,0,&openedRect,0)!=0&&openedRect)ResizeVst2EditorHost(vst2EditorWindow,openedRect->right-openedRect->left,openedRect->bottom-openedRect->top);}
    LayoutSessionEditor(vst2EditorWindow);ResizeVst2EmbeddedEditor();
    ShowWindow(vst2EditorWindow,SW_SHOW);UpdateWindow(vst2EditorWindow);SetForegroundWindow(vst2EditorWindow);SetTimer(vst2EditorWindow,1,30,nullptr);
    MSG msg{};while(IsWindow(vst2EditorWindow)&&InterlockedCompareExchange(&sessionAction,0,0)==0&&GetMessageW(&msg,nullptr,0,0)>0){if(ForwardTransportKey(msg))continue;TranslateMessage(&msg);DispatchMessageW(&msg);}
    if(hasEditor)effect->dispatcher(effect,effEditClose,0,0,nullptr,0);
    vst2SessionEditorActive=false;
    if(vst2EditorWindow&&IsWindow(vst2EditorWindow))DestroyWindow(vst2EditorWindow);
    vst2EditorEffect=nullptr;sessionPluginContainer=nullptr;return InterlockedCompareExchange(&sessionAction,0,0)==1;
}

struct SessionHandles {
    HANDLE mapping{},request{},response{};PluginIpc::SharedBlock* shared{};
    ~SessionHandles(){if(shared)UnmapViewOfFile(shared);if(response)CloseHandle(response);if(request)CloseHandle(request);if(mapping)CloseHandle(mapping);}
    bool open(const std::wstring& name){mapping=OpenFileMappingW(FILE_MAP_ALL_ACCESS,FALSE,PluginIpc::MappingName(name).c_str());if(!mapping)return false;shared=static_cast<PluginIpc::SharedBlock*>(MapViewOfFile(mapping,FILE_MAP_ALL_ACCESS,0,0,sizeof(PluginIpc::SharedBlock)));request=OpenEventW(EVENT_MODIFY_STATE|SYNCHRONIZE,FALSE,PluginIpc::RequestEventName(name).c_str());response=OpenEventW(EVENT_MODIFY_STATE|SYNCHRONIZE,FALSE,PluginIpc::ResponseEventName(name).c_str());return shared&&request&&response&&shared->magic==PluginIpc::kMagic&&shared->version==PluginIpc::kVersion;}
};

void SetSessionState(PluginIpc::SharedBlock* shared,PluginIpc::State state){InterlockedExchange(&shared->state,state);}

void Vst2RealtimeLoop(AEffect* effect,SessionHandles* ipc) {
    SetThreadPriority(GetCurrentThread(),THREAD_PRIORITY_HIGHEST);const int inCount=std::max(1,effect->numInputs),outCount=std::max(1,effect->numOutputs);std::vector<std::vector<float>> in(static_cast<size_t>(inCount),std::vector<float>(PluginIpc::kCapacityFrames)),out(static_cast<size_t>(outCount),std::vector<float>(PluginIpc::kCapacityFrames));std::vector<float*> inPtrs(in.size()),outPtrs(out.size());for(size_t i=0;i<in.size();++i)inPtrs[i]=in[i].data();for(size_t i=0;i<out.size();++i)outPtrs[i]=out[i].data();
    while(InterlockedCompareExchange(&ipc->shared->state,0,0)==PluginIpc::Editing){if(WaitForSingleObject(ipc->request,50)!=WAIT_OBJECT_0)continue;const LONG sequence=InterlockedCompareExchange(&ipc->shared->requestSequence,0,0);const int frames=std::clamp<int>(InterlockedCompareExchange(&ipc->shared->frameCount,0,0),0,static_cast<int>(PluginIpc::kCapacityFrames));if(frames<=0)continue;for(auto& c:in)std::fill(c.begin(),c.end(),0.f);for(auto& c:out)std::fill(c.begin(),c.end(),0.f);for(int c=0;c<inCount;++c)for(int i=0;i<frames;++i)in[static_cast<size_t>(c)][static_cast<size_t>(i)]=ipc->shared->input[static_cast<size_t>(i)*2+static_cast<size_t>(std::min(c,1))];if(effect->processReplacing)effect->processReplacing(effect,inPtrs.data(),outPtrs.data(),frames);else if(effect->process)effect->process(effect,inPtrs.data(),outPtrs.data(),frames);for(int i=0;i<frames;++i)for(int c=0;c<2;++c)ipc->shared->output[static_cast<size_t>(i)*2+static_cast<size_t>(c)]=out[std::min<size_t>(static_cast<size_t>(c),out.size()-1)][static_cast<size_t>(i)];InterlockedExchange(&ipc->shared->responseSequence,sequence);SetEvent(ipc->response);}
}

bool RenderVst2(AEffect* effect,const RawHeader& header,const std::vector<float>& source,std::vector<float>& result,PluginIpc::SharedBlock* progress) {
    const size_t channels=header.channels;result.assign(source.size(),0.f);const int inCount=std::max(1,effect->numInputs),outCount=std::max(1,effect->numOutputs);std::vector<std::vector<float>> in(static_cast<size_t>(inCount),std::vector<float>(static_cast<size_t>(vst2Block))),out(static_cast<size_t>(outCount),std::vector<float>(static_cast<size_t>(vst2Block)));std::vector<float*> inPtrs(in.size()),outPtrs(out.size());for(size_t i=0;i<in.size();++i)inPtrs[i]=in[i].data();for(size_t i=0;i<out.size();++i)outPtrs[i]=out[i].data();
    for(uint64_t base=0;base<header.frames;base+=static_cast<uint64_t>(vst2Block)){const int n=static_cast<int>(std::min<uint64_t>(vst2Block,header.frames-base));for(auto& c:in)std::fill(c.begin(),c.end(),0.f);for(auto& c:out)std::fill(c.begin(),c.end(),0.f);for(int c=0;c<inCount;++c)for(int i=0;i<n;++i)in[static_cast<size_t>(c)][static_cast<size_t>(i)]=source[static_cast<size_t>((base+static_cast<uint64_t>(i))*channels+static_cast<size_t>(std::min<int>(c,static_cast<int>(channels)-1)))];if(effect->processReplacing)effect->processReplacing(effect,inPtrs.data(),outPtrs.data(),n);else if(effect->process)effect->process(effect,inPtrs.data(),outPtrs.data(),n);else return false;for(size_t c=0;c<channels;++c)for(int i=0;i<n;++i)result[static_cast<size_t>((base+static_cast<uint64_t>(i))*channels+c)]=out[std::min(c,out.size()-1)][static_cast<size_t>(i)];InterlockedExchange(&progress->progress,static_cast<LONG>(100*(base+static_cast<uint64_t>(n))/std::max<uint64_t>(1,header.frames)));}return true;
}

int SessionVst2(const std::wstring& plugin,const std::wstring& input,const std::wstring& output,const std::wstring& session) {
    RawHeader header{};std::vector<float> source;if(!ReadRaw(input,header,source))return 40;SessionHandles ipc;if(!ipc.open(session))return 41;vst2Rate=48000.;vst2Block=static_cast<VstInt32>(PluginIpc::kCapacityFrames);auto loaded=LoadVst2(plugin);if(!loaded.effect){SetSessionState(ipc.shared,PluginIpc::Failed);return 42;}loaded.effect->dispatcher(loaded.effect,effOpen,0,0,nullptr,0);loaded.effect->dispatcher(loaded.effect,effSetSampleRate,0,0,nullptr,48000.f);loaded.effect->dispatcher(loaded.effect,effSetBlockSize,0,vst2Block,nullptr,0);loaded.effect->dispatcher(loaded.effect,effMainsChanged,0,1,nullptr,0);SetSessionState(ipc.shared,PluginIpc::Editing);std::thread realtime(Vst2RealtimeLoop,loaded.effect,&ipc);const bool apply=ShowVst2SessionEditor(loaded.effect,plugin);SetSessionState(ipc.shared,apply?PluginIpc::Applying:PluginIpc::Cancelled);SetEvent(ipc.request);realtime.join();if(!apply){loaded.effect->dispatcher(loaded.effect,effMainsChanged,0,0,nullptr,0);UnloadVst2(loaded,true);return 43;}loaded.effect->dispatcher(loaded.effect,effMainsChanged,0,0,nullptr,0);vst2Rate=header.sampleRate;vst2Block=512;loaded.effect->dispatcher(loaded.effect,effSetSampleRate,0,0,nullptr,static_cast<float>(header.sampleRate));loaded.effect->dispatcher(loaded.effect,effSetBlockSize,0,vst2Block,nullptr,0);loaded.effect->dispatcher(loaded.effect,effMainsChanged,0,1,nullptr,0);std::vector<float> result;const bool rendered=RenderVst2(loaded.effect,header,source,result,ipc.shared);loaded.effect->dispatcher(loaded.effect,effMainsChanged,0,0,nullptr,0);UnloadVst2(loaded,true);const bool written=rendered&&WriteRaw(output,header,result);SetSessionState(ipc.shared,written?PluginIpc::Completed:PluginIpc::Failed);return written?0:44;
}

constexpr UINT kVst3ResizeMessage=WM_APP+21;
Steinberg::IPlugView* sessionVst3View{};
HWND sessionVst3Window{};
bool sessionVst3ViewAttached=false;
bool sessionVst3ResizeGuard=false;

bool ResizeVst3SessionHost(HWND window,int pluginWidth,int pluginHeight) {
    if(!window||!IsWindow(window))return false;
    pluginWidth=std::clamp(pluginWidth,kSessionMinimumClientWidth,2400);
    pluginHeight=std::clamp(pluginHeight,1,1400);
    const DWORD style=static_cast<DWORD>(GetWindowLongPtrW(window,GWL_STYLE));
    const DWORD exStyle=static_cast<DWORD>(GetWindowLongPtrW(window,GWL_EXSTYLE));
    RECT outer{0,0,pluginWidth,pluginHeight+kSessionFooter};
    if(!AdjustWindowRectEx(&outer,style,GetMenu(window)!=nullptr,exStyle))return false;
    return SetWindowPos(window,nullptr,0,0,outer.right-outer.left,outer.bottom-outer.top,SWP_NOMOVE|SWP_NOZORDER|SWP_NOACTIVATE)!=FALSE;
}

bool ApplyVst3SessionPluginSize(HWND window,int requestedWidth,int requestedHeight,bool honorConstraints) {
    using namespace Steinberg;
    if(!window||!IsWindow(window)||!sessionVst3View||sessionVst3ResizeGuard)return false;
    sessionVst3ResizeGuard=true;
    int width=std::clamp(requestedWidth,kSessionMinimumClientWidth,2400);
    int height=std::clamp(requestedHeight,1,1400);
    if(honorConstraints&&sessionVst3View->canResize()==kResultTrue){
        ViewRect constrained{0,0,static_cast<int32>(width),static_cast<int32>(height)};
        sessionVst3View->checkSizeConstraint(&constrained);
        const int64_t constrainedWidth=static_cast<int64_t>(constrained.right)-constrained.left;
        const int64_t constrainedHeight=static_cast<int64_t>(constrained.bottom)-constrained.top;
        if(constrainedWidth>0&&constrainedHeight>0){
            width=static_cast<int>(std::clamp<int64_t>(constrainedWidth,kSessionMinimumClientWidth,2400));
            height=static_cast<int>(std::clamp<int64_t>(constrainedHeight,1,1400));
        }
    }
    RECT client{};GetClientRect(window,&client);
    const int currentWidth=std::max(1,static_cast<int>(client.right-client.left));
    const int currentPluginHeight=std::max(1,static_cast<int>(client.bottom-client.top)-kSessionFooter);
    bool resized=true;
    if(currentWidth!=width||currentPluginHeight!=height)resized=ResizeVst3SessionHost(window,width,height);
    LayoutSessionEditor(window);
    GetClientRect(window,&client);
    ViewRect actual{0,0,
        static_cast<int32>(std::max(1,static_cast<int>(client.right-client.left))),
        static_cast<int32>(std::max(1,static_cast<int>(client.bottom-client.top)-kSessionFooter))};
    sessionVst3View->onSize(&actual);
    sessionVst3ResizeGuard=false;
    return resized;
}

class Vst3SessionPlugFrame final:public Steinberg::IPlugFrame {
public:
    void bind(HWND window,Steinberg::IPlugView* view){window_=window;view_=view;}
    void unbind(){window_=nullptr;view_=nullptr;}

    Steinberg::tresult PLUGIN_API resizeView(Steinberg::IPlugView* view,Steinberg::ViewRect* newSize) override {
        using namespace Steinberg;
        if(!view||view!=view_||!newSize||!window_||!IsWindow(window_))return kInvalidArgument;
        if(sessionVst3ResizeGuard)return kResultFalse;
        const int64_t width=static_cast<int64_t>(newSize->right)-newSize->left;
        const int64_t height=static_cast<int64_t>(newSize->bottom)-newSize->top;
        if(width<=0||height<=0)return kInvalidArgument;
        const int safeWidth=static_cast<int>(std::clamp<int64_t>(width,kSessionMinimumClientWidth,2400));
        const int safeHeight=static_cast<int>(std::clamp<int64_t>(height,1,1400));
        if(GetWindowThreadProcessId(window_,nullptr)==GetCurrentThreadId())
            return ApplyVst3SessionPluginSize(window_,safeWidth,safeHeight,false)?kResultTrue:kResultFalse;
        return PostMessageW(window_,kVst3ResizeMessage,static_cast<WPARAM>(safeWidth),static_cast<LPARAM>(safeHeight))?kResultTrue:kResultFalse;
    }

    Steinberg::tresult PLUGIN_API queryInterface(const Steinberg::TUID requestedIid,void** object) override {
        using namespace Steinberg;
        if(!object)return kInvalidArgument;
        *object=nullptr;
        if(FUnknownPrivate::iidEqual(requestedIid,IPlugFrame::iid)||FUnknownPrivate::iidEqual(requestedIid,FUnknown::iid)){
            *object=static_cast<IPlugFrame*>(this);addRef();return kResultTrue;
        }
        return kNoInterface;
    }
    Steinberg::uint32 PLUGIN_API addRef() override{return 1000;}
    Steinberg::uint32 PLUGIN_API release() override{return 1000;}

private:
    HWND window_{};
    Steinberg::IPlugView* view_{};
};

Vst3SessionPlugFrame sessionVst3Frame;
LRESULT CALLBACK Vst3SessionEditorProc(HWND window,UINT message,WPARAM wp,LPARAM lp) {
    if(message==WM_CREATE){SendMessageW(window,WM_SETICON,ICON_BIG,reinterpret_cast<LPARAM>(WorkerIcon()));SendMessageW(window,WM_SETICON,ICON_SMALL,reinterpret_cast<LPARAM>(WorkerIcon(16)));return 0;}
    if(message==kVst3ResizeMessage)return ApplyVst3SessionPluginSize(window,static_cast<int>(wp),static_cast<int>(lp),false)?1:0;
    if(message==WM_NCHITTEST)return SessionResizeHitTest(window,lp);
    if(message==WM_GETMINMAXINFO){SetSessionMinimumTrackSize(window,reinterpret_cast<MINMAXINFO*>(lp));return 0;}
    if(message==WM_PAINT){PaintSessionResizeGrip(window);return 0;}
    if(message==WM_SIZE){
        if(wp!=SIZE_MINIMIZED){
            LayoutSessionEditor(window);
            if(sessionVst3ViewAttached&&!sessionVst3ResizeGuard){
                RECT client{};GetClientRect(window,&client);
                ApplyVst3SessionPluginSize(window,static_cast<int>(client.right-client.left),std::max(1,static_cast<int>(client.bottom-client.top)-kSessionFooter),true);
            }
        }
        return 0;
    }
    if(message==WM_COMMAND&&(LOWORD(wp)==kSessionApply||LOWORD(wp)==kSessionCancel)){InterlockedExchange(&sessionAction,LOWORD(wp)==kSessionApply?1:2);SaveEditorGeometry(window);return 0;}
    if(message==WM_EXITSIZEMOVE){SaveEditorGeometry(window);return 0;}
    if(message==WM_CLOSE){InterlockedExchange(&sessionAction,2);SaveEditorGeometry(window);return 0;}
    if(message==WM_DESTROY){sessionVst3Window=nullptr;return 0;}
    return DefWindowProcW(window,message,wp,lp);
}

bool ShowVst3SessionEditor(Steinberg::Vst::PlugProvider& provider,const std::wstring& pluginPath) {
    using namespace Steinberg;using namespace Steinberg::Vst;
    auto controller=provider.getControllerPtr();if(!controller)return false;
    auto view=owned(controller->createView(ViewType::kEditor));if(!view)return false;
    ViewRect size{};if(view->getSize(&size)!=kResultTrue)return false;
    const int width=std::clamp<int>(size.right-size.left,300,2400),pluginHeight=std::clamp<int>(size.bottom-size.top,120,1400);
    WNDCLASSEXW cls{sizeof(cls)};cls.lpfnWndProc=Vst3SessionEditorProc;cls.hInstance=GetModuleHandleW(nullptr);cls.hIcon=WorkerIcon();cls.hIconSm=WorkerIcon(16);cls.hCursor=LoadCursorW(nullptr,IDC_ARROW);cls.hbrBackground=CreateSolidBrush(RGB(28,30,36));cls.lpszClassName=L"OHVst3RealtimeEditorHost";RegisterClassExW(&cls);
    DWORD style=WS_OVERLAPPED|WS_CAPTION|WS_SYSMENU|WS_MINIMIZEBOX|WS_CLIPCHILDREN;const bool resizable=view->canResize()==kResultTrue;if(resizable)style|=WS_MAXIMIZEBOX|WS_THICKFRAME;
    RECT outer{0,0,width,pluginHeight+kSessionFooter};AdjustWindowRectEx(&outer,style,FALSE,WS_EX_APPWINDOW);
    editorGeometryName=GeometryName(pluginPath);RECT stored{};const bool restored=LoadEditorGeometry(stored);const int x=restored?stored.left:CW_USEDEFAULT,y=restored?stored.top:CW_USEDEFAULT,w=restored&&resizable?std::clamp<int>(stored.right-stored.left,300,2600):outer.right-outer.left,h=restored&&resizable?std::clamp<int>(stored.bottom-stored.top,200,1600):outer.bottom-outer.top;
    const std::wstring title=std::filesystem::path(pluginPath).stem().wstring()+L" — preescucha en tiempo real";
    InterlockedExchange(&sessionAction,0);
    sessionVst3Window=CreateWindowExW(WS_EX_APPWINDOW,cls.lpszClassName,title.c_str(),style,x,y,w,h,nullptr,nullptr,cls.hInstance,nullptr);if(!sessionVst3Window)return false;
    sessionPluginContainer=CreateWindowExW(0,L"STATIC",L"",WS_CHILD|WS_VISIBLE|WS_CLIPCHILDREN|WS_CLIPSIBLINGS,0,0,1,1,sessionVst3Window,nullptr,cls.hInstance,nullptr);
    CreateWindowW(L"BUTTON",L"&Aplicar",WS_CHILD|WS_VISIBLE|WS_CLIPSIBLINGS|WS_TABSTOP|BS_DEFPUSHBUTTON,0,0,94,32,sessionVst3Window,reinterpret_cast<HMENU>(static_cast<INT_PTR>(kSessionApply)),cls.hInstance,nullptr);
    CreateWindowW(L"BUTTON",L"&Cancelar",WS_CHILD|WS_VISIBLE|WS_CLIPSIBLINGS|WS_TABSTOP,0,0,94,32,sessionVst3Window,reinterpret_cast<HMENU>(static_cast<INT_PTR>(kSessionCancel)),cls.hInstance,nullptr);
    LayoutSessionEditor(sessionVst3Window);
    sessionVst3View=view.get();sessionVst3Frame.bind(sessionVst3Window,sessionVst3View);view->setFrame(&sessionVst3Frame);
    if(view->attached(sessionPluginContainer,kPlatformTypeHWND)!=kResultTrue){view->setFrame(nullptr);sessionVst3Frame.unbind();DestroyWindow(sessionVst3Window);sessionVst3View=nullptr;sessionPluginContainer=nullptr;return false;}
    sessionVst3ViewAttached=true;
    RECT client{};GetClientRect(sessionVst3Window,&client);ApplyVst3SessionPluginSize(sessionVst3Window,static_cast<int>(client.right-client.left),std::max(1,static_cast<int>(client.bottom-client.top)-kSessionFooter),true);
    ShowWindow(sessionVst3Window,SW_SHOW);UpdateWindow(sessionVst3Window);SetForegroundWindow(sessionVst3Window);
    MSG msg{};while(IsWindow(sessionVst3Window)&&InterlockedCompareExchange(&sessionAction,0,0)==0&&GetMessageW(&msg,nullptr,0,0)>0){if(ForwardTransportKey(msg))continue;TranslateMessage(&msg);DispatchMessageW(&msg);}
    sessionVst3ViewAttached=false;view->setFrame(nullptr);sessionVst3Frame.unbind();view->removed();
    if(sessionVst3Window&&IsWindow(sessionVst3Window))DestroyWindow(sessionVst3Window);
    sessionVst3View=nullptr;sessionPluginContainer=nullptr;
    return InterlockedCompareExchange(&sessionAction,0,0)==1;
}

void Vst3RealtimeLoop(Steinberg::Vst::IComponent* component,Steinberg::Vst::IAudioProcessor* processor,SessionHandles* ipc) {
    using namespace Steinberg;using namespace Steinberg::Vst;SetThreadPriority(GetCurrentThread(),THREAD_PRIORITY_HIGHEST);HostProcessData data;if(!data.prepare(*component,PluginIpc::kCapacityFrames,kSample32)){SetSessionState(ipc->shared,PluginIpc::Failed);return;}data.processMode=kRealtime;data.symbolicSampleSize=kSample32;ProcessContext context{};context.sampleRate=48000.;context.tempo=120.;data.processContext=&context;
    while(InterlockedCompareExchange(&ipc->shared->state,0,0)==PluginIpc::Editing){if(WaitForSingleObject(ipc->request,50)!=WAIT_OBJECT_0)continue;const LONG sequence=InterlockedCompareExchange(&ipc->shared->requestSequence,0,0);const int32 frames=std::clamp<int32>(InterlockedCompareExchange(&ipc->shared->frameCount,0,0),0,static_cast<int32>(PluginIpc::kCapacityFrames));if(frames<=0)continue;data.numSamples=frames;for(int32 bus=0;bus<data.numInputs;++bus)for(int32 c=0;c<data.inputs[bus].numChannels;++c){float* target=data.inputs[bus].channelBuffers32[c];std::fill(target,target+PluginIpc::kCapacityFrames,0.f);if(bus==0)for(int32 i=0;i<frames;++i)target[i]=ipc->shared->input[static_cast<size_t>(i)*2+static_cast<size_t>(std::min<int32>(c,1))];}for(int32 bus=0;bus<data.numOutputs;++bus)for(int32 c=0;c<data.outputs[bus].numChannels;++c)std::fill(data.outputs[bus].channelBuffers32[c],data.outputs[bus].channelBuffers32[c]+PluginIpc::kCapacityFrames,0.f);if(processor->process(data)==kResultOk&&data.numOutputs>0&&data.outputs[0].numChannels>0){for(int32 i=0;i<frames;++i)for(int32 c=0;c<2;++c)ipc->shared->output[static_cast<size_t>(i)*2+static_cast<size_t>(c)]=data.outputs[0].channelBuffers32[std::min<int32>(c,data.outputs[0].numChannels-1)][i];}else std::copy(ipc->shared->input,ipc->shared->input+static_cast<size_t>(frames)*2,ipc->shared->output);InterlockedExchange(&ipc->shared->responseSequence,sequence);SetEvent(ipc->response);}
}

bool RenderVst3(Steinberg::Vst::IComponent* component,Steinberg::Vst::IAudioProcessor* processor,const RawHeader& header,const std::vector<float>& source,std::vector<float>& result,PluginIpc::SharedBlock* progress) {
    using namespace Steinberg;using namespace Steinberg::Vst;constexpr int32 block=512;HostProcessData data;if(!data.prepare(*component,block,kSample32))return false;data.processMode=kOffline;data.symbolicSampleSize=kSample32;ProcessContext context{};context.sampleRate=header.sampleRate;context.tempo=120.;data.processContext=&context;result.assign(source.size(),0.f);for(uint64_t base=0;base<header.frames;base+=block){const int32 n=static_cast<int32>(std::min<uint64_t>(block,header.frames-base));data.numSamples=n;for(int32 bus=0;bus<data.numInputs;++bus)for(int32 c=0;c<data.inputs[bus].numChannels;++c){float* target=data.inputs[bus].channelBuffers32[c];std::fill(target,target+block,0.f);if(bus==0)for(int32 i=0;i<n;++i)target[i]=source[static_cast<size_t>((base+static_cast<uint64_t>(i))*header.channels+static_cast<uint32_t>(std::min<int32>(c,static_cast<int32>(header.channels)-1)))];}for(int32 bus=0;bus<data.numOutputs;++bus)for(int32 c=0;c<data.outputs[bus].numChannels;++c)std::fill(data.outputs[bus].channelBuffers32[c],data.outputs[bus].channelBuffers32[c]+block,0.f);if(processor->process(data)!=kResultOk||data.numOutputs<1||data.outputs[0].numChannels<1)return false;for(uint32_t c=0;c<header.channels;++c)for(int32 i=0;i<n;++i)result[static_cast<size_t>((base+static_cast<uint64_t>(i))*header.channels+c)]=data.outputs[0].channelBuffers32[std::min<int32>(static_cast<int32>(c),data.outputs[0].numChannels-1)][i];InterlockedExchange(&progress->progress,static_cast<LONG>(100*(base+static_cast<uint64_t>(n))/std::max<uint64_t>(1,header.frames)));}return true;
}

int SessionVst3(const std::wstring& plugin,const std::wstring& input,const std::wstring& output,const std::wstring& session) {
    using namespace Steinberg;using namespace Steinberg::Vst;RawHeader header{};std::vector<float> source;if(!ReadRaw(input,header,source))return 50;SessionHandles ipc;if(!ipc.open(session))return 51;std::string error;auto module=VST3::Hosting::Module::create(Utf8(plugin),error);if(!module){SetSessionState(ipc.shared,PluginIpc::Failed);return 52;}auto factory=module->getFactory();auto host=owned(new HostApplication);PluginContextFactory::instance().setPluginContext(host.get());factory.setHostContext(host.get());int resultCode=53;for(const auto& info:factory.classInfos())if(info.category()==kVstAudioEffectClass){PlugProvider provider(factory,info,true);if(!provider.initialize())continue;auto component=provider.getComponentPtr();FUnknownPtr<IAudioProcessor> processor(component.get());if(!component||!processor||component->getBusCount(kAudio,kInput)<1||component->getBusCount(kAudio,kOutput)<1)continue;component->activateBus(kAudio,kInput,0,true);component->activateBus(kAudio,kOutput,0,true);ProcessSetup realtimeSetup{};realtimeSetup.processMode=kRealtime;realtimeSetup.symbolicSampleSize=kSample32;realtimeSetup.maxSamplesPerBlock=PluginIpc::kCapacityFrames;realtimeSetup.sampleRate=48000.;if(processor->setupProcessing(realtimeSetup)!=kResultOk||component->setActive(true)!=kResultOk)continue;processor->setProcessing(true);SetSessionState(ipc.shared,PluginIpc::Editing);std::thread realtime(Vst3RealtimeLoop,component.get(),processor.get(),&ipc);const bool apply=ShowVst3SessionEditor(provider,plugin);SetSessionState(ipc.shared,apply?PluginIpc::Applying:PluginIpc::Cancelled);SetEvent(ipc.request);realtime.join();processor->setProcessing(false);component->setActive(false);if(!apply){resultCode=54;break;}ProcessSetup offlineSetup{};offlineSetup.processMode=kOffline;offlineSetup.symbolicSampleSize=kSample32;offlineSetup.maxSamplesPerBlock=512;offlineSetup.sampleRate=header.sampleRate;if(processor->setupProcessing(offlineSetup)!=kResultOk||component->setActive(true)!=kResultOk){resultCode=55;break;}processor->setProcessing(true);std::vector<float> rendered;const bool ok=RenderVst3(component.get(),processor.get(),header,source,rendered,ipc.shared)&&WriteRaw(output,header,rendered);processor->setProcessing(false);component->setActive(false);SetSessionState(ipc.shared,ok?PluginIpc::Completed:PluginIpc::Failed);resultCode=ok?0:56;break;}PluginContextFactory::instance().setPluginContext(nullptr);if(resultCode!=0&&InterlockedCompareExchange(&ipc.shared->state,0,0)!=PluginIpc::Cancelled)SetSessionState(ipc.shared,PluginIpc::Failed);return resultCode;
}

int SmokeProcess(const std::wstring& plugin,const std::wstring& output,bool vst3) {
    RawHeader header{{'O','H','A','U','D','R','A','W'},1,48000,2,4800};std::vector<float> samples(static_cast<size_t>(header.frames*header.channels));
    for(uint64_t frame=0;frame<header.frames;++frame){const float value=.1f*static_cast<float>(sin(6.283185307179586*440.0*static_cast<double>(frame)/header.sampleRate));samples[static_cast<size_t>(frame*2)]=value;samples[static_cast<size_t>(frame*2+1)]=value;}
    const std::wstring input=(std::filesystem::temp_directory_path()/(L"oh_plugin_smoke_"+std::to_wstring(GetCurrentProcessId())+L".raw")).wstring();if(!WriteRaw(input,header,samples))return 30;
    const int code=vst3?ProcessVst3(plugin,input,output,false):ProcessVst2(plugin,input,output,false);DeleteFileW(input.c_str());return code;
}
}

int wmain(int argc,wchar_t** argv) {
    SetErrorMode(SEM_FAILCRITICALERRORS|SEM_NOGPFAULTERRORBOX|SEM_NOOPENFILEERRORBOX);CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
    int code=2;if(argc==4&&wcscmp(argv[1],L"--scan")==0)code=Scan(argv[2],argv[3]);
    else if(argc==5&&wcscmp(argv[1],L"--process-vst2")==0)code=ProcessVst2(argv[2],argv[3],argv[4]);
    else if(argc==5&&wcscmp(argv[1],L"--process-vst3")==0)code=ProcessVst3(argv[2],argv[3],argv[4]);
    else if(argc==7&&wcscmp(argv[1],L"--session-vst2")==0){sessionMainWindow=reinterpret_cast<HWND>(static_cast<uintptr_t>(_wcstoui64(argv[6],nullptr,10)));code=SessionVst2(argv[2],argv[3],argv[4],argv[5]);}
    else if(argc==7&&wcscmp(argv[1],L"--session-vst3")==0){sessionMainWindow=reinterpret_cast<HWND>(static_cast<uintptr_t>(_wcstoui64(argv[6],nullptr,10)));code=SessionVst3(argv[2],argv[3],argv[4],argv[5]);}
    else if(argc==4&&wcscmp(argv[1],L"--smoke-vst2")==0)code=SmokeProcess(argv[2],argv[3],false);
    else if(argc==4&&wcscmp(argv[1],L"--smoke-vst3")==0)code=SmokeProcess(argv[2],argv[3],true);
    CoUninitialize();return code;
}
