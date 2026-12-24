#include <windows.h>
#include <windowsx.h>
#include <commctrl.h>
#include <commdlg.h>
#include <dlgs.h>
#include <shellapi.h>
#include <shlwapi.h>
#include <dwmapi.h>
#include <uxtheme.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cwctype>
#include <filesystem>
#include <fstream>
#include <memory>
#include <sstream>
#include <string>
#include <vector>
#include "SoundTouch.h"
#include "audio_document.h"
#include "silence.h"
#include "audio_export_profiles.h"
#include "audio_engine.h"
#include "equalizer_dsp.h"
#include "sample_rate_dsp.h"
#include "plugin_ipc.h"
#include "app_commands.h"
#include "resource.h"
#include "tools_dialogs.h"

#pragma comment(linker, "\"/manifestdependency:type='win32' name='Microsoft.Windows.Common-Controls' version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'\"")

constexpr UINT C_RECENT_BASE=2000;
constexpr UINT C_EQ_PRESET_BASE=3000;
constexpr int PANEL_REORDER=100;
constexpr int PANEL_AUDIO_EFFECTS=101;
constexpr int PANEL_COUNT=Studio::isolatePanel;
constexpr int STUDIO_SLIDER=25;

constexpr UINT WM_AUDIO_FINISHED = WM_APP + 2;
constexpr UINT WM_HIDE_TEMP_MENU = WM_APP + 3;
constexpr int TOP_H = 54, STATUS_H = 28, PANEL_W = 300;
constexpr int WAVE_SAFETY_PAD = 10;
constexpr COLORREF BG = RGB(19,21,27), PANEL = RGB(28,31,39), GRID = RGB(48,52,64);
constexpr COLORREF TEXT = RGB(224,228,236), MUTED = RGB(145,151,164), ACCENT = RGB(57,189,212);

struct EqPreset {
    std::wstring name;
    std::filesystem::path path;
    float master=1.0f;
    std::array<float,EQ_BAND_COUNT> bands{};
};

struct PanelPreset {
    std::wstring name;
    std::filesystem::path path;
    std::vector<float> values;
};

struct AppState {
    HWND hwnd{};
    HMENU menu{};
    HMENU recentMenu{};
    HMENU panelsMenu{};
    HACCEL accelerators{};
    HINSTANCE instance{};
    AudioDocument doc;
    AudioEngine engine;
    std::wstring exeDir, ffmpeg, ini;
    double viewStart = 0.0, viewSpan = 1.0;
    std::wstring savedExportOptions;
    size_t cursor = 0, dragAnchor = 0;
    bool selecting = false, dirtyPaint = true;
    int selectionEdgeDrag = -1;
    int activePanel = 1;
    bool menuBarVisible = true;
    bool menuTemporarilyVisible = false;
    bool toolbarVisible = true;
    bool statusBarVisible = true;
    bool repeatPlayback = false;
    bool repeatSelectionArmed = false;
    size_t repeatSelectionStart = 0, repeatSelectionEnd = 0;
    size_t repeatRangeStart = 0, repeatRangeEnd = 0;
    bool altPending = false;
    int activeSlider = -1;
    int activeSliderRow = -1;
    HFONT font{}, fontBold{}, fontSmall{};
    std::vector<std::wstring> recentFiles;
    std::vector<int> recentPanels{2,3,1};
    std::vector<int> panelOrder{1,2,3,4,5,6,7};
    Studio::Params studio=Studio::defaults();
    int cleanTool=0;
    int boostScroll=0;
    std::vector<EqPreset> eqPresets;
    int selectedEqPreset=-1;
    std::array<std::vector<PanelPreset>,PANEL_COUNT+1> panelPresets;
    std::array<int,PANEL_COUNT+1> selectedPanelPreset=[](){std::array<int,PANEL_COUNT+1> a{};a.fill(-1);return a;}();
} g;

int ShowAlert(const wchar_t* title,const wchar_t* message,bool yesNo);
void ShowAboutDialog();
void HandleCommand(UINT id);
bool CommandAvailable(UINT id);
bool LoadGeometry(const wchar_t* key,RECT& rect,int minWidth,int minHeight);
void SaveGeometry(const wchar_t* key,HWND window);
bool GeometryMaximized(const wchar_t* key);
void InvalidateAll();

HACCEL CreateAppAccelerators(){
    std::array<ACCEL,std::size(kAppShortcuts)> table{};
    for(size_t index=0;index<std::size(kAppShortcuts);++index){
        const auto& shortcut=kAppShortcuts[index];BYTE modifiers=FVIRTKEY;
        if(shortcut.modifiers&ShortcutControl)modifiers|=FCONTROL;
        if(shortcut.modifiers&ShortcutShift)modifiers|=FSHIFT;
        if(shortcut.modifiers&ShortcutAlt)modifiers|=FALT;
        table[index]={modifiers,shortcut.key,shortcut.command};
    }
    return CreateAcceleratorTableW(table.data(),static_cast<int>(table.size()));
}

enum class ToolbarMenu { None, Open, Save, Paste };
struct ToolbarItem {RECT mainRect{},dropRect{};UINT command{};const wchar_t* text{};ToolbarMenu menu=ToolbarMenu::None;};
int ToolbarHeight(){return g.toolbarVisible?TOP_H:0;}
int StatusHeight(){return g.statusBarVisible?STATUS_H:0;}
bool EffectPanel(int panel){return panel>=1&&panel<=PANEL_COUNT;}
bool PanelVisible(){return EffectPanel(g.activePanel)||g.activePanel==PANEL_REORDER||g.activePanel==PANEL_AUDIO_EFFECTS;}
std::vector<ToolbarItem> ToolbarItems(){
    std::vector<ToolbarItem> items;int x=12;auto plain=[&](int width,UINT command,const wchar_t* text){items.push_back({{x,9,x+width,44},{},command,text});x+=width+7;};
    auto split=[&](int mainWidth,UINT command,const wchar_t* text,ToolbarMenu menu){items.push_back({{x,9,x+mainWidth,44},{x+mainWidth,9,x+mainWidth+30,44},command,text,menu});x+=mainWidth+37;};
    split(78,C_OPEN,L"Abrir",ToolbarMenu::Open);split(84,C_SAVE,L"Guardar",ToolbarMenu::Save);split(72,C_PASTE,L"Pegar",ToolbarMenu::Paste);
    x+=8;plain(36,C_SET_SEL_START,L"[");plain(44,g.engine.isPlaying()?C_STOP:C_PLAY,g.engine.isPlaying()?L"■":L"►");plain(36,C_SET_SEL_END,L"]");return items;
}

bool ToolbarMenuAvailable(ToolbarMenu menu){
    switch(menu){
    case ToolbarMenu::Open:return true;
    case ToolbarMenu::Save:return CommandAvailable(C_SAVE_AS)||CommandAvailable(C_SAVE_SEL);
    case ToolbarMenu::Paste:return CommandAvailable(C_PASTE_NEW);
    default:return false;
    }
}

const wchar_t* PanelName(int panel){static const wchar_t* names[]={L"",L"Ajuste general",L"Ecualizador",L"Echo",L"Reverb",L"Potenciador",L"Limpiar",L"Aislamiento"};if(EffectPanel(panel))return names[panel];if(panel==PANEL_AUDIO_EFFECTS)return L"Un toque";if(panel==PANEL_REORDER)return L"Reordenar";return L"";}
UINT PanelCommand(int panel){switch(panel){case 1:return C_PANEL_GENERAL;case 2:return C_PANEL_EQ;case 3:return C_PANEL_ECHO;case 4:return C_PANEL_REVERB;case 5:return C_PANEL_BOOST;case 6:return C_PANEL_CLEAN;case 7:return C_PANEL_ISOLATE;case PANEL_AUDIO_EFFECTS:return C_PANEL_AUDIO_EFFECTS;default:return C_PANEL_REORDER;}}
wchar_t PanelShortcut(int panel){auto it=std::find(g.panelOrder.begin(),g.panelOrder.end(),panel);if(it==g.panelOrder.end())return 0;const size_t position=static_cast<size_t>(it-g.panelOrder.begin());if(position<9)return static_cast<wchar_t>(L'1'+position);if(position==9)return L'0';return 0;}
std::wstring PanelButtonLabel(int panel){if(panel==PANEL_REORDER)return L"R";if(panel==PANEL_AUDIO_EFFECTS)return L"U";wchar_t shortcut=PanelShortcut(panel);return shortcut?std::wstring(1,shortcut):L"–";}
int PanelFromShortcut(WPARAM key){size_t position=static_cast<size_t>(-1);if(key>=L'1'&&key<=L'9')position=static_cast<size_t>(key-L'1');else if(key==L'0')position=9;else if(key>=VK_NUMPAD1&&key<=VK_NUMPAD9)position=static_cast<size_t>(key-VK_NUMPAD1);else if(key==VK_NUMPAD0)position=9;return position<g.panelOrder.size()?g.panelOrder[position]:0;}
std::atomic<bool>* PanelBypass(int panel){if(Studio::panel(panel))return &g.engine.fx.studio.bypass[panel-Studio::boostPanel];switch(panel){case 1:return &g.engine.fx.generalBypass;case 2:return &g.engine.fx.eqBypass;case 3:return &g.engine.fx.echoBypass;case 4:return &g.engine.fx.reverbBypass;default:return nullptr;}}
bool PanelBypassed(int panel){auto* bypass=PanelBypass(panel);return bypass&&bypass->load(std::memory_order_relaxed);}
void TogglePanelBypass(int panel){if(auto* bypass=PanelBypass(panel)){const bool value=!bypass->load(std::memory_order_relaxed);bypass->store(value,std::memory_order_relaxed);std::wstring key=L"Bypass"+std::to_wstring(panel);WritePrivateProfileStringW(L"Effects",key.c_str(),value?L"1":L"0",g.ini.c_str());InvalidateAll();}}

std::wstring FormatTime(size_t frame) {
    double s = frame / 48000.0; int h = static_cast<int>(s/3600); s -= h*3600;
    int m = static_cast<int>(s/60); s -= m*60; wchar_t b[64];
    swprintf_s(b, L"%02d:%02d:%06.3f", h,m,s); return b;
}

void SetDark(HWND w) {
    BOOL dark=TRUE; DwmSetWindowAttribute(w, 20, &dark, sizeof(dark));
    SetWindowTheme(w, L"DarkMode_Explorer", nullptr);
}

void UpdateTitle() {
    std::wstring title = g.doc.path.empty() ? L"Sin título" : std::filesystem::path(g.doc.path).filename().wstring();
    if(g.doc.modified) title += L" *"; SetWindowTextW(g.hwnd,title.c_str());
}

void InvalidateAll() { InvalidateRect(g.hwnd,nullptr,FALSE); UpdateTitle(); }
void CapturePlaybackCursor(){if(g.engine.isPlaying())g.cursor=std::min(g.engine.position(),g.doc.frames());}
void StopPlaybackPreservingCursor(){CapturePlaybackCursor();g.engine.stop();}

void SaveSettings() {
    SaveGeometry(L"MainWindow",g.hwnd);
    WINDOWPLACEMENT wp{sizeof(wp)}; GetWindowPlacement(g.hwnd,&wp);
    wchar_t b[64]; auto wr=wp.rcNormalPosition;
    swprintf_s(b,L"%ld,%ld,%ld,%ld",wr.left,wr.top,wr.right,wr.bottom); WritePrivateProfileStringW(L"Window",L"Rect",b,g.ini.c_str());
    WritePrivateProfileStringW(L"Window",L"Maximized",wp.showCmd==SW_SHOWMAXIMIZED?L"1":L"0",g.ini.c_str());
    swprintf_s(b,L"%d",g.activePanel);WritePrivateProfileStringW(L"Panels",L"ActivePanel",b,g.ini.c_str());
    std::wstring panelHistory;for(size_t i=0;i<g.recentPanels.size();++i){if(i)panelHistory+=L",";panelHistory+=std::to_wstring(g.recentPanels[i]);}WritePrivateProfileStringW(L"Panels",L"Recent",panelHistory.c_str(),g.ini.c_str());
    std::wstring panelOrder;for(size_t i=0;i<g.panelOrder.size();++i){if(i)panelOrder+=L",";panelOrder+=std::to_wstring(g.panelOrder[i]);}WritePrivateProfileStringW(L"Panels",L"Order",panelOrder.c_str(),g.ini.c_str());
    for(size_t i=0;i<8;++i){std::wstring key=L"File"+std::to_wstring(i);WritePrivateProfileStringW(L"RecentFiles",key.c_str(),i<g.recentFiles.size()?g.recentFiles[i].c_str():L"",g.ini.c_str());}
    WritePrivateProfileStringW(L"View",L"MenuBar",g.menuBarVisible?L"1":L"0",g.ini.c_str());
    WritePrivateProfileStringW(L"View",L"Toolbar",g.toolbarVisible?L"1":L"0",g.ini.c_str());
    WritePrivateProfileStringW(L"View",L"StatusBar",g.statusBarVisible?L"1":L"0",g.ini.c_str());
    WritePrivateProfileStringW(L"Playback",L"Repeat",g.repeatPlayback?L"1":L"0",g.ini.c_str());
    swprintf_s(b,L"%.3f",g.engine.fx.gain.load()); WritePrivateProfileStringW(L"Effects",L"Gain",b,g.ini.c_str());
    swprintf_s(b,L"%.3f",g.engine.fx.eqMaster.load());WritePrivateProfileStringW(L"Effects",L"EqMaster",b,g.ini.c_str());for(int band=0;band<EQ_BAND_COUNT;++band){swprintf_s(b,L"%.3f",g.engine.fx.eqBandDb[band].load());std::wstring key=L"EqBand"+std::to_wstring(band);WritePrivateProfileStringW(L"Effects",key.c_str(),b,g.ini.c_str());}
    swprintf_s(b,L"%.3f",g.engine.fx.speed.load()); WritePrivateProfileStringW(L"Effects",L"Speed",b,g.ini.c_str());
    swprintf_s(b,L"%.3f",g.engine.fx.pitch.load()); WritePrivateProfileStringW(L"Effects",L"Pitch",b,g.ini.c_str());
    swprintf_s(b,L"%.0f",g.engine.fx.resampleRateHz.load()); WritePrivateProfileStringW(L"Effects",L"ResampleRateHz",b,g.ini.c_str());
    swprintf_s(b,L"%.0f",g.engine.fx.playbackRateHz.load()); WritePrivateProfileStringW(L"Effects",L"PlaybackRateHz",b,g.ini.c_str());
    swprintf_s(b,L"%.3f",g.engine.fx.echoDelayMs.load());WritePrivateProfileStringW(L"Effects",L"EchoDelayMs",b,g.ini.c_str());
    swprintf_s(b,L"%.3f",g.engine.fx.echoFeedback.load());WritePrivateProfileStringW(L"Effects",L"EchoFeedback",b,g.ini.c_str());
    swprintf_s(b,L"%.3f",g.engine.fx.echoMix.load());WritePrivateProfileStringW(L"Effects",L"EchoMix",b,g.ini.c_str());
    swprintf_s(b,L"%.3f",g.engine.fx.reverbRoom.load());WritePrivateProfileStringW(L"Effects",L"ReverbRoom",b,g.ini.c_str());
    swprintf_s(b,L"%.3f",g.engine.fx.reverbDamping.load());WritePrivateProfileStringW(L"Effects",L"ReverbDamping",b,g.ini.c_str());
    swprintf_s(b,L"%.3f",g.engine.fx.reverbMix.load());WritePrivateProfileStringW(L"Effects",L"ReverbMix",b,g.ini.c_str());
    for(int i=0;i<Studio::OH_COUNT;++i){
        swprintf_s(b,L"%.3f",g.studio[i]);
        WritePrivateProfileStringW(L"Effects",(L"Studio"+std::to_wstring(i)).c_str(),b,g.ini.c_str());
    }
    WritePrivateProfileStringW(L"Panels",L"CleanTool",std::to_wstring(g.cleanTool).c_str(),g.ini.c_str());
    for(int panel=1;panel<=PANEL_COUNT;++panel){std::wstring key=L"Bypass"+std::to_wstring(panel);WritePrivateProfileStringW(L"Effects",key.c_str(),PanelBypassed(panel)?L"1":L"0",g.ini.c_str());}
}

float IniFloat(const wchar_t* key,float fallback) { wchar_t b[64]; GetPrivateProfileStringW(L"Effects",key,L"",b,64,g.ini.c_str()); return *b?static_cast<float>(_wtof(b)):fallback; }

constexpr const wchar_t* LEGACY_GEOMETRY_REGISTRY=L"Software\\OH Audio Editor\\WindowGeometry";
std::wstring GeometryRegistryPath(){
    static std::wstring path;if(!path.empty())return path;unsigned long long hash=1469598103934665603ULL;
    for(wchar_t c:g.exeDir){hash^=static_cast<unsigned long long>(std::towlower(c));hash*=1099511628211ULL;}
    wchar_t suffix[32];swprintf_s(suffix,L"%016llX",hash);path=std::wstring(LEGACY_GEOMETRY_REGISTRY)+L"\\Installations\\"+suffix;return path;
}
bool ReadRegistryString(const std::wstring& path,const wchar_t* name,std::wstring& value){
    HKEY key{};if(RegOpenKeyExW(HKEY_CURRENT_USER,path.c_str(),0,KEY_QUERY_VALUE,&key)!=ERROR_SUCCESS)return false;DWORD type=0,bytes=0;
    LONG result=RegQueryValueExW(key,name,nullptr,&type,nullptr,&bytes);if(result!=ERROR_SUCCESS||type!=REG_SZ||bytes<sizeof(wchar_t)){RegCloseKey(key);return false;}
    value.resize(bytes/sizeof(wchar_t));result=RegQueryValueExW(key,name,nullptr,&type,reinterpret_cast<BYTE*>(value.data()),&bytes);RegCloseKey(key);
    if(result!=ERROR_SUCCESS)return false;value.resize(wcsnlen_s(value.c_str(),value.size()));return true;
}
bool ReadGeometryValue(const wchar_t* name,std::wstring& value){
    if(ReadRegistryString(GeometryRegistryPath(),name,value))return true;
    wchar_t iniValue[128];GetPrivateProfileStringW(L"DialogGeometry",name,L"",iniValue,128,g.ini.c_str());if(*iniValue){value=iniValue;return true;}
    return ReadRegistryString(LEGACY_GEOMETRY_REGISTRY,name,value);
}
void WriteGeometryValue(const wchar_t* name,const std::wstring& value){
    const std::wstring path=GeometryRegistryPath();HKEY key{};DWORD disposition=0;
    if(RegCreateKeyExW(HKEY_CURRENT_USER,path.c_str(),0,nullptr,REG_OPTION_NON_VOLATILE,KEY_SET_VALUE,nullptr,&key,&disposition)==ERROR_SUCCESS){RegSetValueExW(key,name,0,REG_SZ,reinterpret_cast<const BYTE*>(value.c_str()),static_cast<DWORD>((value.size()+1)*sizeof(wchar_t)));RegCloseKey(key);}
    WritePrivateProfileStringW(L"DialogGeometry",name,value.c_str(),g.ini.c_str());
}
bool GeometryMaximized(const wchar_t* key){std::wstring name=std::wstring(key)+L".Maximized",value;return ReadGeometryValue(name.c_str(),value)&&value==L"1";}

RECT ClampToVisibleWorkArea(RECT rect,int minWidth,int minHeight){
    (void)minWidth;(void)minHeight;const int width=rect.right-rect.left,height=rect.bottom-rect.top;
    RECT titleProbe{rect.left,rect.top,std::min<LONG>(rect.right,rect.left+240),std::min<LONG>(rect.bottom,rect.top+48)};
    if(MonitorFromRect(&titleProbe,MONITOR_DEFAULTTONULL))return {rect.left,rect.top,rect.left+width,rect.top+height};
    HMONITOR monitor=MonitorFromRect(&rect,MONITOR_DEFAULTTONEAREST);MONITORINFO info{sizeof(info)};GetMonitorInfoW(monitor,&info);RECT work=info.rcWork;
    LONG left=work.left+std::min<LONG>(32,std::max(0L,work.right-work.left-240));LONG top=work.top+std::min<LONG>(32,std::max(0L,work.bottom-work.top-48));
    return {left,top,left+width,top+height};
}

bool LoadGeometry(const wchar_t* key,RECT& rect,int minWidth,int minHeight){
    std::wstring stored;if(!ReadGeometryValue(key,stored))return false;long l,t,r,b;
    if(swscanf_s(stored.c_str(),L"%ld,%ld,%ld,%ld",&l,&t,&r,&b)!=4||r-l<120||b-t<80)return false;
    rect=ClampToVisibleWorkArea({l,t,r,b},minWidth,minHeight);return true;
}

void SaveGeometry(const wchar_t* key,HWND window){
    if(!window||!IsWindow(window))return;WINDOWPLACEMENT placement{sizeof(placement)};if(!GetWindowPlacement(window,&placement))return;
    if(!IsIconic(window)&&!IsZoomed(window)){RECT r{};if(GetWindowRect(window,&r)){wchar_t value[128];swprintf_s(value,L"%ld,%ld,%ld,%ld",r.left,r.top,r.right,r.bottom);WriteGeometryValue(key,value);}}
    else{std::wstring existing;if(!ReadGeometryValue(key,existing)){RECT r=placement.rcNormalPosition;wchar_t value[128];swprintf_s(value,L"%ld,%ld,%ld,%ld",r.left,r.top,r.right,r.bottom);WriteGeometryValue(key,value);}}
    const std::wstring maxKey=std::wstring(key)+L".Maximized";WriteGeometryValue(maxKey.c_str(),placement.showCmd==SW_SHOWMAXIMIZED?L"1":L"0");
    WritePrivateProfileStringW(nullptr,nullptr,nullptr,g.ini.c_str());
}

LRESULT CALLBACK FileDialogParentProc(HWND dialog,UINT message,WPARAM wp,LPARAM lp,UINT_PTR subclassId,DWORD_PTR data){
    auto* geometryKey=reinterpret_cast<const wchar_t*>(data);
    if(message==WM_EXITSIZEMOVE)SaveGeometry(geometryKey,dialog);
    if(message==WM_SYSCOMMAND&&(wp&0xFFF0)==SC_MAXIMIZE)SaveGeometry(geometryKey,dialog);
    if(message==WM_NCDESTROY){SaveGeometry(geometryKey,dialog);RemoveWindowSubclass(dialog,FileDialogParentProc,subclassId);}
    return DefSubclassProc(dialog,message,wp,lp);
}

UINT_PTR CALLBACK FileDialogHook(HWND hook,UINT message,WPARAM controlId,LPARAM param){
    if(message==WM_INITDIALOG){auto* ofn=reinterpret_cast<OPENFILENAMEW*>(param);SetWindowLongPtrW(hook,DWLP_USER,reinterpret_cast<LONG_PTR>(ofn));SetWindowSubclass(GetParent(hook),FileDialogParentProc,0x4F484745,static_cast<DWORD_PTR>(ofn->lCustData));PostMessageW(hook,WM_APP+77,0,0);SetTimer(hook,77,100,nullptr);return TRUE;}
    auto* ofn=reinterpret_cast<OPENFILENAMEW*>(GetWindowLongPtrW(hook,DWLP_USER));
    if((message==WM_APP+77||(message==WM_TIMER&&controlId==77))&&ofn){if(message==WM_TIMER)KillTimer(hook,77);HWND dialog=GetParent(hook);auto* geometryKey=reinterpret_cast<const wchar_t*>(ofn->lCustData);RECT r;if(LoadGeometry(geometryKey,r,540,400)){SetWindowPos(dialog,nullptr,r.left,r.top,r.right-r.left,r.bottom-r.top,SWP_NOZORDER|SWP_NOACTIVATE);if(GeometryMaximized(geometryKey))ShowWindow(dialog,SW_MAXIMIZE);}return TRUE;}
    return FALSE;
}

bool ConfirmDiscard() {
    if(!g.doc.modified) return true;
    return ShowAlert(L"Cambios sin guardar",L"Hay cambios sin guardar. ¿Deseas descartarlos?",true)==IDYES;
}

std::wstring PickFileFiltered(bool save,const wchar_t* title,const wchar_t* geometryKey,const wchar_t* filter,const wchar_t* initial=L"",const wchar_t* defExt=L"wav") {
    std::array<wchar_t,32768> file{}; if(initial) wcsncpy_s(file.data(),file.size(),initial,_TRUNCATE);
    OPENFILENAMEW ofn{sizeof(ofn)}; ofn.hwndOwner=g.hwnd; ofn.lpstrTitle=title; ofn.lpstrFile=file.data(); ofn.nMaxFile=static_cast<DWORD>(file.size());
    ofn.lpstrFilter=filter;ofn.nFilterIndex=1;ofn.lpstrDefExt=defExt;ofn.Flags=OFN_EXPLORER|OFN_ENABLEHOOK|OFN_ENABLESIZING|OFN_PATHMUSTEXIST|(save?OFN_OVERWRITEPROMPT:OFN_FILEMUSTEXIST);ofn.lpfnHook=FileDialogHook;ofn.lCustData=reinterpret_cast<LPARAM>(geometryKey);
    return (save?GetSaveFileNameW(&ofn):GetOpenFileNameW(&ofn))?file.data():L"";
}

constexpr const wchar_t* kSaveExtensions[]={L".wav",L".mp3",L".flac",L".ogg",L".opus",L".m4a",L".m4b",L".mp4",L".aac",L".wma",L".gsm",L".vox",L".raw",L".rss",L".amr"};
struct AudioSaveDialogData {
    const wchar_t* geometryKey;
    std::wstring options;
    std::vector<AudioExportProfile> profiles;
};

void FillAudioAttributes(HWND hook,OPENFILENAMEW* ofn,bool restore=false){
    auto* data=reinterpret_cast<AudioSaveDialogData*>(ofn->lCustData);
    const size_t index=std::min<size_t>(ofn->nFilterIndex-1,std::size(kSaveExtensions)-1);
    data->profiles=AudioExportProfiles(kSaveExtensions[index]);
    HWND combo=GetDlgItem(hook,IDC_AUDIO_ATTRIBUTES);SendMessageW(combo,CB_RESETCONTENT,0,0);
    size_t selected=0;
    for(size_t i=0;i<data->profiles.size();++i){SendMessageW(combo,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(data->profiles[i].label.c_str()));if(restore&&data->profiles[i].options==data->options)selected=i;}
    SendMessageW(combo,CB_SETCURSEL,selected,0);
    SendMessageW(GetParent(hook),CDM_SETDEFEXT,0,reinterpret_cast<LPARAM>(kSaveExtensions[index]+1));
}

void LayoutAudioAttributes(HWND hook){
    HWND type=GetDlgItem(GetParent(hook),cmb1),combo=GetDlgItem(hook,IDC_AUDIO_ATTRIBUTES);
    RECT typeRect{},comboRect{};
    if(type&&combo&&GetWindowRect(type,&typeRect)&&GetWindowRect(combo,&comboRect)){
        MapWindowPoints(nullptr,hook,reinterpret_cast<POINT*>(&typeRect),2);
        MapWindowPoints(nullptr,hook,reinterpret_cast<POINT*>(&comboRect),2);
        SetWindowPos(combo,nullptr,typeRect.left,comboRect.top,typeRect.right-typeRect.left,comboRect.bottom-comboRect.top,SWP_NOZORDER|SWP_NOACTIVATE);
        RECT labelRect{};HWND typeLabel=GetDlgItem(GetParent(hook),stc2),label=GetDlgItem(hook,IDC_AUDIO_ATTRIBUTES_LABEL);
        if(GetWindowRect(typeLabel,&labelRect)){
            MapWindowPoints(nullptr,hook,reinterpret_cast<POINT*>(&labelRect),2);
            SetWindowPos(label,nullptr,labelRect.left,comboRect.top+3,typeRect.left-labelRect.left-5,labelRect.bottom-labelRect.top,SWP_NOZORDER|SWP_NOACTIVATE);
        }
        auto font=SendMessageW(type,WM_GETFONT,0,0);SendMessageW(combo,WM_SETFONT,font,TRUE);SendMessageW(label,WM_SETFONT,font,TRUE);
        int widest=0;HDC dc=GetDC(combo);auto previous=SelectObject(dc,reinterpret_cast<HFONT>(font));
        auto* ofn=reinterpret_cast<OPENFILENAMEW*>(GetWindowLongPtrW(hook,DWLP_USER));
        if(ofn){auto* data=reinterpret_cast<AudioSaveDialogData*>(ofn->lCustData);for(const auto& profile:data->profiles){SIZE size{};GetTextExtentPoint32W(dc,profile.label.c_str(),static_cast<int>(profile.label.size()),&size);widest=std::max(widest,static_cast<int>(size.cx));}}
        SelectObject(dc,previous);ReleaseDC(combo,dc);SendMessageW(combo,CB_SETDROPPEDWIDTH,widest+32,0);
    }
}

UINT_PTR CALLBACK AudioSaveDialogHook(HWND hook,UINT message,WPARAM wp,LPARAM lp){
    if(message==WM_INITDIALOG){
        auto* ofn=reinterpret_cast<OPENFILENAMEW*>(lp);auto* data=reinterpret_cast<AudioSaveDialogData*>(ofn->lCustData);
        SetWindowLongPtrW(hook,DWLP_USER,reinterpret_cast<LONG_PTR>(ofn));
        SetWindowSubclass(GetParent(hook),FileDialogParentProc,0x4F484745,reinterpret_cast<DWORD_PTR>(data->geometryKey));
        FillAudioAttributes(hook,ofn,true);SetTimer(hook,77,100,nullptr);return TRUE;
    }
    auto* ofn=reinterpret_cast<OPENFILENAMEW*>(GetWindowLongPtrW(hook,DWLP_USER));if(!ofn)return FALSE;
    if(message==WM_TIMER&&wp==77){
        KillTimer(hook,77);auto* data=reinterpret_cast<AudioSaveDialogData*>(ofn->lCustData);RECT r{};
        if(LoadGeometry(data->geometryKey,r,540,400)){SetWindowPos(GetParent(hook),nullptr,r.left,r.top,r.right-r.left,r.bottom-r.top,SWP_NOZORDER|SWP_NOACTIVATE);if(GeometryMaximized(data->geometryKey))ShowWindow(GetParent(hook),SW_MAXIMIZE);}
        LayoutAudioAttributes(hook);return TRUE;
    }
    if(message==WM_SIZE){LayoutAudioAttributes(hook);return FALSE;}
    if(message==WM_NOTIFY){
        const auto* notification=reinterpret_cast<OFNOTIFYW*>(lp);
        if(notification->hdr.code==CDN_INITDONE){LayoutAudioAttributes(hook);return TRUE;}
        if(notification->hdr.code==CDN_TYPECHANGE){
            FillAudioAttributes(hook,ofn);LayoutAudioAttributes(hook);
            // Keep an existing filename consistent with the selected encoder/container.
            HWND nameControl=GetDlgItem(GetParent(hook),cmb13);if(!nameControl)nameControl=GetDlgItem(GetParent(hook),edt1);
            wchar_t name[32768]{};GetWindowTextW(nameControl,name,32768);
            std::filesystem::path filename(name);
            if(filename.has_extension()&&filename.wstring().find(L'*')==std::wstring::npos){filename.replace_extension(kSaveExtensions[ofn->nFilterIndex-1]);SetWindowTextW(nameControl,filename.c_str());}
            return TRUE;
        }
        if(notification->hdr.code==CDN_FILEOK){
            std::wstring ext=std::filesystem::path(ofn->lpstrFile).extension().wstring();std::transform(ext.begin(),ext.end(),ext.begin(),::towlower);
            if(ext!=kSaveExtensions[ofn->nFilterIndex-1]){
                MessageBoxW(GetParent(hook),L"Selecciona el tipo de archivo correspondiente a la extensión del nombre para elegir sus atributos.",L"Tipo de archivo",MB_OK|MB_ICONINFORMATION);
                SetWindowLongPtrW(hook,DWLP_MSGRESULT,1);return TRUE;
            }
            auto* data=reinterpret_cast<AudioSaveDialogData*>(ofn->lCustData);
            const LRESULT selected=SendDlgItemMessageW(hook,IDC_AUDIO_ATTRIBUTES,CB_GETCURSEL,0,0);
            if(selected>=0&&static_cast<size_t>(selected)<data->profiles.size())data->options=data->profiles[selected].options;
        }
    }
    return FALSE;
}

std::wstring PickAudioSave(const wchar_t* title,const wchar_t* geometryKey,const wchar_t* initial,std::wstring& options){
    static const wchar_t filter[]=L"WAV sin pérdida\0*.wav\0MP3\0*.mp3\0FLAC\0*.flac\0Ogg Vorbis\0*.ogg\0Opus\0*.opus\0MPEG-4/AAC (M4A)\0*.m4a\0Audiolibro AAC (M4B)\0*.m4b\0MPEG-4 (MP4)\0*.mp4\0AAC\0*.aac\0Windows Media\0*.wma\0GSM\0*.gsm\0VOX\0*.vox\0RAW\0*.raw\0RSS con MP3\0*.rss\0AMR\0*.amr\0\0";
    std::array<wchar_t,32768> file{};if(initial)wcsncpy_s(file.data(),file.size(),initial,_TRUNCATE);
    AudioSaveDialogData data{geometryKey,options,{}};
    OPENFILENAMEW ofn{sizeof(ofn)};ofn.hwndOwner=g.hwnd;ofn.hInstance=g.instance;ofn.lpstrTitle=title;ofn.lpstrFilter=filter;ofn.nFilterIndex=1;
    std::wstring ext=std::filesystem::path(file.data()).extension().wstring();std::transform(ext.begin(),ext.end(),ext.begin(),::towlower);
    for(size_t i=0;i<std::size(kSaveExtensions);++i)if(ext==kSaveExtensions[i])ofn.nFilterIndex=static_cast<DWORD>(i+1);
    ofn.lpstrDefExt=kSaveExtensions[ofn.nFilterIndex-1]+1;ofn.lpstrFile=file.data();ofn.nMaxFile=static_cast<DWORD>(file.size());
    ofn.Flags=OFN_EXPLORER|OFN_ENABLEHOOK|OFN_ENABLETEMPLATE|OFN_ENABLESIZING|OFN_PATHMUSTEXIST|OFN_OVERWRITEPROMPT;
    ofn.lpTemplateName=MAKEINTRESOURCEW(IDD_AUDIO_ATTRIBUTES);ofn.lpfnHook=AudioSaveDialogHook;ofn.lCustData=reinterpret_cast<LPARAM>(&data);
    if(!GetSaveFileNameW(&ofn))return L"";options=data.options;return file.data();
}

std::wstring PickFile(bool save,const wchar_t* title,const wchar_t* geometryKey,const wchar_t* initial=L"",const wchar_t* defExt=L"wav") {
    static const wchar_t filter[] = L"Audio compatible\0*.mp3;*.mp4;*.wav;*.wma;*.m4a;*.m4b;*.ogg;*.opus;*.flac;*.aac;*.gsm;*.vox;*.raw;*.rss;*.amr\0WAV sin pérdida\0*.wav\0MP3\0*.mp3\0FLAC\0*.flac\0Ogg/Opus\0*.ogg;*.opus\0MPEG-4/AAC\0*.m4a;*.m4b;*.mp4;*.aac\0Windows Media\0*.wma\0Todos los archivos\0*.*\0\0";
    return PickFileFiltered(save,title,geometryKey,filter,initial,defExt);
}

std::wstring PickEqPresetFile(bool save,const wchar_t* title,const wchar_t* geometryKey,const wchar_t* initial=L"") {
    static const wchar_t filter[]=L"Preset de ecualizador OH\0*.oheq\0Todos los archivos\0*.*\0\0";
    return PickFileFiltered(save,title,geometryKey,filter,initial,L"oheq");
}

std::wstring PickEqPresetImportFile(const wchar_t* title,const wchar_t* geometryKey) {
    static const wchar_t filter[]=L"Presets de ecualizador OH\0*.oheq;*.oheqpack\0Preset individual OH\0*.oheq\0Paquete de presets OH\0*.oheqpack\0Todos los archivos\0*.*\0\0";
    return PickFileFiltered(false,title,geometryKey,filter,L"",L"oheq");
}

std::wstring PickEqPresetCollectionFile(bool save,const wchar_t* title,const wchar_t* geometryKey,const wchar_t* initial=L"") {
    static const wchar_t filter[]=L"Paquete de presets de ecualizador OH\0*.oheqpack\0Todos los archivos\0*.*\0\0";
    return PickFileFiltered(save,title,geometryKey,filter,initial,L"oheqpack");
}

std::wstring MenuSafeName(const std::wstring& text){std::wstring result;for(wchar_t c:text){result+=c;if(c==L'&')result+=L'&';}return result;}
void RefreshRecentMenu(){if(!g.recentMenu)return;while(GetMenuItemCount(g.recentMenu)>0)DeleteMenu(g.recentMenu,0,MF_BYPOSITION);if(g.recentFiles.empty())AppendMenuW(g.recentMenu,MF_STRING|MF_GRAYED,C_RECENT_BASE,L"(Vacío)");else for(size_t i=0;i<g.recentFiles.size()&&i<8;++i){std::wstring name=MenuSafeName(std::filesystem::path(g.recentFiles[i]).filename().wstring());AppendMenuW(g.recentMenu,MF_STRING,C_RECENT_BASE+static_cast<UINT>(i),name.c_str());}}
void AddRecentFile(const std::wstring& path){if(path.empty())return;auto same=[&](const std::wstring& item){return _wcsicmp(item.c_str(),path.c_str())==0;};std::erase_if(g.recentFiles,same);g.recentFiles.insert(g.recentFiles.begin(),path);if(g.recentFiles.size()>8)g.recentFiles.resize(8);for(size_t i=0;i<8;++i){std::wstring key=L"File"+std::to_wstring(i);WritePrivateProfileStringW(L"RecentFiles",key.c_str(),i<g.recentFiles.size()?g.recentFiles[i].c_str():L"",g.ini.c_str());}RefreshRecentMenu();}
void SetRadioStyle(HMENU menu,UINT command){MENUITEMINFOW item{sizeof(item)};item.fMask=MIIM_FTYPE;if(GetMenuItemInfoW(menu,command,FALSE,&item)){item.fType|=MFT_RADIOCHECK;SetMenuItemInfoW(menu,command,FALSE,&item);}}
void RefreshPanelsMenu(){if(!g.panelsMenu)return;while(GetMenuItemCount(g.panelsMenu)>0)DeleteMenu(g.panelsMenu,0,MF_BYPOSITION);for(int panel:g.panelOrder){std::wstring label=PanelName(panel);if(wchar_t shortcut=PanelShortcut(panel)){label+=L"\t";label+=shortcut;}UINT command=PanelCommand(panel);AppendMenuW(g.panelsMenu,MF_STRING,command,label.c_str());SetRadioStyle(g.panelsMenu,command);}AppendMenuW(g.panelsMenu,MF_SEPARATOR,0,nullptr);AppendMenuW(g.panelsMenu,MF_STRING,C_PANEL_AUDIO_EFFECTS,L"Un toque\tU");SetRadioStyle(g.panelsMenu,C_PANEL_AUDIO_EFFECTS);AppendMenuW(g.panelsMenu,MF_STRING,C_PANEL_REORDER,L"Reordenar\tR");SetRadioStyle(g.panelsMenu,C_PANEL_REORDER);}
void PersistPanelOrder(){std::wstring value;for(size_t i=0;i<g.panelOrder.size();++i){if(i)value+=L",";value+=std::to_wstring(g.panelOrder[i]);}WritePrivateProfileStringW(L"Panels",L"Order",value.c_str(),g.ini.c_str());}
void MovePanel(size_t index,int direction){if(index>=g.panelOrder.size())return;const ptrdiff_t target=static_cast<ptrdiff_t>(index)+direction;if(target<0||target>=static_cast<ptrdiff_t>(g.panelOrder.size()))return;std::swap(g.panelOrder[index],g.panelOrder[static_cast<size_t>(target)]);PersistPanelOrder();RefreshPanelsMenu();DrawMenuBar(g.hwnd);InvalidateAll();}
void ActivatePanel(int panel){if(!EffectPanel(panel)&&panel!=PANEL_REORDER&&panel!=PANEL_AUDIO_EFFECTS)return;if(g.activePanel==panel)g.activePanel=0;else{g.activePanel=panel;std::erase(g.recentPanels,panel);g.recentPanels.push_back(panel);while(g.recentPanels.size()>3)g.recentPanels.erase(g.recentPanels.begin());}g.activeSlider=-1;g.activeSliderRow=-1;DrawMenuBar(g.hwnd);InvalidateAll();}

struct ProgressDialogData {std::wstring status;int percent=0;bool cancelled=false;HWND cancelButton{};};
LRESULT CALLBACK ProgressProc(HWND w,UINT m,WPARAM wp,LPARAM lp){auto* p=reinterpret_cast<ProgressDialogData*>(GetWindowLongPtrW(w,GWLP_USERDATA));
    if(m==WM_CREATE){p=reinterpret_cast<ProgressDialogData*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);SetWindowLongPtrW(w,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(p));p->cancelButton=CreateWindowW(L"BUTTON",L"Cancelar",WS_CHILD|WS_VISIBLE|WS_TABSTOP,306,88,92,32,w,(HMENU)IDCANCEL,g.instance,nullptr);SendMessageW(p->cancelButton,WM_SETFONT,reinterpret_cast<WPARAM>(g.font),TRUE);SetWindowTheme(p->cancelButton,L"DarkMode_Explorer",nullptr);SetDark(w);return 0;}
    if(m==WM_COMMAND&&LOWORD(wp)==IDCANCEL){if(p){p->cancelled=true;p->status=L"Cancelando…";EnableWindow(p->cancelButton,FALSE);InvalidateRect(w,nullptr,FALSE);}return 0;}
    if(m==WM_CLOSE){if(p){p->cancelled=true;p->status=L"Cancelando…";EnableWindow(p->cancelButton,FALSE);InvalidateRect(w,nullptr,FALSE);}return 0;}
    if(m==WM_SIZE&&p){RECT c;GetClientRect(w,&c);MoveWindow(p->cancelButton,std::max(18L,c.right-110),std::max(82L,c.bottom-48),92,32,TRUE);return 0;}
    if(m==WM_GETMINMAXINFO){reinterpret_cast<MINMAXINFO*>(lp)->ptMinTrackSize={420,160};return 0;}
    if(m==WM_EXITSIZEMOVE){SaveGeometry(L"ProgressDialog",w);return 0;}if(m==WM_SYSCOMMAND&&(wp&0xFFF0)==SC_MAXIMIZE)SaveGeometry(L"ProgressDialog",w);
    if(m==WM_DESTROY){SaveGeometry(L"ProgressDialog",w);return 0;}
    if(m==WM_ERASEBKGND)return 1;
    if(m==WM_PAINT&&p){PAINTSTRUCT ps;HDC dc=BeginPaint(w,&ps);RECT c;GetClientRect(w,&c);HBRUSH bg=CreateSolidBrush(PANEL);FillRect(dc,&c,bg);DeleteObject(bg);SelectObject(dc,g.font);SetBkMode(dc,TRANSPARENT);SetTextColor(dc,TEXT);RECT status{20,14,c.right-20,40};DrawTextW(dc,p->status.c_str(),-1,&status,DT_LEFT|DT_VCENTER|DT_SINGLELINE|DT_END_ELLIPSIS);RECT bar{20,48,c.right-20,78};HBRUSH trough=CreateSolidBrush(RGB(42,46,56));FillRect(dc,&bar,trough);DeleteObject(trough);RECT fill=bar;fill.right=fill.left+static_cast<LONG>((fill.right-fill.left)*std::clamp(p->percent,0,100)/100.0);HBRUSH accent=CreateSolidBrush(ACCENT);FillRect(dc,&fill,accent);DeleteObject(accent);wchar_t percentage[16];swprintf_s(percentage,L"%d%%",std::clamp(p->percent,0,100));SetTextColor(dc,TEXT);DrawTextW(dc,percentage,-1,&bar,DT_CENTER|DT_VCENTER|DT_SINGLELINE);EndPaint(w,&ps);return 0;}
    return DefWindowProcW(w,m,wp,lp);
}

HWND BeginProgress(const wchar_t* title,ProgressDialogData& data){RECT owner;GetWindowRect(g.hwnd,&owner);RECT geometry{owner.left+100,owner.top+100,owner.left+540,owner.top+280};LoadGeometry(L"ProgressDialog",geometry,420,160);HWND w=CreateWindowExW(WS_EX_DLGMODALFRAME,L"OHProgress",title,WS_POPUP|WS_CAPTION|WS_SYSMENU|WS_THICKFRAME,geometry.left,geometry.top,geometry.right-geometry.left,geometry.bottom-geometry.top,g.hwnd,nullptr,g.instance,&data);if(w){EnableWindow(g.hwnd,FALSE);ShowWindow(w,SW_SHOW);UpdateWindow(w);}return w;}
bool UpdateProgress(HWND dialog,ProgressDialogData& data,int percent,const std::wstring& status){data.percent=std::clamp(percent,0,100);data.status=status;if(dialog){InvalidateRect(dialog,nullptr,FALSE);UpdateWindow(dialog);}MSG msg;while(PeekMessageW(&msg,nullptr,0,0,PM_REMOVE)){if(msg.message==WM_QUIT){data.cancelled=true;PostQuitMessage(static_cast<int>(msg.wParam));break;}if(!dialog||!IsDialogMessageW(dialog,&msg)){TranslateMessage(&msg);DispatchMessageW(&msg);}}return !data.cancelled;}
void EndProgress(HWND dialog){if(dialog&&IsWindow(dialog)){SaveGeometry(L"ProgressDialog",dialog);DestroyWindow(dialog);}EnableWindow(g.hwnd,TRUE);SetForegroundWindow(g.hwnd);}

bool OpenPath(const std::wstring& path) {
    if(path.empty()||!ConfirmDiscard()) return false; StopPlaybackPreservingCursor();
    AudioDocument fresh; std::wstring error;ProgressDialogData progress{L"Preparando apertura…"};HWND dialog=BeginProgress(L"Abriendo audio",progress);
    const bool loaded=LoadAudioWithFFmpeg(g.ffmpeg,path,fresh,error,[&](int value,const std::wstring& status){return UpdateProgress(dialog,progress,value,status);});const bool cancelled=progress.cancelled;EndProgress(dialog);
    if(loaded) {
        std::lock_guard lock(g.doc.mutex); g.doc.samples=std::move(fresh.samples); g.doc.waveformPyramid=std::move(fresh.waveformPyramid); g.doc.sampleRate=fresh.sampleRate; g.doc.channels=fresh.channels;
        g.doc.path=fresh.path; g.savedExportOptions.clear(); g.doc.modified=false; g.doc.clearSelection(); g.doc.undoStack.clear(); g.doc.redoStack.clear();
        g.cursor=0; g.viewStart=0; g.viewSpan=std::max(.01,g.doc.frames()/48000.0);
        AddRecentFile(g.doc.path);
    } else {if(!cancelled)ShowAlert(L"No se pudo abrir",error.c_str(),false);InvalidateAll();return false;}
    InvalidateAll();return true;
}

bool SaveTo(std::wstring path,bool selection,const std::wstring& options={}) {
    if(path.empty()) return false; StopPlaybackPreservingCursor();
    size_t a=0,b=g.doc.frames(); if(selection){a=g.doc.selStart;b=g.doc.selEnd;}
    std::wstring error;ProgressDialogData progress{L"Preparando guardado…"};HWND dialog=BeginProgress(selection?L"Guardando selección":L"Guardando audio",progress);bool ok=SaveAudioWithFFmpeg(g.ffmpeg,path,g.doc,a,b,error,[&](int value,const std::wstring& status){return UpdateProgress(dialog,progress,value,status);},options);const bool cancelled=progress.cancelled;EndProgress(dialog);
    if(!ok&&!cancelled) ShowAlert(L"No se pudo guardar",error.c_str(),false);
    else if(ok&&!selection){g.doc.path=path;g.savedExportOptions=options;g.doc.modified=false;UpdateTitle();}
    return ok;
}

void SaveCurrent(bool as=false) {
    std::wstring path=g.doc.path,options=g.savedExportOptions; if(as||path.empty()) path=PickAudioSave(L"Guardar audio como",L"SaveAudio",path.c_str(),options); if(!path.empty()) SaveTo(path,false,options);
}

struct PromptData { const wchar_t* title; const wchar_t* label; double value,min,max; bool ok=false; HWND edit{}; };
LRESULT CALLBACK PromptProc(HWND w,UINT m,WPARAM wp,LPARAM lp) {
    auto* p=reinterpret_cast<PromptData*>(GetWindowLongPtrW(w,GWLP_USERDATA));
    if(m==WM_CREATE){p=reinterpret_cast<PromptData*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);SetWindowLongPtrW(w,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(p));
        CreateWindowW(L"STATIC",p->label,WS_CHILD|WS_VISIBLE,18,20,330,24,w,nullptr,g.instance,nullptr);
        p->edit=CreateWindowExW(WS_EX_CLIENTEDGE,L"EDIT",L"",WS_CHILD|WS_VISIBLE|WS_TABSTOP|ES_AUTOHSCROLL,18,52,330,30,w,(HMENU)10,g.instance,nullptr);
        wchar_t b[64];swprintf_s(b,L"%.3f",p->value);SetWindowTextW(p->edit,b);SendMessageW(p->edit,EM_SETSEL,0,-1);
        CreateWindowW(L"BUTTON",L"Aceptar",WS_CHILD|WS_VISIBLE|WS_TABSTOP|BS_DEFPUSHBUTTON,172,100,84,32,w,(HMENU)IDOK,g.instance,nullptr);
        CreateWindowW(L"BUTTON",L"Cancelar",WS_CHILD|WS_VISIBLE|WS_TABSTOP,264,100,84,32,w,(HMENU)IDCANCEL,g.instance,nullptr);
        EnumChildWindows(w,[](HWND c,LPARAM){SendMessageW(c,WM_SETFONT,(WPARAM)g.font,TRUE);SetWindowTheme(c,L"DarkMode_Explorer",nullptr);return TRUE;},0);SetDark(w);SetFocus(p->edit);return 0;}
    if(m==WM_COMMAND&&(LOWORD(wp)==IDOK||LOWORD(wp)==IDCANCEL)){if(LOWORD(wp)==IDOK){wchar_t b[128];GetWindowTextW(p->edit,b,128);double v=_wtof(b);if(v<p->min||v>p->max){MessageBeep(MB_ICONWARNING);return 0;}p->value=v;p->ok=true;}DestroyWindow(w);return 0;}
    if(m==WM_SIZE&&p){RECT c;GetClientRect(w,&c);MoveWindow(p->edit,18,52,std::max(120L,c.right-36),30,TRUE);MoveWindow(GetDlgItem(w,IDOK),std::max(18L,c.right-194),std::max(94L,c.bottom-52),84,32,TRUE);MoveWindow(GetDlgItem(w,IDCANCEL),std::max(110L,c.right-102),std::max(94L,c.bottom-52),84,32,TRUE);return 0;}
    if(m==WM_GETMINMAXINFO){auto* mm=reinterpret_cast<MINMAXINFO*>(lp);mm->ptMinTrackSize={384,180};return 0;}
    if(m==WM_EXITSIZEMOVE&&p){SaveGeometry(p->title,w);return 0;}
    if(m==WM_SYSCOMMAND&&p&&(wp&0xFFF0)==SC_MAXIMIZE)SaveGeometry(p->title,w);
    if(m==WM_DESTROY&&p){SaveGeometry(p->title,w);return 0;}
    if(m==WM_CLOSE){if(p)SaveGeometry(p->title,w);DestroyWindow(w);return 0;}
    if(m==WM_CTLCOLORSTATIC){SetTextColor((HDC)wp,TEXT);SetBkColor((HDC)wp,PANEL);return (LRESULT)GetStockObject(DC_BRUSH);}
    if(m==WM_ERASEBKGND){SetDCBrushColor((HDC)wp,PANEL);RECT r;GetClientRect(w,&r);FillRect((HDC)wp,&r,(HBRUSH)GetStockObject(DC_BRUSH));return 1;}
    return DefWindowProcW(w,m,wp,lp);
}

bool PromptNumber(const wchar_t* title,const wchar_t* label,double& value,double min,double max) {
    PromptData p{title,label,value,min,max};RECT owner;GetWindowRect(g.hwnd,&owner);RECT geometry{owner.left+80,owner.top+80,owner.left+464,owner.top+260};LoadGeometry(title,geometry,384,180);
    HWND w=CreateWindowExW(WS_EX_DLGMODALFRAME,L"OHPrompt",title,WS_POPUP|WS_CAPTION|WS_SYSMENU|WS_THICKFRAME,geometry.left,geometry.top,geometry.right-geometry.left,geometry.bottom-geometry.top,g.hwnd,nullptr,g.instance,&p);
    if(!w)return false;EnableWindow(g.hwnd,FALSE);ShowWindow(w,SW_SHOW);UpdateWindow(w);MSG msg;
    while(IsWindow(w)&&GetMessageW(&msg,nullptr,0,0)>0){if(!IsDialogMessageW(w,&msg)){TranslateMessage(&msg);DispatchMessageW(&msg);}}
    EnableWindow(g.hwnd,TRUE);SetForegroundWindow(g.hwnd);if(p.ok)value=p.value;return p.ok;
}

struct TextPromptData {const wchar_t* title;const wchar_t* label;std::wstring value;bool ok=false;HWND edit{};};
LRESULT CALLBACK TextPromptProc(HWND w,UINT m,WPARAM wp,LPARAM lp){auto* p=reinterpret_cast<TextPromptData*>(GetWindowLongPtrW(w,GWLP_USERDATA));
    if(m==WM_CREATE){p=reinterpret_cast<TextPromptData*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);SetWindowLongPtrW(w,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(p));CreateWindowW(L"STATIC",p->label,WS_CHILD|WS_VISIBLE,18,20,330,24,w,nullptr,g.instance,nullptr);p->edit=CreateWindowExW(WS_EX_CLIENTEDGE,L"EDIT",p->value.c_str(),WS_CHILD|WS_VISIBLE|WS_TABSTOP|ES_AUTOHSCROLL,18,52,330,30,w,(HMENU)10,g.instance,nullptr);SendMessageW(p->edit,EM_SETSEL,0,-1);CreateWindowW(L"BUTTON",L"Guardar",WS_CHILD|WS_VISIBLE|WS_TABSTOP|BS_DEFPUSHBUTTON,172,100,84,32,w,(HMENU)IDOK,g.instance,nullptr);CreateWindowW(L"BUTTON",L"Cancelar",WS_CHILD|WS_VISIBLE|WS_TABSTOP,264,100,84,32,w,(HMENU)IDCANCEL,g.instance,nullptr);EnumChildWindows(w,[](HWND child,LPARAM){SendMessageW(child,WM_SETFONT,reinterpret_cast<WPARAM>(g.font),TRUE);SetWindowTheme(child,L"DarkMode_Explorer",nullptr);return TRUE;},0);SetDark(w);SetFocus(p->edit);return 0;}
    if(m==WM_COMMAND&&(LOWORD(wp)==IDOK||LOWORD(wp)==IDCANCEL)){if(LOWORD(wp)==IDOK){int length=GetWindowTextLengthW(p->edit);std::wstring value(static_cast<size_t>(length)+1,L'\0');GetWindowTextW(p->edit,value.data(),length+1);value.resize(static_cast<size_t>(length));while(!value.empty()&&iswspace(value.front()))value.erase(value.begin());while(!value.empty()&&iswspace(value.back()))value.pop_back();if(value.empty()){MessageBeep(MB_ICONWARNING);return 0;}p->value=std::move(value);p->ok=true;}DestroyWindow(w);return 0;}
    if(m==WM_SIZE&&p){RECT c;GetClientRect(w,&c);MoveWindow(p->edit,18,52,std::max(120L,c.right-36),30,TRUE);MoveWindow(GetDlgItem(w,IDOK),std::max(18L,c.right-194),std::max(94L,c.bottom-52),84,32,TRUE);MoveWindow(GetDlgItem(w,IDCANCEL),std::max(110L,c.right-102),std::max(94L,c.bottom-52),84,32,TRUE);return 0;}
    if(m==WM_GETMINMAXINFO){reinterpret_cast<MINMAXINFO*>(lp)->ptMinTrackSize={384,180};return 0;}if(m==WM_EXITSIZEMOVE){SaveGeometry(L"EqPresetName",w);return 0;}if(m==WM_SYSCOMMAND&&(wp&0xFFF0)==SC_MAXIMIZE)SaveGeometry(L"EqPresetName",w);if(m==WM_DESTROY){SaveGeometry(L"EqPresetName",w);return 0;}if(m==WM_CLOSE){DestroyWindow(w);return 0;}
    if(m==WM_CTLCOLORSTATIC){SetTextColor(reinterpret_cast<HDC>(wp),TEXT);SetBkColor(reinterpret_cast<HDC>(wp),PANEL);SetDCBrushColor(reinterpret_cast<HDC>(wp),PANEL);return reinterpret_cast<LRESULT>(GetStockObject(DC_BRUSH));}if(m==WM_ERASEBKGND){SetDCBrushColor(reinterpret_cast<HDC>(wp),PANEL);RECT r;GetClientRect(w,&r);FillRect(reinterpret_cast<HDC>(wp),&r,reinterpret_cast<HBRUSH>(GetStockObject(DC_BRUSH)));return 1;}return DefWindowProcW(w,m,wp,lp);
}

bool PromptText(const wchar_t* title,const wchar_t* label,std::wstring& value){TextPromptData p{title,label,value};RECT owner;GetWindowRect(g.hwnd,&owner);RECT geometry{owner.left+80,owner.top+80,owner.left+464,owner.top+260};LoadGeometry(L"EqPresetName",geometry,384,180);HWND w=CreateWindowExW(WS_EX_DLGMODALFRAME,L"OHTextPrompt",title,WS_POPUP|WS_CAPTION|WS_SYSMENU|WS_THICKFRAME,geometry.left,geometry.top,geometry.right-geometry.left,geometry.bottom-geometry.top,g.hwnd,nullptr,g.instance,&p);if(!w)return false;EnableWindow(g.hwnd,FALSE);ShowWindow(w,SW_SHOW);UpdateWindow(w);MSG msg;while(IsWindow(w)&&GetMessageW(&msg,nullptr,0,0)>0){if(!IsDialogMessageW(w,&msg)){TranslateMessage(&msg);DispatchMessageW(&msg);}}EnableWindow(g.hwnd,TRUE);SetForegroundWindow(g.hwnd);if(p.ok)value=p.value;return p.ok;}

struct AlertData {const wchar_t* title;const wchar_t* text;bool yesNo;int result=IDCANCEL;};
LRESULT CALLBACK AlertProc(HWND w,UINT m,WPARAM wp,LPARAM lp){auto* p=reinterpret_cast<AlertData*>(GetWindowLongPtrW(w,GWLP_USERDATA));
    if(m==WM_CREATE){p=reinterpret_cast<AlertData*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);SetWindowLongPtrW(w,GWLP_USERDATA,(LONG_PTR)p);if(p->yesNo){CreateWindowW(L"BUTTON",L"Sí",WS_CHILD|WS_VISIBLE|WS_TABSTOP|BS_DEFPUSHBUTTON,220,140,84,32,w,(HMENU)IDYES,g.instance,nullptr);CreateWindowW(L"BUTTON",L"No",WS_CHILD|WS_VISIBLE|WS_TABSTOP,312,140,84,32,w,(HMENU)IDNO,g.instance,nullptr);}else CreateWindowW(L"BUTTON",L"Aceptar",WS_CHILD|WS_VISIBLE|WS_TABSTOP|BS_DEFPUSHBUTTON,312,140,84,32,w,(HMENU)IDOK,g.instance,nullptr);EnumChildWindows(w,[](HWND c,LPARAM){SendMessageW(c,WM_SETFONT,(WPARAM)g.font,TRUE);SetWindowTheme(c,L"DarkMode_Explorer",nullptr);return TRUE;},0);SetDark(w);return 0;}
    if(m==WM_COMMAND&&(LOWORD(wp)==IDYES||LOWORD(wp)==IDNO||LOWORD(wp)==IDOK)){p->result=LOWORD(wp);SaveGeometry(p->title,w);DestroyWindow(w);return 0;}if(m==WM_CLOSE){if(p)SaveGeometry(p->title,w);DestroyWindow(w);return 0;}
    if(m==WM_SIZE&&p){RECT c;GetClientRect(w,&c);if(p->yesNo){MoveWindow(GetDlgItem(w,IDYES),std::max(18L,c.right-194),std::max(100L,c.bottom-52),84,32,TRUE);MoveWindow(GetDlgItem(w,IDNO),std::max(110L,c.right-102),std::max(100L,c.bottom-52),84,32,TRUE);}else MoveWindow(GetDlgItem(w,IDOK),std::max(18L,c.right-102),std::max(100L,c.bottom-52),84,32,TRUE);InvalidateRect(w,nullptr,FALSE);return 0;}
    if(m==WM_GETMINMAXINFO){reinterpret_cast<MINMAXINFO*>(lp)->ptMinTrackSize={420,220};return 0;}if(m==WM_EXITSIZEMOVE&&p){SaveGeometry(p->title,w);return 0;}if(m==WM_SYSCOMMAND&&p&&(wp&0xFFF0)==SC_MAXIMIZE)SaveGeometry(p->title,w);if(m==WM_DESTROY&&p){SaveGeometry(p->title,w);return 0;}
    if(m==WM_ERASEBKGND){SetDCBrushColor((HDC)wp,PANEL);RECT r;GetClientRect(w,&r);FillRect((HDC)wp,&r,(HBRUSH)GetStockObject(DC_BRUSH));return 1;}
    if(m==WM_PAINT&&p){PAINTSTRUCT ps;HDC dc=BeginPaint(w,&ps);RECT c;GetClientRect(w,&c);HBRUSH brush=CreateSolidBrush(PANEL);FillRect(dc,&c,brush);DeleteObject(brush);SelectObject(dc,g.font);SetTextColor(dc,TEXT);SetBkMode(dc,TRANSPARENT);RECT tr{24,24,c.right-24,c.bottom-72};DrawTextW(dc,p->text,-1,&tr,DT_LEFT|DT_TOP|DT_WORDBREAK);EndPaint(w,&ps);return 0;}return DefWindowProcW(w,m,wp,lp);}

int ShowAlert(const wchar_t* title,const wchar_t* message,bool yesNo){AlertData p{title,message,yesNo};RECT owner;GetWindowRect(g.hwnd,&owner);RECT geometry{owner.left+100,owner.top+100,owner.left+560,owner.top+340};LoadGeometry(title,geometry,420,220);HWND w=CreateWindowExW(WS_EX_DLGMODALFRAME,L"OHAlert",title,WS_POPUP|WS_CAPTION|WS_SYSMENU|WS_THICKFRAME,geometry.left,geometry.top,geometry.right-geometry.left,geometry.bottom-geometry.top,g.hwnd,nullptr,g.instance,&p);if(!w)return IDCANCEL;EnableWindow(g.hwnd,FALSE);ShowWindow(w,SW_SHOW);UpdateWindow(w);MSG msg;while(IsWindow(w)&&GetMessageW(&msg,nullptr,0,0)>0){if(!IsDialogMessageW(w,&msg)){TranslateMessage(&msg);DispatchMessageW(&msg);}}EnableWindow(g.hwnd,TRUE);SetForegroundWindow(g.hwnd);return p.result;}

struct AboutData{HWND link{};HFONT underline{};bool hover=false;};
LRESULT CALLBACK AboutLinkProc(HWND w,UINT m,WPARAM wp,LPARAM lp,UINT_PTR,DWORD_PTR value){auto* data=reinterpret_cast<AboutData*>(value);if(m==WM_MOUSEMOVE&&data&&!data->hover){data->hover=true;SendMessageW(w,WM_SETFONT,reinterpret_cast<WPARAM>(data->underline),TRUE);TRACKMOUSEEVENT track{sizeof(track),TME_LEAVE,w,0};TrackMouseEvent(&track);return 0;}if(m==WM_MOUSELEAVE&&data){data->hover=false;SendMessageW(w,WM_SETFONT,reinterpret_cast<WPARAM>(g.font),TRUE);return 0;}if(m==WM_SETCURSOR){SetCursor(LoadCursorW(nullptr,IDC_HAND));return TRUE;}if(m==WM_LBUTTONUP){ShellExecuteW(w,L"open",L"https://carvalsoft.blogspot.mx/",nullptr,nullptr,SW_SHOWNORMAL);return 0;}if(m==WM_NCDESTROY)RemoveWindowSubclass(w,AboutLinkProc,1);return DefSubclassProc(w,m,wp,lp);}
LRESULT CALLBACK AboutProc(HWND w,UINT m,WPARAM wp,LPARAM lp){
    auto* data=reinterpret_cast<AboutData*>(GetWindowLongPtrW(w,GWLP_USERDATA));
    if(m==WM_CREATE){
        data=reinterpret_cast<AboutData*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
        SetWindowLongPtrW(w,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(data));
        CreateWindowW(L"STATIC",L"OH Audio Editor",WS_CHILD|WS_VISIBLE,24,24,400,28,w,reinterpret_cast<HMENU>(10),g.instance,nullptr);
        CreateWindowW(L"STATIC",L"Versión 1.1.0",WS_CHILD|WS_VISIBLE,24,62,400,24,w,reinterpret_cast<HMENU>(11),g.instance,nullptr);
        const wchar_t* prefix=L"Desarrollado por";
        const wchar_t* linkText=L"CarValSoft";
        SIZE prefixSize{},spaceSize{},linkSize{};
        HDC dc=GetDC(w);
        HFONT oldFont=dc?static_cast<HFONT>(SelectObject(dc,g.font)):nullptr;
        if(dc){
            GetTextExtentPoint32W(dc,prefix,static_cast<int>(wcslen(prefix)),&prefixSize);
            GetTextExtentPoint32W(dc,L" ",1,&spaceSize);
            GetTextExtentPoint32W(dc,linkText,static_cast<int>(wcslen(linkText)),&linkSize);
            SelectObject(dc,oldFont);
            ReleaseDC(w,dc);
        }
        CreateWindowW(L"STATIC",prefix,WS_CHILD|WS_VISIBLE,24,96,prefixSize.cx+1,24,w,reinterpret_cast<HMENU>(12),g.instance,nullptr);
        const int linkX=24+prefixSize.cx+spaceSize.cx;
        data->link=CreateWindowW(L"STATIC",linkText,WS_CHILD|WS_VISIBLE|SS_NOTIFY,linkX,96,linkSize.cx+2,24,w,reinterpret_cast<HMENU>(13),g.instance,nullptr);
        CreateWindowW(L"STATIC",L"2026",WS_CHILD|WS_VISIBLE,linkX+linkSize.cx+spaceSize.cx,96,60,24,w,reinterpret_cast<HMENU>(14),g.instance,nullptr);
        CreateWindowW(L"STATIC",L"Motor de audio FFmpeg. Salida WASAPI de baja latencia y edición PCM de 32 bits.\nHost VST2/VST3 de 64 bits con aislamiento de procesos.",WS_CHILD|WS_VISIBLE,24,140,420,64,w,reinterpret_cast<HMENU>(15),g.instance,nullptr);
        CreateWindowW(L"BUTTON",L"Aceptar",WS_CHILD|WS_VISIBLE|WS_TABSTOP|BS_DEFPUSHBUTTON,360,218,88,32,w,reinterpret_cast<HMENU>(IDOK),g.instance,nullptr);
        LOGFONTW lf{};GetObjectW(g.font,sizeof(lf),&lf);lf.lfUnderline=TRUE;data->underline=CreateFontIndirectW(&lf);
        EnumChildWindows(w,[](HWND child,LPARAM){SendMessageW(child,WM_SETFONT,reinterpret_cast<WPARAM>(g.font),TRUE);SetWindowTheme(child,L"DarkMode_Explorer",nullptr);return TRUE;},0);
        SendMessageW(GetDlgItem(w,10),WM_SETFONT,reinterpret_cast<WPARAM>(g.fontBold),TRUE);
        SetWindowSubclass(data->link,AboutLinkProc,1,reinterpret_cast<DWORD_PTR>(data));
        SetDark(w);
        return 0;
    }
    if(m==WM_COMMAND&&LOWORD(wp)==IDOK){DestroyWindow(w);return 0;}
    if(m==WM_SIZE&&data){RECT c{};GetClientRect(w,&c);MoveWindow(GetDlgItem(w,15),24,140,std::max(240L,c.right-48),std::max(50L,c.bottom-220),TRUE);MoveWindow(GetDlgItem(w,IDOK),std::max(24L,c.right-112),std::max(210L,c.bottom-52),88,32,TRUE);return 0;}
    if(m==WM_GETMINMAXINFO){reinterpret_cast<MINMAXINFO*>(lp)->ptMinTrackSize={500,320};return 0;}
    if(m==WM_EXITSIZEMOVE){SaveGeometry(L"About",w);return 0;}
    if(m==WM_CLOSE){DestroyWindow(w);return 0;}
    if(m==WM_DESTROY){SaveGeometry(L"About",w);if(data&&data->underline){DeleteObject(data->underline);data->underline=nullptr;}return 0;}
    if(m==WM_CTLCOLORSTATIC){SetTextColor(reinterpret_cast<HDC>(wp),reinterpret_cast<HWND>(lp)==data->link?ACCENT:TEXT);SetBkColor(reinterpret_cast<HDC>(wp),PANEL);SetDCBrushColor(reinterpret_cast<HDC>(wp),PANEL);return reinterpret_cast<LRESULT>(GetStockObject(DC_BRUSH));}
    if(m==WM_ERASEBKGND){SetDCBrushColor(reinterpret_cast<HDC>(wp),PANEL);RECT r{};GetClientRect(w,&r);FillRect(reinterpret_cast<HDC>(wp),&r,reinterpret_cast<HBRUSH>(GetStockObject(DC_BRUSH)));return 1;}
    return DefWindowProcW(w,m,wp,lp);
}
void ShowAboutDialog(){AboutData data{};RECT owner{};GetWindowRect(g.hwnd,&owner);RECT geometry{owner.left+100,owner.top+100,owner.left+600,owner.top+420};LoadGeometry(L"About",geometry,500,320);HWND w=CreateWindowExW(WS_EX_DLGMODALFRAME,L"OHAbout",L"Acerca de",WS_POPUP|WS_CAPTION|WS_SYSMENU,geometry.left,geometry.top,geometry.right-geometry.left,geometry.bottom-geometry.top,g.hwnd,nullptr,g.instance,&data);if(!w)return;EnableWindow(g.hwnd,FALSE);ShowWindow(w,GeometryMaximized(L"About")?SW_MAXIMIZE:SW_SHOW);UpdateWindow(w);MSG msg{};while(IsWindow(w)&&GetMessageW(&msg,nullptr,0,0)>0){if(!IsDialogMessageW(w,&msg)){TranslateMessage(&msg);DispatchMessageW(&msg);}}EnableWindow(g.hwnd,TRUE);SetForegroundWindow(g.hwnd);}

std::string WideToUtf8(const std::wstring& value){if(value.empty())return {};int count=WideCharToMultiByte(CP_UTF8,0,value.data(),static_cast<int>(value.size()),nullptr,0,nullptr,nullptr);std::string result(static_cast<size_t>(count),'\0');WideCharToMultiByte(CP_UTF8,0,value.data(),static_cast<int>(value.size()),result.data(),count,nullptr,nullptr);return result;}
std::wstring Utf8ToWide(const std::string& value){if(value.empty())return {};int count=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,value.data(),static_cast<int>(value.size()),nullptr,0);if(!count)return {};std::wstring result(static_cast<size_t>(count),L'\0');MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,value.data(),static_cast<int>(value.size()),result.data(),count);return result;}
std::filesystem::path EqPresetDirectory(){return std::filesystem::path(g.exeDir)/L"presets"/L"equalizer";}
std::wstring SafePresetFilename(const std::wstring& name){std::wstring value;for(wchar_t c:name){if(c<L' '||wcschr(L"<>:\"/\\|?*",c))value+=L'_';else value+=c;}while(!value.empty()&&(value.back()==L'.'||value.back()==L' '))value.pop_back();if(value.empty())value=L"Preset";return value;}
bool WriteEqPresetFile(const std::filesystem::path& path,const EqPreset& preset,std::wstring& error){try{std::filesystem::create_directories(path.parent_path());std::ofstream out(path,std::ios::binary|std::ios::trunc);if(!out){error=L"No se pudo escribir el preset.";return false;}out<<"OH_AUDIO_EQ_PRESET_V1\n"<<"Name="<<WideToUtf8(preset.name)<<"\n"<<"Master="<<preset.master<<"\n";for(int band=0;band<EQ_BAND_COUNT;++band)out<<"Band"<<band<<"="<<preset.bands[band]<<"\n";if(!out){error=L"No se pudo completar el archivo de preset.";return false;}return true;}catch(...){error=L"No se pudo escribir el preset.";return false;}}
bool ReadEqPresetFile(const std::filesystem::path& path,EqPreset& preset,std::wstring& error){try{std::ifstream in(path,std::ios::binary);if(!in){error=L"No se pudo abrir el preset.";return false;}std::string line;if(!std::getline(in,line)||line!="OH_AUDIO_EQ_PRESET_V1"){error=L"El archivo no es un preset de ecualizador válido.";return false;}bool haveName=false,haveMaster=false;std::array<bool,EQ_BAND_COUNT> haveBands{};while(std::getline(in,line)){if(!line.empty()&&line.back()=='\r')line.pop_back();size_t split=line.find('=');if(split==std::string::npos)continue;std::string key=line.substr(0,split),value=line.substr(split+1);if(key=="Name"){preset.name=Utf8ToWide(value);haveName=!preset.name.empty();}else if(key=="Master"){preset.master=std::clamp(std::stof(value),0.0f,1.0f);haveMaster=true;}else if(key.rfind("Band",0)==0){int band=std::stoi(key.substr(4));if(band>=0&&band<EQ_BAND_COUNT){preset.bands[band]=std::clamp(std::stof(value),-12.0f,12.0f);haveBands[band]=true;}}}if(!haveName||!haveMaster||!std::all_of(haveBands.begin(),haveBands.end(),[](bool value){return value;})){error=L"El preset está incompleto o dañado.";return false;}preset.path=path;return true;}catch(...){error=L"El preset está incompleto o dañado.";return false;}}
bool WriteEqPresetCollectionFile(const std::filesystem::path& path,const std::vector<EqPreset>& presets,std::wstring& error){try{std::filesystem::create_directories(path.parent_path());std::ofstream out(path,std::ios::binary|std::ios::trunc);if(!out){error=L"No se pudo escribir el paquete de presets.";return false;}out<<"OH_AUDIO_EQ_PRESET_COLLECTION_V1\n"<<"Count="<<presets.size()<<"\n";for(const auto& preset:presets){out<<"[Preset]\n"<<"Name="<<WideToUtf8(preset.name)<<"\n"<<"Master="<<preset.master<<"\n";for(int band=0;band<EQ_BAND_COUNT;++band)out<<"Band"<<band<<"="<<preset.bands[band]<<"\n";}if(!out){error=L"No se pudo completar el paquete de presets.";return false;}return true;}catch(...){error=L"No se pudo escribir el paquete de presets.";return false;}}
bool ReadEqPresetCollectionFile(const std::filesystem::path& path,std::vector<EqPreset>& presets,std::wstring& error){try{std::ifstream in(path,std::ios::binary);if(!in){error=L"No se pudo abrir el archivo de presets.";return false;}std::string line;if(!std::getline(in,line)){error=L"El archivo de presets está vacío.";return false;}if(!line.empty()&&line.back()=='\r')line.pop_back();if(line=="OH_AUDIO_EQ_PRESET_V1"){EqPreset preset;if(!ReadEqPresetFile(path,preset,error))return false;presets={std::move(preset)};return true;}if(line!="OH_AUDIO_EQ_PRESET_COLLECTION_V1"){error=L"El archivo no es un preset o paquete de ecualizador válido.";return false;}size_t expected=0;bool haveCount=false,inPreset=false,haveName=false,haveMaster=false;std::array<bool,EQ_BAND_COUNT> haveBands{};EqPreset current;auto finishPreset=[&](){if(!inPreset)return true;if(!haveName||!haveMaster||!std::all_of(haveBands.begin(),haveBands.end(),[](bool value){return value;}))return false;presets.push_back(current);return true;};while(std::getline(in,line)){if(!line.empty()&&line.back()=='\r')line.pop_back();if(line=="[Preset]"){if(!finishPreset()){error=L"El paquete contiene un preset incompleto o dañado.";return false;}current=EqPreset{};haveName=false;haveMaster=false;haveBands.fill(false);inPreset=true;continue;}size_t split=line.find('=');if(split==std::string::npos)continue;std::string key=line.substr(0,split),value=line.substr(split+1);if(!inPreset&&key=="Count"){expected=static_cast<size_t>(std::stoull(value));haveCount=true;continue;}if(!inPreset)continue;if(key=="Name"){current.name=Utf8ToWide(value);haveName=!current.name.empty();}else if(key=="Master"){current.master=std::clamp(std::stof(value),0.0f,1.0f);haveMaster=true;}else if(key.rfind("Band",0)==0){int band=std::stoi(key.substr(4));if(band>=0&&band<EQ_BAND_COUNT){current.bands[band]=std::clamp(std::stof(value),-12.0f,12.0f);haveBands[band]=true;}}}if(!finishPreset()){error=L"El paquete contiene un preset incompleto o dañado.";return false;}if(!haveCount||expected==0||presets.size()!=expected){error=L"El paquete de presets está incompleto o dañado.";return false;}return true;}catch(...){error=L"El archivo de presets está incompleto o dañado.";return false;}}
void LoadEqPresets(const std::wstring& selectName=L""){g.eqPresets.clear();try{std::filesystem::create_directories(EqPresetDirectory());for(const auto& entry:std::filesystem::directory_iterator(EqPresetDirectory()))if(entry.is_regular_file()&&_wcsicmp(entry.path().extension().c_str(),L".oheq")==0){EqPreset preset;std::wstring error;if(ReadEqPresetFile(entry.path(),preset,error))g.eqPresets.push_back(std::move(preset));}}catch(...){}std::sort(g.eqPresets.begin(),g.eqPresets.end(),[](const EqPreset& a,const EqPreset& b){return _wcsicmp(a.name.c_str(),b.name.c_str())<0;});g.selectedEqPreset=-1;if(!selectName.empty())for(size_t i=0;i<g.eqPresets.size();++i)if(_wcsicmp(g.eqPresets[i].name.c_str(),selectName.c_str())==0){g.selectedEqPreset=static_cast<int>(i);break;}}
void ApplyEqPreset(size_t index){if(index>=g.eqPresets.size())return;const auto& preset=g.eqPresets[index];g.engine.fx.eqMaster=preset.master;for(int band=0;band<EQ_BAND_COUNT;++band)g.engine.fx.eqBandDb[band]=preset.bands[band];g.selectedEqPreset=static_cast<int>(index);InvalidateAll();}
std::filesystem::path AvailablePresetPath(const std::wstring& name){std::filesystem::path base=EqPresetDirectory()/(SafePresetFilename(name)+L".oheq");if(!std::filesystem::exists(base))return base;for(unsigned n=2;n<10000;++n){auto candidate=EqPresetDirectory()/(SafePresetFilename(name)+L" ("+std::to_wstring(n)+L").oheq");if(!std::filesystem::exists(candidate))return candidate;}return base;}
void AddEqPreset(){std::wstring name=g.selectedEqPreset>=0&&g.selectedEqPreset<static_cast<int>(g.eqPresets.size())?g.eqPresets[g.selectedEqPreset].name:L"";if(!PromptText(L"Guardar preset",L"Nombre del preset:",name))return;for(wchar_t& c:name)if(c==L'\r'||c==L'\n')c=L' ';int existing=-1;for(size_t i=0;i<g.eqPresets.size();++i)if(_wcsicmp(g.eqPresets[i].name.c_str(),name.c_str())==0){existing=static_cast<int>(i);break;}if(existing>=0&&ShowAlert(L"Reemplazar preset",L"Ya existe un preset con ese nombre. ¿Deseas reemplazarlo?",true)!=IDYES)return;EqPreset preset;preset.name=name;preset.master=g.engine.fx.eqMaster.load();for(int band=0;band<EQ_BAND_COUNT;++band)preset.bands[band]=g.engine.fx.eqBandDb[band].load();preset.path=existing>=0?g.eqPresets[existing].path:AvailablePresetPath(name);std::wstring error;if(!WriteEqPresetFile(preset.path,preset,error)){ShowAlert(L"Preset",error.c_str(),false);return;}LoadEqPresets(name);InvalidateAll();}
void DeleteEqPreset(){if(g.selectedEqPreset<0||g.selectedEqPreset>=static_cast<int>(g.eqPresets.size()))return;const EqPreset preset=g.eqPresets[g.selectedEqPreset];std::wstring message=L"¿Deseas eliminar el preset ‘"+preset.name+L"’?";if(ShowAlert(L"Eliminar preset",message.c_str(),true)!=IDYES)return;if(!DeleteFileW(preset.path.c_str())){ShowAlert(L"Preset",L"No se pudo eliminar el preset seleccionado.",false);return;}LoadEqPresets();InvalidateAll();}
void ImportEqPreset(){std::wstring source=PickEqPresetImportFile(L"Importar presets",L"ImportEqPreset");if(source.empty())return;std::vector<EqPreset> imported;std::wstring error;if(!ReadEqPresetCollectionFile(source,imported,error)){ShowAlert(L"Importar presets",error.c_str(),false);return;}size_t replacements=0;for(const auto& preset:imported)if(std::any_of(g.eqPresets.begin(),g.eqPresets.end(),[&](const EqPreset& existing){return _wcsicmp(existing.name.c_str(),preset.name.c_str())==0;}))++replacements;if(replacements){std::wstring message=replacements==1?L"Ya existe un preset con el mismo nombre. ¿Deseas reemplazarlo?":L"Ya existen "+std::to_wstring(replacements)+L" presets con los mismos nombres. ¿Deseas reemplazarlos?";if(ShowAlert(L"Reemplazar presets",message.c_str(),true)!=IDYES)return;}const std::wstring firstName=imported.front().name;size_t written=0;for(auto& preset:imported){auto existing=std::find_if(g.eqPresets.begin(),g.eqPresets.end(),[&](const EqPreset& item){return _wcsicmp(item.name.c_str(),preset.name.c_str())==0;});preset.path=existing!=g.eqPresets.end()?existing->path:AvailablePresetPath(preset.name);if(!WriteEqPresetFile(preset.path,preset,error)){std::wstring message=L"Se importaron "+std::to_wstring(written)+L" de "+std::to_wstring(imported.size())+L" presets.\n\n"+error;ShowAlert(L"Importar presets",message.c_str(),false);LoadEqPresets();return;}++written;}LoadEqPresets(firstName);if(imported.size()==1&&g.selectedEqPreset>=0)ApplyEqPreset(static_cast<size_t>(g.selectedEqPreset));else{std::wstring message=std::to_wstring(written)+L" presets importados correctamente.";ShowAlert(L"Importar presets",message.c_str(),false);}InvalidateAll();}
void ExportEqPreset(){if(g.selectedEqPreset<0||g.selectedEqPreset>=static_cast<int>(g.eqPresets.size()))return;const EqPreset& preset=g.eqPresets[g.selectedEqPreset];std::wstring initial=(std::filesystem::path(g.exeDir)/(SafePresetFilename(preset.name)+L".oheq")).wstring();std::wstring output=PickEqPresetFile(true,L"Exportar preset",L"ExportEqPreset",initial.c_str());if(output.empty())return;std::wstring error;if(!WriteEqPresetFile(output,preset,error))ShowAlert(L"Exportar preset",error.c_str(),false);}
void ExportAllEqPresets(){if(g.eqPresets.empty())return;std::wstring initial=(std::filesystem::path(g.exeDir)/L"Presets de ecualizador.oheqpack").wstring();std::wstring output=PickEqPresetCollectionFile(true,L"Exportar todos",L"ExportAllEqPresets",initial.c_str());if(output.empty())return;std::wstring error;if(!WriteEqPresetCollectionFile(output,g.eqPresets,error)){ShowAlert(L"Exportar todos",error.c_str(),false);return;}std::wstring message=std::to_wstring(g.eqPresets.size())+L" presets exportados en un único archivo.";ShowAlert(L"Exportar todos",message.c_str(),false);}

bool StandardPresetPanel(int panel){return EffectPanel(panel)&&panel!=2;}
const wchar_t* PanelPresetExtension(int panel){switch(panel){case 1:return L"ohgeneral";case 3:return L"ohecho";case 5:return L"ohboost";case 6:return L"ohclean";case 7:return L"ohisolate";default:return L"ohreverb";}}
const wchar_t* PanelPresetPackExtension(int panel){switch(panel){case 1:return L"ohgeneralpack";case 3:return L"oechopack";case 5:return L"ohboostpack";case 6:return L"ohcleanpack";case 7:return L"ohisolatepack";default:return L"ohreverbpack";}}
const char* PanelPresetSignature(int panel,bool collection){
    if(panel==5)return collection?"OH_AUDIO_BOOST_PRESET_COLLECTION_V1":"OH_AUDIO_BOOST_PRESET_V1";
    if(panel==6)return collection?"OH_AUDIO_CLEAN_PRESET_COLLECTION_V1":"OH_AUDIO_CLEAN_PRESET_V1";
    if(panel==7)return collection?"OH_AUDIO_ISOLATE_PRESET_COLLECTION_V1":"OH_AUDIO_ISOLATE_PRESET_V1";
    if(panel==1)return collection?"OH_AUDIO_GENERAL_PRESET_COLLECTION_V1":"OH_AUDIO_GENERAL_PRESET_V1";if(panel==3)return collection?"OH_AUDIO_ECHO_PRESET_COLLECTION_V1":"OH_AUDIO_ECHO_PRESET_V1";return collection?"OH_AUDIO_REVERB_PRESET_COLLECTION_V1":"OH_AUDIO_REVERB_PRESET_V1";}
size_t PanelPresetValueCount(int panel){return Studio::panel(panel)?Studio::count(panel):panel==1?5:3;}
float ClampPanelPresetValue(int panel,size_t index,float value){
    if(Studio::panel(panel))return static_cast<float>(Studio::controls[Studio::beginIndex(panel)+index].clamp(value));
    if(panel==1){switch(index){case 0:return std::clamp(value,0.0f,2.0f);case 1:return std::clamp(value,.5f,2.0f);case 2:return std::clamp(value,-12.0f,12.0f);default:return std::clamp(value,8000.0f,96000.0f);}}if(panel==3&&index==0)return std::clamp(value,10.0f,1000.0f);return std::clamp(value,0.0f,1.0f);}
std::filesystem::path PanelPresetDirectory(int panel){const wchar_t* folder=panel==5?L"boost":panel==6?L"clean":panel==7?L"isolate":panel==1?L"general":panel==3?L"echo":L"reverb";return std::filesystem::path(g.exeDir)/L"presets"/folder;}
std::vector<float> CapturePanelPresetValues(int panel){
    if(Studio::panel(panel))return std::vector<float>(g.studio.begin()+Studio::beginIndex(panel),g.studio.begin()+Studio::beginIndex(panel+1));
    if(panel==1)return {g.engine.fx.gain.load(),g.engine.fx.speed.load(),g.engine.fx.pitch.load(),g.engine.fx.resampleRateHz.load(),g.engine.fx.playbackRateHz.load()};if(panel==3)return {g.engine.fx.echoDelayMs.load(),g.engine.fx.echoFeedback.load(),g.engine.fx.echoMix.load()};return {g.engine.fx.reverbRoom.load(),g.engine.fx.reverbDamping.load(),g.engine.fx.reverbMix.load()};}
void ApplyStandardPanelPreset(int panel,size_t index){if(!StandardPresetPanel(panel)||index>=g.panelPresets[panel].size())return;const auto& values=g.panelPresets[panel][index].values;if(panel==1&&values.size()==5){g.engine.fx.gain=values[0];g.engine.fx.speed=values[1];g.engine.fx.pitch=values[2];g.engine.fx.resampleRateHz=values[3];g.engine.fx.playbackRateHz=values[4];}else if(panel==3&&values.size()==3){g.engine.fx.echoDelayMs=values[0];g.engine.fx.echoFeedback=values[1];g.engine.fx.echoMix=values[2];}else if(panel==4&&values.size()==3){g.engine.fx.reverbRoom=values[0];g.engine.fx.reverbDamping=values[1];g.engine.fx.reverbMix=values[2];}
    else if(Studio::panel(panel)&&values.size()==PanelPresetValueCount(panel)){
        for(int i=0;i<Studio::count(panel);++i){
            const int param=Studio::beginIndex(panel)+i;
            g.studio[param]=Studio::controls[param].clamp(values[i]);
        }
        g.engine.fx.studio.publish(g.studio);
    }else return;
    g.selectedPanelPreset[panel]=static_cast<int>(index);InvalidateAll();}

bool WritePanelPresetFile(const std::filesystem::path& path,int panel,const PanelPreset& preset,std::wstring& error){try{std::filesystem::create_directories(path.parent_path());std::ofstream out(path,std::ios::binary|std::ios::trunc);if(!out){error=L"No se pudo escribir el preset.";return false;}out<<PanelPresetSignature(panel,false)<<"\n"<<"Name="<<WideToUtf8(preset.name)<<"\n";for(size_t i=0;i<preset.values.size();++i)out<<"Value"<<i<<"="<<preset.values[i]<<"\n";if(!out){error=L"No se pudo completar el archivo de preset.";return false;}return true;}catch(...){error=L"No se pudo escribir el preset.";return false;}}
bool ReadPanelPresetFile(const std::filesystem::path& path,int panel,PanelPreset& preset,std::wstring& error){try{std::ifstream in(path,std::ios::binary);if(!in){error=L"No se pudo abrir el preset.";return false;}std::string line;if(!std::getline(in,line)||line!=PanelPresetSignature(panel,false)){error=L"El archivo no es un preset válido para este panel.";return false;}const size_t count=PanelPresetValueCount(panel);preset.values.assign(count,0.0f);std::vector<bool> have(count);bool haveName=false;while(std::getline(in,line)){if(!line.empty()&&line.back()=='\r')line.pop_back();size_t split=line.find('=');if(split==std::string::npos)continue;std::string key=line.substr(0,split),value=line.substr(split+1);if(key=="Name"){preset.name=Utf8ToWide(value);haveName=!preset.name.empty();}else if(key.rfind("Value",0)==0){size_t index=static_cast<size_t>(std::stoul(key.substr(5)));if(index<count){preset.values[index]=ClampPanelPresetValue(panel,index,std::stof(value));have[index]=true;}}}if(!haveName||!std::all_of(have.begin(),have.end(),[](bool value){return value;})){error=L"El preset está incompleto o dañado.";return false;}preset.path=path;return true;}catch(...){error=L"El preset está incompleto o dañado.";return false;}}
bool WritePanelPresetCollectionFile(const std::filesystem::path& path,int panel,const std::vector<PanelPreset>& presets,std::wstring& error){try{std::filesystem::create_directories(path.parent_path());std::ofstream out(path,std::ios::binary|std::ios::trunc);if(!out){error=L"No se pudo escribir el paquete de presets.";return false;}out<<PanelPresetSignature(panel,true)<<"\nCount="<<presets.size()<<"\n";for(const auto& preset:presets){out<<"[Preset]\nName="<<WideToUtf8(preset.name)<<"\n";for(size_t i=0;i<preset.values.size();++i)out<<"Value"<<i<<"="<<preset.values[i]<<"\n";}if(!out){error=L"No se pudo completar el paquete de presets.";return false;}return true;}catch(...){error=L"No se pudo escribir el paquete de presets.";return false;}}
bool ReadPanelPresetCollectionFile(const std::filesystem::path& path,int panel,std::vector<PanelPreset>& presets,std::wstring& error){try{std::ifstream in(path,std::ios::binary);if(!in){error=L"No se pudo abrir el archivo de presets.";return false;}std::string line;if(!std::getline(in,line)){error=L"El archivo de presets está vacío.";return false;}if(!line.empty()&&line.back()=='\r')line.pop_back();if(line==PanelPresetSignature(panel,false)){PanelPreset preset;if(!ReadPanelPresetFile(path,panel,preset,error))return false;presets={std::move(preset)};return true;}if(line!=PanelPresetSignature(panel,true)){error=L"El archivo no corresponde a este panel.";return false;}size_t expected=0;bool haveCount=false,inPreset=false,haveName=false;const size_t count=PanelPresetValueCount(panel);std::vector<bool> have(count);PanelPreset current;current.values.assign(count,0.0f);auto finish=[&](){if(!inPreset)return true;if(!haveName||!std::all_of(have.begin(),have.end(),[](bool value){return value;}))return false;presets.push_back(current);return true;};while(std::getline(in,line)){if(!line.empty()&&line.back()=='\r')line.pop_back();if(line=="[Preset]"){if(!finish()){error=L"El paquete contiene un preset incompleto o dañado.";return false;}current=PanelPreset{};current.values.assign(count,0.0f);have.assign(count,false);haveName=false;inPreset=true;continue;}size_t split=line.find('=');if(split==std::string::npos)continue;std::string key=line.substr(0,split),value=line.substr(split+1);if(!inPreset&&key=="Count"){expected=static_cast<size_t>(std::stoull(value));haveCount=true;continue;}if(!inPreset)continue;if(key=="Name"){current.name=Utf8ToWide(value);haveName=!current.name.empty();}else if(key.rfind("Value",0)==0){size_t index=static_cast<size_t>(std::stoul(key.substr(5)));if(index<count){current.values[index]=ClampPanelPresetValue(panel,index,std::stof(value));have[index]=true;}}}if(!finish()){error=L"El paquete contiene un preset incompleto o dañado.";return false;}if(!haveCount||expected==0||presets.size()!=expected){error=L"El paquete de presets está incompleto o dañado.";return false;}return true;}catch(...){error=L"El archivo de presets está incompleto o dañado.";return false;}}

std::filesystem::path AvailablePanelPresetPath(int panel,const std::wstring& name){const std::wstring ext=L"."+std::wstring(PanelPresetExtension(panel));std::filesystem::path base=PanelPresetDirectory(panel)/(SafePresetFilename(name)+ext);if(!std::filesystem::exists(base))return base;for(unsigned n=2;n<10000;++n){auto candidate=PanelPresetDirectory(panel)/(SafePresetFilename(name)+L" ("+std::to_wstring(n)+L")"+ext);if(!std::filesystem::exists(candidate))return candidate;}return base;}
void LoadPanelPresets(int panel,const std::wstring& selectName=L""){if(!StandardPresetPanel(panel))return;auto& list=g.panelPresets[panel];list.clear();try{std::filesystem::create_directories(PanelPresetDirectory(panel));const std::wstring ext=L"."+std::wstring(PanelPresetExtension(panel));for(const auto& entry:std::filesystem::directory_iterator(PanelPresetDirectory(panel)))if(entry.is_regular_file()&&_wcsicmp(entry.path().extension().c_str(),ext.c_str())==0){PanelPreset preset;std::wstring error;if(ReadPanelPresetFile(entry.path(),panel,preset,error))list.push_back(std::move(preset));}}catch(...){}std::sort(list.begin(),list.end(),[](const PanelPreset& a,const PanelPreset& b){return _wcsicmp(a.name.c_str(),b.name.c_str())<0;});g.selectedPanelPreset[panel]=-1;if(!selectName.empty())for(size_t i=0;i<list.size();++i)if(_wcsicmp(list[i].name.c_str(),selectName.c_str())==0){g.selectedPanelPreset[panel]=static_cast<int>(i);break;}}
std::wstring PickPanelPresetPath(int panel,bool save,bool collection,bool import,const wchar_t* title,const wchar_t* geometryKey,const wchar_t* initial=L""){const std::wstring ext=PanelPresetExtension(panel),pack=PanelPresetPackExtension(panel);std::wstring filter;if(import){filter=L"Presets de "+std::wstring(PanelName(panel))+L" OH";filter.push_back(0);filter+=L"*."+ext+L";*."+pack;filter.push_back(0);filter+=L"Preset individual OH";filter.push_back(0);filter+=L"*."+ext;filter.push_back(0);filter+=L"Paquete de presets OH";filter.push_back(0);filter+=L"*."+pack;filter.push_back(0);}else{filter=(collection?L"Paquete de presets de ":L"Preset de ")+std::wstring(PanelName(panel))+L" OH";filter.push_back(0);filter+=L"*."+(collection?pack:ext);filter.push_back(0);}filter+=L"Todos los archivos";filter.push_back(0);filter+=L"*.*";filter.push_back(0);filter.push_back(0);return PickFileFiltered(save,title,geometryKey,filter.c_str(),initial,(collection?pack:ext).c_str());}
void AddStandardPanelPreset(int panel){auto& list=g.panelPresets[panel];int& selected=g.selectedPanelPreset[panel];std::wstring name=selected>=0&&selected<static_cast<int>(list.size())?list[selected].name:L"";if(!PromptText(L"Guardar preset",L"Nombre del preset:",name))return;for(wchar_t& c:name)if(c==L'\r'||c==L'\n')c=L' ';int existing=-1;for(size_t i=0;i<list.size();++i)if(_wcsicmp(list[i].name.c_str(),name.c_str())==0){existing=static_cast<int>(i);break;}if(existing>=0&&ShowAlert(L"Reemplazar preset",L"Ya existe un preset con ese nombre. ¿Deseas reemplazarlo?",true)!=IDYES)return;PanelPreset preset{name,existing>=0?list[existing].path:AvailablePanelPresetPath(panel,name),CapturePanelPresetValues(panel)};std::wstring error;if(!WritePanelPresetFile(preset.path,panel,preset,error)){ShowAlert(L"Preset",error.c_str(),false);return;}LoadPanelPresets(panel,name);InvalidateAll();}
void DeleteStandardPanelPreset(int panel){auto& list=g.panelPresets[panel];int selected=g.selectedPanelPreset[panel];if(selected<0||selected>=static_cast<int>(list.size()))return;const PanelPreset preset=list[selected];std::wstring message=L"¿Deseas eliminar el preset ‘"+preset.name+L"’?";if(ShowAlert(L"Eliminar preset",message.c_str(),true)!=IDYES)return;if(!DeleteFileW(preset.path.c_str())){ShowAlert(L"Preset",L"No se pudo eliminar el preset seleccionado.",false);return;}LoadPanelPresets(panel);InvalidateAll();}
void ImportStandardPanelPreset(int panel){std::wstring key=L"Import"+std::wstring(PanelName(panel))+L"Preset";std::wstring source=PickPanelPresetPath(panel,false,false,true,L"Importar presets",key.c_str());if(source.empty())return;std::vector<PanelPreset> imported;std::wstring error;if(!ReadPanelPresetCollectionFile(source,panel,imported,error)){ShowAlert(L"Importar presets",error.c_str(),false);return;}auto& list=g.panelPresets[panel];size_t replacements=0;for(const auto& preset:imported)if(std::any_of(list.begin(),list.end(),[&](const PanelPreset& existing){return _wcsicmp(existing.name.c_str(),preset.name.c_str())==0;}))++replacements;if(replacements){std::wstring message=replacements==1?L"Ya existe un preset con el mismo nombre. ¿Deseas reemplazarlo?":L"Ya existen "+std::to_wstring(replacements)+L" presets con los mismos nombres. ¿Deseas reemplazarlos?";if(ShowAlert(L"Reemplazar presets",message.c_str(),true)!=IDYES)return;}const std::wstring firstName=imported.front().name;size_t written=0;for(auto& preset:imported){auto existing=std::find_if(list.begin(),list.end(),[&](const PanelPreset& item){return _wcsicmp(item.name.c_str(),preset.name.c_str())==0;});preset.path=existing!=list.end()?existing->path:AvailablePanelPresetPath(panel,preset.name);if(!WritePanelPresetFile(preset.path,panel,preset,error)){std::wstring message=L"Se importaron "+std::to_wstring(written)+L" de "+std::to_wstring(imported.size())+L" presets.\n\n"+error;ShowAlert(L"Importar presets",message.c_str(),false);LoadPanelPresets(panel);return;}++written;}LoadPanelPresets(panel,firstName);if(imported.size()==1&&g.selectedPanelPreset[panel]>=0)ApplyStandardPanelPreset(panel,static_cast<size_t>(g.selectedPanelPreset[panel]));else ShowAlert(L"Importar presets",(std::to_wstring(written)+L" presets importados correctamente.").c_str(),false);InvalidateAll();}
void ExportStandardPanelPreset(int panel){auto& list=g.panelPresets[panel];int selected=g.selectedPanelPreset[panel];if(selected<0||selected>=static_cast<int>(list.size()))return;const auto& preset=list[selected];std::wstring initial=(std::filesystem::path(g.exeDir)/(SafePresetFilename(preset.name)+L"."+PanelPresetExtension(panel))).wstring();std::wstring key=L"Export"+std::wstring(PanelName(panel))+L"Preset";std::wstring output=PickPanelPresetPath(panel,true,false,false,L"Exportar preset",key.c_str(),initial.c_str());if(output.empty())return;std::wstring error;if(!WritePanelPresetFile(output,panel,preset,error))ShowAlert(L"Exportar preset",error.c_str(),false);}
void ExportAllStandardPanelPresets(int panel){auto& list=g.panelPresets[panel];if(list.empty())return;std::wstring initial=(std::filesystem::path(g.exeDir)/(L"Presets de "+std::wstring(PanelName(panel))+L"."+PanelPresetPackExtension(panel))).wstring();std::wstring key=L"ExportAll"+std::wstring(PanelName(panel))+L"Presets";std::wstring output=PickPanelPresetPath(panel,true,true,false,L"Exportar todos",key.c_str(),initial.c_str());if(output.empty())return;std::wstring error;if(!WritePanelPresetCollectionFile(output,panel,list,error)){ShowAlert(L"Exportar todos",error.c_str(),false);return;}ShowAlert(L"Exportar todos",(std::to_wstring(list.size())+L" presets exportados en un único archivo.").c_str(),false);}

size_t PresetCount(int panel){return panel==2?g.eqPresets.size():StandardPresetPanel(panel)?g.panelPresets[panel].size():0;}
int SelectedPreset(int panel){return panel==2?g.selectedEqPreset:StandardPresetPanel(panel)?g.selectedPanelPreset[panel]:-1;}
std::wstring SelectedPresetName(int panel){int selected=SelectedPreset(panel);if(selected<0)return L"Preset…";if(panel==2&&selected<static_cast<int>(g.eqPresets.size()))return g.eqPresets[selected].name;if(StandardPresetPanel(panel)&&selected<static_cast<int>(g.panelPresets[panel].size()))return g.panelPresets[panel][selected].name;return L"Preset…";}
void ApplyPreset(int panel,size_t index){if(panel==2)ApplyEqPreset(index);else ApplyStandardPanelPreset(panel,index);}
void AddPreset(int panel){if(panel==2)AddEqPreset();else AddStandardPanelPreset(panel);}
void DeletePreset(int panel){if(panel==2)DeleteEqPreset();else DeleteStandardPanelPreset(panel);}
void ImportPreset(int panel){if(panel==2)ImportEqPreset();else ImportStandardPanelPreset(panel);}
void ExportPreset(int panel){if(panel==2)ExportEqPreset();else ExportStandardPanelPreset(panel);}
void ExportAllPresets(int panel){if(panel==2)ExportAllEqPresets();else ExportAllStandardPanelPresets(panel);}

void StartPlayback() {
    if(g.doc.samples.empty())return;
    if(g.engine.isPlaying()){if(g.engine.isPaused())g.engine.resume();else{g.engine.pause();CapturePlaybackCursor();}InvalidateAll();return;}
    size_t a=g.doc.hasSelection()?g.doc.selStart:g.cursor,b=g.doc.hasSelection()?g.doc.selEnd:g.doc.frames();
    if(a>=b)a=0;g.repeatRangeStart=a;g.repeatRangeEnd=b;g.repeatSelectionArmed=g.repeatPlayback&&g.doc.hasSelection();if(g.repeatSelectionArmed){g.repeatSelectionStart=g.doc.selStart;g.repeatSelectionEnd=g.doc.selEnd;}
    if(g.engine.play(&g.doc,a,b,g.hwnd))SetTimer(g.hwnd,1,30,nullptr);else ShowAlert(L"Reproducción",L"No se pudo abrir el dispositivo de audio predeterminado.",false);InvalidateAll();
}

void StartPlaybackAt(size_t frame) {
    if(g.doc.samples.empty())return;
    StopPlaybackPreservingCursor();KillTimer(g.hwnd,1);g.cursor=std::min(frame,g.doc.frames());
    size_t a=g.cursor,b=g.doc.frames();g.repeatRangeStart=a;g.repeatRangeEnd=b;g.repeatSelectionArmed=false;
    if(g.repeatPlayback&&g.doc.hasSelection()&&g.cursor<=g.doc.selEnd){g.repeatSelectionArmed=true;g.repeatSelectionStart=g.doc.selStart;g.repeatSelectionEnd=g.doc.selEnd;b=g.doc.selEnd;if(a>=b)a=g.doc.selStart;}
    if(a>=b){InvalidateAll();return;}
    if(g.engine.play(&g.doc,a,b,g.hwnd))SetTimer(g.hwnd,1,30,nullptr);
    else ShowAlert(L"Reproducción",L"No se pudo abrir el dispositivo de audio predeterminado.",false);
    InvalidateAll();
}

void StartPlaybackAtSelectionStart(){if(!g.doc.hasSelection())return;StopPlaybackPreservingCursor();KillTimer(g.hwnd,1);g.cursor=g.doc.selStart;g.repeatRangeStart=g.doc.selStart;g.repeatRangeEnd=g.doc.selEnd;g.repeatSelectionArmed=g.repeatPlayback;g.repeatSelectionStart=g.doc.selStart;g.repeatSelectionEnd=g.doc.selEnd;if(g.engine.play(&g.doc,g.doc.selStart,g.doc.selEnd,g.hwnd))SetTimer(g.hwnd,1,30,nullptr);else ShowAlert(L"Reproducción",L"No se pudo abrir el dispositivo de audio predeterminado.",false);InvalidateAll();}

void RestartRepeatedPlayback(){if(!g.repeatPlayback||g.doc.samples.empty())return;size_t a=0,b=0;if(g.repeatSelectionArmed&&g.doc.hasSelection()){g.repeatSelectionStart=g.doc.selStart;g.repeatSelectionEnd=g.doc.selEnd;a=g.repeatSelectionStart;b=g.repeatSelectionEnd;}else{a=std::min(g.repeatRangeStart,g.doc.frames());b=std::min(g.repeatRangeEnd,g.doc.frames());if(a>=b){a=0;b=g.doc.frames();}}if(a<b&&g.engine.play(&g.doc,a,b,g.hwnd))SetTimer(g.hwnd,1,30,nullptr);else InvalidateAll();}

void SeekPausedPlayback(size_t frame){if(!g.engine.isPaused())return;frame=std::min(frame,g.doc.frames());size_t end=g.doc.frames();g.repeatRangeStart=frame;g.repeatRangeEnd=end;g.repeatSelectionArmed=false;if(g.repeatPlayback&&g.doc.hasSelection()&&frame<=g.doc.selEnd){g.repeatSelectionArmed=true;g.repeatSelectionStart=g.doc.selStart;g.repeatSelectionEnd=g.doc.selEnd;end=g.doc.selEnd;}g.engine.seek(frame,end);}
void SyncRepeatToCurrentSelection(bool restartPlayback){
    if(!g.doc.hasSelection()){
        g.repeatSelectionArmed=false;g.repeatSelectionStart=g.repeatSelectionEnd=0;g.repeatRangeStart=0;g.repeatRangeEnd=g.doc.frames();
        if(!restartPlayback||!g.repeatPlayback||!g.engine.isPlaying())return;
        const bool paused=g.engine.isPaused();size_t position=std::min(g.engine.position(),g.doc.frames());if(position>=g.doc.frames())position=0;g.cursor=position;
        if(paused){g.engine.seek(position,g.doc.frames());return;}
        g.engine.stop();KillTimer(g.hwnd,1);if(position<g.doc.frames()&&g.engine.play(&g.doc,position,g.doc.frames(),g.hwnd))SetTimer(g.hwnd,1,30,nullptr);else InvalidateAll();return;
    }
    g.repeatSelectionStart=g.doc.selStart;g.repeatSelectionEnd=g.doc.selEnd;g.repeatRangeStart=g.doc.selStart;g.repeatRangeEnd=g.doc.selEnd;
    if(!g.repeatPlayback){g.repeatSelectionArmed=false;return;}
    g.repeatSelectionArmed=true;if(!restartPlayback||!g.engine.isPlaying())return;
    const bool paused=g.engine.isPaused();const size_t position=std::min(g.engine.position(),g.doc.frames());const size_t start=position>=g.doc.selStart&&position<g.doc.selEnd?position:g.doc.selStart;g.cursor=start;
    if(paused){g.engine.seek(start,g.doc.selEnd);return;}
    g.engine.stop();KillTimer(g.hwnd,1);if(g.engine.play(&g.doc,start,g.doc.selEnd,g.hwnd))SetTimer(g.hwnd,1,30,nullptr);else ShowAlert(L"Reproducción",L"No se pudo reajustar la reproducción a la selección actual.",false);
}

void CopyToSystemClipboard() {
    g.doc.copySelection(); if(g.doc.clipboard.empty())return;
    UINT fmt=RegisterClipboardFormatW(L"OH_AUDIO_EDITOR_PCM_F32_V1"); size_t bytes=sizeof(uint32_t)*3+g.doc.clipboard.size()*sizeof(float);
    HGLOBAL h=GlobalAlloc(GMEM_MOVEABLE,bytes); if(!h)return; auto* p=static_cast<uint8_t*>(GlobalLock(h));
    uint32_t head[3]={static_cast<uint32_t>(g.doc.channels),static_cast<uint32_t>(g.doc.sampleRate),static_cast<uint32_t>(g.doc.clipboard.size())};
    memcpy(p,head,sizeof(head));memcpy(p+sizeof(head),g.doc.clipboard.data(),g.doc.clipboard.size()*sizeof(float));GlobalUnlock(h);
    if(OpenClipboard(g.hwnd)){EmptyClipboard();SetClipboardData(fmt,h);CloseClipboard();}else GlobalFree(h);
}

bool ReadSystemClipboard() {
    UINT fmt=RegisterClipboardFormatW(L"OH_AUDIO_EDITOR_PCM_F32_V1");if(!OpenClipboard(g.hwnd))return false;HGLOBAL h=GetClipboardData(fmt);
    if(!h){CloseClipboard();return false;}auto* p=static_cast<uint8_t*>(GlobalLock(h));SIZE_T bytes=GlobalSize(h);bool ok=false;
    if(p&&bytes>=12){auto* head=reinterpret_cast<uint32_t*>(p);size_t n=head[2];if(head[0]==(uint32_t)g.doc.channels&&head[1]==(uint32_t)g.doc.sampleRate&&12+n*sizeof(float)<=bytes){g.doc.clipboard.assign(reinterpret_cast<float*>(p+12),reinterpret_cast<float*>(p+12)+n);ok=true;}}
    if(p)GlobalUnlock(h);CloseClipboard();return ok;
}

bool LaunchEditorWindow(const std::wstring& path){
    if(path.empty())return false;
    std::array<wchar_t,32768> executable{};
    const DWORD length=GetModuleFileNameW(nullptr,executable.data(),static_cast<DWORD>(executable.size()));
    if(length==0||length>=executable.size()){
        ShowAlert(L"Abrir en una nueva ventana",L"No se pudo localizar el ejecutable de OH Audio Editor.",false);
        return false;
    }
    const std::wstring arguments=L"\""+path+L"\"";
    const HINSTANCE launched=ShellExecuteW(g.hwnd,L"open",executable.data(),arguments.c_str(),g.exeDir.c_str(),SW_SHOWNORMAL);
    if(reinterpret_cast<INT_PTR>(launched)<=32){
        ShowAlert(L"Abrir en una nueva ventana",L"No se pudo crear una nueva ventana de OH Audio Editor.",false);
        return false;
    }
    return true;
}

void OpenInNewWindow(){
    const std::wstring path=PickFile(false,L"Abrir audio",L"OpenAudio");
    if(!path.empty())LaunchEditorWindow(path);
}

void PasteNewWindow() {
    if(!ReadSystemClipboard()&&g.doc.clipboard.empty())return;std::wstring temp=(std::filesystem::temp_directory_path()/(L"OH_paste_"+std::to_wstring(GetTickCount64())+L".wav")).wstring();
    if(WriteFloatWav(temp,g.doc.clipboard.data(),g.doc.clipboard.size()/g.doc.channels,g.doc.channels,g.doc.sampleRate))
        LaunchEditorWindow(temp);
}

// Minimal, SDK-independent VST2 ABI host. It processes the current selection in-place.
using VstIntPtr=intptr_t; using VstInt32=int32_t; struct AEffect;
using DispatcherProc=VstIntPtr(__cdecl*)(AEffect*,VstInt32,VstInt32,VstIntPtr,void*,float);
using ProcessProc=void(__cdecl*)(AEffect*,float**,float**,VstInt32);
struct AEffect { VstInt32 magic;DispatcherProc dispatcher;ProcessProc process;void* setParameter;void* getParameter;VstInt32 numPrograms,numParams,numInputs,numOutputs,flags;void* resvd1,*resvd2;VstInt32 initialDelay,realQualities,offQualities;float ioRatio;void* object,*user;VstInt32 uniqueID,version;ProcessProc processReplacing;void* processDoubleReplacing;char future[56]; };
VstIntPtr __cdecl AudioMaster(AEffect*,VstInt32 opcode,VstInt32,VstIntPtr,void*,float){if(opcode==0)return 2400;return 0;}

void RunLegacyVstUnused() {
    wchar_t file[MAX_PATH]{};static const wchar_t filt[]=L"Plugin VST2 de 64 bits\0*.dll\0Todos\0*.*\0\0";
    OPENFILENAMEW o{sizeof(o)};o.hwndOwner=g.hwnd;o.lpstrFilter=filt;o.lpstrFile=file;o.nMaxFile=MAX_PATH;o.Flags=OFN_EXPLORER|OFN_ENABLEHOOK|OFN_ENABLESIZING|OFN_FILEMUSTEXIST|OFN_PATHMUSTEXIST;o.lpfnHook=FileDialogHook;o.lCustData=reinterpret_cast<LPARAM>(L"VSTPlugin");
    if(!GetOpenFileNameW(&o))return;HMODULE lib=LoadLibraryW(file);if(!lib){ShowAlert(L"VST",L"No se pudo cargar el plugin. Debe ser VST2 de 64 bits.",false);return;}
    using MainFn=AEffect*(__cdecl*)(VstIntPtr(__cdecl*)(AEffect*,VstInt32,VstInt32,VstIntPtr,void*,float));
    auto mainFn=reinterpret_cast<MainFn>(GetProcAddress(lib,"VSTPluginMain"));if(!mainFn)mainFn=reinterpret_cast<MainFn>(GetProcAddress(lib,"main"));
    AEffect* fx=mainFn?mainFn(AudioMaster):nullptr;if(!fx||fx->magic!=0x56737450||!fx->dispatcher){FreeLibrary(lib);ShowAlert(L"VST",L"El archivo no es un plugin VST2 válido.",false);return;}
    auto [a,b]=g.doc.hasSelection()?std::pair{g.doc.selStart,g.doc.selEnd}:std::pair<size_t,size_t>{0,g.doc.frames()};if(b<=a){fx->dispatcher(fx,1,0,0,nullptr,0);FreeLibrary(lib);return;}
    StopPlaybackPreservingCursor();ProgressDialogData progress{L"Preparando plugin…"};HWND dialog=BeginProgress(L"Procesando con VST",progress);fx->dispatcher(fx,0,0,0,nullptr,0);fx->dispatcher(fx,24,0,0,nullptr,(float)g.doc.sampleRate);fx->dispatcher(fx,23,0,512,nullptr,0);fx->dispatcher(fx,12,0,1,nullptr,0);
    std::vector<float> processed(g.doc.samples.begin()+static_cast<ptrdiff_t>(a*g.doc.channels),g.doc.samples.begin()+static_cast<ptrdiff_t>(b*g.doc.channels));std::array<std::vector<float>,2> in{std::vector<float>(512),std::vector<float>(512)},out{std::vector<float>(512),std::vector<float>(512)};float* ip[2]={in[0].data(),in[1].data()},*op[2]={out[0].data(),out[1].data()};
    for(size_t base=a;base<b&&!progress.cancelled;base+=512){UpdateProgress(dialog,progress,5+static_cast<int>(90.0*(base-a)/std::max<size_t>(1,b-a)),L"Procesando con el plugin…");int n=(int)std::min<size_t>(512,b-base);for(int c=0;c<2;++c)for(int i=0;i<n;++i)in[c][i]=g.doc.samples[(base+i)*g.doc.channels+std::min(c,g.doc.channels-1)];
        if(fx->processReplacing)fx->processReplacing(fx,ip,op,n);else if(fx->process)fx->process(fx,ip,op,n);else break;
        for(int c=0;c<std::min(2,g.doc.channels);++c)for(int i=0;i<n;++i)processed[(base-a+i)*g.doc.channels+c]=std::clamp(out[c][i],-1.0f,1.0f);}
    fx->dispatcher(fx,12,0,0,nullptr,0);fx->dispatcher(fx,1,0,0,nullptr,0);FreeLibrary(lib);if(!progress.cancelled){UpdateProgress(dialog,progress,98,L"Actualizando documento…");g.doc.snapshot();std::copy(processed.begin(),processed.end(),g.doc.samples.begin()+static_cast<ptrdiff_t>(a*g.doc.channels));g.doc.invalidateWaveform();g.doc.modified=true;UpdateProgress(dialog,progress,100,L"Procesamiento completado.");}EndProgress(dialog);InvalidateAll();
}

ToolDialogsContext MakeToolDialogsContext(){ToolDialogsContext context{};context.owner=g.hwnd;context.instance=g.instance;context.font=g.font;context.ffmpeg=g.ffmpeg;context.pluginWorker=g.exeDir+L"\\OH Plugin Worker.exe";context.ini=g.ini;context.document=&g.doc;context.stopPlayback=[](){StopPlaybackPreservingCursor();};context.documentChanged=[](){g.doc.invalidateWaveform();InvalidateAll();};context.attachPluginPreview=[](const std::wstring& session){return g.engine.attachPluginPreview(session);};context.detachPluginPreview=[](const std::wstring& session){g.engine.detachPluginPreview(session);};context.translateAccelerator=[](MSG& message){return g.accelerators&&(message.hwnd==g.hwnd||IsChild(g.hwnd,message.hwnd))&&TranslateAcceleratorW(g.hwnd,g.accelerators,&message)!=0;};context.alert=[](const wchar_t* title,const wchar_t* message,bool yesNo){return ShowAlert(title,message,yesNo);};context.loadGeometry=[](const wchar_t* key,RECT& rect,int minWidth,int minHeight){return LoadGeometry(key,rect,minWidth,minHeight);};context.saveGeometry=[](const wchar_t* key,HWND window){SaveGeometry(key,window);};context.geometryMaximized=[](const wchar_t* key){return GeometryMaximized(key);};return context;}
void RunVst(){const auto context=MakeToolDialogsContext();ShowPluginManagerDialog(context);}

struct PanelEffectSettings {Studio::Params studio;float gain,speed,pitch,resampleRate,playbackRate,eqMaster;std::array<float,EQ_BAND_COUNT> eqBands{};float echoDelay,echoFeedback,echoMix,reverbRoom,reverbDamping,reverbMix;};
PanelEffectSettings CurrentPanelEffects(){PanelEffectSettings v{};v.studio=g.engine.fx.studio.effective(g.studio);v.gain=g.engine.fx.gain.load();v.speed=g.engine.fx.speed.load();v.pitch=g.engine.fx.pitch.load();v.resampleRate=g.engine.fx.resampleRateHz.load();v.playbackRate=g.engine.fx.playbackRateHz.load();v.eqMaster=g.engine.fx.eqMaster.load();for(int band=0;band<EQ_BAND_COUNT;++band)v.eqBands[band]=g.engine.fx.eqBandDb[band].load();v.echoDelay=g.engine.fx.echoDelayMs.load();v.echoFeedback=g.engine.fx.echoFeedback.load();v.echoMix=g.engine.fx.echoMix.load();v.reverbRoom=g.engine.fx.reverbRoom.load();v.reverbDamping=g.engine.fx.reverbDamping.load();v.reverbMix=g.engine.fx.reverbMix.load();return v;}
bool EqBandsChanged(const PanelEffectSettings& v){return std::any_of(v.eqBands.begin(),v.eqBands.end(),[](float gain){return std::abs(gain)>0.000001f;});}
bool PanelEffectsChanged(){auto v=CurrentPanelEffects();constexpr float e=0.000001f;const bool general=!PanelBypassed(1)&&(std::abs(v.gain-1.0f)>e||std::abs(v.speed-1.0f)>e||std::abs(v.pitch)>e||std::abs(v.resampleRate-48000.0f)>.5f||std::abs(v.playbackRate-48000.0f)>.5f);const bool eq=!PanelBypassed(2)&&v.eqMaster>e&&EqBandsChanged(v);const bool echo=!PanelBypassed(3)&&std::abs(v.echoMix)>e;const bool reverb=!PanelBypassed(4)&&std::abs(v.reverbMix)>e;return general||eq||echo||reverb||Studio::enabled(v.studio);}
bool CanApplyPanelEffects(){return !g.doc.samples.empty()&&PanelEffectsChanged();}

void ApplyPanelEffects() {
    if(!CanApplyPanelEffects())return;const PanelEffectSettings v=CurrentPanelEffects();const bool hadSelection=g.doc.hasSelection();
    const auto [a,b]=hadSelection?std::pair{g.doc.selStart,g.doc.selEnd}:std::pair<size_t,size_t>{0,g.doc.frames()};if(b<=a)return;
    constexpr float epsilon=0.000001f;const bool generalChanged=!PanelBypassed(1)&&(std::abs(v.gain-1.0f)>epsilon||std::abs(v.speed-1.0f)>epsilon||std::abs(v.pitch)>epsilon||std::abs(v.resampleRate-48000.0f)>.5f||std::abs(v.playbackRate-48000.0f)>.5f);const bool eqChanged=!PanelBypassed(2)&&v.eqMaster>epsilon&&EqBandsChanged(v);const bool echoChanged=!PanelBypassed(3)&&v.echoMix>epsilon;const bool reverbChanged=!PanelBypassed(4)&&v.reverbMix>epsilon;
    const bool timeChanged=generalChanged&&(std::abs(v.speed-1.0f)>epsilon||std::abs(v.pitch)>epsilon||std::abs(v.playbackRate-48000.0f)>.5f);StopPlaybackPreservingCursor();KillTimer(g.hwnd,1);ProgressDialogData progress{L"Preparando efectos…"};HWND dialog=BeginProgress(L"Aplicando efectos",progress);bool completed=false;
    try {
        const int channels=g.doc.channels;std::vector<float> echo(static_cast<size_t>(g.doc.sampleRate)*channels),reverbA(1493*channels),reverbB(2111*channels),reverbDamped(channels);size_t echoWrite=0,reverbWriteA=0,reverbWriteB=0;TenBandEqualizer equalizer;if(eqChanged)equalizer.reset(v.eqBands,v.eqMaster,g.doc.sampleRate);const float safeFeedback=std::min(v.echoFeedback,.98f),safeRoom=std::min(v.reverbRoom,.98f),safeDamping=std::min(v.reverbDamping,.98f);
        // Match the preview source stage. Process only the selected range,
        // including its final partial block, without an extra full-track copy.
        const float sourceRate=generalChanged?v.resampleRate:48000.0f;
        Studio::Stream studio;
        constexpr size_t cacheFrames=4096;
        std::array<float,2*cacheFrames> cache;
        size_t cacheStart=a, cacheEnd=a;
        auto sampleAt=[&](size_t frame,int channel){
            if(frame>=cacheEnd){
                cacheStart=frame;
                cacheEnd=frame+std::min(cacheFrames,b-frame);
                studio.read(g.doc.samples.data(),g.doc.frames(),channels,frame,b,
                    static_cast<unsigned>(cacheEnd-frame),sourceRate,v.studio,cache.data());
            }
            float x=cache[2*(frame-cacheStart)+std::min(channel,1)];
            if(eqChanged)x=equalizer.process(x,channel,v.eqMaster);if(generalChanged)x*=v.gain;if(echoChanged){size_t delayFrames=std::clamp<size_t>(static_cast<size_t>(v.echoDelay*g.doc.sampleRate/1000.0f),1,g.doc.sampleRate-1),read=(echoWrite+g.doc.sampleRate-delayFrames)%g.doc.sampleRate;float delayed=echo[read*channels+channel];echo[echoWrite*channels+channel]=std::clamp(x+delayed*safeFeedback,-1.f,1.f);x=x*(1-v.echoMix)+delayed*v.echoMix;}if(reverbChanged){float ra=reverbA[reverbWriteA*channels+channel],rb=reverbB[reverbWriteB*channels+channel],wet=(ra+rb)*.5f;reverbDamped[channel]=wet*(1-safeDamping)+reverbDamped[channel]*safeDamping;reverbA[reverbWriteA*channels+channel]=std::clamp(x+reverbDamped[channel]*safeRoom,-1.f,1.f);reverbB[reverbWriteB*channels+channel]=std::clamp(x+ra*safeRoom*.83f,-1.f,1.f);x=x*(1-v.reverbMix)+wet*v.reverbMix;}if(channel==channels-1){if(echoChanged)echoWrite=(echoWrite+1)%g.doc.sampleRate;if(reverbChanged){reverbWriteA=(reverbWriteA+1)%1493;reverbWriteB=(reverbWriteB+1)%2111;}}return std::clamp(x,-1.f,1.f);};
        const float effectiveSpeed=timeChanged?v.speed*(v.playbackRate/48000.0f):1.0f;std::vector<float> processed;processed.reserve(static_cast<size_t>((b-a)/std::max(.1f,effectiveSpeed)+4096)*channels);
        if(timeChanged){soundtouch::SoundTouch processor;processor.setSampleRate(g.doc.sampleRate);processor.setChannels(channels);processor.setTempo(v.speed);processor.setPitchSemiTones(v.pitch);processor.setRate(v.playbackRate/48000.0f);processor.setSetting(SETTING_USE_QUICKSEEK,1);processor.setSetting(SETTING_SEQUENCE_MS,24);processor.setSetting(SETTING_SEEKWINDOW_MS,10);processor.setSetting(SETTING_OVERLAP_MS,6);
            constexpr size_t blockFrames=4096;std::vector<float> input(blockFrames*channels),output(blockFrames*channels);
            auto drain=[&](){for(;;){unsigned count=processor.receiveSamples(output.data(),static_cast<unsigned>(blockFrames));if(!count)break;processed.insert(processed.end(),output.begin(),output.begin()+static_cast<ptrdiff_t>(count*channels));}};
            for(size_t base=a;base<b;base+=blockFrames){if(!UpdateProgress(dialog,progress,5+static_cast<int>(90.0*(base-a)/std::max<size_t>(1,b-a)),L"Aplicando efectos…"))break;size_t count=std::min(blockFrames,b-base);for(size_t frame=0;frame<count;++frame)for(int channel=0;channel<channels;++channel)input[frame*channels+channel]=sampleAt(base+frame,channel);processor.putSamples(input.data(),static_cast<unsigned>(count));drain();}
            if(!progress.cancelled){processor.flush();drain();}
        }else{processed.resize((b-a)*channels);for(size_t frame=a;frame<b&&!progress.cancelled;++frame){if(((frame-a)&0xfff)==0)UpdateProgress(dialog,progress,5+static_cast<int>(90.0*(frame-a)/std::max<size_t>(1,b-a)),L"Aplicando efectos…");for(int channel=0;channel<channels;++channel)processed[(frame-a)*channels+channel]=sampleAt(frame,channel);}}
        if(!progress.cancelled&&UpdateProgress(dialog,progress,98,L"Actualizando documento…")){
            // Allocate before editing: a failed growth leaves the document intact.
            g.doc.samples.reserve(g.doc.samples.size()-(b-a)*channels+processed.size());
            g.doc.snapshot();g.doc.samples.erase(g.doc.samples.begin()+static_cast<ptrdiff_t>(a*channels),g.doc.samples.begin()+static_cast<ptrdiff_t>(b*channels));g.doc.samples.insert(g.doc.samples.begin()+static_cast<ptrdiff_t>(a*channels),processed.begin(),processed.end());g.doc.invalidateWaveform();if(hadSelection){g.doc.selStart=a;g.doc.selEnd=a+processed.size()/channels;}else g.doc.clearSelection();g.cursor=std::min(g.cursor,g.doc.frames());g.doc.modified=true;UpdateProgress(dialog,progress,100,L"Procesamiento aplicado.");completed=true;}
    }catch(...){EndProgress(dialog);ShowAlert(L"Aplicar efectos",L"No se pudieron aplicar los efectos al audio.",false);InvalidateAll();return;}
    EndProgress(dialog);
    if(completed){
        // Preserve all settings, but don't audition the just-baked processors twice.
        for(int panel=Studio::boostPanel;panel<=PANEL_COUNT;++panel)
            if(Studio::enabled(v.studio,panel)&&!PanelBypassed(panel)) TogglePanelBypass(panel);
    }
    InvalidateAll();
}

HMENU BuildMenu() {
    HMENU bar=CreateMenu(),file=CreatePopupMenu(),edit=CreatePopupMenu(),transport=CreatePopupMenu(),view=CreatePopupMenu(),tools=CreatePopupMenu(),help=CreatePopupMenu();g.panelsMenu=CreatePopupMenu();
    g.recentMenu=CreatePopupMenu();AppendMenuW(file,MF_STRING,C_NEW,L"Nuevo\tCtrl+N");AppendMenuW(file,MF_STRING,C_OPEN,L"Abrir…\tCtrl+O");AppendMenuW(file,MF_POPUP,(UINT_PTR)g.recentMenu,L"Recientes");AppendMenuW(file,MF_STRING,C_SAVE,L"Guardar\tCtrl+S");AppendMenuW(file,MF_STRING,C_SAVE_AS,L"Guardar como…\tCtrl+Mayús+S");AppendMenuW(file,MF_STRING,C_SAVE_SEL,L"Guardar selección como…\tCtrl+Alt+S");AppendMenuW(file,MF_SEPARATOR,0,nullptr);AppendMenuW(file,MF_STRING,C_EXIT,L"Salir\tAlt+F4");RefreshRecentMenu();
    AppendMenuW(edit,MF_STRING,C_UNDO,L"Deshacer\tCtrl+Z");AppendMenuW(edit,MF_STRING,C_REDO,L"Rehacer\tCtrl+Y");AppendMenuW(edit,MF_SEPARATOR,0,nullptr);AppendMenuW(edit,MF_STRING,C_CUT,L"Cortar\tCtrl+X");AppendMenuW(edit,MF_STRING,C_COPY,L"Copiar\tCtrl+C");AppendMenuW(edit,MF_STRING,C_PASTE,L"Pegar\tCtrl+V");AppendMenuW(edit,MF_STRING,C_PASTE_NEW,L"Pegar en una ventana nueva\tCtrl+Mayús+V");AppendMenuW(edit,MF_STRING,C_DELETE,L"Eliminar\tSupr");AppendMenuW(edit,MF_STRING,C_SELECT_ALL,L"Seleccionar todo\tCtrl+A");
    AppendMenuW(transport,MF_STRING,C_PLAY,L"Reproducir / Pausa\tEspacio");AppendMenuW(transport,MF_STRING,C_PLAY_START,L"Reproducir desde el principio\tF1");AppendMenuW(transport,MF_STRING,C_PLAY_SEL_START,L"Reproducir desde el inicio de la selección\tF2");AppendMenuW(transport,MF_STRING,C_STOP,L"Detener\tEsc");AppendMenuW(transport,MF_STRING,C_HOME,L"Ir al inicio\tInicio");AppendMenuW(transport,MF_STRING,C_END,L"Ir al final\tFin");AppendMenuW(transport,MF_SEPARATOR,0,nullptr);AppendMenuW(transport,MF_STRING,C_REPEAT,L"Repetir");
    AppendMenuW(view,MF_STRING,C_MENUBAR,L"Barra de menús");AppendMenuW(view,MF_STRING,C_TOOLBAR,L"Barra de herramientas");AppendMenuW(view,MF_STRING,C_STATUSBAR,L"Barra de estado");AppendMenuW(view,MF_SEPARATOR,0,nullptr);AppendMenuW(view,MF_STRING,C_ZOOM_IN,L"Acercar\tCtrl++");AppendMenuW(view,MF_STRING,C_ZOOM_OUT,L"Alejar\tCtrl+-");AppendMenuW(view,MF_STRING,C_ZOOM_SEL,L"Zoom a selección\tMayús+A");AppendMenuW(view,MF_STRING,C_ZOOM_ALL,L"Ver todo\tMayús+A");
    AppendMenuW(tools,MF_STRING,C_VST,L"Procesar con complemento VST…");AppendMenuW(tools,MF_STRING,C_BATCH_CONVERT,L"Conversión por lotes…");AppendMenuW(tools,MF_STRING,C_EDIT_METADATA,L"Editar metadatos…");
    RefreshPanelsMenu();
    AppendMenuW(help,MF_STRING,C_ABOUT,L"Acerca de");AppendMenuW(bar,MF_POPUP,(UINT_PTR)file,L"Archivo");AppendMenuW(bar,MF_POPUP,(UINT_PTR)edit,L"Editar");AppendMenuW(bar,MF_POPUP,(UINT_PTR)transport,L"Reproducción");AppendMenuW(bar,MF_POPUP,(UINT_PTR)view,L"Vista");AppendMenuW(bar,MF_POPUP,(UINT_PTR)g.panelsMenu,L"Paneles");AppendMenuW(bar,MF_POPUP,(UINT_PTR)tools,L"Herramientas");AppendMenuW(bar,MF_POPUP,(UINT_PTR)help,L"Ayuda");return bar;
}

void Zoom(double factor,size_t center) {
    double total=std::max(.01,g.doc.frames()/48000.0),old=std::clamp(g.viewSpan,.01,total),now=std::clamp(old*factor,.01,total),c=center/48000.0;
    double rel=old>0?(c-g.viewStart)/old:.5;g.viewStart=std::clamp(c-rel*now,0.0,std::max(0.0,total-now));g.viewSpan=now;InvalidateAll();
}

RECT WaveContentRect(const RECT& wave){RECT content=wave;int width=static_cast<int>(wave.right-wave.left);int inset=std::min(WAVE_SAFETY_PAD,std::max(0,(width-1)/2));content.left+=inset;content.right-=inset;return content;}
size_t XToFrame(int x,const RECT& wave) {RECT content=WaveContentRect(wave);if(content.right<=content.left)return 0;double t=std::clamp((x-content.left)/(double)(content.right-content.left),0.0,1.0);if(t<=0.0)return std::min(g.doc.frames(),static_cast<size_t>(g.viewStart*48000.0));if(t>=1.0)return std::min(g.doc.frames(),static_cast<size_t>((g.viewStart+g.viewSpan)*48000.0));return std::min(g.doc.frames(),static_cast<size_t>((g.viewStart+t*g.viewSpan)*48000.0));}
int FrameToX(size_t f,const RECT& wave){RECT content=WaveContentRect(wave);double s=f/48000.0;return content.left+(int)((s-g.viewStart)/g.viewSpan*(content.right-content.left));}
int SelectionEdgeAt(int x,int y,const RECT& wave){
    if(!g.doc.hasSelection()||y<wave.top||y>=wave.bottom)return -1;
    RECT content=WaveContentRect(wave);const int start=FrameToX(g.doc.selStart,wave),end=FrameToX(g.doc.selEnd,wave);
    int best=-1,distance=7;
    if(start>=content.left-6&&start<=content.right+6&&std::abs(x-start)<distance){best=0;distance=std::abs(x-start);}
    if(end>=content.left-6&&end<=content.right+6&&std::abs(x-end)<distance)best=1;
    return best;
}

RECT WaveRect(HWND w){RECT c;GetClientRect(w,&c);return {0,ToolbarHeight(),c.right-(PanelVisible()?PANEL_W:0),c.bottom-StatusHeight()};}
bool IsStudioSlider(int idx){return idx>=STUDIO_SLIDER&&idx<STUDIO_SLIDER+Studio::OH_COUNT;}
void PublishStudio(int panel){
    g.selectedPanelPreset[panel]=-1;
    g.engine.fx.studio.publish(g.studio);
    InvalidateAll();
}
void SetStudioValue(int param,double value){
    const double next=Studio::controls[param].clamp(value);
    if(g.studio[param]==next)return;
    g.studio[param]=next;
    PublishStudio(g.activePanel);
}
int StudioHeight(const RECT& c){return static_cast<int>(c.bottom)-StatusHeight()-ToolbarHeight();}
int BoostPitch(const RECT& c){return std::clamp((StudioHeight(c)-98)/Studio::OH_BOOST_COUNT,27,47);}
int BoostOverflow(const RECT& c){return std::max(0,98+BoostPitch(c)*Studio::OH_BOOST_COUNT-StudioHeight(c));}
int CleanBase(){return Studio::OH_CLEAN_PARAM(g.cleanTool);}
RECT ToolSelector(const RECT& c){
    int y=ToolbarHeight()+98;
    return {c.right-PANEL_W+14,y,c.right-14,y+29};
}
RECT IsolationOption(int mode,const RECT& c){
    RECT r=ToolSelector(c);
    OffsetRect(&r,0,(mode-1)*33);
    return r;
}
void SelectCleanup(HWND w,const RECT& rect){
    HMENU list=CreatePopupMenu();
    if(!list)return;
    for(int i=0;i<Studio::OH_CLEAN_COUNT;++i){
        const int amount=static_cast<int>(g.studio[Studio::OH_CLEAN_PARAM(i)]);
        std::wstring label=Studio::tools[i];
        if(amount>0)label+=L"\t"+std::to_wstring(amount)+L"%";
        AppendMenuW(list,MF_STRING|(i==g.cleanTool?MF_CHECKED:0),i+1,label.c_str());
    }
    POINT pt{rect.left,rect.bottom};ClientToScreen(w,&pt);
    const UINT choice=TrackPopupMenu(list,TPM_RETURNCMD|TPM_LEFTALIGN|TPM_TOPALIGN,pt.x,pt.y,0,w,nullptr);
    DestroyMenu(list);
    if(choice>0&&choice<=Studio::OH_CLEAN_COUNT){
        g.cleanTool=static_cast<int>(choice)-1;
        InvalidateAll();
    }
}
RECT StudioSliderRect(int row,const RECT& c){
    if(g.activePanel==Studio::boostPanel){
        const int pitch=BoostPitch(c);
        const int y=ToolbarHeight()+96+pitch/2+row*pitch-std::min(g.boostScroll,BoostOverflow(c));
        return {c.right-PANEL_W+139,y-10,c.right-56,y+10};
    }
    const bool clean=g.activePanel==Studio::cleanPanel;
    const int step=std::clamp((StudioHeight(c)-(clean?135:168))/(clean?3:2),44,63);
    const int y=ToolbarHeight()+(clean?154:187)+row*step;
    return {c.right-PANEL_W+20,y,c.right-20,y+20};
}
RECT StudioLabelRect(int row,const RECT& c){
    const RECT r=StudioSliderRect(row,c);
    if(g.activePanel==Studio::boostPanel)return {c.right-PANEL_W+14,r.top-2,r.left-12,r.bottom+2};
    return {r.left,r.top-21,r.right,r.top};
}
RECT StudioHitRect(int row,const RECT& c){
    RECT hit=StudioSliderRect(row,c);
    InflateRect(&hit,7,g.activePanel==Studio::boostPanel?3:1);
    hit.top=std::max<LONG>(hit.top,ToolbarHeight()+94);
    hit.bottom=std::min<LONG>(hit.bottom,c.bottom-StatusHeight());
    return hit;
}
bool StudioClick(HWND w,const RECT& c,POINT pt){
    if(pt.y<ToolbarHeight()+94||pt.y>=c.bottom-StatusHeight())return false;
    if(g.activePanel==Studio::cleanPanel){
        RECT selector=ToolSelector(c);
        if(PtInRect(&selector,pt)){SelectCleanup(w,selector);return true;}
    }
    if(g.activePanel==Studio::isolatePanel){
        for(int mode=1;mode<=2;++mode){
            RECT rect=IsolationOption(mode,c);
            if(PtInRect(&rect,pt)){
                SetStudioValue(Studio::OH_ISOLATE,g.studio[Studio::OH_ISOLATE]==mode?0:mode);
                return true;
            }
        }
    }
    return false;
}

std::vector<int> VisibleSliders(){
    if(g.activePanel==Studio::boostPanel){
        std::vector<int> result;
        for(int i=0;i<Studio::OH_BOOST_COUNT;++i)result.push_back(STUDIO_SLIDER+i);
        return result;
    }
    if(g.activePanel==Studio::cleanPanel){
        const int i=STUDIO_SLIDER+CleanBase();
        return {i,i+1,i+2};
    }
    if(g.activePanel==Studio::isolatePanel)return {STUDIO_SLIDER+Studio::OH_ISO_MIX,STUDIO_SLIDER+Studio::OH_ISO_FOCUS};
    switch(g.activePanel){case 1:return {0,4,5,23,24};case 2:return {12};case 3:return {6,7,8};case 4:return {9,10,11};default:return {};}}
RECT SliderRect(int row,const RECT& c){if(Studio::panel(g.activePanel))return StudioSliderRect(row,c);const bool compact=g.activePanel==2;int y=ToolbarHeight()+(compact?112:120)+row*(compact?44:61);return {c.right-PANEL_W+20,y,c.right-20,y+(compact?22:28)};}
float SliderValue(int idx){if(IsStudioSlider(idx))return static_cast<float>(g.studio[idx-STUDIO_SLIDER]);switch(idx){case 0:return g.engine.fx.gain.load();case 4:return g.engine.fx.speed.load();case 5:return g.engine.fx.pitch.load();case 6:return g.engine.fx.echoDelayMs.load();case 7:return g.engine.fx.echoFeedback.load();case 8:return g.engine.fx.echoMix.load();case 9:return g.engine.fx.reverbRoom.load();case 10:return g.engine.fx.reverbDamping.load();case 11:return g.engine.fx.reverbMix.load();case 12:return g.engine.fx.eqMaster.load();case 23:return g.engine.fx.resampleRateHz.load();case 24:return g.engine.fx.playbackRateHz.load();default:return idx>=13&&idx<13+EQ_BAND_COUNT?g.engine.fx.eqBandDb[idx-13].load():0.0f;}}
const wchar_t* SliderName(int idx){static const wchar_t* eqLabels[EQ_BAND_COUNT]={L"31",L"62",L"125",L"250",L"500",L"1K",L"2K",L"4K",L"8K",L"16K"};switch(idx){case 0:return L"Ganancia";case 4:return L"Velocidad";case 5:return L"Tono";case 6:return L"Retardo";case 7:return L"Retroalimentación";case 8:return L"Mezcla";case 9:return L"Tamaño";case 10:return L"Amortiguación";case 11:return L"Mezcla";case 12:return L"Master";case 23:return L"Resample";case 24:return L"Playback rate";default:return idx>=13&&idx<13+EQ_BAND_COUNT?eqLabels[idx-13]:L"";}}
void ResetSlider(int idx){if(IsStudioSlider(idx)){SetStudioValue(idx-STUDIO_SLIDER,Studio::controls[idx-STUDIO_SLIDER].initial);return;}switch(idx){case 0:g.engine.fx.gain=1.0f;break;case 4:g.engine.fx.speed=1.0f;break;case 5:g.engine.fx.pitch=0.0f;break;case 6:g.engine.fx.echoDelayMs=250.0f;break;case 7:g.engine.fx.echoFeedback=.35f;break;case 8:g.engine.fx.echoMix=0.0f;break;case 9:g.engine.fx.reverbRoom=.60f;break;case 10:g.engine.fx.reverbDamping=.40f;break;case 11:g.engine.fx.reverbMix=0.0f;break;case 12:g.engine.fx.eqMaster=1.0f;break;case 23:g.engine.fx.resampleRateHz=48000.0f;break;case 24:g.engine.fx.playbackRateHz=48000.0f;break;default:if(idx>=13&&idx<13+EQ_BAND_COUNT)g.engine.fx.eqBandDb[idx-13]=0.0f;break;}InvalidateAll();}
bool PanelValuesChanged(int panel){if(Studio::panel(panel))return Studio::changed(g.studio,panel);constexpr float epsilon=.00001f;switch(panel){case 1:return std::abs(g.engine.fx.gain.load()-1.0f)>epsilon||std::abs(g.engine.fx.speed.load()-1.0f)>epsilon||std::abs(g.engine.fx.pitch.load())>epsilon||std::abs(g.engine.fx.resampleRateHz.load()-48000.0f)>.5f||std::abs(g.engine.fx.playbackRateHz.load()-48000.0f)>.5f;case 2:if(std::abs(g.engine.fx.eqMaster.load()-1.0f)>epsilon)return true;for(int band=0;band<EQ_BAND_COUNT;++band)if(std::abs(g.engine.fx.eqBandDb[band].load())>epsilon)return true;return false;case 3:return std::abs(g.engine.fx.echoDelayMs.load()-250.0f)>epsilon||std::abs(g.engine.fx.echoFeedback.load()-.35f)>epsilon||std::abs(g.engine.fx.echoMix.load())>epsilon;case 4:return std::abs(g.engine.fx.reverbRoom.load()-.60f)>epsilon||std::abs(g.engine.fx.reverbDamping.load()-.40f)>epsilon||std::abs(g.engine.fx.reverbMix.load())>epsilon;default:return false;}}
void ResetPanel(int panel){if(Studio::panel(panel)){Studio::reset(g.studio,panel);PublishStudio(panel);return;}switch(panel){case 1:ResetSlider(0);ResetSlider(4);ResetSlider(5);ResetSlider(23);ResetSlider(24);g.selectedPanelPreset[1]=-1;break;case 2:ResetSlider(12);for(int band=0;band<EQ_BAND_COUNT;++band)ResetSlider(13+band);g.selectedEqPreset=-1;break;case 3:ResetSlider(6);ResetSlider(7);ResetSlider(8);g.selectedPanelPreset[3]=-1;break;case 4:ResetSlider(9);ResetSlider(10);ResetSlider(11);g.selectedPanelPreset[4]=-1;break;}InvalidateAll();}
float SliderNormalized(int idx,float v){
    if(IsStudioSlider(idx)){
        const auto& spec=Studio::controls[idx-STUDIO_SLIDER];
        return static_cast<float>((v-spec.low)/(spec.high-spec.low));
    }
    switch(idx){case 0:return v/2;case 5:return (v+12)/24;case 4:return (v-.5f)/1.5f;case 6:return (v-10)/990;case 23:case 24:return (v-8000)/88000;default:return idx>=13&&idx<13+EQ_BAND_COUNT?(v+12)/24:v;}}
RECT SliderKnobRect(int idx,int row,const RECT& c){RECT r=SliderRect(row,c);float t=std::clamp(SliderNormalized(idx,SliderValue(idx)),0.f,1.f);int cy=(r.top+r.bottom)/2,k=r.left+(int)(t*(r.right-r.left));return {k-8,cy-11,k+9,cy+12};}
RECT PanelCloseRect(const RECT& c){int top=ToolbarHeight();return {c.right-40,top+4,c.right-12,top+30};}
RECT GlobalBypassRect(const RECT& c){int top=ToolbarHeight(),left=c.right-PANEL_W+20;return {left,top+34,left+78,top+60};}
RECT GlobalResetRect(const RECT& c){int top=ToolbarHeight(),left=c.right-PANEL_W+104;return {left,top+34,left+72,top+60};}
RECT GlobalApplyRect(const RECT& c){int top=ToolbarHeight(),left=c.right-PANEL_W+182;return {left,top+34,c.right-20,top+60};}
RECT EqPresetSelectRect(const RECT& c){int top=ToolbarHeight()+64,left=c.right-PANEL_W+14;return {left,top,c.right-134,top+26};}
RECT EqPresetPlusRect(const RECT& c){RECT select=EqPresetSelectRect(c);return {select.right+4,select.top,select.right+36,select.bottom};}
RECT EqPresetMinusRect(const RECT& c){RECT plus=EqPresetPlusRect(c);return {plus.right+4,plus.top,plus.right+36,plus.bottom};}
RECT EqPresetOptionsRect(const RECT& c){RECT minus=EqPresetMinusRect(c);return {minus.right+4,minus.top,c.right-14,minus.bottom};}
RECT ReorderRowRect(size_t row,const RECT& c){const int pitch=std::clamp((StudioHeight(c)-50)/PANEL_COUNT,30,52);
    int top=ToolbarHeight()+50+static_cast<int>(row)*pitch;
    return {c.right-PANEL_W+14,top,c.right-14,top+pitch-6};}
RECT ReorderUpRect(size_t row,const RECT& c){RECT r=ReorderRowRect(row,c);return {r.right-68,r.top+5,r.right-38,r.bottom-5};}
RECT ReorderDownRect(size_t row,const RECT& c){RECT r=ReorderRowRect(row,c);return {r.right-32,r.top+5,r.right-2,r.bottom-5};}
RECT PanelEffectActionRect(int row,const RECT& c){int top=ToolbarHeight()+52+row*50;return {c.right-PANEL_W+14,top,c.right-14,top+38};}
RECT PanelEffectFadeLabelRect(const RECT& c){RECT row=PanelEffectActionRect(1,c);return {row.left,row.top,row.left+76,row.bottom};}
RECT PanelEffectFadeInRect(const RECT& c){RECT row=PanelEffectActionRect(1,c);return {row.left+80,row.top,row.left+171,row.bottom};}
RECT PanelEffectFadeOutRect(const RECT& c){RECT row=PanelEffectActionRect(1,c);return {row.left+175,row.top,row.right,row.bottom};}
RECT EqBandAreaRect(const RECT& c){int top=ToolbarHeight()+136;return {c.right-PANEL_W+14,top,c.right-14,top+140};}
RECT EqBandCellRect(int band,const RECT& c){RECT area=EqBandAreaRect(c);int width=area.right-area.left,cellLeft=area.left+width*band/EQ_BAND_COUNT,cellRight=area.left+width*(band+1)/EQ_BAND_COUNT;return {cellLeft,area.top+26,cellRight,area.bottom-25};}
RECT EqBandKnobRect(int band,const RECT& c){RECT cell=EqBandCellRect(band,c);float normalized=std::clamp((g.engine.fx.eqBandDb[band].load()+12.0f)/24.0f,0.0f,1.0f);int x=(cell.left+cell.right)/2,y=cell.bottom-static_cast<int>(normalized*(cell.bottom-cell.top));return {x-8,y-7,x+9,y+8};}
void SetEqBandFromY(int band,int y,const RECT& c){RECT cell=EqBandCellRect(band,c);float normalized=std::clamp((cell.bottom-y)/static_cast<float>(std::max(1L,cell.bottom-cell.top)),0.0f,1.0f);g.engine.fx.eqBandDb[band]=-12.0f+normalized*24.0f;InvalidateAll();}
void SetSlider(int idx,int x,const RECT& r){
    float t=std::clamp((x-r.left)/(float)(r.right-r.left),0.f,1.f);
    if(IsStudioSlider(idx)){
        const auto& spec=Studio::controls[idx-STUDIO_SLIDER];
        SetStudioValue(idx-STUDIO_SLIDER,spec.low+t*(spec.high-spec.low));return;
    }
    switch(idx){case 0:g.engine.fx.gain=t*2.f;break;case 4:g.engine.fx.speed=.5f+t*1.5f;break;case 5:g.engine.fx.pitch=-12+t*24;break;case 6:g.engine.fx.echoDelayMs=10+t*990;break;case 7:g.engine.fx.echoFeedback=t;break;case 8:g.engine.fx.echoMix=t;break;case 9:g.engine.fx.reverbRoom=t;break;case 10:g.engine.fx.reverbDamping=t;break;case 11:g.engine.fx.reverbMix=t;break;case 12:g.engine.fx.eqMaster=t;break;case 23:g.engine.fx.resampleRateHz=std::round((8000+t*88000)/100)*100;break;case 24:g.engine.fx.playbackRateHz=std::round((8000+t*88000)/100)*100;break;default:if(idx>=13&&idx<13+EQ_BAND_COUNT)g.engine.fx.eqBandDb[idx-13]=-12+t*24;break;}InvalidateAll();}

void ShowPresetSelector(HWND w,const RECT& rect,int panel){HMENU menu=CreatePopupMenu();if(!menu)return;const size_t count=PresetCount(panel);const int selected=SelectedPreset(panel);if(!count)AppendMenuW(menu,MF_STRING|MF_GRAYED,C_EQ_PRESET_BASE,L"(Sin presets)");else for(size_t i=0;i<count;++i){std::wstring name=panel==2?g.eqPresets[i].name:g.panelPresets[panel][i].name;AppendMenuW(menu,MF_STRING|(static_cast<int>(i)==selected?MF_CHECKED:0),C_EQ_PRESET_BASE+static_cast<UINT>(i),MenuSafeName(name).c_str());}POINT point{rect.left,rect.bottom};ClientToScreen(w,&point);UINT command=TrackPopupMenu(menu,TPM_RETURNCMD|TPM_LEFTALIGN|TPM_TOPALIGN|TPM_RIGHTBUTTON,point.x,point.y,0,w,nullptr);DestroyMenu(menu);if(command>=C_EQ_PRESET_BASE&&command<C_EQ_PRESET_BASE+count)ApplyPreset(panel,command-C_EQ_PRESET_BASE);}
void ShowPresetOptions(HWND w,const RECT& rect,int panel){HMENU menu=CreatePopupMenu();if(!menu)return;AppendMenuW(menu,MF_STRING,1,L"Importar");AppendMenuW(menu,MF_STRING|(SelectedPreset(panel)>=0?0:MF_GRAYED),2,L"Exportar");AppendMenuW(menu,MF_STRING|(PresetCount(panel)>0?0:MF_GRAYED),3,L"Exportar todos");POINT point{rect.left,rect.bottom};ClientToScreen(w,&point);UINT command=TrackPopupMenu(menu,TPM_RETURNCMD|TPM_LEFTALIGN|TPM_TOPALIGN|TPM_RIGHTBUTTON,point.x,point.y,0,w,nullptr);DestroyMenu(menu);if(command==1)ImportPreset(panel);else if(command==2)ExportPreset(panel);else if(command==3)ExportAllPresets(panel);}

void TextAt(HDC dc,const wchar_t* text,RECT r,COLORREF color,UINT flags=DT_LEFT|DT_VCENTER|DT_SINGLELINE){SetTextColor(dc,color);SetBkMode(dc,TRANSPARENT);DrawTextW(dc,text,-1,&r,flags);}
void Fill(HDC dc,RECT r,COLORREF color){HBRUSH b=CreateSolidBrush(color);FillRect(dc,&r,b);DeleteObject(b);}
void FillAlpha(HDC dc,RECT r,COLORREF color,BYTE alpha){if(r.right<=r.left||r.bottom<=r.top)return;HDC layer=CreateCompatibleDC(dc);HBITMAP pixel=CreateCompatibleBitmap(dc,1,1),old=(HBITMAP)SelectObject(layer,pixel);SetPixelV(layer,0,0,color);BLENDFUNCTION blend{AC_SRC_OVER,0,alpha,0};AlphaBlend(dc,r.left,r.top,r.right-r.left,r.bottom-r.top,layer,0,0,1,1,blend);SelectObject(layer,old);DeleteObject(pixel);DeleteDC(layer);}
void Line(HDC dc,int x1,int y1,int x2,int y2,COLORREF color,int width=1){HPEN p=CreatePen(PS_SOLID,width,color);auto old=SelectObject(dc,p);MoveToEx(dc,x1,y1,nullptr);LineTo(dc,x2,y2);SelectObject(dc,old);DeleteObject(p);}
std::vector<std::pair<int,RECT>> RecentPanelButtons(const RECT& c){std::vector<std::pair<int,RECT>> result;if(!g.toolbarVisible)return result;int x=c.right-12-static_cast<int>(g.recentPanels.size())*39;for(int panel:g.recentPanels){result.push_back({panel,{x,9,x+32,44}});x+=39;}return result;}

void PaintStudio(HDC dc,const RECT& c,POINT mouse){
    const int saved=SaveDC(dc);
    IntersectClipRect(dc,c.right-PANEL_W+1,ToolbarHeight()+94,c.right,c.bottom-StatusHeight());
    const bool boost=g.activePanel==Studio::boostPanel;
    const bool clean=g.activePanel==Studio::cleanPanel;
    if(clean){
        RECT sel=ToolSelector(c);
        Fill(dc,sel,PtInRect(&sel,mouse)?RGB(54,59,70):RGB(36,40,49));
        RECT label{sel.left+9,sel.top,sel.right-27,sel.bottom};
        TextAt(dc,Studio::tools[g.cleanTool],label,TEXT,DT_SINGLELINE|DT_VCENTER|DT_END_ELLIPSIS);
        TextAt(dc,L"▼",{sel.right-25,sel.top,sel.right,sel.bottom},MUTED,DT_SINGLELINE|DT_CENTER|DT_VCENTER);
    }else if(!boost){
        for(int mode=1;mode<=2;++mode){
            RECT r=IsolationOption(mode,c);
            const bool on=g.studio[Studio::OH_ISOLATE]==mode;
            Fill(dc,r,on?RGB(32,102,107):PtInRect(&r,mouse)?RGB(54,59,70):RGB(36,40,49));
            TextAt(dc,on?L"●":L"○",{r.left+7,r.top,r.left+24,r.bottom},on?TEXT:MUTED);
            r.left+=29;
            TextAt(dc,mode==1?L"Eliminar voz":L"Eliminar música (instrumental)",r,TEXT);
        }
    }
    const auto sliders=VisibleSliders();
    for(int row=0;row<static_cast<int>(sliders.size());++row){
        const int idx=sliders[row],param=idx-STUDIO_SLIDER;
        const auto& spec=Studio::controls[param];
        const RECT r=StudioSliderRect(row,c);
        RECT label=StudioLabelRect(row,c);
        const double v=g.studio[param];
        wchar_t value[48]{};
        if(boost)swprintf_s(value,L"%.0f",v);
        else if(spec.step<1)swprintf_s(value,L"%.1f %ls",v,spec.unit);
        else swprintf_s(value,L"%.0f %ls",v,spec.unit);
        RECT number=boost?RECT{r.right+10,label.top,c.right-13,label.bottom}:label;
        if(!boost)label.right-=88;
        TextAt(dc,spec.label,label,TEXT,DT_LEFT|DT_VCENTER|DT_SINGLELINE|DT_END_ELLIPSIS);
        TextAt(dc,value,number,PtInRect(&number,mouse)||v!=spec.initial?ACCENT:MUTED,DT_RIGHT|DT_VCENTER|DT_SINGLELINE);
        const int cy=(r.top+r.bottom)/2;
        Line(dc,r.left,cy,r.right,cy,RGB(70,76,90),4);
        RECT knob=SliderKnobRect(idx,row,c);
        const int x=(knob.left+knob.right)/2;
        if(x>r.left)Line(dc,r.left,cy,x,cy,RGB(38,123,140),4);
        InflateRect(&knob,-2,-3);
        Fill(dc,knob,ACCENT);
    }
    if(boost){
        const int extra=BoostOverflow(c);
        if(extra>0){
            const int top=ToolbarHeight()+96,height=std::max(1,StudioHeight(c)-98);
            const int thumb=height*height/(height+extra);
            int y=top+std::min(g.boostScroll,extra)*(height-thumb)/extra;
            Fill(dc,{c.right-6,y,c.right-3,y+thumb},MUTED);
        }
    }else{
        RECT last=StudioSliderRect(static_cast<int>(sliders.size())-1,c);
        RECT note{last.left,last.bottom+12,last.right,c.bottom-StatusHeight()-4};
        if(note.bottom-note.top>=32){
            std::wstring text;
            if(clean){
                int count=0;
                for(int i=0;i<Studio::OH_CLEAN_COUNT;++i)if(g.studio[Studio::OH_CLEAN_PARAM(i)]>0)++count;
                text=L"Limpiezas activas ("+std::to_wstring(count)+L"). ";
                if(g.cleanTool==Studio::OH_DECLIP)text+=L"Reconstruye picos ya saturados y reserva margen de salida.";
                else if(g.cleanTool==Studio::OH_CLIP)text+=L"Al 100 % limita los picos de esta etapa al techo elegido.";
                else text+=L"Intensidad 0 desactiva la herramienta seleccionada.";
            }else{
                const int mode=static_cast<int>(g.studio[Studio::OH_ISOLATE]);
                text=mode==1?L"Conserva el acompañamiento. ":mode==2?L"Conserva la voz. ":L"Elige una opción. ";
                text+=L"Separación aproximada para voz centrada en estéreo. Pulsa de nuevo para desactivar.";
            }
            SelectObject(dc,g.fontSmall);
            TextAt(dc,text.c_str(),note,MUTED,DT_LEFT|DT_WORDBREAK|DT_NOPREFIX);
        }
    }
    RestoreDC(dc,saved);
}

void PaintApp(HWND w) {
    PAINTSTRUCT ps;HDC out=BeginPaint(w,&ps);RECT c;GetClientRect(w,&c);HDC dc=CreateCompatibleDC(out);HBITMAP bmp=CreateCompatibleBitmap(out,std::max(1L,c.right),std::max(1L,c.bottom)),oldBmp=(HBITMAP)SelectObject(dc,bmp);SelectObject(dc,g.font);Fill(dc,c,BG);
    POINT mouse;GetCursorPos(&mouse);ScreenToClient(w,&mouse);
    if(g.toolbarVisible){RECT top{0,0,c.right,TOP_H};Fill(dc,top,PANEL);Line(dc,0,TOP_H-1,c.right,TOP_H-1,GRID);
        for(const auto& item:ToolbarItems()){bool enabled=CommandAvailable(item.command),mainHover=enabled&&PtInRect(&item.mainRect,mouse);Fill(dc,item.mainRect,mainHover?RGB(54,59,70):enabled?RGB(39,43,52):RGB(31,34,41));if(item.command==C_STOP&&enabled)Fill(dc,item.mainRect,RGB(35,100,110));TextAt(dc,item.text,item.mainRect,enabled?TEXT:MUTED,DT_CENTER|DT_VCENTER|DT_SINGLELINE);
            if(item.menu!=ToolbarMenu::None){bool menuEnabled=ToolbarMenuAvailable(item.menu);bool dropHover=menuEnabled&&PtInRect(&item.dropRect,mouse);Fill(dc,item.dropRect,dropHover?RGB(54,59,70):menuEnabled?RGB(39,43,52):RGB(31,34,41));Line(dc,item.dropRect.left,item.dropRect.top+7,item.dropRect.left,item.dropRect.bottom-7,GRID);TextAt(dc,L"▼",item.dropRect,menuEnabled?TEXT:MUTED,DT_CENTER|DT_VCENTER|DT_SINGLELINE);}}
        for(auto [panel,rect]:RecentPanelButtons(c)){bool active=g.activePanel==panel,hover=PtInRect(&rect,mouse);Fill(dc,rect,active?RGB(32,102,107):hover?RGB(54,59,70):RGB(39,43,52));std::wstring label=PanelButtonLabel(panel);TextAt(dc,label.c_str(),rect,active?TEXT:MUTED,DT_CENTER|DT_VCENTER|DT_SINGLELINE);}
    }
    RECT wave=WaveRect(w);Fill(dc,wave,RGB(14,16,21));
    if(g.doc.samples.empty()) {
        RECT empty=wave;TextAt(dc,L"Arrastra un archivo aquí o usa Ctrl+O para comenzar",empty,MUTED,DT_CENTER|DT_VCENTER|DT_SINGLELINE);
    } else {
        RECT content=WaveContentRect(wave);
        for(int i=0;i<=10;++i){int x=content.left+(content.right-content.left)*i/10;Line(dc,x,wave.top,x,wave.bottom,GRID);double sec=g.viewStart+g.viewSpan*i/10;wchar_t b[32];swprintf_s(b,L"%.2fs",sec);RECT tr{x+4,wave.top+3,std::min<LONG>(content.right,x+80),wave.top+22};TextAt(dc,b,tr,MUTED);}
        int mid=(wave.top+wave.bottom)/2;Line(dc,content.left,mid,content.right,mid,GRID);
        int savedDc=SaveDC(dc);IntersectClipRect(dc,wave.left,wave.top,wave.right,wave.bottom);HPEN pen=CreatePen(PS_SOLID,1,ACCENT);auto old=SelectObject(dc,pen);const int width=std::max(1,(int)(content.right-content.left));double first=g.viewStart*48000.0,perPixel=g.viewSpan*48000.0/width;
        if(g.doc.waveformPyramid.empty()){std::wstring ignored;BuildWaveformPyramid(g.doc,{},0,1,L"",ignored);}
        for(int x=0;x<width;++x){size_t a=std::min(g.doc.frames(),(size_t)(first+x*perPixel)),b=std::min(g.doc.frames(),(size_t)(first+(x+1)*perPixel)+1);const auto [lo,hi]=g.doc.waveformRange(a,b);int y1=std::clamp(mid-(int)(hi*(wave.bottom-wave.top)*.43),static_cast<int>(wave.top),static_cast<int>(wave.bottom-1)),y2=std::clamp(mid-(int)(lo*(wave.bottom-wave.top)*.43),static_cast<int>(wave.top),static_cast<int>(wave.bottom-1));MoveToEx(dc,content.left+x,y1,nullptr);LineTo(dc,content.left+x,y2+1);}SelectObject(dc,old);DeleteObject(pen);RestoreDC(dc,savedDc);
        if(g.doc.hasSelection()){RECT sr{std::clamp<LONG>((LONG)FrameToX(g.doc.selStart,wave),content.left,content.right),wave.top,std::clamp<LONG>((LONG)FrameToX(g.doc.selEnd,wave),content.left,content.right),wave.bottom};if(sr.left>sr.right)std::swap(sr.left,sr.right);FillAlpha(dc,sr,RGB(0x59,0x25,0x21),128);}
        size_t play=g.engine.isPlaying()&&!g.engine.isPaused()?g.engine.position():g.cursor;int px=FrameToX(play,wave);if(px>=content.left&&px<=content.right)Line(dc,px,wave.top,px,wave.bottom,RGB(255,164,74),2);
    }
    if(PanelVisible()){
        int toolbarTop=ToolbarHeight();RECT side{c.right-PANEL_W,toolbarTop,c.right,c.bottom-StatusHeight()};Fill(dc,side,PANEL);Line(dc,side.left,side.top,side.left,side.bottom,GRID);RECT title{side.left+20,side.top+5,side.right-48,side.top+31};SelectObject(dc,g.fontBold);TextAt(dc,PanelName(g.activePanel),title,TEXT);SelectObject(dc,g.font);
        RECT close=PanelCloseRect(c);bool closeHover=PtInRect(&close,mouse);Fill(dc,close,closeHover?RGB(124,54,59):RGB(45,49,59));TextAt(dc,L"×",close,TEXT,DT_CENTER|DT_VCENTER|DT_SINGLELINE);
        if(g.activePanel==PANEL_REORDER){
            for(size_t row=0;row<g.panelOrder.size();++row){int panel=g.panelOrder[row];RECT item=ReorderRowRect(row,c);Fill(dc,item,RGB(36,40,49));wchar_t shortcut=PanelShortcut(panel);RECT shortcutRect{item.left+8,item.top,item.left+32,item.bottom};std::wstring shortcutText=shortcut?std::wstring(1,shortcut):L"–";TextAt(dc,shortcutText.c_str(),shortcutRect,ACCENT,DT_CENTER|DT_VCENTER|DT_SINGLELINE);RECT nameRect{item.left+38,item.top,item.right-74,item.bottom};TextAt(dc,PanelName(panel),nameRect,TEXT);RECT up=ReorderUpRect(row,c),down=ReorderDownRect(row,c);bool canUp=row>0,canDown=row+1<g.panelOrder.size();Fill(dc,up,canUp&&PtInRect(&up,mouse)?RGB(54,59,70):canUp?RGB(45,49,59):RGB(31,34,41));Fill(dc,down,canDown&&PtInRect(&down,mouse)?RGB(54,59,70):canDown?RGB(45,49,59):RGB(31,34,41));TextAt(dc,L"↑",up,canUp?TEXT:MUTED,DT_CENTER|DT_VCENTER|DT_SINGLELINE);TextAt(dc,L"↓",down,canDown?TEXT:MUTED,DT_CENTER|DT_VCENTER|DT_SINGLELINE);}
        }else if(g.activePanel==PANEL_AUDIO_EFFECTS){
            auto drawAction=[&](RECT rect,UINT command,const wchar_t* label){bool enabled=CommandAvailable(command),hover=enabled&&PtInRect(&rect,mouse);Fill(dc,rect,hover?RGB(54,59,70):enabled?RGB(39,43,52):RGB(31,34,41));TextAt(dc,label,rect,enabled?TEXT:MUTED,DT_CENTER|DT_VCENTER|DT_SINGLELINE);};
            drawAction(PanelEffectActionRect(0,c),C_NORMALIZE,L"Normalizar");
            RECT fadeLabel=PanelEffectFadeLabelRect(c);TextAt(dc,L"Fundido",fadeLabel,TEXT,DT_LEFT|DT_VCENTER|DT_SINGLELINE);
            drawAction(PanelEffectFadeInRect(c),C_FADE_IN,L"Entrada");drawAction(PanelEffectFadeOutRect(c),C_FADE_OUT,L"Salida");
            drawAction(PanelEffectActionRect(2,c),C_REVERSE,L"Reversa");
            drawAction(PanelEffectActionRect(3,c),C_MUTE_SELECTION,L"Silenciar");
            drawAction(PanelEffectActionRect(4,c),C_PAUSES,L"Control de silencios…");
        }else{
            RECT bypass=GlobalBypassRect(c),reset=GlobalResetRect(c),apply=GlobalApplyRect(c);bool bypassed=PanelBypassed(g.activePanel),resetEnabled=PanelValuesChanged(g.activePanel),applyEnabled=CanApplyPanelEffects(),applyHover=applyEnabled&&PtInRect(&apply,mouse);Fill(dc,bypass,bypassed?RGB(102,62,62):RGB(32,102,107));TextAt(dc,bypassed?L"Bypass":L"Activo",bypass,TEXT,DT_CENTER|DT_VCENTER|DT_SINGLELINE);Fill(dc,reset,resetEnabled&&PtInRect(&reset,mouse)?RGB(54,59,70):resetEnabled?RGB(39,43,52):RGB(31,34,41));TextAt(dc,L"Reset",reset,resetEnabled?TEXT:MUTED,DT_CENTER|DT_VCENTER|DT_SINGLELINE);Fill(dc,apply,applyHover?RGB(54,112,118):applyEnabled?RGB(39,82,88):RGB(36,39,46));TextAt(dc,L"Aplicar",apply,applyEnabled?TEXT:MUTED,DT_CENTER|DT_VCENTER|DT_SINGLELINE);
            {RECT select=EqPresetSelectRect(c),plus=EqPresetPlusRect(c),minus=EqPresetMinusRect(c),options=EqPresetOptionsRect(c);Fill(dc,select,PtInRect(&select,mouse)?RGB(54,59,70):RGB(36,40,49));std::wstring selected=SelectedPresetName(g.activePanel);RECT selectText{select.left+8,select.top,select.right-22,select.bottom};TextAt(dc,selected.c_str(),selectText,SelectedPreset(g.activePanel)>=0?TEXT:MUTED,DT_LEFT|DT_VCENTER|DT_SINGLELINE|DT_END_ELLIPSIS);RECT triangle{select.right-22,select.top,select.right,select.bottom};TextAt(dc,L"▼",triangle,MUTED,DT_CENTER|DT_VCENTER|DT_SINGLELINE);Fill(dc,plus,PtInRect(&plus,mouse)?RGB(54,59,70):RGB(39,43,52));TextAt(dc,L"+",plus,TEXT,DT_CENTER|DT_VCENTER|DT_SINGLELINE);bool canDelete=SelectedPreset(g.activePanel)>=0;Fill(dc,minus,canDelete&&PtInRect(&minus,mouse)?RGB(54,59,70):canDelete?RGB(39,43,52):RGB(31,34,41));TextAt(dc,L"-",minus,canDelete?TEXT:MUTED,DT_CENTER|DT_VCENTER|DT_SINGLELINE);Fill(dc,options,PtInRect(&options,mouse)?RGB(54,59,70):RGB(39,43,52));TextAt(dc,L"▼",options,TEXT,DT_CENTER|DT_VCENTER|DT_SINGLELINE);}
            if(Studio::panel(g.activePanel))PaintStudio(dc,c,mouse);
            else {auto sliders=VisibleSliders();for(size_t row=0;row<sliders.size();++row){int idx=sliders[row];RECT r=SliderRect(static_cast<int>(row),c),lab{r.left,r.top-22,r.right,r.top};float v=SliderValue(idx);wchar_t b[80];if(idx==0||idx==12||(idx>=7&&idx<=11))swprintf_s(b,L"%s  %.0f%%",SliderName(idx),v*100);else if(idx>=13&&idx<13+EQ_BAND_COUNT)swprintf_s(b,L"%s  %+.1f dB",SliderName(idx),v);else if(idx==4)swprintf_s(b,L"%s  %.2fx",SliderName(idx),v);else if(idx==5)swprintf_s(b,L"%s  %+.1f st",SliderName(idx),v);else if(idx==6)swprintf_s(b,L"%s  %.0f ms",SliderName(idx),v);else if(idx==23||idx==24)swprintf_s(b,L"%s  %.0f Hz",SliderName(idx),v);else swprintf_s(b,L"%s",SliderName(idx));TextAt(dc,b,lab,TEXT);int cy=(r.top+r.bottom)/2;Line(dc,r.left,cy,r.right,cy,RGB(70,76,90),4);RECT knob=SliderKnobRect(idx,static_cast<int>(row),c);InflateRect(&knob,-2,-3);Fill(dc,knob,ACCENT);}}
            if(g.activePanel==2){SelectObject(dc,g.fontSmall);for(int band=0;band<EQ_BAND_COUNT;++band){RECT cell=EqBandCellRect(band,c);int x=(cell.left+cell.right)/2,zero=(cell.top+cell.bottom)/2;RECT label{cell.left,cell.top-26,cell.right,cell.top-7};TextAt(dc,SliderName(13+band),label,MUTED,DT_CENTER|DT_VCENTER|DT_SINGLELINE);Line(dc,x,cell.top,x,cell.bottom,RGB(70,76,90),4);Line(dc,x-5,zero,x+6,zero,GRID,2);float value=g.engine.fx.eqBandDb[band].load();RECT knob=EqBandKnobRect(band,c);Fill(dc,knob,std::abs(value)<.001f?MUTED:ACCENT);wchar_t valueText[16];swprintf_s(valueText,L"%+.0f",value);RECT valueRect{cell.left,cell.bottom+5,cell.right,cell.bottom+25};TextAt(dc,valueText,valueRect,std::abs(value)<.001f?MUTED:TEXT,DT_CENTER|DT_VCENTER|DT_SINGLELINE);}SelectObject(dc,g.font);}
        }
    }
    if(g.statusBarVisible){RECT status{0,c.bottom-STATUS_H,c.right,c.bottom};Fill(dc,status,RGB(23,25,31));Line(dc,0,status.top,c.right,status.top,GRID);std::wstring st;
        if(g.doc.samples.empty())st=L"Listo";else {st=L"Cursor: "+FormatTime(g.engine.isPlaying()&&!g.engine.isPaused()?g.engine.position():g.cursor)+L"    Duración: "+FormatTime(g.doc.frames());if(g.doc.hasSelection())st+=L"    Selección: "+FormatTime(g.doc.selStart)+L" – "+FormatTime(g.doc.selEnd)+L" ("+FormatTime(g.doc.selEnd-g.doc.selStart)+L")";st+=L"    48 kHz / "+std::to_wstring(g.doc.channels)+L" canales";}
        RECT sr{12,status.top,status.right-8,status.bottom};TextAt(dc,st.c_str(),sr,MUTED);
    }
    BitBlt(out,0,0,c.right,c.bottom,dc,0,0,SRCCOPY);SelectObject(dc,oldBmp);DeleteObject(bmp);DeleteDC(dc);EndPaint(w,&ps);
}

bool ClipboardAudioAvailable(){return !g.doc.clipboard.empty()||IsClipboardFormatAvailable(RegisterClipboardFormatW(L"OH_AUDIO_EDITOR_PCM_F32_V1"));}
bool CommandAvailable(UINT id){const bool audio=!g.doc.samples.empty(),selection=g.doc.hasSelection();switch(id){
    case C_SAVE:case C_SAVE_AS:case C_SELECT_ALL:case C_PLAY:case C_PLAY_START:case C_HOME:case C_END:case C_ZOOM_ALL:case C_ZOOM_CONTEXT:case C_NORMALIZE:case C_REVERSE:case C_GAIN:case C_PAUSES:return audio;
    case C_SET_SEL_START:return audio&&g.cursor<(selection?g.doc.selEnd:g.doc.frames())&&(!selection||g.cursor!=g.doc.selStart);
    case C_SET_SEL_END:return audio&&g.cursor>(selection?g.doc.selStart:0)&&(!selection||g.cursor!=g.doc.selEnd);
    case C_SAVE_SEL:case C_CUT:case C_COPY:case C_DELETE:case C_ZOOM_SEL:case C_PLAY_SEL_START:case C_MUTE_SELECTION:return selection;
    case C_FADE_IN:case C_FADE_OUT:return audio;
    case C_UNDO:return !g.doc.undoStack.empty();case C_REDO:return !g.doc.redoStack.empty();
    case C_PASTE:case C_PASTE_NEW:return ClipboardAudioAvailable();case C_STOP:return g.engine.isPlaying();
    case C_ZOOM_IN:return audio&&g.viewSpan>.010001;case C_ZOOM_OUT:return audio&&g.viewSpan+0.000001<g.doc.frames()/48000.0;
    default:return true;}}
void ApplyMenuAvailability(HMENU menu){const UINT commands[]={C_SAVE,C_SAVE_AS,C_SAVE_SEL,C_UNDO,C_REDO,C_CUT,C_COPY,C_PASTE,C_PASTE_NEW,C_DELETE,C_SELECT_ALL,C_PLAY,C_PLAY_START,C_PLAY_SEL_START,C_STOP,C_HOME,C_END,C_ZOOM_IN,C_ZOOM_OUT,C_ZOOM_SEL,C_ZOOM_ALL,C_VST};for(UINT id:commands)EnableMenuItem(menu,id,MF_BYCOMMAND|(CommandAvailable(id)?MF_ENABLED:MF_GRAYED));}

void ContextMenu(HWND w,int x,int y){HMENU m=CreatePopupMenu();AppendMenuW(m,MF_STRING,C_PLAY,L"Reproducir / Pausa");AppendMenuW(m,MF_SEPARATOR,0,nullptr);AppendMenuW(m,MF_STRING,C_CUT,L"Cortar");AppendMenuW(m,MF_STRING,C_COPY,L"Copiar");AppendMenuW(m,MF_STRING,C_PASTE,L"Pegar");AppendMenuW(m,MF_STRING,C_DELETE,L"Eliminar");AppendMenuW(m,MF_SEPARATOR,0,nullptr);AppendMenuW(m,MF_STRING,C_SAVE_SEL,L"Guardar selección como…");AppendMenuW(m,MF_STRING,C_ZOOM_SEL,L"Zoom a selección");ApplyMenuAvailability(m);TrackPopupMenu(m,TPM_RIGHTBUTTON,x,y,0,w,nullptr);DestroyMenu(m);}

void ShowToolbarMenu(HWND w,const ToolbarItem& item){
    HMENU menu=CreatePopupMenu();if(!menu)return;
    if(item.menu==ToolbarMenu::Open)AppendMenuW(menu,MF_STRING,C_OPEN_NEW,L"Abrir en una nueva ventana");
    else if(item.menu==ToolbarMenu::Save){AppendMenuW(menu,MF_STRING,C_SAVE_AS,L"Guardar como...");AppendMenuW(menu,MF_STRING,C_SAVE_SEL,L"Guardar selección como...");}
    else if(item.menu==ToolbarMenu::Paste)AppendMenuW(menu,MF_STRING,C_PASTE_NEW,L"Pegar en una ventana nueva");
    ApplyMenuAvailability(menu);
    POINT anchor{item.mainRect.left,item.mainRect.bottom};ClientToScreen(w,&anchor);UINT command=TrackPopupMenu(menu,TPM_RETURNCMD|TPM_LEFTALIGN|TPM_TOPALIGN|TPM_RIGHTBUTTON,anchor.x,anchor.y,0,w,nullptr);DestroyMenu(menu);if(command)HandleCommand(command);
}

void PersistBool(const wchar_t* section,const wchar_t* key,bool value){WritePrivateProfileStringW(section,key,value?L"1":L"0",g.ini.c_str());WritePrivateProfileStringW(nullptr,nullptr,nullptr,g.ini.c_str());}
void HideTemporaryMenu(HWND w){if(!g.menuBarVisible&&g.menuTemporarilyVisible){g.menuTemporarilyVisible=false;SetMenu(w,nullptr);DrawMenuBar(w);InvalidateRect(w,nullptr,FALSE);}}
void ShowTemporaryMenu(HWND w){if(!g.menuBarVisible&&!g.menuTemporarilyVisible){g.menuTemporarilyVisible=true;SetMenu(w,g.menu);DrawMenuBar(w);InvalidateRect(w,nullptr,FALSE);PostMessageW(w,WM_SYSCOMMAND,SC_KEYMENU,0);}}

static int PauseChoice(HWND w, int id) {
    return int(SendDlgItemMessageW(w,id,CB_GETCURSEL,0,0));
}

static void UpdatePauseControls(HWND w) {
    int action = PauseChoice(w,205);
    bool file = TabCtrl_GetCurSel(GetDlgItem(w,208)) == 1;
    EnableWindow(GetDlgItem(w,204),PauseChoice(w,203)!=0);
    for (int id=206; id<=216; ++id) {
        bool visible = id<=207 ? action==1 :
            action==2 && (id==208 || id==216 || (id>=213)==file);
        ShowWindow(GetDlgItem(w,id),visible ? SW_SHOW : SW_HIDE);
    }
}

static bool ApplyPauses(HWND w) {
    auto warn = [w](const std::wstring& message) {
        MessageBoxW(w,message.c_str(),L"Control de silencios",MB_OK|MB_ICONWARNING);
        return false;
    };
    auto read = [&](int id,int low,int high,int& dest) {
        BOOL ok = FALSE;
        int value = int(GetDlgItemInt(w,id,&ok,TRUE));
        if (!ok || value<low || value>high) {
            warn(L"Introduce un número entero entre "+std::to_wstring(low)+L" y "+std::to_wstring(high)+L".");
            SetFocus(GetDlgItem(w,id));
            return false;
        }
        dest = value;
        return true;
    };
    pauses::Settings s;
    s.filter = PauseChoice(w,203);
    int action = PauseChoice(w,205);
    if (action==1) s.mode = pauses::Mode::Resize;
    if (action==2) s.mode = TabCtrl_GetCurSel(GetDlgItem(w,208))==1 ? pauses::Mode::File : pauses::Mode::Tone;
    if (!read(201,-96,-1,s.db) || !read(202,1,3600000,s.minimum) ||
        (s.filter && !read(204,1,3600000,s.limit)) ||
        (action==1 && !read(207,1,3600000,s.duration)) ||
        (s.mode==pauses::Mode::Tone && (!read(210,20,20000,s.hz) || !read(212,1,100,s.volume)))) return false;

    auto& doc = g.doc;
    const bool selected = doc.hasSelection();
    size_t first = selected ? doc.selStart : 0;
    size_t end = selected ? doc.selEnd : doc.frames();
    auto gaps = pauses::detect(doc.samples,first,end,s);
    if (gaps.empty()) return warn(L"No hay silencios que cumplan estos criterios.");
    std::vector<float> clip;
    if (s.mode==pauses::Mode::File) {
        std::wstring path(32768,0),error;
        path.resize(GetDlgItemTextW(w,213,path.data(),32768));
        if (path.empty()) return warn(L"Selecciona un archivo de audio.");
        size_t longest = 0;
        for (auto gap : gaps) longest = std::max(longest,gap.length);
        if (!LoadPauseClip(g.ffmpeg,path,longest,clip,error)) return warn(error);
    }
    auto result = pauses::render(doc.samples,gaps,s,clip);
    size_t tail = doc.frames()-end;
    doc.undoStack.push_back(std::move(doc.samples));
    if (doc.undoStack.size()>20) doc.undoStack.erase(doc.undoStack.begin());
    doc.redoStack.clear();
    doc.samples = std::move(result);
    doc.invalidateWaveform();
    doc.modified = true;
    if (selected) doc.selEnd = doc.frames()-tail;
    else doc.clearSelection();
    g.cursor = first;
    g.viewStart = 0;
    g.viewSpan = std::max(.01,doc.frames()/48000.);
    InvalidateAll();
    return true;
}

static INT_PTR CALLBACK PauseDialog(HWND w,UINT msg,WPARAM wp,LPARAM lp) {
    if (msg==WM_INITDIALOG) {
        SetDlgItemTextW(w,200,g.doc.hasSelection()?L"Aplicar a la selección actual":L"Aplicar a toda la pista");
        for (auto label : {L"Todos los silencios",L"Silencios inferiores a",L"Silencios mayores a"})
            SendDlgItemMessageW(w,203,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(label));
        for (auto label : {L"Eliminar silencios",L"Cambiar la duración del silencio",L"Reemplazar por sonido"})
            SendDlgItemMessageW(w,205,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(label));
        for (int id : {203,205}) SendDlgItemMessageW(w,id,CB_SETCURSEL,0,0);
        SetWindowPos(GetDlgItem(w,208),HWND_BOTTOM,0,0,0,0,SWP_NOMOVE|SWP_NOSIZE|SWP_NOACTIVATE);
        SetDlgItemInt(w,201,-45,TRUE);
        SetDlgItemInt(w,202,50,FALSE);
        SetDlgItemInt(w,204,500,FALSE);
        SetDlgItemInt(w,207,250,FALSE);
        SetDlgItemInt(w,210,1000,FALSE);
        SetDlgItemInt(w,212,20,FALSE);
        int index = 0;
        for (auto label : {L"Beep",L"Archivo"}) {
            TCITEMW item{};
            item.mask = TCIF_TEXT;
            item.pszText = const_cast<wchar_t*>(label);
            SendDlgItemMessageW(w,208,TCM_INSERTITEMW,index++,reinterpret_cast<LPARAM>(&item));
        }
        UpdatePauseControls(w);
        return TRUE;
    }
    if (msg==WM_NOTIFY && reinterpret_cast<NMHDR*>(lp)->code==TCN_SELCHANGE) {
        UpdatePauseControls(w);
        return TRUE;
    }
    if (msg!=WM_COMMAND) return FALSE;
    switch (LOWORD(wp)) {
    case 203: case 205:
        if (HIWORD(wp)==CBN_SELCHANGE) UpdatePauseControls(w);
        return TRUE;
    case 214: {
        wchar_t path[32768]{};
        OPENFILENAMEW o{sizeof(o)};
        o.hwndOwner=w;
        o.lpstrFile=path;
        o.nMaxFile=32768;
        o.lpstrFilter=L"Audio\0*.wav;*.mp3;*.flac;*.ogg;*.m4a;*.aac;*.opus\0Todos los archivos\0*.*\0";
        o.Flags=OFN_FILEMUSTEXIST|OFN_NOCHANGEDIR;
        if (GetOpenFileNameW(&o)) SetDlgItemTextW(w,213,path);
        return TRUE;
    }
    case IDOK:
        try {
            if (ApplyPauses(w)) EndDialog(w,IDOK);
        } catch (const std::exception&) {
            MessageBoxW(w,L"No se pudo generar el audio. Prueba una duración o selección menor.",L"Silencios",MB_ICONERROR);
        }
        return TRUE;
    case IDCANCEL: EndDialog(w,IDCANCEL); return TRUE;
    }
    return FALSE;
}

void HandleCommand(UINT id) {
    if(id>=C_RECENT_BASE&&id<C_RECENT_BASE+8){size_t index=id-C_RECENT_BASE;if(index<g.recentFiles.size())OpenPath(g.recentFiles[index]);return;}
    if(!CommandAvailable(id))return;
    const size_t previousFrames=g.doc.frames();
    const bool fitted=g.viewStart<.000001&&g.viewSpan+.000001>=previousFrames/48000.0;
    switch(id){
    case C_NEW:if(ConfirmDiscard()){StopPlaybackPreservingCursor();g.repeatSelectionArmed=false;g.doc.samples.clear();g.doc.invalidateWaveform();g.doc.path.clear();g.doc.modified=false;g.doc.clearSelection();g.doc.clipboard.clear();g.doc.undoStack.clear();g.doc.redoStack.clear();g.cursor=0;g.viewStart=0;g.viewSpan=1;InvalidateAll();}break;
    case C_OPEN:OpenPath(PickFile(false,L"Abrir audio",L"OpenAudio"));break;
    case C_OPEN_NEW:OpenInNewWindow();break;
    case C_SAVE:SaveCurrent();break;case C_SAVE_AS:SaveCurrent(true);break;
    case C_SAVE_SEL:if(g.doc.hasSelection()){std::wstring options;auto path=PickAudioSave(L"Guardar selección como",L"SaveSelection",L"",options);SaveTo(path,true,options);}else MessageBeep(MB_ICONINFORMATION);break;
    case C_EXIT:SendMessageW(g.hwnd,WM_CLOSE,0,0);break;
    case C_UNDO:StopPlaybackPreservingCursor();g.doc.undo();SyncRepeatToCurrentSelection(false);InvalidateAll();break;case C_REDO:StopPlaybackPreservingCursor();g.doc.redo();SyncRepeatToCurrentSelection(false);InvalidateAll();break;
    case C_COPY:CopyToSystemClipboard();break;case C_CUT:StopPlaybackPreservingCursor();CopyToSystemClipboard();g.doc.eraseSelection();SyncRepeatToCurrentSelection(false);InvalidateAll();break;
    case C_PASTE:StopPlaybackPreservingCursor();if(ReadSystemClipboard()){g.doc.paste();SyncRepeatToCurrentSelection(false);InvalidateAll();}break;case C_PASTE_NEW:PasteNewWindow();break;
    case C_DELETE:StopPlaybackPreservingCursor();g.doc.eraseSelection();SyncRepeatToCurrentSelection(false);InvalidateAll();break;case C_SELECT_ALL:g.doc.selectAll();SyncRepeatToCurrentSelection(true);InvalidateAll();break;
    case C_PLAY:StartPlayback();break;case C_PLAY_START:StartPlaybackAt(0);break;case C_PLAY_SEL_START:StartPlaybackAtSelectionStart();break;case C_STOP:StopPlaybackPreservingCursor();g.repeatSelectionArmed=false;KillTimer(g.hwnd,1);InvalidateAll();break;
    case C_SET_SEL_START:{const size_t end=g.doc.hasSelection()?g.doc.selEnd:g.doc.frames();if(g.cursor<end){g.doc.selStart=g.cursor;g.doc.selEnd=end;SyncRepeatToCurrentSelection(true);InvalidateAll();}}break;
    case C_SET_SEL_END:{const size_t start=g.doc.hasSelection()?g.doc.selStart:0;if(g.cursor>start){g.doc.selStart=start;g.doc.selEnd=g.cursor;SyncRepeatToCurrentSelection(true);InvalidateAll();}}break;
    case C_REPEAT:g.repeatPlayback=!g.repeatPlayback;if(g.repeatPlayback)SyncRepeatToCurrentSelection(false);else g.repeatSelectionArmed=false;PersistBool(L"Playback",L"Repeat",g.repeatPlayback);break;
    case C_HOME:g.cursor=0;SeekPausedPlayback(g.cursor);InvalidateAll();break;case C_END:g.cursor=g.doc.frames();SeekPausedPlayback(g.cursor);InvalidateAll();break;
    case C_ZOOM_IN:Zoom(.5,g.cursor);break;case C_ZOOM_OUT:Zoom(2,g.cursor);break;
    case C_ZOOM_ALL:g.viewStart=0;g.viewSpan=std::max(.01,g.doc.frames()/48000.0);InvalidateAll();break;
    case C_ZOOM_SEL:if(g.doc.hasSelection()){g.viewStart=g.doc.selStart/48000.0;g.viewSpan=std::max(.01,(g.doc.selEnd-g.doc.selStart)/48000.0);InvalidateAll();}break;
    case C_ZOOM_CONTEXT:HandleCommand(g.doc.hasSelection()?C_ZOOM_SEL:C_ZOOM_ALL);break;
    case C_NORMALIZE:StopPlaybackPreservingCursor();g.doc.normalize();InvalidateAll();break;case C_REVERSE:StopPlaybackPreservingCursor();g.doc.reverse();InvalidateAll();break;
    case C_FADE_IN:StopPlaybackPreservingCursor();g.doc.fade(true);InvalidateAll();break;case C_FADE_OUT:StopPlaybackPreservingCursor();g.doc.fade(false);InvalidateAll();break;
    case C_GAIN:{double db=0;if(PromptNumber(L"Amplificar",L"Ganancia en dB (-60 a +24):",db,-60,24)){StopPlaybackPreservingCursor();g.doc.applyGain((float)std::pow(10.0,db/20));InvalidateAll();}}break;
    case C_PAUSES:
        StopPlaybackPreservingCursor();
        g.doc.normalizeSelection();
        DialogBoxW(g.instance,MAKEINTRESOURCEW(IDD_PAUSES),g.hwnd,PauseDialog);
        break;
    case C_MUTE_SELECTION:StopPlaybackPreservingCursor();g.doc.silenceSelection();InvalidateAll();break;
    case C_VST:RunVst();break;
    case C_BATCH_CONVERT:{const auto context=MakeToolDialogsContext();ShowBatchConversionDialog(context);}break;
    case C_EDIT_METADATA:{const auto context=MakeToolDialogsContext();ShowMetadataDialog(context);}break;
    case C_MENUBAR:g.menuBarVisible=!g.menuBarVisible;PersistBool(L"View",L"MenuBar",g.menuBarVisible);if(g.menuBarVisible){g.menuTemporarilyVisible=false;SetMenu(g.hwnd,g.menu);DrawMenuBar(g.hwnd);InvalidateAll();}else{g.menuTemporarilyVisible=false;PostMessageW(g.hwnd,WM_HIDE_TEMP_MENU,0,0);}break;
    case C_TOOLBAR:g.toolbarVisible=!g.toolbarVisible;PersistBool(L"View",L"Toolbar",g.toolbarVisible);InvalidateAll();break;
    case C_STATUSBAR:g.statusBarVisible=!g.statusBarVisible;PersistBool(L"View",L"StatusBar",g.statusBarVisible);InvalidateAll();break;
    case C_PANEL_GENERAL:ActivatePanel(1);break;case C_PANEL_EQ:ActivatePanel(2);break;case C_PANEL_ECHO:ActivatePanel(3);break;case C_PANEL_REVERB:ActivatePanel(4);break;
    case C_PANEL_BOOST:ActivatePanel(5);break;
    case C_PANEL_CLEAN:ActivatePanel(6);break;
    case C_PANEL_ISOLATE:ActivatePanel(7);break;
    case C_PANEL_AUDIO_EFFECTS:ActivatePanel(PANEL_AUDIO_EFFECTS);break;case C_PANEL_REORDER:ActivatePanel(PANEL_REORDER);break;
    case C_ABOUT:ShowAboutDialog();break;
    }
    if(g.doc.frames()!=previousFrames){
        const double total=g.doc.frames()?std::max(.01,g.doc.frames()/48000.0):1.0;
        g.viewSpan=fitted?total:std::clamp(g.viewSpan,.01,total);
        g.viewStart=std::clamp(g.viewStart,0.0,std::max(0.0,total-g.viewSpan));
        g.cursor=std::min(g.cursor,g.doc.frames());
        InvalidateAll();
    }
}

LRESULT CALLBACK MainProc(HWND w,UINT m,WPARAM wp,LPARAM lp) {
    switch(m){
    case WM_CREATE:SetDark(w);DragAcceptFiles(w,TRUE);return 0;
    case WM_GETMINMAXINFO:{
        // Keep the selector, the isolation buttons and all cleanup controls reachable.
        auto* limits=reinterpret_cast<MINMAXINFO*>(lp);
        limits->ptMinTrackSize={640,440};
        return 0;
    }
    case WM_ERASEBKGND:return 1;
    case WM_PAINT:PaintApp(w);return 0;
    case WM_SIZE:{
        RECT c;GetClientRect(w,&c);
        g.boostScroll=std::min(g.boostScroll,BoostOverflow(c));
        InvalidateRect(w,nullptr,FALSE);return 0;
    }
    case WM_TIMER:if(wp==1){if(g.engine.isPlaying()&&!g.engine.isPaused()){size_t position=std::min(g.engine.position(),g.doc.frames());g.cursor=position;if(g.repeatPlayback&&g.doc.hasSelection()&&!g.repeatSelectionArmed&&position>=g.doc.selStart&&position<=g.doc.selEnd){StopPlaybackPreservingCursor();g.repeatSelectionArmed=true;g.repeatSelectionStart=g.doc.selStart;g.repeatSelectionEnd=g.doc.selEnd;size_t start=position>=g.repeatSelectionEnd?g.repeatSelectionStart:position;if(start<g.repeatSelectionEnd)g.engine.play(&g.doc,start,g.repeatSelectionEnd,g.hwnd);}}InvalidateRect(w,nullptr,FALSE);if(!g.engine.isPlaying())KillTimer(w,1);}return 0;
    case WM_AUDIO_FINISHED:g.cursor=std::min(g.engine.position(),g.doc.frames());KillTimer(w,1);g.engine.stop();if(g.repeatPlayback&&!g.doc.samples.empty())RestartRepeatedPlayback();else InvalidateAll();return 0;
    case PluginIpc::kTransportMessage:{
        const bool control=(lp&PluginIpc::kTransportControl)!=0,shift=(lp&PluginIpc::kTransportShift)!=0,alt=(lp&PluginIpc::kTransportAlt)!=0,repeat=(lp&PluginIpc::kTransportRepeat)!=0;
        if(!control&&!alt){if(int panel=PanelFromShortcut(wp)){if(!repeat)ActivatePanel(panel);return 0;}if(wp==L'U'){if(!repeat)ActivatePanel(PANEL_AUDIO_EFFECTS);return 0;}if(wp==L'R'){if(!repeat)ActivatePanel(PANEL_REORDER);return 0;}}
        if(wp==VK_LEFT||wp==VK_RIGHT){size_t step=control?48000:480;size_t old=g.cursor;g.cursor=wp==VK_LEFT?(g.cursor>step?g.cursor-step:0):std::min(g.doc.frames(),g.cursor+step);if(shift){if(!g.doc.hasSelection())g.dragAnchor=old;g.doc.selStart=std::min(g.dragAnchor,g.cursor);g.doc.selEnd=std::max(g.dragAnchor,g.cursor);}else g.doc.clearSelection();SeekPausedPlayback(g.cursor);SyncRepeatToCurrentSelection(true);InvalidateAll();return 0;}
        if(wp==VK_F1)StartPlaybackAt(0);else if(wp==VK_F2)StartPlaybackAtSelectionStart();return 0;
    }
    case WM_HIDE_TEMP_MENU:if(!g.menuBarVisible){g.menuTemporarilyVisible=false;SetMenu(w,nullptr);DrawMenuBar(w);InvalidateRect(w,nullptr,FALSE);}return 0;
    case WM_COMMAND:HandleCommand(LOWORD(wp));return 0;
    case WM_INITMENUPOPUP:{HMENU menu=(HMENU)wp;ApplyMenuAvailability(menu);CheckMenuItem(menu,C_MENUBAR,MF_BYCOMMAND|(g.menuBarVisible?MF_CHECKED:MF_UNCHECKED));CheckMenuItem(menu,C_TOOLBAR,MF_BYCOMMAND|(g.toolbarVisible?MF_CHECKED:MF_UNCHECKED));CheckMenuItem(menu,C_STATUSBAR,MF_BYCOMMAND|(g.statusBarVisible?MF_CHECKED:MF_UNCHECKED));CheckMenuItem(menu,C_REPEAT,MF_BYCOMMAND|(g.repeatPlayback?MF_CHECKED:MF_UNCHECKED));for(int panel:g.panelOrder)CheckMenuItem(menu,PanelCommand(panel),MF_BYCOMMAND|MF_UNCHECKED);CheckMenuItem(menu,C_PANEL_AUDIO_EFFECTS,MF_BYCOMMAND|MF_UNCHECKED);CheckMenuItem(menu,C_PANEL_REORDER,MF_BYCOMMAND|MF_UNCHECKED);if(EffectPanel(g.activePanel)||g.activePanel==PANEL_AUDIO_EFFECTS)CheckMenuItem(menu,PanelCommand(g.activePanel),MF_BYCOMMAND|MF_CHECKED);else if(g.activePanel==PANEL_REORDER)CheckMenuItem(menu,C_PANEL_REORDER,MF_BYCOMMAND|MF_CHECKED);return 0;}
    case WM_EXITMENULOOP:if(g.menuTemporarilyVisible&&!g.menuBarVisible)PostMessageW(w,WM_HIDE_TEMP_MENU,0,0);return 0;
    case WM_ACTIVATEAPP:if(!wp&&g.menuTemporarilyVisible&&!g.menuBarVisible){EndMenu();PostMessageW(w,WM_HIDE_TEMP_MENU,0,0);}break;
    case WM_SYSKEYDOWN:if(!g.menuBarVisible){if(wp==VK_MENU){g.altPending=true;return 0;}g.altPending=false;}break;
    case WM_SYSKEYUP:if(!g.menuBarVisible&&wp==VK_MENU){bool toggle=g.altPending;g.altPending=false;if(toggle){if(g.menuTemporarilyVisible){EndMenu();PostMessageW(w,WM_HIDE_TEMP_MENU,0,0);}else ShowTemporaryMenu(w);}return 0;}break;
    case WM_SETCURSOR:if(LOWORD(lp)==HTCLIENT){POINT p{};GetCursorPos(&p);ScreenToClient(w,&p);RECT wave=WaveRect(w);if(g.selectionEdgeDrag>=0||SelectionEdgeAt(p.x,p.y,wave)>=0){SetCursor(LoadCursorW(nullptr,IDC_SIZEWE));return TRUE;}}break;
    case WM_LBUTTONDOWN:{SetFocus(w);int x=GET_X_LPARAM(lp),y=GET_Y_LPARAM(lp);RECT c;GetClientRect(w,&c);
        if(g.toolbarVisible)for(const auto& item:ToolbarItems()){if(PtInRect(&item.mainRect,{x,y})){if(CommandAvailable(item.command))HandleCommand(item.command);return 0;}if(item.menu!=ToolbarMenu::None&&PtInRect(&item.dropRect,{x,y})){if(ToolbarMenuAvailable(item.menu))ShowToolbarMenu(w,item);return 0;}}
        if(g.toolbarVisible)for(auto [panel,rect]:RecentPanelButtons(c))if(PtInRect(&rect,{x,y})){ActivatePanel(panel);return 0;}
        if(PanelVisible()){RECT panelArea{c.right-PANEL_W,ToolbarHeight(),c.right,c.bottom-StatusHeight()};RECT close=PanelCloseRect(c);if(PtInRect(&close,{x,y})){g.activePanel=0;g.activeSlider=-1;g.activeSliderRow=-1;InvalidateAll();return 0;}if(g.activePanel==PANEL_REORDER&&PtInRect(&panelArea,{x,y})){for(size_t row=0;row<g.panelOrder.size();++row){RECT up=ReorderUpRect(row,c),down=ReorderDownRect(row,c);if(PtInRect(&up,{x,y})){MovePanel(row,-1);return 0;}if(PtInRect(&down,{x,y})){MovePanel(row,1);return 0;}}return 0;}if(g.activePanel==PANEL_AUDIO_EFFECTS&&PtInRect(&panelArea,{x,y})){const std::array<std::pair<RECT,UINT>,6> actions={{{PanelEffectActionRect(0,c),C_NORMALIZE},{PanelEffectFadeInRect(c),C_FADE_IN},{PanelEffectFadeOutRect(c),C_FADE_OUT},{PanelEffectActionRect(2,c),C_REVERSE},{PanelEffectActionRect(3,c),C_MUTE_SELECTION},{PanelEffectActionRect(4,c),C_PAUSES}}};for(const auto& [rect,command]:actions)if(PtInRect(&rect,{x,y})){if(CommandAvailable(command))HandleCommand(command);return 0;}return 0;}RECT bypass=GlobalBypassRect(c),reset=GlobalResetRect(c),apply=GlobalApplyRect(c);if(PtInRect(&bypass,{x,y})){TogglePanelBypass(g.activePanel);return 0;}if(PtInRect(&reset,{x,y})){if(PanelValuesChanged(g.activePanel))ResetPanel(g.activePanel);return 0;}if(PtInRect(&apply,{x,y})){if(CanApplyPanelEffects())ApplyPanelEffects();return 0;}if(EffectPanel(g.activePanel)){RECT select=EqPresetSelectRect(c),plus=EqPresetPlusRect(c),minus=EqPresetMinusRect(c),options=EqPresetOptionsRect(c);if(PtInRect(&select,{x,y})){ShowPresetSelector(w,select,g.activePanel);return 0;}if(PtInRect(&plus,{x,y})){AddPreset(g.activePanel);return 0;}if(PtInRect(&minus,{x,y})){DeletePreset(g.activePanel);return 0;}if(PtInRect(&options,{x,y})){ShowPresetOptions(w,options,g.activePanel);return 0;}}
        if(Studio::panel(g.activePanel)&&StudioClick(w,c,{x,y}))return 0;
        auto sliders=VisibleSliders();
        for(size_t row=0;row<sliders.size();++row){
            const int line=static_cast<int>(row);
            RECT r=SliderRect(line,c),hit=r;
            if(Studio::panel(g.activePanel)){
                hit=StudioHitRect(line,c);
                RECT label=StudioLabelRect(line,c);
                if(g.activePanel==Studio::boostPanel){label.left=r.right+9;label.right=c.right-8;}
                if(y>=ToolbarHeight()+94&&y<c.bottom-StatusHeight()&&PtInRect(&label,{x,y})){
                    const int param=sliders[row]-STUDIO_SLIDER;
                    const auto& spec=Studio::controls[param];
                    double value=g.studio[param];
                    wchar_t prompt[96];
                    swprintf_s(prompt,L"%ls (%g – %g %ls)",spec.label,spec.low,spec.high,spec.unit);
                    if(PromptNumber(spec.label,prompt,value,spec.low,spec.high))SetStudioValue(param,value);
                    return 0;
                }
            }else InflateRect(&hit,0,10);
            if(PtInRect(&hit,{x,y})){g.activeSlider=sliders[row];g.activeSliderRow=static_cast<int>(row);SetCapture(w);SetSlider(g.activeSlider,x,r);return 0;}}if(g.activePanel==2)for(int band=0;band<EQ_BAND_COUNT;++band){RECT cell=EqBandCellRect(band,c);InflateRect(&cell,0,8);if(PtInRect(&cell,{x,y})){g.activeSlider=13+band;g.activeSliderRow=-1;SetCapture(w);SetEqBandFromY(band,y,c);return 0;}}}
        RECT wave=WaveRect(w);if(PtInRect(&wave,{x,y})&&!g.doc.samples.empty()){const int edge=SelectionEdgeAt(x,y,wave);if(edge>=0&&!(GetKeyState(VK_CONTROL)&0x8000)&&!(GetKeyState(VK_SHIFT)&0x8000)){g.selectionEdgeDrag=edge;SetCapture(w);SetCursor(LoadCursorW(nullptr,IDC_SIZEWE));return 0;}size_t f=XToFrame(x,wave);
            if(GetKeyState(VK_CONTROL)&0x8000){StartPlaybackAt(f);return 0;}
            if(GetKeyState(VK_SHIFT)&0x8000){size_t opposite=g.doc.hasSelection()&&g.doc.selEnd>=f?g.doc.selEnd:g.doc.frames();g.cursor=f;g.doc.selStart=f;g.doc.selEnd=opposite;g.doc.normalizeSelection();SeekPausedPlayback(g.cursor);SyncRepeatToCurrentSelection(true);InvalidateAll();return 0;}
            g.dragAnchor=f;g.cursor=f;g.doc.selStart=g.doc.selEnd=f;g.repeatSelectionArmed=false;SeekPausedPlayback(g.cursor);SyncRepeatToCurrentSelection(true);g.selecting=true;SetCapture(w);InvalidateAll();return 0;}break;}
    case WM_MOUSEMOVE:{int x=GET_X_LPARAM(lp),y=GET_Y_LPARAM(lp);if(g.activeSlider>=0){RECT c;GetClientRect(w,&c);if(g.activeSlider>=13&&g.activeSlider<13+EQ_BAND_COUNT)SetEqBandFromY(g.activeSlider-13,y,c);else{RECT r=SliderRect(g.activeSliderRow,c);SetSlider(g.activeSlider,x,r);}return 0;}if(g.selectionEdgeDrag>=0){RECT wave=WaveRect(w);size_t f=XToFrame(x,wave);if(g.selectionEdgeDrag==0){g.doc.selStart=std::min(f,g.doc.selEnd-1);g.cursor=g.doc.selStart;}else{g.doc.selEnd=std::max(f,g.doc.selStart+1);g.cursor=g.doc.selEnd;}SyncRepeatToCurrentSelection(false);SeekPausedPlayback(g.cursor);SetCursor(LoadCursorW(nullptr,IDC_SIZEWE));InvalidateAll();return 0;}if(g.selecting){RECT wave=WaveRect(w);size_t f=XToFrame(x,wave);g.cursor=f;g.doc.selStart=std::min(g.dragAnchor,f);g.doc.selEnd=std::max(g.dragAnchor,f);SyncRepeatToCurrentSelection(false);SeekPausedPlayback(g.cursor);InvalidateAll();return 0;}RECT client;GetClientRect(w,&client);if(g.toolbarVisible){RECT toolbarArea{0,0,client.right,TOP_H};InvalidateRect(w,&toolbarArea,FALSE);}if(g.activePanel==PANEL_REORDER||g.activePanel==PANEL_AUDIO_EFFECTS||Studio::panel(g.activePanel)){RECT panelArea{client.right-PANEL_W,ToolbarHeight(),client.right,client.bottom-StatusHeight()};InvalidateRect(w,&panelArea,FALSE);}break;}
    case WM_LBUTTONUP:if(g.selecting||g.activeSlider>=0||g.selectionEdgeDrag>=0){const bool selectionChanged=g.selecting||g.selectionEdgeDrag>=0;g.selecting=false;g.activeSlider=-1;g.activeSliderRow=-1;g.selectionEdgeDrag=-1;ReleaseCapture();if(selectionChanged)SyncRepeatToCurrentSelection(true);InvalidateAll();return 0;}break;
    case WM_LBUTTONDBLCLK:{POINT p{GET_X_LPARAM(lp),GET_Y_LPARAM(lp)};RECT c;GetClientRect(w,&c);if(PanelVisible()){
        if(Studio::panel(g.activePanel)&&p.x>=c.right-PANEL_W&&(p.y<ToolbarHeight()+94||p.y>=c.bottom-StatusHeight()))return 0;
        auto sliders=VisibleSliders();for(size_t row=0;row<sliders.size();++row){RECT knob=SliderKnobRect(sliders[row],static_cast<int>(row),c);InflateRect(&knob,5,5);if(PtInRect(&knob,p)){ResetSlider(sliders[row]);return 0;}}if(g.activePanel==2)for(int band=0;band<EQ_BAND_COUNT;++band){RECT knob=EqBandKnobRect(band,c);InflateRect(&knob,5,5);if(PtInRect(&knob,p)){ResetSlider(13+band);return 0;}}}RECT wave=WaveRect(w);if(PtInRect(&wave,p)){g.doc.selectAll();SyncRepeatToCurrentSelection(true);InvalidateAll();}return 0;}
    case WM_RBUTTONUP:{POINT p{GET_X_LPARAM(lp),GET_Y_LPARAM(lp)};RECT wave=WaveRect(w);if(PtInRect(&wave,p)){size_t f=XToFrame(p.x,wave);if(GetKeyState(VK_SHIFT)&0x8000){size_t opposite=g.doc.hasSelection()&&g.doc.selStart<=f?g.doc.selStart:0;g.cursor=f;g.doc.selStart=opposite;g.doc.selEnd=f;g.doc.normalizeSelection();SeekPausedPlayback(g.cursor);SyncRepeatToCurrentSelection(true);InvalidateAll();return 0;}if(!g.doc.hasSelection()){g.cursor=f;SeekPausedPlayback(g.cursor);}ClientToScreen(w,&p);ContextMenu(w,p.x,p.y);InvalidateAll();}return 0;}
    case WM_MOUSEWHEEL:{short d=GET_WHEEL_DELTA_WPARAM(wp);
        if(Studio::panel(g.activePanel)){
            RECT c;GetClientRect(w,&c);
            POINT pt{GET_X_LPARAM(lp),GET_Y_LPARAM(lp)};ScreenToClient(w,&pt);
            if(pt.x>=c.right-PANEL_W&&pt.y>=ToolbarHeight()&&pt.y<c.bottom-StatusHeight()){
                if(g.activePanel==Studio::boostPanel){
                    g.boostScroll=std::clamp(g.boostScroll+(d>0?-1:1)*BoostPitch(c),0,BoostOverflow(c));
                    InvalidateAll();
                }
                return 0;
            }
        }
        if(GetKeyState(VK_SHIFT)&0x8000){double maxStart=std::max(0.0,g.doc.frames()/48000.0-g.viewSpan);g.viewStart=std::clamp(g.viewStart-(d/120.0)*g.viewSpan*.12,0.0,maxStart);InvalidateAll();}else Zoom(d>0?.75:1.333,g.cursor);return 0;}
    case WM_KEYDOWN:
        // These transport keys must not depend on the outer accelerator loop:
        // tool windows run a nested message pump while a plug-in session exists.
        if(wp==VK_F1||wp==VK_F2){if(!(lp&(1LL<<30))){if(wp==VK_F1)StartPlaybackAt(0);else StartPlaybackAtSelectionStart();}return 0;}
        if(!(GetKeyState(VK_CONTROL)&0x8000)&&!(GetKeyState(VK_MENU)&0x8000)){if(int panel=PanelFromShortcut(wp)){if(!(lp&(1LL<<30)))ActivatePanel(panel);return 0;}if(wp==L'U'){if(!(lp&(1LL<<30)))ActivatePanel(PANEL_AUDIO_EFFECTS);return 0;}if(wp==L'R'){if(!(lp&(1LL<<30)))ActivatePanel(PANEL_REORDER);return 0;}}
        if(wp==VK_SPACE){if(!(lp&(1LL<<30)))HandleCommand(C_PLAY);return 0;}if(wp==VK_ESCAPE){HandleCommand(C_STOP);return 0;}if(wp==VK_DELETE){HandleCommand(C_DELETE);return 0;}
        if(wp==VK_LEFT||wp==VK_RIGHT){size_t step=(GetKeyState(VK_CONTROL)&0x8000)?48000:480;size_t old=g.cursor;g.cursor=wp==VK_LEFT?(g.cursor>step?g.cursor-step:0):std::min(g.doc.frames(),g.cursor+step);const bool extending=GetKeyState(VK_SHIFT)&0x8000;if(extending){if(!g.doc.hasSelection())g.dragAnchor=old;g.doc.selStart=std::min(g.dragAnchor,g.cursor);g.doc.selEnd=std::max(g.dragAnchor,g.cursor);}else g.doc.clearSelection();SeekPausedPlayback(g.cursor);SyncRepeatToCurrentSelection(true);InvalidateAll();return 0;}break;
    case WM_DROPFILES:{HDROP d=(HDROP)wp;wchar_t path[32768];if(DragQueryFileW(d,0,path,32768))OpenPath(path);DragFinish(d);return 0;}
    case WM_EXITSIZEMOVE:SaveSettings();return 0;
    case WM_SYSCOMMAND:if((wp&0xFFF0)==SC_MAXIMIZE)SaveGeometry(L"MainWindow",w);break;
    case WM_CLOSE:if(!ConfirmDiscard())return 0;SaveSettings();StopPlaybackPreservingCursor();DestroyWindow(w);return 0;
    case WM_DESTROY:DeleteObject(g.font);DeleteObject(g.fontBold);DeleteObject(g.fontSmall);PostQuitMessage(0);return 0;
    }
    return DefWindowProcW(w,m,wp,lp);
}

int WINAPI wWinMain(HINSTANCE instance,HINSTANCE,LPWSTR,int show) {
    SetProcessDPIAware();g.instance=instance;wchar_t exe[MAX_PATH];GetModuleFileNameW(nullptr,exe,MAX_PATH);g.exeDir=std::filesystem::path(exe).parent_path().wstring();g.ini=g.exeDir+L"\\settings.ini";
    g.ffmpeg=g.exeDir+L"\\tools\\ffmpeg.exe";if(!std::filesystem::exists(g.ffmpeg)){auto dev=std::filesystem::path(g.exeDir).parent_path().parent_path()/L"third_party/ffmpeg-9.0.1-essentials_build/bin/ffmpeg.exe";if(std::filesystem::exists(dev))g.ffmpeg=dev.wstring();}
    INITCOMMONCONTROLSEX ic{sizeof(ic),ICC_TAB_CLASSES|ICC_STANDARD_CLASSES|ICC_BAR_CLASSES};InitCommonControlsEx(&ic);OleInitialize(nullptr);
    NONCLIENTMETRICSW ncm{sizeof(ncm)};SystemParametersInfoW(SPI_GETNONCLIENTMETRICS,sizeof(ncm),&ncm,0);ncm.lfMessageFont.lfHeight=-16;wcscpy_s(ncm.lfMessageFont.lfFaceName,L"Segoe UI");g.font=CreateFontIndirectW(&ncm.lfMessageFont);ncm.lfMessageFont.lfWeight=FW_SEMIBOLD;g.fontBold=CreateFontIndirectW(&ncm.lfMessageFont);ncm.lfMessageFont.lfWeight=FW_NORMAL;ncm.lfMessageFont.lfHeight=-12;g.fontSmall=CreateFontIndirectW(&ncm.lfMessageFont);
    HICON appIcon=static_cast<HICON>(LoadImageW(instance,MAKEINTRESOURCEW(IDI_APP),IMAGE_ICON,0,0,LR_DEFAULTSIZE));HICON appIconSmall=static_cast<HICON>(LoadImageW(instance,MAKEINTRESOURCEW(IDI_APP),IMAGE_ICON,16,16,0));
    WNDCLASSEXW prompt{sizeof(prompt),CS_DBLCLKS,PromptProc,0,0,instance,appIcon,LoadCursor(nullptr,IDC_ARROW),(HBRUSH)GetStockObject(BLACK_BRUSH),nullptr,L"OHPrompt",appIconSmall};RegisterClassExW(&prompt);
    WNDCLASSEXW textPrompt{sizeof(textPrompt),CS_DBLCLKS,TextPromptProc,0,0,instance,appIcon,LoadCursor(nullptr,IDC_ARROW),(HBRUSH)GetStockObject(BLACK_BRUSH),nullptr,L"OHTextPrompt",appIconSmall};RegisterClassExW(&textPrompt);
    WNDCLASSEXW alert{sizeof(alert),CS_DBLCLKS|CS_HREDRAW|CS_VREDRAW,AlertProc,0,0,instance,appIcon,LoadCursor(nullptr,IDC_ARROW),(HBRUSH)GetStockObject(BLACK_BRUSH),nullptr,L"OHAlert",appIconSmall};RegisterClassExW(&alert);
    WNDCLASSEXW about{sizeof(about),CS_DBLCLKS|CS_HREDRAW|CS_VREDRAW,AboutProc,0,0,instance,appIcon,LoadCursor(nullptr,IDC_ARROW),(HBRUSH)GetStockObject(BLACK_BRUSH),nullptr,L"OHAbout",appIconSmall};RegisterClassExW(&about);
    WNDCLASSEXW progress{sizeof(progress),CS_DBLCLKS|CS_HREDRAW|CS_VREDRAW,ProgressProc,0,0,instance,appIcon,LoadCursor(nullptr,IDC_ARROW),(HBRUSH)GetStockObject(BLACK_BRUSH),nullptr,L"OHProgress",appIconSmall};RegisterClassExW(&progress);
    WNDCLASSEXW wc{sizeof(wc),CS_DBLCLKS|CS_HREDRAW|CS_VREDRAW,MainProc,0,0,instance,appIcon,LoadCursor(nullptr,IDC_ARROW),nullptr,nullptr,L"OHAudioEditorWindow",appIconSmall};RegisterClassExW(&wc);
    int x=CW_USEDEFAULT,y=CW_USEDEFAULT,cw=1280,ch=760;RECT restoredMain{};bool mainGeometryLoaded=LoadGeometry(L"MainWindow",restoredMain,800,500);if(mainGeometryLoaded){x=restoredMain.left;y=restoredMain.top;cw=restoredMain.right-restoredMain.left;ch=restoredMain.bottom-restoredMain.top;}else{wchar_t rect[128];GetPrivateProfileStringW(L"Window",L"Rect",L"",rect,128,g.ini.c_str());long l,t,r,b;if(swscanf_s(rect,L"%ld,%ld,%ld,%ld",&l,&t,&r,&b)==4&&r-l>=800&&b-t>=500){RECT restored=ClampToVisibleWorkArea({l,t,r,b},800,500);x=restored.left;y=restored.top;cw=restored.right-restored.left;ch=restored.bottom-restored.top;}}
    wchar_t storedOrder[256]{};GetPrivateProfileStringW(L"Panels",L"Order",L"",storedOrder,256,g.ini.c_str());if(*storedOrder){g.panelOrder.clear();std::wstringstream stream(storedOrder);std::wstring item;while(std::getline(stream,item,L',')){int panel=_wtoi(item.c_str());if(EffectPanel(panel)&&std::find(g.panelOrder.begin(),g.panelOrder.end(),panel)==g.panelOrder.end())g.panelOrder.push_back(panel);}for(int panel=1;panel<=PANEL_COUNT;++panel)if(std::find(g.panelOrder.begin(),g.panelOrder.end(),panel)==g.panelOrder.end())g.panelOrder.push_back(panel);}
    int storedPanel=static_cast<int>(GetPrivateProfileIntW(L"Panels",L"ActivePanel",GetPrivateProfileIntW(L"Panels",L"RealtimeEffects",1,g.ini.c_str())?1:0,g.ini.c_str()));g.activePanel=(EffectPanel(storedPanel)||storedPanel==PANEL_REORDER||storedPanel==PANEL_AUDIO_EFFECTS)?storedPanel:0;
    wchar_t panelHistory[64]{};GetPrivateProfileStringW(L"Panels",L"Recent",L"",panelHistory,64,g.ini.c_str());if(*panelHistory){g.recentPanels.clear();std::wstringstream stream(panelHistory);std::wstring item;while(std::getline(stream,item,L',')){int panel=_wtoi(item.c_str());if((EffectPanel(panel)||panel==PANEL_REORDER||panel==PANEL_AUDIO_EFFECTS)&&std::find(g.recentPanels.begin(),g.recentPanels.end(),panel)==g.recentPanels.end())g.recentPanels.push_back(panel);}while(g.recentPanels.size()>3)g.recentPanels.erase(g.recentPanels.begin());}
    if(PanelVisible()){std::erase(g.recentPanels,g.activePanel);g.recentPanels.push_back(g.activePanel);while(g.recentPanels.size()>3)g.recentPanels.erase(g.recentPanels.begin());}for(int panel:g.panelOrder)if(g.recentPanels.size()<3&&std::find(g.recentPanels.begin(),g.recentPanels.end(),panel)==g.recentPanels.end())g.recentPanels.insert(PanelVisible()?g.recentPanels.end()-1:g.recentPanels.end(),panel);
    for(size_t i=0;i<8;++i){wchar_t recent[32768]{};std::wstring key=L"File"+std::to_wstring(i);GetPrivateProfileStringW(L"RecentFiles",key.c_str(),L"",recent,32768,g.ini.c_str());if(*recent)g.recentFiles.emplace_back(recent);}
    g.menuBarVisible=GetPrivateProfileIntW(L"View",L"MenuBar",1,g.ini.c_str())!=0;
    g.toolbarVisible=GetPrivateProfileIntW(L"View",L"Toolbar",1,g.ini.c_str())!=0;
    g.statusBarVisible=GetPrivateProfileIntW(L"View",L"StatusBar",1,g.ini.c_str())!=0;
    g.repeatPlayback=GetPrivateProfileIntW(L"Playback",L"Repeat",0,g.ini.c_str())!=0;
    g.engine.fx.gain=IniFloat(L"Gain",1);g.engine.fx.eqMaster=IniFloat(L"EqMaster",1);for(int band=0;band<EQ_BAND_COUNT;++band){std::wstring key=L"EqBand"+std::to_wstring(band);g.engine.fx.eqBandDb[band]=IniFloat(key.c_str(),0);}g.engine.fx.speed=IniFloat(L"Speed",1);g.engine.fx.pitch=IniFloat(L"Pitch",0);g.engine.fx.resampleRateHz=std::clamp(IniFloat(L"ResampleRateHz",48000),8000.0f,96000.0f);g.engine.fx.playbackRateHz=std::clamp(IniFloat(L"PlaybackRateHz",48000),8000.0f,96000.0f);g.engine.fx.echoDelayMs=IniFloat(L"EchoDelayMs",250);g.engine.fx.echoFeedback=IniFloat(L"EchoFeedback",.35f);g.engine.fx.echoMix=IniFloat(L"EchoMix",0);g.engine.fx.reverbRoom=IniFloat(L"ReverbRoom",.60f);g.engine.fx.reverbDamping=IniFloat(L"ReverbDamping",.40f);g.engine.fx.reverbMix=IniFloat(L"ReverbMix",0);g.engine.fx.generalBypass=GetPrivateProfileIntW(L"Effects",L"Bypass1",0,g.ini.c_str())!=0;g.engine.fx.eqBypass=GetPrivateProfileIntW(L"Effects",L"Bypass2",0,g.ini.c_str())!=0;g.engine.fx.echoBypass=GetPrivateProfileIntW(L"Effects",L"Bypass3",0,g.ini.c_str())!=0;g.engine.fx.reverbBypass=GetPrivateProfileIntW(L"Effects",L"Bypass4",0,g.ini.c_str())!=0;
    for(int i=0;i<Studio::OH_COUNT;++i){
        const auto& spec=Studio::controls[i];
        g.studio[i]=spec.clamp(IniFloat((L"Studio"+std::to_wstring(i)).c_str(),static_cast<float>(spec.initial)));
    }
    g.cleanTool=std::clamp(static_cast<int>(GetPrivateProfileIntW(L"Panels",L"CleanTool",0,g.ini.c_str())),0,Studio::OH_CLEAN_COUNT-1);
    for(int n=Studio::boostPanel;n<=PANEL_COUNT;++n)
        PanelBypass(n)->store(GetPrivateProfileIntW(L"Effects",(L"Bypass"+std::to_wstring(n)).c_str(),0,g.ini.c_str())!=0);
    g.engine.fx.studio.publish(g.studio);
    LoadEqPresets();
    for(int n=1;n<=PANEL_COUNT;++n) if(StandardPresetPanel(n)) LoadPanelPresets(n);
    g.menu=BuildMenu();g.hwnd=CreateWindowExW(WS_EX_ACCEPTFILES,L"OHAudioEditorWindow",L"Sin título",WS_OVERLAPPEDWINDOW|WS_CLIPCHILDREN,x,y,cw,ch,nullptr,g.menuBarVisible?g.menu:nullptr,instance,nullptr);if(!g.hwnd)return 1;
    if(!std::filesystem::exists(g.ffmpeg))ShowAlert(L"Componente faltante",L"No se encontró tools\\ffmpeg.exe. La importación y exportación requieren este componente portable.",false);
    if((mainGeometryLoaded&&GeometryMaximized(L"MainWindow"))||(!mainGeometryLoaded&&GetPrivateProfileIntW(L"Window",L"Maximized",0,g.ini.c_str())))show=SW_SHOWMAXIMIZED;ShowWindow(g.hwnd,show);UpdateWindow(g.hwnd);
    int argc=0;LPWSTR* argv=CommandLineToArgvW(GetCommandLineW(),&argc);if(argc>1)OpenPath(argv[1]);LocalFree(argv);
    g.accelerators=CreateAppAccelerators();
    MSG msg;while(GetMessageW(&msg,nullptr,0,0)>0){if(!g.accelerators||!TranslateAcceleratorW(g.hwnd,g.accelerators,&msg)){TranslateMessage(&msg);DispatchMessageW(&msg);}}if(g.accelerators)DestroyAcceleratorTable(g.accelerators);OleUninitialize();return (int)msg.wParam;
}
