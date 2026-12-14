#include "tools_dialogs.h"
#include "resource.h"
#include "plugin_ipc.h"
#include <commctrl.h>
#include <commdlg.h>
#include <shobjidl.h>
#include <dwmapi.h>
#include <uxtheme.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <vector>

namespace {
constexpr COLORREF kBg=RGB(28,31,39),kText=RGB(224,228,236),kMuted=RGB(145,151,164);
constexpr int ID_ADD=100,ID_ADD_FOLDER=101,ID_REMOVE=102,ID_OUTPUT=103,ID_CONVERT=104,ID_FORMAT=105,ID_LIST=106,ID_PATH=107,ID_SCAN=108,ID_PROCESS=109,ID_STATUS=110,ID_BROWSE=111,ID_SAVE=112,ID_UPDATE=113,ID_FILTER=114;

void Dark(HWND window){BOOL dark=TRUE;DwmSetWindowAttribute(window,20,&dark,sizeof(dark));SetWindowTheme(window,L"DarkMode_Explorer",nullptr);}
void FontChildren(HWND window,HFONT font){EnumChildWindows(window,[](HWND child,LPARAM value){SendMessageW(child,WM_SETFONT,static_cast<WPARAM>(value),TRUE);SetWindowTheme(child,L"DarkMode_Explorer",nullptr);return TRUE;},reinterpret_cast<LPARAM>(font));}
LRESULT CommonColors(UINT message,WPARAM wp){if(message==WM_CTLCOLORSTATIC){SetTextColor(reinterpret_cast<HDC>(wp),kText);SetBkColor(reinterpret_cast<HDC>(wp),kBg);SetDCBrushColor(reinterpret_cast<HDC>(wp),kBg);return reinterpret_cast<LRESULT>(GetStockObject(DC_BRUSH));}if(message==WM_CTLCOLOREDIT||message==WM_CTLCOLORLISTBOX){SetTextColor(reinterpret_cast<HDC>(wp),kText);SetBkColor(reinterpret_cast<HDC>(wp),RGB(35,38,47));SetDCBrushColor(reinterpret_cast<HDC>(wp),RGB(35,38,47));return reinterpret_cast<LRESULT>(GetStockObject(DC_BRUSH));}return 0;}

std::wstring QuoteArg(const std::wstring& value){if(value.empty())return L"\"\"";if(value.find_first_of(L" \t\"")==std::wstring::npos)return value;std::wstring out=L"\"";size_t slashes=0;for(wchar_t c:value){if(c==L'\\'){++slashes;continue;}if(c==L'\"'){out.append(slashes*2+1,L'\\');out+=L'\"';slashes=0;continue;}out.append(slashes,L'\\');slashes=0;out+=c;}out.append(slashes*2,L'\\');out+=L'\"';return out;}
std::wstring TempPath(const wchar_t* stem,const wchar_t* extension){return (std::filesystem::temp_directory_path()/(std::wstring(stem)+std::to_wstring(GetCurrentProcessId())+L"_"+std::to_wstring(GetTickCount64())+extension)).wstring();}

struct ProgressState{const ToolDialogsContext* ctx{};bool cancel=false;int percent=0;std::wstring status;HWND window{},button{};};
LRESULT CALLBACK ProgressProc(HWND w,UINT m,WPARAM wp,LPARAM lp){auto* state=reinterpret_cast<ProgressState*>(GetWindowLongPtrW(w,GWLP_USERDATA));if(m==WM_CREATE){state=reinterpret_cast<ProgressState*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);SetWindowLongPtrW(w,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(state));state->window=w;state->button=CreateWindowW(L"BUTTON",L"Cancelar",WS_CHILD|WS_VISIBLE|WS_TABSTOP,300,88,96,32,w,reinterpret_cast<HMENU>(IDCANCEL),state->ctx->instance,nullptr);FontChildren(w,state->ctx->font);Dark(w);return 0;}if(m==WM_COMMAND&&LOWORD(wp)==IDCANCEL){state->cancel=true;EnableWindow(state->button,FALSE);state->status=L"Cancelando…";InvalidateRect(w,nullptr,FALSE);return 0;}if(m==WM_CLOSE){state->cancel=true;EnableWindow(state->button,FALSE);return 0;}if(m==WM_SIZE&&state){RECT c{};GetClientRect(w,&c);MoveWindow(state->button,std::max(18L,c.right-112),std::max(84L,c.bottom-48),96,32,TRUE);return 0;}if(m==WM_GETMINMAXINFO){reinterpret_cast<MINMAXINFO*>(lp)->ptMinTrackSize={420,160};return 0;}if((m==WM_EXITSIZEMOVE||m==WM_DESTROY)&&state){state->ctx->saveGeometry(L"ToolsProgress",w);return 0;}if(m==WM_ERASEBKGND)return 1;if(m==WM_PAINT&&state){PAINTSTRUCT ps{};HDC dc=BeginPaint(w,&ps);RECT c{};GetClientRect(w,&c);HBRUSH bg=CreateSolidBrush(kBg);FillRect(dc,&c,bg);DeleteObject(bg);SelectObject(dc,state->ctx->font);SetBkMode(dc,TRANSPARENT);SetTextColor(dc,kText);RECT text{20,14,c.right-20,42};DrawTextW(dc,state->status.c_str(),-1,&text,DT_LEFT|DT_VCENTER|DT_SINGLELINE|DT_END_ELLIPSIS);RECT bar{20,50,c.right-20,78};HBRUSH trough=CreateSolidBrush(RGB(42,46,56));FillRect(dc,&bar,trough);DeleteObject(trough);RECT fill=bar;fill.right=fill.left+(fill.right-fill.left)*std::clamp(state->percent,0,100)/100;HBRUSH accent=CreateSolidBrush(RGB(57,189,212));FillRect(dc,&fill,accent);DeleteObject(accent);wchar_t p[16];swprintf_s(p,L"%d%%",std::clamp(state->percent,0,100));DrawTextW(dc,p,-1,&bar,DT_CENTER|DT_VCENTER|DT_SINGLELINE);EndPaint(w,&ps);return 0;}if(auto color=CommonColors(m,wp))return color;return DefWindowProcW(w,m,wp,lp);}

void RegisterProgress(const ToolDialogsContext& c){static bool done=false;if(done)return;WNDCLASSEXW cls{sizeof(cls),CS_HREDRAW|CS_VREDRAW,ProgressProc,0,0,c.instance,LoadIconW(c.instance,MAKEINTRESOURCEW(IDI_APP)),LoadCursorW(nullptr,IDC_ARROW),nullptr,nullptr,L"OHToolsProgress",LoadIconW(c.instance,MAKEINTRESOURCEW(IDI_APP))};RegisterClassExW(&cls);done=true;}
HWND OpenProgress(ProgressState& state,const wchar_t* title){RegisterProgress(*state.ctx);RECT owner{};GetWindowRect(state.ctx->owner,&owner);RECT r{owner.left+120,owner.top+100,owner.left+560,owner.top+270};state.ctx->loadGeometry(L"ToolsProgress",r,420,160);HWND w=CreateWindowExW(WS_EX_DLGMODALFRAME,L"OHToolsProgress",title,WS_POPUP|WS_CAPTION|WS_SYSMENU|WS_THICKFRAME,r.left,r.top,r.right-r.left,r.bottom-r.top,state.ctx->owner,nullptr,state.ctx->instance,&state);if(w){ShowWindow(w,state.ctx->geometryMaximized(L"ToolsProgress")?SW_MAXIMIZE:SW_SHOW);UpdateWindow(w);}return w;}
bool PumpProgress(ProgressState& state,int percent,const std::wstring& text){state.percent=std::clamp(percent,0,100);state.status=text;InvalidateRect(state.window,nullptr,FALSE);UpdateWindow(state.window);MSG msg{};while(PeekMessageW(&msg,nullptr,0,0,PM_REMOVE)){if(msg.message==WM_QUIT){state.cancel=true;PostQuitMessage(static_cast<int>(msg.wParam));break;}if(!IsDialogMessageW(state.window,&msg)){TranslateMessage(&msg);DispatchMessageW(&msg);}}return !state.cancel;}
void CloseProgress(ProgressState& state){if(state.window&&IsWindow(state.window)){state.ctx->saveGeometry(L"ToolsProgress",state.window);DestroyWindow(state.window);}state.window=nullptr;}

struct ProcessWindowProbe{DWORD processId{};HWND window{};};
BOOL CALLBACK FindVisibleProcessWindow(HWND window,LPARAM value){
    auto* probe=reinterpret_cast<ProcessWindowProbe*>(value);DWORD processId=0;GetWindowThreadProcessId(window,&processId);
    if(processId==probe->processId&&IsWindowVisible(window)){probe->window=window;return FALSE;}return TRUE;
}
HWND VisibleProcessWindow(DWORD processId){ProcessWindowProbe probe{processId};EnumWindows(FindVisibleProcessWindow,reinterpret_cast<LPARAM>(&probe));return probe.window;}

bool RunProcess(const std::wstring& command,ProgressState& progress,DWORD& exitCode,DWORD timeoutMs=0,bool watchEditor=false){
    std::vector<wchar_t> mutableCommand(command.begin(),command.end());mutableCommand.push_back(0);STARTUPINFOW si{sizeof(si)};PROCESS_INFORMATION pi{};HANDLE job=CreateJobObjectW(nullptr,nullptr);
    if(job){JOBOBJECT_EXTENDED_LIMIT_INFORMATION limit{};limit.BasicLimitInformation.LimitFlags=JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;SetInformationJobObject(job,JobObjectExtendedLimitInformation,&limit,sizeof(limit));}
    if(!CreateProcessW(nullptr,mutableCommand.data(),nullptr,nullptr,FALSE,CREATE_NO_WINDOW|CREATE_SUSPENDED,nullptr,nullptr,&si,&pi)){if(job)CloseHandle(job);return false;}
    if(job)AssignProcessToJobObject(job,pi.hProcess);ResumeThread(pi.hThread);const ULONGLONG start=GetTickCount64();bool editorObserved=false,progressHidden=false;
    for(;;){
        const DWORD wait=WaitForSingleObject(pi.hProcess,35);
        if(watchEditor){
            HWND editor=wait==WAIT_OBJECT_0?nullptr:VisibleProcessWindow(pi.dwProcessId);
            if(editor){
                if(!editorObserved){editorObserved=true;ShowWindow(progress.window,SW_HIDE);progressHidden=true;SetForegroundWindow(editor);}
                PumpProgress(progress,15,L"Complemento abierto");
            }else{
                if(progressHidden){ShowWindow(progress.window,SW_SHOWNOACTIVATE);progressHidden=false;}
                PumpProgress(progress,editorObserved?90:15,editorObserved?L"Procesando audio con el complemento…":L"Abriendo complemento…");
            }
        }else PumpProgress(progress,progress.percent,progress.status);
        if(progress.cancel||(timeoutMs&&GetTickCount64()-start>timeoutMs)){if(job)TerminateJobObject(job,ERROR_CANCELLED);else TerminateProcess(pi.hProcess,ERROR_CANCELLED);WaitForSingleObject(pi.hProcess,3000);break;}
        if(wait==WAIT_OBJECT_0)break;
    }
    if(progressHidden)ShowWindow(progress.window,SW_SHOWNOACTIVATE);GetExitCodeProcess(pi.hProcess,&exitCode);CloseHandle(pi.hThread);CloseHandle(pi.hProcess);if(job)CloseHandle(job);return !progress.cancel;
}

thread_local const ToolDialogsContext* activeToolsContext=nullptr;
LRESULT CALLBACK ToolsPickerParentProc(HWND dialog,UINT message,WPARAM wp,LPARAM lp,UINT_PTR id,DWORD_PTR data){auto* context=reinterpret_cast<const ToolDialogsContext*>(data);if((message==WM_EXITSIZEMOVE||message==WM_NCDESTROY)&&context)context->saveGeometry(L"ToolsAudioPicker",dialog);if(message==WM_NCDESTROY)RemoveWindowSubclass(dialog,ToolsPickerParentProc,id);return DefSubclassProc(dialog,message,wp,lp);}
UINT_PTR CALLBACK ToolsPickerHook(HWND hook,UINT message,WPARAM controlId,LPARAM parameter){if(message==WM_INITDIALOG){auto* ofn=reinterpret_cast<OPENFILENAMEW*>(parameter);SetWindowLongPtrW(hook,DWLP_USER,reinterpret_cast<LONG_PTR>(ofn));SetWindowSubclass(GetParent(hook),ToolsPickerParentProc,0x4F48544F,static_cast<DWORD_PTR>(ofn->lCustData));SetTimer(hook,91,60,nullptr);return TRUE;}if(message==WM_TIMER&&controlId==91){KillTimer(hook,91);auto* ofn=reinterpret_cast<OPENFILENAMEW*>(GetWindowLongPtrW(hook,DWLP_USER));auto* context=ofn?reinterpret_cast<const ToolDialogsContext*>(ofn->lCustData):nullptr;RECT r{};if(context&&context->loadGeometry(L"ToolsAudioPicker",r,640,440)){SetWindowPos(GetParent(hook),nullptr,r.left,r.top,r.right-r.left,r.bottom-r.top,SWP_NOZORDER|SWP_NOACTIVATE);if(context->geometryMaximized(L"ToolsAudioPicker"))ShowWindow(GetParent(hook),SW_MAXIMIZE);}return TRUE;}return FALSE;}
std::wstring PickFolder(HWND owner){IFileDialog* dialog=nullptr;if(FAILED(CoCreateInstance(CLSID_FileOpenDialog,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&dialog))))return {};static const GUID clientGuid={0xeab92dd1,0xf01c,0x4d5f,{0x8f,0x75,0x84,0xb4,0xe3,0x80,0x0d,0x12}};dialog->SetClientGuid(clientGuid);DWORD opts{};dialog->GetOptions(&opts);dialog->SetOptions(opts|FOS_PICKFOLDERS|FOS_FORCEFILESYSTEM);std::wstring result;if(SUCCEEDED(dialog->Show(owner))){IShellItem* item=nullptr;if(SUCCEEDED(dialog->GetResult(&item))){PWSTR path=nullptr;if(SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH,&path))){result=path;CoTaskMemFree(path);}item->Release();}}dialog->Release();return result;}
std::vector<std::wstring> PickAudioFiles(HWND owner){std::vector<wchar_t> buffer(65536);static const wchar_t filter[]=L"Audio compatible\0*.mp3;*.mp4;*.wav;*.wma;*.m4a;*.m4b;*.ogg;*.opus;*.flac;*.aac;*.gsm;*.vox;*.raw;*.rss;*.amr\0Todos los archivos\0*.*\0\0";OPENFILENAMEW ofn{sizeof(ofn)};ofn.hwndOwner=owner;ofn.lpstrFilter=filter;ofn.lpstrFile=buffer.data();ofn.nMaxFile=static_cast<DWORD>(buffer.size());ofn.Flags=OFN_EXPLORER|OFN_ALLOWMULTISELECT|OFN_FILEMUSTEXIST|OFN_PATHMUSTEXIST|OFN_ENABLEHOOK|OFN_ENABLESIZING;ofn.lpfnHook=ToolsPickerHook;ofn.lCustData=reinterpret_cast<LPARAM>(activeToolsContext);if(!GetOpenFileNameW(&ofn))return {};std::vector<std::wstring> files;std::wstring first=buffer.data();const wchar_t* next=buffer.data()+first.size()+1;if(!*next)files.push_back(first);else for(;*next;next+=wcslen(next)+1)files.push_back((std::filesystem::path(first)/next).wstring());return files;}
bool AudioExtension(const std::filesystem::path& path){static const std::set<std::wstring> extensions={L".mp3",L".mp4",L".wav",L".wma",L".m4a",L".m4b",L".ogg",L".opus",L".flac",L".aac",L".gsm",L".vox",L".raw",L".rss",L".amr"};std::wstring ext=path.extension().wstring();std::transform(ext.begin(),ext.end(),ext.begin(),towlower);return extensions.count(ext)>0;}
int RunModal(HWND window,const ToolDialogsContext& c){EnableWindow(c.owner,FALSE);ShowWindow(window,c.geometryMaximized(GetClassNameW(window,nullptr,0)?L"":L"")?SW_MAXIMIZE:SW_SHOW);UpdateWindow(window);MSG msg{};while(IsWindow(window)&&GetMessageW(&msg,nullptr,0,0)>0){if(!IsDialogMessageW(window,&msg)){TranslateMessage(&msg);DispatchMessageW(&msg);}}EnableWindow(c.owner,TRUE);SetForegroundWindow(c.owner);return 0;}

struct BatchData{const ToolDialogsContext* ctx{};std::vector<std::wstring> files;HWND window{},list{},formatLabel{},format{},outputLabel{},output{},convert{},status{};};
constexpr int kBatchDialogWidth=790;
constexpr int kBatchDialogHeight=440;
void RefreshBatch(BatchData& d){SendMessageW(d.list,LB_RESETCONTENT,0,0);for(const auto& file:d.files)SendMessageW(d.list,LB_ADDSTRING,0,reinterpret_cast<LPARAM>(file.c_str()));EnableWindow(d.convert,!d.files.empty()&&GetWindowTextLengthW(d.output)>0);std::wstring status=std::to_wstring(d.files.size())+(d.files.size()==1?L" archivo":L" archivos");SetWindowTextW(d.status,status.c_str());}
void AddBatchFile(BatchData& d,const std::wstring& path){if(std::find_if(d.files.begin(),d.files.end(),[&](const auto& item){return _wcsicmp(item.c_str(),path.c_str())==0;})==d.files.end())d.files.push_back(path);}
void ConvertBatch(BatchData& d){wchar_t outBuffer[32768]{};GetWindowTextW(d.output,outBuffer,32768);std::filesystem::path outputDir=outBuffer;if(d.files.empty()||outputDir.empty())return;std::error_code ec;std::filesystem::create_directories(outputDir,ec);if(ec){d.ctx->alert(L"Conversión por lotes",L"No se pudo crear la carpeta de destino.",false);return;}int format=static_cast<int>(SendMessageW(d.format,CB_GETCURSEL,0,0));struct Format{const wchar_t* ext;const wchar_t* args;};static const Format formats[]={{L".wav",L"-c:a pcm_s24le"},{L".mp3",L"-c:a libmp3lame -q:a 2"},{L".flac",L"-c:a flac"},{L".m4a",L"-c:a aac -b:a 256k"},{L".ogg",L"-c:a libvorbis -q:a 6"},{L".opus",L"-c:a libopus -b:a 192k"},{L".wma",L"-c:a wmav2 -b:a 256k"},{L".aac",L"-c:a aac -b:a 256k"}};format=std::clamp(format,0,static_cast<int>(std::size(formats))-1);ProgressState progress{d.ctx};OpenProgress(progress,L"Conversión por lotes");size_t completed=0;std::vector<std::wstring> failures;
    for(size_t i=0;i<d.files.size()&&!progress.cancel;++i){const std::filesystem::path input=d.files[i];std::filesystem::path target=outputDir/(input.stem().wstring()+formats[format].ext);for(int suffix=2;std::filesystem::exists(target)&&suffix<10000;++suffix)target=outputDir/(input.stem().wstring()+L" ("+std::to_wstring(suffix)+L")"+formats[format].ext);std::filesystem::path staged=target.parent_path()/(target.stem().wstring()+L".ohpart"+target.extension().wstring());PumpProgress(progress,static_cast<int>(100*i/std::max<size_t>(1,d.files.size())),L"Convirtiendo "+input.filename().wstring()+L"…");std::wstring command=QuoteArg(d.ctx->ffmpeg)+L" -hide_banner -loglevel error -nostdin -y -i "+QuoteArg(input.wstring())+L" -vn -map_metadata 0 "+formats[format].args+L" "+QuoteArg(staged.wstring());DWORD code=1;if(RunProcess(command,progress,code)&&code==0&&MoveFileExW(staged.c_str(),target.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH))++completed;else{DeleteFileW(staged.c_str());if(!progress.cancel)failures.push_back(input.filename().wstring());}}
    CloseProgress(progress);if(progress.cancel)d.ctx->alert(L"Conversión por lotes",L"La conversión fue cancelada. Los archivos ya terminados se conservaron.",false);else{std::wstring message=L"Conversión completada: "+std::to_wstring(completed)+L" de "+std::to_wstring(d.files.size())+L" archivos.";if(!failures.empty()){message+=L"\n\nNo se pudieron convertir:";for(const auto& file:failures)message+=L"\n• "+file;}d.ctx->alert(L"Conversión por lotes",message.c_str(),false);}}

LRESULT CALLBACK BatchProc(HWND w,UINT m,WPARAM wp,LPARAM lp){
    auto* d=reinterpret_cast<BatchData*>(GetWindowLongPtrW(w,GWLP_USERDATA));
    if(m==WM_CREATE){
        d=reinterpret_cast<BatchData*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
        SetWindowLongPtrW(w,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(d));
        d->window=w;
        CreateWindowW(L"STATIC",L"Archivos de entrada",WS_CHILD|WS_VISIBLE,18,14,200,24,w,nullptr,d->ctx->instance,nullptr);
        d->list=CreateWindowExW(WS_EX_CLIENTEDGE,L"LISTBOX",L"",WS_CHILD|WS_VISIBLE|WS_TABSTOP|LBS_EXTENDEDSEL|WS_VSCROLL|WS_HSCROLL,18,40,580,220,w,reinterpret_cast<HMENU>(ID_LIST),d->ctx->instance,nullptr);
        CreateWindowW(L"BUTTON",L"Agregar archivos…",WS_CHILD|WS_VISIBLE|WS_TABSTOP,612,40,146,32,w,reinterpret_cast<HMENU>(ID_ADD),d->ctx->instance,nullptr);
        CreateWindowW(L"BUTTON",L"Agregar carpeta…",WS_CHILD|WS_VISIBLE|WS_TABSTOP,612,80,146,32,w,reinterpret_cast<HMENU>(ID_ADD_FOLDER),d->ctx->instance,nullptr);
        CreateWindowW(L"BUTTON",L"Quitar",WS_CHILD|WS_VISIBLE|WS_TABSTOP,612,120,146,32,w,reinterpret_cast<HMENU>(ID_REMOVE),d->ctx->instance,nullptr);
        d->status=CreateWindowW(L"STATIC",L"0 archivos",WS_CHILD|WS_VISIBLE,612,166,146,24,w,reinterpret_cast<HMENU>(ID_STATUS),d->ctx->instance,nullptr);
        d->formatLabel=CreateWindowW(L"STATIC",L"Formato de salida",WS_CHILD|WS_VISIBLE,18,250,150,24,w,nullptr,d->ctx->instance,nullptr);
        d->format=CreateWindowW(WC_COMBOBOXW,L"",WS_CHILD|WS_VISIBLE|WS_TABSTOP|CBS_DROPDOWNLIST,18,318,220,260,w,reinterpret_cast<HMENU>(ID_FORMAT),d->ctx->instance,nullptr);
        for(const wchar_t* name:{L"WAV 24-bit",L"MP3 alta calidad",L"FLAC",L"M4A / AAC",L"Ogg Vorbis",L"Opus",L"Windows Media Audio",L"AAC"})SendMessageW(d->format,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(name));
        SendMessageW(d->format,CB_SETCURSEL,0,0);
        d->outputLabel=CreateWindowW(L"STATIC",L"Carpeta de destino",WS_CHILD|WS_VISIBLE,286,250,240,24,w,nullptr,d->ctx->instance,nullptr);
        d->output=CreateWindowExW(WS_EX_CLIENTEDGE,L"EDIT",L"",WS_CHILD|WS_VISIBLE|WS_TABSTOP|ES_AUTOHSCROLL,256,318,400,30,w,reinterpret_cast<HMENU>(ID_OUTPUT),d->ctx->instance,nullptr);
        CreateWindowW(L"BUTTON",L"Examinar…",WS_CHILD|WS_VISIBLE|WS_TABSTOP,664,318,104,30,w,reinterpret_cast<HMENU>(ID_BROWSE),d->ctx->instance,nullptr);
        d->convert=CreateWindowW(L"BUTTON",L"Convertir",WS_CHILD|WS_VISIBLE|WS_TABSTOP|BS_DEFPUSHBUTTON,562,426,96,34,w,reinterpret_cast<HMENU>(ID_CONVERT),d->ctx->instance,nullptr);
        CreateWindowW(L"BUTTON",L"Cerrar",WS_CHILD|WS_VISIBLE|WS_TABSTOP,666,426,92,34,w,reinterpret_cast<HMENU>(IDCANCEL),d->ctx->instance,nullptr);
        FontChildren(w,d->ctx->font);Dark(w);RefreshBatch(*d);return 0;
    }
    if(m==WM_COMMAND&&d){
        switch(LOWORD(wp)){
        case ID_ADD:for(const auto& file:PickAudioFiles(w))AddBatchFile(*d,file);RefreshBatch(*d);break;
        case ID_ADD_FOLDER:{auto folder=PickFolder(w);if(!folder.empty()){std::error_code ec;for(std::filesystem::recursive_directory_iterator it(folder,std::filesystem::directory_options::skip_permission_denied,ec),end;it!=end;it.increment(ec))if(!ec&&it->is_regular_file(ec)&&AudioExtension(it->path()))AddBatchFile(*d,it->path().wstring());RefreshBatch(*d);}}break;
        case ID_REMOVE:{for(LRESULT i=SendMessageW(d->list,LB_GETCOUNT,0,0)-1;i>=0;--i)if(SendMessageW(d->list,LB_GETSEL,i,0)>0)d->files.erase(d->files.begin()+i);RefreshBatch(*d);}break;
        case ID_BROWSE:{auto folder=PickFolder(w);if(!folder.empty()){SetWindowTextW(d->output,folder.c_str());RefreshBatch(*d);}}break;
        case ID_OUTPUT:if(HIWORD(wp)==EN_CHANGE)RefreshBatch(*d);break;
        case ID_CONVERT:ConvertBatch(*d);break;
        case IDCANCEL:DestroyWindow(w);break;
        }
        return 0;
    }
    if(m==WM_SIZE&&d){
        RECT c{};GetClientRect(w,&c);
        const int rightButtonsX=std::max(500L,c.right-180);
        const int buttonX=rightButtonsX+14;
        const int bottomButtonsY=c.bottom-52;
        const int controlY=bottomButtonsY-68;
        const int labelY=controlY-26;
        MoveWindow(d->list,18,40,rightButtonsX-18,std::max(100,labelY-52),TRUE);
        MoveWindow(GetDlgItem(w,ID_ADD),buttonX,40,146,32,TRUE);
        MoveWindow(GetDlgItem(w,ID_ADD_FOLDER),buttonX,80,146,32,TRUE);
        MoveWindow(GetDlgItem(w,ID_REMOVE),buttonX,120,146,32,TRUE);
        MoveWindow(d->status,buttonX,166,146,24,TRUE);
        const int formatW=std::clamp<int>(static_cast<int>((c.right-54)/3),220,280);
        const int destinationX=286;
        const int browseW=104;
        const int destinationW=std::max(180,static_cast<int>(c.right-destinationX-18-browseW-10));
        MoveWindow(d->formatLabel,18,labelY,150,24,TRUE);
        MoveWindow(d->format,18,controlY,formatW,260,TRUE);
        MoveWindow(d->outputLabel,destinationX,labelY,240,24,TRUE);
        MoveWindow(GetDlgItem(w,ID_OUTPUT),destinationX,controlY,destinationW,30,TRUE);
        MoveWindow(GetDlgItem(w,ID_BROWSE),destinationX+destinationW+10,controlY,browseW,30,TRUE);
        MoveWindow(GetDlgItem(w,ID_STATUS),buttonX,166,146,24,TRUE);
        MoveWindow(GetDlgItem(w,IDCANCEL),c.right-92,bottomButtonsY,74,34,TRUE);
        MoveWindow(d->convert,c.right-196,bottomButtonsY,96,34,TRUE);
        return 0;
    }
    if(m==WM_GETMINMAXINFO){
        auto* info=reinterpret_cast<MINMAXINFO*>(lp);
        info->ptMinTrackSize={kBatchDialogWidth,kBatchDialogHeight};
        info->ptMaxTrackSize={kBatchDialogWidth,kBatchDialogHeight};
        info->ptMaxSize={kBatchDialogWidth,kBatchDialogHeight};
        return 0;
    }
    if(m==WM_WINDOWPOSCHANGING){
        auto* position=reinterpret_cast<WINDOWPOS*>(lp);
        if((position->flags&SWP_NOSIZE)==0){
            position->cx=kBatchDialogWidth;
            position->cy=kBatchDialogHeight;
        }
        return 0;
    }
    if((m==WM_EXITSIZEMOVE||m==WM_DESTROY)&&d)d->ctx->saveGeometry(L"BatchConversion",w);
    if(m==WM_CLOSE){DestroyWindow(w);return 0;}
    if(m==WM_ERASEBKGND){SetDCBrushColor(reinterpret_cast<HDC>(wp),kBg);RECT r{};GetClientRect(w,&r);FillRect(reinterpret_cast<HDC>(wp),&r,reinterpret_cast<HBRUSH>(GetStockObject(DC_BRUSH)));return 1;}
    if(auto color=CommonColors(m,wp))return color;
    return DefWindowProcW(w,m,wp,lp);
}

std::string ReadUtf8(const std::wstring& path){std::ifstream in(std::filesystem::path(path),std::ios::binary);return {std::istreambuf_iterator<char>(in),{}};}
std::wstring Wide(const std::string& value){if(value.empty())return {};int count=MultiByteToWideChar(CP_UTF8,0,value.data(),static_cast<int>(value.size()),nullptr,0);std::wstring result(static_cast<size_t>(count),L'\0');MultiByteToWideChar(CP_UTF8,0,value.data(),static_cast<int>(value.size()),result.data(),count);return result;}
std::string Narrow(const std::wstring& value){if(value.empty())return {};int count=WideCharToMultiByte(CP_UTF8,0,value.data(),static_cast<int>(value.size()),nullptr,0,nullptr,nullptr);std::string result(static_cast<size_t>(count),'\0');WideCharToMultiByte(CP_UTF8,0,value.data(),static_cast<int>(value.size()),result.data(),count,nullptr,nullptr);return result;}
std::string Lower(std::string value){std::transform(value.begin(),value.end(),value.begin(),[](unsigned char c){return static_cast<char>(std::tolower(c));});return value;}
std::string UnescapeMeta(const std::string& value){std::string out;for(size_t i=0;i<value.size();++i){if(value[i]=='\\'&&i+1<value.size()){char c=value[++i];out+=c=='n'?'\n':c;}else out+=value[i];}return out;}
struct MetadataData{const ToolDialogsContext* ctx{};HWND window{},path{},save{};std::array<HWND,10> fields{};std::wstring file;};
constexpr std::array<const wchar_t*,10> MetaLabels={L"Título",L"Artista",L"Álbum",L"Artista del álbum",L"Compositor",L"Género",L"Fecha / año",L"Pista",L"Comentario",L"Copyright"};
constexpr std::array<const wchar_t*,10> MetaKeys={L"title",L"artist",L"album",L"album_artist",L"composer",L"genre",L"date",L"track",L"comment",L"copyright"};
void LoadMetadata(MetadataData& d,const std::wstring& file){if(file.empty())return;d.file=file;SetWindowTextW(d.path,file.c_str());EnableWindow(d.save,TRUE);for(HWND field:d.fields)SetWindowTextW(field,L"");std::wstring meta=TempPath(L"oh_meta_",L".txt");ProgressState progress{d.ctx};OpenProgress(progress,L"Leyendo metadatos");PumpProgress(progress,10,L"Leyendo etiquetas…");DWORD code=1;std::wstring command=QuoteArg(d.ctx->ffmpeg)+L" -hide_banner -loglevel error -nostdin -y -i "+QuoteArg(file)+L" -f ffmetadata "+QuoteArg(meta);RunProcess(command,progress,code);CloseProgress(progress);if(code!=0||progress.cancel){DeleteFileW(meta.c_str());if(!progress.cancel)d.ctx->alert(L"Editar metadatos",L"No se pudieron leer los metadatos de este archivo.",false);return;}std::map<std::string,std::string> values;std::istringstream stream(ReadUtf8(meta));std::string line;while(std::getline(stream,line)){if(!line.empty()&&line.back()=='\r')line.pop_back();if(line.empty()||line[0]==';')continue;if(line[0]=='[')break;auto at=line.find('=');if(at!=std::string::npos)values[Lower(line.substr(0,at))]=UnescapeMeta(line.substr(at+1));}DeleteFileW(meta.c_str());for(size_t i=0;i<MetaKeys.size();++i){auto it=values.find(Narrow(MetaKeys[i]));if(it!=values.end())SetWindowTextW(d.fields[i],Wide(it->second).c_str());}}
void SaveMetadata(MetadataData& d){if(d.file.empty())return;if(d.ctx->document&&!d.ctx->document->path.empty()&&_wcsicmp(d.ctx->document->path.c_str(),d.file.c_str())==0&&d.ctx->document->modified){d.ctx->alert(L"Editar metadatos",L"Guarda primero los cambios de audio pendientes antes de modificar las etiquetas del archivo.",false);return;}std::filesystem::path original=d.file;std::filesystem::path staged=original.parent_path()/(original.stem().wstring()+L".ohmeta"+original.extension().wstring());std::wstring command=QuoteArg(d.ctx->ffmpeg)+L" -hide_banner -loglevel error -nostdin -y -i "+QuoteArg(d.file)+L" -map 0 -c copy -map_metadata 0";for(size_t i=0;i<MetaKeys.size();++i){int length=GetWindowTextLengthW(d.fields[i]);std::wstring value(static_cast<size_t>(length)+1,L'\0');GetWindowTextW(d.fields[i],value.data(),length+1);value.resize(static_cast<size_t>(length));command+=L" -metadata "+QuoteArg(std::wstring(MetaKeys[i])+L"="+value);}command+=L" "+QuoteArg(staged.wstring());ProgressState progress{d.ctx};OpenProgress(progress,L"Guardando metadatos");PumpProgress(progress,15,L"Escribiendo etiquetas…");DWORD code=1;RunProcess(command,progress,code);if(!progress.cancel&&code==0){PumpProgress(progress,95,L"Reemplazando archivo…");if(!MoveFileExW(staged.c_str(),original.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH))code=GetLastError();}CloseProgress(progress);if(progress.cancel){DeleteFileW(staged.c_str());return;}if(code!=0){DeleteFileW(staged.c_str());d.ctx->alert(L"Editar metadatos",L"No se pudieron guardar las etiquetas. El archivo original no fue modificado.",false);}else d.ctx->alert(L"Editar metadatos",L"Los metadatos se guardaron correctamente.",false);}
LRESULT CALLBACK MetadataProc(HWND w,UINT m,WPARAM wp,LPARAM lp){auto* d=reinterpret_cast<MetadataData*>(GetWindowLongPtrW(w,GWLP_USERDATA));if(m==WM_CREATE){d=reinterpret_cast<MetadataData*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);SetWindowLongPtrW(w,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(d));d->window=w;CreateWindowW(L"STATIC",L"Archivo",WS_CHILD|WS_VISIBLE,18,15,80,22,w,nullptr,d->ctx->instance,nullptr);d->path=CreateWindowExW(WS_EX_CLIENTEDGE,L"EDIT",L"",WS_CHILD|WS_VISIBLE|ES_READONLY|ES_AUTOHSCROLL,18,39,598,30,w,reinterpret_cast<HMENU>(ID_PATH),d->ctx->instance,nullptr);CreateWindowW(L"BUTTON",L"Examinar…",WS_CHILD|WS_VISIBLE|WS_TABSTOP,630,39,110,30,w,reinterpret_cast<HMENU>(ID_BROWSE),d->ctx->instance,nullptr);for(size_t i=0;i<d->fields.size();++i){int column=i<5?0:1,row=static_cast<int>(i%5),x=18+column*365,y=90+row*66;CreateWindowW(L"STATIC",MetaLabels[i],WS_CHILD|WS_VISIBLE,x,y,330,22,w,nullptr,d->ctx->instance,nullptr);d->fields[i]=CreateWindowExW(WS_EX_CLIENTEDGE,L"EDIT",L"",WS_CHILD|WS_VISIBLE|WS_TABSTOP|ES_AUTOHSCROLL,x,y+24,345,30,w,reinterpret_cast<HMENU>(200+i),d->ctx->instance,nullptr);}CreateWindowW(L"BUTTON",L"Guardar",WS_CHILD|WS_VISIBLE|WS_TABSTOP|BS_DEFPUSHBUTTON,540,438,96,34,w,reinterpret_cast<HMENU>(ID_SAVE),d->ctx->instance,nullptr);CreateWindowW(L"BUTTON",L"Cerrar",WS_CHILD|WS_VISIBLE|WS_TABSTOP,644,438,96,34,w,reinterpret_cast<HMENU>(IDCANCEL),d->ctx->instance,nullptr);FontChildren(w,d->ctx->font);Dark(w);if(!d->file.empty())PostMessageW(w,WM_APP+1,0,0);return 0;}if(m==WM_APP+1&&d){LoadMetadata(*d,d->file);return 0;}if(m==WM_COMMAND&&d){if(LOWORD(wp)==ID_BROWSE){auto files=PickAudioFiles(w);if(!files.empty())LoadMetadata(*d,files.front());}else if(LOWORD(wp)==ID_SAVE)SaveMetadata(*d);else if(LOWORD(wp)==IDCANCEL)DestroyWindow(w);return 0;}if(m==WM_SIZE&&d){RECT c{};GetClientRect(w,&c);MoveWindow(d->path,18,39,std::max(300L,c.right-160),30,TRUE);MoveWindow(GetDlgItem(w,ID_BROWSE),c.right-128,39,110,30,TRUE);int fieldWidth=std::max(180L,(c.right-54)/2);for(size_t i=0;i<d->fields.size();++i){int col=i<5?0:1,row=static_cast<int>(i%5),x=18+col*(fieldWidth+18),y=90+row*66;MoveWindow(d->fields[i],x,y+24,fieldWidth,30,TRUE);}MoveWindow(GetDlgItem(w,ID_SAVE),c.right-218,c.bottom-52,96,34,TRUE);MoveWindow(GetDlgItem(w,IDCANCEL),c.right-114,c.bottom-52,96,34,TRUE);return 0;}if(m==WM_GETMINMAXINFO){reinterpret_cast<MINMAXINFO*>(lp)->ptMinTrackSize={770,530};return 0;}if((m==WM_EXITSIZEMOVE||m==WM_DESTROY)&&d)d->ctx->saveGeometry(L"MetadataEditor",w);if(m==WM_CLOSE){DestroyWindow(w);return 0;}if(m==WM_ERASEBKGND){SetDCBrushColor(reinterpret_cast<HDC>(wp),kBg);RECT r{};GetClientRect(w,&r);FillRect(reinterpret_cast<HDC>(wp),&r,reinterpret_cast<HBRUSH>(GetStockObject(DC_BRUSH)));return 1;}if(auto color=CommonColors(m,wp))return color;return DefWindowProcW(w,m,wp,lp);}

struct PluginInfo{std::wstring path,name,vendor,format;bool vst2=false,vst3=false;int inputs=0,outputs=0;};
struct PluginData{const ToolDialogsContext* ctx{};HWND window{},root{},list{},scan{},update{},filter{},process{},status{};std::vector<PluginInfo> plugins;std::vector<std::wstring> directories;std::wstring filterText;};
std::map<std::string,std::string> ParseKeyValues(const std::wstring& path){std::map<std::string,std::string> result;std::istringstream stream(ReadUtf8(path));std::string line;while(std::getline(stream,line)){if(!line.empty()&&line.back()=='\r')line.pop_back();auto at=line.find('=');if(at!=std::string::npos&&result.count(line.substr(0,at))==0)result[line.substr(0,at)]=line.substr(at+1);}return result;}
void UpdatePluginStatus(PluginData& d,size_t ignored);
std::wstring PluginPathFromRow(const PluginData& d,int row);
bool MatchesPluginFilter(const PluginInfo& plugin,const std::wstring& filter);
void RefreshPlugins(PluginData& d){
    const std::wstring filter=d.filterText;
    const std::wstring selectedPath=PluginPathFromRow(d,ListView_GetNextItem(d.list,-1,LVNI_SELECTED));
    ListView_DeleteAllItems(d.list);
    int visible=0;
    for(size_t i=0;i<d.plugins.size();++i){
        const auto& plugin=d.plugins[i];
        if(!MatchesPluginFilter(plugin,filter))continue;
        LVITEMW item{};item.mask=LVIF_TEXT|LVIF_PARAM;item.iItem=visible;item.pszText=const_cast<wchar_t*>(plugin.name.c_str());item.lParam=static_cast<LPARAM>(i);
        ListView_InsertItem(d.list,&item);
        ListView_SetItemText(d.list,visible,1,const_cast<wchar_t*>(plugin.format.c_str()));
        ListView_SetItemText(d.list,visible,2,const_cast<wchar_t*>(plugin.vendor.c_str()));
        ListView_SetItemText(d.list,visible,3,const_cast<wchar_t*>(plugin.path.c_str()));
        ++visible;
    }
    if(!filter.empty()){
        std::wstring text=std::to_wstring(visible)+L" resultados de "+std::to_wstring(d.plugins.size())+L" complementos · "+std::to_wstring(d.directories.size())+L" directorios registrados";
        SetWindowTextW(d.status,text.c_str());
    }else UpdatePluginStatus(d,0);
    if(!selectedPath.empty()){
        for(int row=0;row<ListView_GetItemCount(d.list);++row){
            if(PluginPathFromRow(d,row)==selectedPath){
                ListView_SetItemState(d.list,row,LVIS_SELECTED|LVIS_FOCUSED,LVIS_SELECTED|LVIS_FOCUSED);
                ListView_EnsureVisible(d.list,row,FALSE);
                break;
            }
        }
    }
    EnableWindow(d.process,ListView_GetNextItem(d.list,-1,LVNI_SELECTED)>=0&&d.ctx->document&&!d.ctx->document->samples.empty());
}
void ScanPlugins(PluginData& d){wchar_t rootText[32768]{};GetWindowTextW(d.root,rootText,32768);std::filesystem::path root=rootText;if(root.empty()||!std::filesystem::exists(root)){d.ctx->alert(L"Complementos de audio",L"Selecciona una carpeta de complementos válida.",false);return;}std::vector<std::filesystem::path> candidates;std::error_code ec;for(std::filesystem::recursive_directory_iterator it(root,std::filesystem::directory_options::skip_permission_denied,ec),end;it!=end;it.increment(ec)){if(ec){ec.clear();continue;}auto ext=it->path().extension().wstring();std::transform(ext.begin(),ext.end(),ext.begin(),towlower);if(it->is_directory(ec)&&ext==L".vst3"){candidates.push_back(it->path());it.disable_recursion_pending();}else if(it->is_regular_file(ec)&&(ext==L".dll"||ext==L".vst3"))candidates.push_back(it->path());}d.plugins.clear();ProgressState progress{d.ctx};OpenProgress(progress,L"Buscando complementos");size_t ignored=0;for(size_t i=0;i<candidates.size()&&!progress.cancel;++i){PumpProgress(progress,static_cast<int>(100*i/std::max<size_t>(1,candidates.size())),L"Analizando "+candidates[i].filename().wstring()+L"…");std::wstring result=TempPath(L"oh_plugin_",L".txt");std::wstring command=QuoteArg(d.ctx->pluginWorker)+L" --scan "+QuoteArg(candidates[i].wstring())+L" "+QuoteArg(result);DWORD code=1;RunProcess(command,progress,code,15000);auto values=ParseKeyValues(result);DeleteFileW(result.c_str());if(code==0&&values["status"]=="ok"){PluginInfo p;p.path=candidates[i].wstring();p.vst2=values["vst2"]=="1";p.vst3=values["vst3"]=="1";p.name=Wide(!values["name"].empty()?values["name"]:values["vst3_name"]);if(p.name.empty())p.name=candidates[i].stem().wstring();p.vendor=Wide(!values["vendor"].empty()?values["vendor"]:values["vst3_vendor"]);p.format=Wide(values["format"]);p.inputs=atoi(values["inputs"].c_str());p.outputs=atoi(values["outputs"].c_str());d.plugins.push_back(std::move(p));}else ++ignored;}CloseProgress(progress);std::sort(d.plugins.begin(),d.plugins.end(),[](const auto& a,const auto& b){return _wcsicmp(a.name.c_str(),b.name.c_str())<0;});RefreshPlugins(d);std::wstring status=std::to_wstring(d.plugins.size())+L" complementos compatibles";if(ignored)status+=L" · "+std::to_wstring(ignored)+L" módulos no compatibles omitidos";SetWindowTextW(d.status,status.c_str());}

std::wstring PluginCatalogPath(const PluginData& d){return (std::filesystem::path(d.ctx->ini).parent_path()/L"plugin_catalog.tsv").wstring();}
std::wstring EscapeCatalogField(const std::wstring& value){std::wstring out;out.reserve(value.size());for(wchar_t c:value){if(c==L'\\')out+=L"\\\\";else if(c==L'\t')out+=L"\\t";else if(c==L'\r')out+=L"\\r";else if(c==L'\n')out+=L"\\n";else out+=c;}return out;}
std::wstring UnescapeCatalogField(const std::wstring& value){std::wstring out;for(size_t i=0;i<value.size();++i){if(value[i]==L'\\'&&i+1<value.size()){wchar_t c=value[++i];out+=c==L't'?L'\t':c==L'r'?L'\r':c==L'n'?L'\n':c;}else out+=value[i];}return out;}
std::vector<std::wstring> SplitCatalogLine(const std::wstring& line){std::vector<std::wstring> fields;size_t start=0;for(size_t i=0;i<=line.size();++i)if(i==line.size()||line[i]==L'\t'){fields.push_back(UnescapeCatalogField(line.substr(start,i-start)));start=i+1;}return fields;}
bool SamePath(const std::wstring& a,const std::wstring& b){return _wcsicmp(a.c_str(),b.c_str())==0;}
void SortPlugins(PluginData& d){std::sort(d.plugins.begin(),d.plugins.end(),[](const auto& a,const auto& b){int byName=_wcsicmp(a.name.c_str(),b.name.c_str());return byName?byName<0:_wcsicmp(a.path.c_str(),b.path.c_str())<0;});}
void UpdatePluginStatus(PluginData& d,size_t ignored=0){std::wstring text=std::to_wstring(d.plugins.size())+L" complementos compatibles · "+std::to_wstring(d.directories.size())+L" directorios registrados";if(ignored)text+=L" · "+std::to_wstring(ignored)+L" módulos no compatibles omitidos";SetWindowTextW(d.status,text.c_str());}
std::wstring LowerWide(std::wstring value){std::transform(value.begin(),value.end(),value.begin(),[](wchar_t c){return static_cast<wchar_t>(towlower(c));});return value;}
bool ContainsInsensitive(const std::wstring& haystack,const std::wstring& needle){if(needle.empty())return true;return LowerWide(haystack).find(LowerWide(needle))!=std::wstring::npos;}
bool MatchesPluginFilter(const PluginInfo& plugin,const std::wstring& filter){if(filter.empty())return true;return ContainsInsensitive(plugin.name,filter)||ContainsInsensitive(plugin.vendor,filter)||ContainsInsensitive(plugin.format,filter)||ContainsInsensitive(plugin.path,filter);}
std::wstring PluginPathFromRow(const PluginData& d,int row){LVITEMW item{};item.mask=LVIF_PARAM;item.iItem=row;item.iSubItem=0;if(!ListView_GetItem(d.list,&item))return {};const size_t index=static_cast<size_t>(item.lParam);return index<d.plugins.size()?d.plugins[index].path:L"";}
void SavePluginCatalog(const PluginData& d){
    std::filesystem::path target=PluginCatalogPath(d),staged=target;staged+=L".tmp";std::ofstream out(staged,std::ios::binary|std::ios::trunc);if(!out)return;
    for(const auto& dir:d.directories)out<<"D\t"<<Narrow(EscapeCatalogField(dir))<<"\n";
    for(const auto& p:d.plugins)out<<"P\t"<<Narrow(EscapeCatalogField(p.path))<<"\t"<<Narrow(EscapeCatalogField(p.name))<<"\t"<<Narrow(EscapeCatalogField(p.vendor))<<"\t"<<Narrow(EscapeCatalogField(p.format))<<"\t"<<(p.vst2?1:0)<<"\t"<<(p.vst3?1:0)<<"\t"<<p.inputs<<"\t"<<p.outputs<<"\n";
    out.close();if(out)MoveFileExW(staged.c_str(),target.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH);else DeleteFileW(staged.c_str());
}
void LoadPluginCatalog(PluginData& d){
    std::istringstream input(ReadUtf8(PluginCatalogPath(d)));std::string raw;
    while(std::getline(input,raw)){if(!raw.empty()&&raw.back()=='\r')raw.pop_back();auto fields=SplitCatalogLine(Wide(raw));if(fields.empty())continue;
        if(fields[0]==L"D"&&fields.size()>=2){if(std::none_of(d.directories.begin(),d.directories.end(),[&](const auto& v){return SamePath(v,fields[1]);}))d.directories.push_back(fields[1]);}
        else if(fields[0]==L"P"&&fields.size()>=9){PluginInfo p;p.path=fields[1];p.name=fields[2];p.vendor=fields[3];p.format=fields[4];p.vst2=fields[5]==L"1";p.vst3=fields[6]==L"1";p.inputs=_wtoi(fields[7].c_str());p.outputs=_wtoi(fields[8].c_str());if(std::none_of(d.plugins.begin(),d.plugins.end(),[&](const auto& v){return SamePath(v.path,p.path);}))d.plugins.push_back(std::move(p));}
    }
    SortPlugins(d);
}
std::vector<std::filesystem::path> PluginCandidates(const std::vector<std::wstring>& roots){
    std::vector<std::filesystem::path> result;std::set<std::wstring> seen;
    for(const auto& rootText:roots){std::filesystem::path root=rootText;std::error_code ec;if(root.empty()||!std::filesystem::exists(root,ec))continue;
        for(std::filesystem::recursive_directory_iterator it(root,std::filesystem::directory_options::skip_permission_denied,ec),end;it!=end;it.increment(ec)){if(ec){ec.clear();continue;}auto ext=it->path().extension().wstring();std::transform(ext.begin(),ext.end(),ext.begin(),towlower);std::filesystem::path candidate;if(it->is_directory(ec)&&ext==L".vst3"){candidate=it->path();it.disable_recursion_pending();}else if(it->is_regular_file(ec)&&(ext==L".dll"||ext==L".vst3"))candidate=it->path();if(!candidate.empty()){std::wstring key=candidate.lexically_normal().wstring();std::transform(key.begin(),key.end(),key.begin(),towlower);if(seen.insert(key).second)result.push_back(std::move(candidate));}}
    }
    return result;
}
bool ScanPluginRoots(PluginData& d,const std::vector<std::wstring>& roots,bool replaceCatalog){
    auto candidates=PluginCandidates(roots);ProgressState progress{d.ctx};OpenProgress(progress,replaceCatalog?L"Actualizando complementos":L"Buscando complementos");size_t ignored=0;std::vector<PluginInfo> found;
    for(size_t i=0;i<candidates.size()&&!progress.cancel;++i){PumpProgress(progress,static_cast<int>(100*i/std::max<size_t>(1,candidates.size())),L"Analizando "+candidates[i].filename().wstring()+L"…");std::wstring result=TempPath(L"oh_plugin_",L".txt");std::wstring command=QuoteArg(d.ctx->pluginWorker)+L" --scan "+QuoteArg(candidates[i].wstring())+L" "+QuoteArg(result);DWORD code=1;RunProcess(command,progress,code,15000);auto values=ParseKeyValues(result);DeleteFileW(result.c_str());if(code==0&&values["status"]=="ok"){PluginInfo p;p.path=candidates[i].wstring();p.vst2=values["vst2"]=="1";p.vst3=values["vst3"]=="1";p.name=Wide(!values["name"].empty()?values["name"]:values["vst3_name"]);if(p.name.empty())p.name=candidates[i].stem().wstring();p.vendor=Wide(!values["vendor"].empty()?values["vendor"]:values["vst3_vendor"]);p.format=Wide(values["format"]);p.inputs=atoi(values["inputs"].c_str());p.outputs=atoi(values["outputs"].c_str());found.push_back(std::move(p));}else ++ignored;}
    CloseProgress(progress);if(progress.cancel)return false;
    if(replaceCatalog)d.plugins=std::move(found);else for(auto& plugin:found){auto it=std::find_if(d.plugins.begin(),d.plugins.end(),[&](const auto& current){return SamePath(current.path,plugin.path);});if(it==d.plugins.end())d.plugins.push_back(std::move(plugin));else *it=std::move(plugin);}
    SortPlugins(d);RefreshPlugins(d);UpdatePluginStatus(d,ignored);SavePluginCatalog(d);return true;
}
void ScanPluginsPersistent(PluginData& d){wchar_t rootText[32768]{};GetWindowTextW(d.root,rootText,32768);std::filesystem::path root=rootText;std::error_code ec;if(root.empty()||!std::filesystem::exists(root,ec)){d.ctx->alert(L"Complementos de audio",L"Selecciona una carpeta de complementos válida.",false);return;}std::wstring normalized=root.lexically_normal().wstring();if(ScanPluginRoots(d,{normalized},false)){if(std::none_of(d.directories.begin(),d.directories.end(),[&](const auto& v){return SamePath(v,normalized);}))d.directories.push_back(normalized);SendMessageW(d.root,CB_RESETCONTENT,0,0);for(const auto& directory:d.directories)SendMessageW(d.root,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(directory.c_str()));SetWindowTextW(d.root,normalized.c_str());UpdatePluginStatus(d);SavePluginCatalog(d);}}
void UpdatePlugins(PluginData& d){if(d.directories.empty()){d.ctx->alert(L"Complementos de audio",L"Primero registra al menos un directorio mediante Buscar.",false);return;}ScanPluginRoots(d,d.directories,true);}
#pragma pack(push,1)
struct RawHeader{char magic[8];uint32_t version,sampleRate,channels;uint64_t frames;};
#pragma pack(pop)
bool WriteRaw(const std::wstring& path,const RawHeader& header,const std::vector<float>& samples){std::ofstream out(std::filesystem::path(path),std::ios::binary|std::ios::trunc);out.write(reinterpret_cast<const char*>(&header),sizeof(header));out.write(reinterpret_cast<const char*>(samples.data()),static_cast<std::streamsize>(samples.size()*sizeof(float)));return static_cast<bool>(out);}
bool ReadRaw(const std::wstring& path,RawHeader& header,std::vector<float>& samples){std::ifstream in(std::filesystem::path(path),std::ios::binary);in.read(reinterpret_cast<char*>(&header),sizeof(header));if(!in||memcmp(header.magic,"OHAUDRAW",8)||header.version!=1)return false;samples.resize(static_cast<size_t>(header.frames*header.channels));in.read(reinterpret_cast<char*>(samples.data()),static_cast<std::streamsize>(samples.size()*sizeof(float)));return static_cast<bool>(in);}
void ProcessPlugin(PluginData& d){int selected=ListView_GetNextItem(d.list,-1,LVNI_SELECTED);if(selected<0||static_cast<size_t>(selected)>=d.plugins.size()||!d.ctx->document||d.ctx->document->samples.empty())return;const PluginInfo plugin=d.plugins[static_cast<size_t>(selected)];if(plugin.inputs<1&&plugin.vst2){d.ctx->alert(L"Complementos de audio",L"El complemento seleccionado no tiene entrada de audio y no puede procesar una región.",false);return;}auto& doc=*d.ctx->document;const auto range=doc.hasSelection()?std::pair{doc.selStart,doc.selEnd}:std::pair<size_t,size_t>{0,doc.frames()};if(range.second<=range.first)return;d.ctx->stopPlayback();RawHeader header{{'O','H','A','U','D','R','A','W'},1,static_cast<uint32_t>(doc.sampleRate),static_cast<uint32_t>(doc.channels),range.second-range.first};std::vector<float> source(doc.samples.begin()+static_cast<ptrdiff_t>(range.first*doc.channels),doc.samples.begin()+static_cast<ptrdiff_t>(range.second*doc.channels));std::wstring input=TempPath(L"oh_vst_in_",L".raw"),output=TempPath(L"oh_vst_out_",L".raw");if(!WriteRaw(input,header,source)){d.ctx->alert(L"Complementos de audio",L"No se pudo preparar el audio para el complemento.",false);return;}ProgressState progress{d.ctx};OpenProgress(progress,L"Procesando con complemento");PumpProgress(progress,15,plugin.vst2?L"Configura el complemento y cierra su ventana para aplicar…":L"Procesando con VST3…");std::wstring mode=plugin.vst2?L"--process-vst2":L"--process-vst3";std::wstring command=QuoteArg(d.ctx->pluginWorker)+L" "+mode+L" "+QuoteArg(plugin.path)+L" "+QuoteArg(input)+L" "+QuoteArg(output);DWORD code=1;RunProcess(command,progress,code);std::vector<float> processed;RawHeader resultHeader{};bool valid=!progress.cancel&&code==0&&ReadRaw(output,resultHeader,processed)&&resultHeader.channels==header.channels&&resultHeader.frames==header.frames;DeleteFileW(input.c_str());DeleteFileW(output.c_str());if(valid){PumpProgress(progress,98,L"Actualizando el documento…");doc.snapshot();std::copy(processed.begin(),processed.end(),doc.samples.begin()+static_cast<ptrdiff_t>(range.first*doc.channels));doc.modified=true;}CloseProgress(progress);if(!progress.cancel&&!valid)d.ctx->alert(L"Complementos de audio",L"El complemento terminó con un error o produjo audio no válido. El documento original no fue modificado.",false);if(valid)d.ctx->documentChanged();}
LRESULT CALLBACK PluginProc(HWND w,UINT m,WPARAM wp,LPARAM lp){
    auto* d=reinterpret_cast<PluginData*>(GetWindowLongPtrW(w,GWLP_USERDATA));
    if(m==WM_CREATE){
        d=reinterpret_cast<PluginData*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
        SetWindowLongPtrW(w,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(d));
        d->window=w;
        CreateWindowW(L"STATIC",L"Carpeta de complementos",WS_CHILD|WS_VISIBLE,18,14,220,24,w,nullptr,d->ctx->instance,nullptr);
        d->root=CreateWindowExW(WS_EX_CLIENTEDGE,L"EDIT",L"E:\\VSTPlugins",WS_CHILD|WS_VISIBLE|WS_TABSTOP|ES_AUTOHSCROLL,18,40,650,30,w,reinterpret_cast<HMENU>(ID_PATH),d->ctx->instance,nullptr);
        CreateWindowW(L"BUTTON",L"Examinar…",WS_CHILD|WS_VISIBLE|WS_TABSTOP,682,40,104,30,w,reinterpret_cast<HMENU>(ID_BROWSE),d->ctx->instance,nullptr);
        d->scan=CreateWindowW(L"BUTTON",L"Buscar",WS_CHILD|WS_VISIBLE|WS_TABSTOP,798,40,90,30,w,reinterpret_cast<HMENU>(ID_SCAN),d->ctx->instance,nullptr);
        d->list=CreateWindowExW(WS_EX_CLIENTEDGE,WC_LISTVIEWW,L"",WS_CHILD|WS_VISIBLE|WS_TABSTOP|LVS_REPORT|LVS_SINGLESEL|LVS_SHOWSELALWAYS,18,84,870,340,w,reinterpret_cast<HMENU>(ID_LIST),d->ctx->instance,nullptr);
        ListView_SetExtendedListViewStyle(d->list,LVS_EX_FULLROWSELECT|LVS_EX_DOUBLEBUFFER|LVS_EX_LABELTIP);
        for(const auto& [name,width]:std::array<std::pair<const wchar_t*,int>,4>{{{L"Complemento",220},{L"Formato",110},{L"Fabricante",170},{L"Ruta",360}}}){
            LVCOLUMNW col{};col.mask=LVCF_TEXT|LVCF_WIDTH;col.pszText=const_cast<wchar_t*>(name);col.cx=width;ListView_InsertColumn(d->list,Header_GetItemCount(ListView_GetHeader(d->list)),&col);
        }
        d->status=CreateWindowW(L"STATIC",L"Selecciona una carpeta y pulsa Buscar.",WS_CHILD|WS_VISIBLE,18,438,600,24,w,reinterpret_cast<HMENU>(ID_STATUS),d->ctx->instance,nullptr);
        d->process=CreateWindowW(L"BUTTON",L"Abrir",WS_CHILD|WS_VISIBLE|WS_TABSTOP|BS_DEFPUSHBUTTON,788,474,110,34,w,reinterpret_cast<HMENU>(ID_PROCESS),d->ctx->instance,nullptr);
        FontChildren(w,d->ctx->font);Dark(w);EnableWindow(d->process,FALSE);return 0;
    }
    if(m==WM_COMMAND&&d){
        if(LOWORD(wp)==ID_BROWSE){auto folder=PickFolder(w);if(!folder.empty())SetWindowTextW(d->root,folder.c_str());}
        else if(LOWORD(wp)==ID_SCAN)ScanPlugins(*d);
        else if(LOWORD(wp)==ID_PROCESS)ProcessPlugin(*d);
        else if(LOWORD(wp)==IDCANCEL)DestroyWindow(w);
        return 0;
    }
    if(m==WM_NOTIFY&&d&&reinterpret_cast<NMHDR*>(lp)->idFrom==ID_LIST){
        auto* hdr=reinterpret_cast<NMHDR*>(lp);
        if(hdr->code==LVN_ITEMCHANGED){
            int selected=ListView_GetNextItem(d->list,-1,LVNI_SELECTED);
            EnableWindow(d->process,selected>=0&&d->ctx->document&&!d->ctx->document->samples.empty());
        }else if(hdr->code==NM_DBLCLK)ProcessPlugin(*d);
        return 0;
    }
    if(m==WM_SIZE&&d){
        RECT c{};GetClientRect(w,&c);
        MoveWindow(d->root,18,40,std::max(260L,c.right-258),30,TRUE);
        MoveWindow(GetDlgItem(w,ID_BROWSE),c.right-240,40,104,30,TRUE);
        MoveWindow(d->scan,c.right-124,40,106,30,TRUE);
        MoveWindow(d->list,18,84,c.right-36,std::max(180L,c.bottom-186),TRUE);
        MoveWindow(d->status,18,c.bottom-88,c.right-160,24,TRUE);
        MoveWindow(d->process,c.right-128,c.bottom-54,110,34,TRUE);
        return 0;
    }
    if(m==WM_GETMINMAXINFO){reinterpret_cast<MINMAXINFO*>(lp)->ptMinTrackSize={920,590};return 0;}
    if((m==WM_EXITSIZEMOVE||m==WM_DESTROY)&&d)d->ctx->saveGeometry(L"PluginManager",w);
    if(m==WM_CLOSE){DestroyWindow(w);return 0;}
    if(m==WM_ERASEBKGND){SetDCBrushColor(reinterpret_cast<HDC>(wp),kBg);RECT r{};GetClientRect(w,&r);FillRect(reinterpret_cast<HDC>(wp),&r,reinterpret_cast<HBRUSH>(GetStockObject(DC_BRUSH)));return 1;}
    if(auto color=CommonColors(m,wp))return color;
    return DefWindowProcW(w,m,wp,lp);
}

void ProcessPluginResponsive(PluginData& d){
    int selected=ListView_GetNextItem(d.list,-1,LVNI_SELECTED);if(selected<0||static_cast<size_t>(selected)>=d.plugins.size()||!d.ctx->document||d.ctx->document->samples.empty())return;const PluginInfo plugin=d.plugins[static_cast<size_t>(selected)];
    if(plugin.inputs<1&&plugin.vst2){d.ctx->alert(L"Complementos de audio",L"El complemento seleccionado no tiene entrada de audio y no puede procesar una región.",false);return;}
    auto& doc=*d.ctx->document;const auto range=doc.hasSelection()?std::pair{doc.selStart,doc.selEnd}:std::pair<size_t,size_t>{0,doc.frames()};if(range.second<=range.first)return;const size_t originalFrames=doc.frames();d.ctx->stopPlayback();
    RawHeader header{{'O','H','A','U','D','R','A','W'},1,static_cast<uint32_t>(doc.sampleRate),static_cast<uint32_t>(doc.channels),range.second-range.first};std::vector<float> source(doc.samples.begin()+static_cast<ptrdiff_t>(range.first*doc.channels),doc.samples.begin()+static_cast<ptrdiff_t>(range.second*doc.channels));std::wstring input=TempPath(L"oh_vst_in_",L".raw"),output=TempPath(L"oh_vst_out_",L".raw");
    if(!WriteRaw(input,header,source)){d.ctx->alert(L"Complementos de audio",L"No se pudo preparar el audio para el complemento.",false);return;}
    const std::wstring session=std::to_wstring(GetCurrentProcessId())+L"_"+std::to_wstring(GetTickCount64());HANDLE mapping=CreateFileMappingW(INVALID_HANDLE_VALUE,nullptr,PAGE_READWRITE,0,sizeof(PluginIpc::SharedBlock),PluginIpc::MappingName(session).c_str());PluginIpc::SharedBlock* shared=mapping?static_cast<PluginIpc::SharedBlock*>(MapViewOfFile(mapping,FILE_MAP_ALL_ACCESS,0,0,sizeof(PluginIpc::SharedBlock))):nullptr;HANDLE request=CreateEventW(nullptr,FALSE,FALSE,PluginIpc::RequestEventName(session).c_str()),response=CreateEventW(nullptr,FALSE,FALSE,PluginIpc::ResponseEventName(session).c_str());
    if(!mapping||!shared||!request||!response){if(shared)UnmapViewOfFile(shared);if(mapping)CloseHandle(mapping);if(request)CloseHandle(request);if(response)CloseHandle(response);DeleteFileW(input.c_str());d.ctx->alert(L"Complementos de audio",L"No se pudo iniciar el canal de preescucha del complemento.",false);return;}ZeroMemory(shared,sizeof(*shared));shared->magic=PluginIpc::kMagic;shared->version=PluginIpc::kVersion;shared->capacityFrames=PluginIpc::kCapacityFrames;shared->sampleRate=48000;shared->channels=PluginIpc::kChannels;
    std::wstring mode=plugin.vst2?L"--session-vst2":L"--session-vst3";std::wstring command=QuoteArg(d.ctx->pluginWorker)+L" "+mode+L" "+QuoteArg(plugin.path)+L" "+QuoteArg(input)+L" "+QuoteArg(output)+L" "+QuoteArg(session)+L" "+std::to_wstring(reinterpret_cast<uintptr_t>(d.ctx->owner));std::vector<wchar_t> mutableCommand(command.begin(),command.end());mutableCommand.push_back(0);STARTUPINFOW si{sizeof(si)};PROCESS_INFORMATION pi{};HANDLE job=CreateJobObjectW(nullptr,nullptr);if(job){JOBOBJECT_EXTENDED_LIMIT_INFORMATION limit{};limit.BasicLimitInformation.LimitFlags=JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;SetInformationJobObject(job,JobObjectExtendedLimitInformation,&limit,sizeof(limit));}
    bool launched=CreateProcessW(nullptr,mutableCommand.data(),nullptr,nullptr,FALSE,CREATE_NO_WINDOW|CREATE_SUSPENDED,nullptr,nullptr,&si,&pi)!=FALSE;if(launched){if(job)AssignProcessToJobObject(job,pi.hProcess);ResumeThread(pi.hThread);}ProgressState progress{d.ctx};bool progressOpen=false,previewAttached=false,editorOpened=false,cancelled=false;DWORD code=1;
    if(launched){for(;;){
        const DWORD wait=WaitForSingleObject(pi.hProcess,16);const LONG state=InterlockedCompareExchange(&shared->state,0,0);
        if(state==PluginIpc::Editing&&!editorOpened){editorOpened=true;previewAttached=d.ctx->attachPluginPreview&&d.ctx->attachPluginPreview(session);ShowWindow(d.window,SW_HIDE);EnableWindow(d.ctx->owner,TRUE);SetForegroundWindow(d.ctx->owner);}
        if(state==PluginIpc::Applying){
            if(previewAttached&&d.ctx->detachPluginPreview){d.ctx->detachPluginPreview(session);previewAttached=false;}
            if(!progressOpen){OpenProgress(progress,L"Aplicando complemento");progressOpen=true;}
            PumpProgress(progress,std::clamp<int>(InterlockedCompareExchange(&shared->progress,0,0),0,100),L"Aplicando el estado verificado…");
            if(progress.cancel){cancelled=true;if(job)TerminateJobObject(job,ERROR_CANCELLED);else TerminateProcess(pi.hProcess,ERROR_CANCELLED);}
        }else{
            MSG msg{};while(PeekMessageW(&msg,nullptr,0,0,PM_REMOVE)){
                if(msg.message==WM_QUIT){cancelled=true;PostQuitMessage(static_cast<int>(msg.wParam));if(job)TerminateJobObject(job,ERROR_CANCELLED);else TerminateProcess(pi.hProcess,ERROR_CANCELLED);break;}
                if(d.ctx->translateAccelerator&&d.ctx->translateAccelerator(msg))continue;
                TranslateMessage(&msg);DispatchMessageW(&msg);
            }
        }
        if(wait==WAIT_OBJECT_0||cancelled)break;
    }WaitForSingleObject(pi.hProcess,3000);GetExitCodeProcess(pi.hProcess,&code);}
    if(previewAttached&&d.ctx->detachPluginPreview)d.ctx->detachPluginPreview(session);if(progressOpen)CloseProgress(progress);if(launched){CloseHandle(pi.hThread);CloseHandle(pi.hProcess);}if(job)CloseHandle(job);UnmapViewOfFile(shared);CloseHandle(mapping);CloseHandle(request);CloseHandle(response);
    std::vector<float> processed;RawHeader resultHeader{};bool valid=!cancelled&&launched&&code==0&&doc.frames()==originalFrames&&ReadRaw(output,resultHeader,processed)&&resultHeader.channels==header.channels&&resultHeader.frames==header.frames;DeleteFileW(input.c_str());DeleteFileW(output.c_str());if(valid){doc.snapshot();std::copy(processed.begin(),processed.end(),doc.samples.begin()+static_cast<ptrdiff_t>(range.first*doc.channels));doc.modified=true;d.ctx->documentChanged();}else if(!cancelled&&code!=43&&code!=54)d.ctx->alert(L"Complementos de audio",L"El complemento terminó con un error o el documento cambió durante la sesión. El audio original no fue modificado.",false);if(IsWindow(d.window)){if(editorOpened)DestroyWindow(d.window);else{ShowWindow(d.window,SW_SHOW);SetForegroundWindow(d.window);}}
}
LRESULT CALLBACK PluginProcPersistent(HWND w,UINT m,WPARAM wp,LPARAM lp){
    auto* d=reinterpret_cast<PluginData*>(GetWindowLongPtrW(w,GWLP_USERDATA));
    if(m==WM_CREATE){
        d=reinterpret_cast<PluginData*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
        SetWindowLongPtrW(w,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(d));
        d->window=w;
        CreateWindowW(L"STATIC",L"Carpeta de complementos",WS_CHILD|WS_VISIBLE,18,14,220,24,w,nullptr,d->ctx->instance,nullptr);
        d->root=CreateWindowExW(WS_EX_CLIENTEDGE,L"COMBOBOX",L"",WS_CHILD|WS_VISIBLE|WS_TABSTOP|WS_VSCROLL|CBS_DROPDOWN|CBS_AUTOHSCROLL,18,40,520,260,w,reinterpret_cast<HMENU>(ID_PATH),d->ctx->instance,nullptr);
        CreateWindowW(L"BUTTON",L"Examinar…",WS_CHILD|WS_VISIBLE|WS_TABSTOP,550,40,104,30,w,reinterpret_cast<HMENU>(ID_BROWSE),d->ctx->instance,nullptr);
        d->scan=CreateWindowW(L"BUTTON",L"Buscar",WS_CHILD|WS_VISIBLE|WS_TABSTOP,666,40,90,30,w,reinterpret_cast<HMENU>(ID_SCAN),d->ctx->instance,nullptr);
        d->update=CreateWindowW(L"BUTTON",L"Actualizar",WS_CHILD|WS_VISIBLE|WS_TABSTOP,768,40,120,30,w,reinterpret_cast<HMENU>(ID_UPDATE),d->ctx->instance,nullptr);
        d->filter=CreateWindowExW(WS_EX_CLIENTEDGE,L"EDIT",L"",WS_CHILD|WS_VISIBLE|WS_TABSTOP|ES_AUTOHSCROLL,900,40,180,30,w,reinterpret_cast<HMENU>(ID_FILTER),d->ctx->instance,nullptr);
        SendMessageW(d->filter,EM_SETCUEBANNER,TRUE,reinterpret_cast<LPARAM>(L"Filtrar"));
        d->list=CreateWindowExW(WS_EX_CLIENTEDGE,WC_LISTVIEWW,L"",WS_CHILD|WS_VISIBLE|WS_TABSTOP|LVS_REPORT|LVS_SINGLESEL|LVS_SHOWSELALWAYS,18,84,870,340,w,reinterpret_cast<HMENU>(ID_LIST),d->ctx->instance,nullptr);
        ListView_SetExtendedListViewStyle(d->list,LVS_EX_FULLROWSELECT|LVS_EX_DOUBLEBUFFER|LVS_EX_LABELTIP);
        for(const auto& [name,width]:std::array<std::pair<const wchar_t*,int>,4>{{{L"Complemento",220},{L"Formato",110},{L"Fabricante",170},{L"Ruta",360}}}){
            LVCOLUMNW col{};col.mask=LVCF_TEXT|LVCF_WIDTH;col.pszText=const_cast<wchar_t*>(name);col.cx=width;ListView_InsertColumn(d->list,Header_GetItemCount(ListView_GetHeader(d->list)),&col);
        }
        d->status=CreateWindowW(L"STATIC",L"Catálogo de complementos",WS_CHILD|WS_VISIBLE,18,438,600,24,w,reinterpret_cast<HMENU>(ID_STATUS),d->ctx->instance,nullptr);
        d->process=CreateWindowW(L"BUTTON",L"Abrir",WS_CHILD|WS_VISIBLE|WS_TABSTOP|BS_DEFPUSHBUTTON,790,474,110,34,w,reinterpret_cast<HMENU>(ID_PROCESS),d->ctx->instance,nullptr);
        FontChildren(w,d->ctx->font);Dark(w);LoadPluginCatalog(*d);
        for(const auto& directory:d->directories)SendMessageW(d->root,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(directory.c_str()));
        SetWindowTextW(d->root,d->directories.empty()?L"E:\\VSTPlugins":d->directories.back().c_str());
        SetWindowTextW(d->filter,L"");
        d->filterText.clear();
        RefreshPlugins(*d);UpdatePluginStatus(*d);
        EnableWindow(d->process,FALSE);
        EnableWindow(d->update,!d->directories.empty());
        return 0;
    }
    if(m==WM_COMMAND&&d){
        switch(LOWORD(wp)){
        case ID_BROWSE:{auto folder=PickFolder(w);if(!folder.empty())SetWindowTextW(d->root,folder.c_str());}break;
        case ID_SCAN:ScanPluginsPersistent(*d);EnableWindow(d->update,!d->directories.empty());break;
        case ID_UPDATE:UpdatePlugins(*d);break;
        case ID_PROCESS:ProcessPluginResponsive(*d);break;
        case ID_FILTER:
            if(HIWORD(wp)==EN_CHANGE){
                int len=GetWindowTextLengthW(d->filter);
                std::wstring text(static_cast<size_t>(len)+1,L'\0');
                if(len>0){GetWindowTextW(d->filter,text.data(),len+1);text.resize(static_cast<size_t>(len));}
                else text.clear();
                d->filterText=std::move(text);
                RefreshPlugins(*d);
            }
            break;
        case IDCANCEL:DestroyWindow(w);break;
        }
        return 0;
    }
    if(m==WM_NOTIFY&&d&&reinterpret_cast<NMHDR*>(lp)->idFrom==ID_LIST){
        auto* hdr=reinterpret_cast<NMHDR*>(lp);
        if(hdr->code==LVN_ITEMCHANGED){
            int selected=ListView_GetNextItem(d->list,-1,LVNI_SELECTED);
            EnableWindow(d->process,selected>=0&&d->ctx->document&&!d->ctx->document->samples.empty());
        }else if(hdr->code==NM_DBLCLK)ProcessPluginResponsive(*d);
        return 0;
    }
    if(m==WM_SIZE&&d){
        RECT c{};GetClientRect(w,&c);
        const int browseW=104, scanW=90, updateW=120;
        const int filterW=std::clamp<int>(static_cast<int>((c.right-540)/2),160,260);
        const int filterX=c.right-18-filterW;
        const int updateX=filterX-10-updateW;
        const int scanX=updateX-10-scanW;
        const int browseX=scanX-10-browseW;
        const int rootW=std::max(240,browseX-10-18);
        MoveWindow(d->root,18,40,rootW,30,TRUE);
        MoveWindow(GetDlgItem(w,ID_BROWSE),browseX,40,browseW,30,TRUE);
        MoveWindow(d->scan,scanX,40,scanW,30,TRUE);
        MoveWindow(d->update,updateX,40,updateW,30,TRUE);
        MoveWindow(d->filter,filterX,40,filterW,30,TRUE);
        MoveWindow(d->list,18,84,c.right-36,std::max(180L,c.bottom-186),TRUE);
        MoveWindow(d->status,18,c.bottom-88,c.right-160,24,TRUE);
        MoveWindow(d->process,c.right-128,c.bottom-54,110,34,TRUE);
        return 0;
    }
    if(m==WM_GETMINMAXINFO){reinterpret_cast<MINMAXINFO*>(lp)->ptMinTrackSize={920,590};return 0;}
    if((m==WM_EXITSIZEMOVE||m==WM_DESTROY)&&d){d->ctx->saveGeometry(L"PluginManager",w);if(m==WM_DESTROY)SavePluginCatalog(*d);}
    if(m==WM_CLOSE){DestroyWindow(w);return 0;}
    if(m==WM_ERASEBKGND){SetDCBrushColor(reinterpret_cast<HDC>(wp),kBg);RECT r{};GetClientRect(w,&r);FillRect(reinterpret_cast<HDC>(wp),&r,reinterpret_cast<HBRUSH>(GetStockObject(DC_BRUSH)));return 1;}
    if(auto color=CommonColors(m,wp))return color;
    return DefWindowProcW(w,m,wp,lp);
}

template<typename Proc>void RegisterDialogClass(const ToolDialogsContext& c,const wchar_t* name,Proc proc){WNDCLASSEXW cls{sizeof(cls),CS_HREDRAW|CS_VREDRAW,proc,0,0,c.instance,LoadIconW(c.instance,MAKEINTRESOURCEW(IDI_APP)),LoadCursorW(nullptr,IDC_ARROW),nullptr,nullptr,name,LoadIconW(c.instance,MAKEINTRESOURCEW(IDI_APP))};RegisterClassExW(&cls);}
HWND CreateRemembered(const ToolDialogsContext& c,const wchar_t* cls,const wchar_t* title,const wchar_t* key,int width,int height,int minWidth,int minHeight,void* data,bool resizable=true){RECT owner{};GetWindowRect(c.owner,&owner);RECT r{owner.left+60,owner.top+50,owner.left+60+width,owner.top+50+height};c.loadGeometry(key,r,minWidth,minHeight);DWORD style=WS_POPUP|WS_CAPTION|WS_SYSMENU|WS_CLIPCHILDREN|(resizable?WS_THICKFRAME:0);return CreateWindowExW(WS_EX_DLGMODALFRAME,cls,title,style,r.left,r.top,r.right-r.left,r.bottom-r.top,c.owner,nullptr,c.instance,data);}
void ModalWindow(HWND window,const ToolDialogsContext& c,const wchar_t* key){EnableWindow(c.owner,FALSE);ShowWindow(window,c.geometryMaximized(key)?SW_MAXIMIZE:SW_SHOW);UpdateWindow(window);MSG msg{};while(IsWindow(window)&&GetMessageW(&msg,nullptr,0,0)>0){if(!IsDialogMessageW(window,&msg)){TranslateMessage(&msg);DispatchMessageW(&msg);}}EnableWindow(c.owner,TRUE);SetForegroundWindow(c.owner);}
void InteractiveWindow(HWND window,const ToolDialogsContext& c,const wchar_t* key){ShowWindow(window,c.geometryMaximized(key)?SW_MAXIMIZE:SW_SHOW);UpdateWindow(window);MSG msg{};while(IsWindow(window)&&GetMessageW(&msg,nullptr,0,0)>0){if(!IsDialogMessageW(window,&msg)){TranslateMessage(&msg);DispatchMessageW(&msg);}}if(IsWindow(c.owner))SetForegroundWindow(c.owner);}
}

void ShowBatchConversionDialog(const ToolDialogsContext& c){
    activeToolsContext=&c;
    RegisterDialogClass(c,L"OHBatchConversion",BatchProc);
    BatchData data{&c};
    HWND window=CreateRemembered(c,L"OHBatchConversion",L"Conversión por lotes",L"BatchConversion",kBatchDialogWidth,kBatchDialogHeight,kBatchDialogWidth,kBatchDialogHeight,&data,false);
    if(window){
        SetWindowPos(window,nullptr,0,0,kBatchDialogWidth,kBatchDialogHeight,SWP_NOMOVE|SWP_NOZORDER|SWP_NOACTIVATE);
        EnableWindow(c.owner,FALSE);
        ShowWindow(window,SW_SHOW);
        UpdateWindow(window);
        MSG msg{};
        while(IsWindow(window)&&GetMessageW(&msg,nullptr,0,0)>0){
            if(!IsDialogMessageW(window,&msg)){
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
        }
        EnableWindow(c.owner,TRUE);
        SetForegroundWindow(c.owner);
    }
    activeToolsContext=nullptr;
}
void ShowMetadataDialog(const ToolDialogsContext& c){activeToolsContext=&c;RegisterDialogClass(c,L"OHMetadataEditor",MetadataProc);MetadataData data{&c};if(c.document&&!c.document->path.empty())data.file=c.document->path;HWND window=CreateRemembered(c,L"OHMetadataEditor",L"Editar metadatos",L"MetadataEditor",770,530,770,530,&data,false);if(window){data.save=GetDlgItem(window,ID_SAVE);EnableWindow(data.save,!data.file.empty());ModalWindow(window,c,L"MetadataEditor");}activeToolsContext=nullptr;}
void ShowPluginManagerDialog(const ToolDialogsContext& c){activeToolsContext=&c;RegisterDialogClass(c,L"OHPluginManagerPersistent",PluginProcPersistent);PluginData data{&c};HWND window=CreateRemembered(c,L"OHPluginManagerPersistent",L"Complementos de audio",L"PluginManager",920,590,920,590,&data);if(window){ListView_SetBkColor(data.list,RGB(35,38,47));ListView_SetTextBkColor(data.list,RGB(35,38,47));ListView_SetTextColor(data.list,kText);SetWindowTheme(ListView_GetHeader(data.list),L"DarkMode_Explorer",nullptr);InteractiveWindow(window,c,L"PluginManager");}activeToolsContext=nullptr;}
