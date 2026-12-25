// Native PowerMix desktop. The UI never owns a physical audio stream.
#include <windows.h>
#include <commctrl.h>
#include <objbase.h>
#include "virtual_audio.hpp"
#include <algorithm>
#include <memory>
#include <string>
#include <thread>
#include <vector>
#include <exception>
#include <utility>
#include <filesystem>
#include <fstream>

namespace {
enum { ID_START=100, ID_STOP, ID_REFRESH, ID_MUTE, ID_LAN, ID_GAME, ID_CHAT, ID_MASTER, ID_MIC, ID_PREPARE };
constexpr UINT WM_ROUTE_DONE=WM_APP+1;
struct App {
    HWND combo[5]{}, status{}, start{}, stop{}, refresh{}, prepare{}, mute{}, lan{}, local{}, peer{}, level[4]{}, value[4]{};
    std::vector<pm::Endpoint> endpoints;
    pm::LocalRouteControls controls;
    std::thread worker;
    bool running=false, closing=false;
    unsigned prepare_ticks=0;
    HFONT heading{};
    HANDLE companion{}; DWORD companion_pid=0;
};
App app;
std::wstring widen(const std::string& s){
    int n=MultiByteToWideChar(CP_UTF8,0,s.data(),static_cast<int>(s.size()),nullptr,0);
    std::wstring w(n,L'\0');if(n>0)MultiByteToWideChar(CP_UTF8,0,s.data(),static_cast<int>(s.size()),w.data(),n);return w;
}
std::string text(HWND h){wchar_t b[64]{};GetWindowTextW(h,b,64);std::string s;for(wchar_t ch:std::wstring(b)){if(ch>127)return {};s.push_back(char(ch));}return s;}
HWND make(HWND p,LPCWSTR cls,LPCWSTR label,DWORD style,int x,int y,int w,int h,int id=0){
    HWND c=CreateWindowExW(0,cls,label,WS_CHILD|WS_VISIBLE|style,x,y,w,h,p,reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),GetModuleHandleW(nullptr),nullptr);
    SendMessageW(c,WM_SETFONT,reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)),TRUE);return c;
}
bool virtual_name(const pm::Endpoint& ep){return ep.name.find("PowerMix")!=std::string::npos || ep.name.find("Virtual Cable")!=std::string::npos;}
bool appropriate(const pm::Endpoint& ep,int i){
    if(ep.capture!=(i==0||i==4))return false;
    if(i<2)return !virtual_name(ep);
    if(i==2)return ep.name=="Speakers (Virtual Cable 01)"||ep.name.find("PowerMix Game")!=std::string::npos;
    if(i==3)return ep.name=="Speakers (Virtual Cable 02)"||ep.name.find("PowerMix Mic Feed")!=std::string::npos;
    return ep.name=="Microphone (Virtual Cable 02)"||ep.name.find("PowerMix Microphone")!=std::string::npos;
}
bool checked(HWND h){return SendMessageW(h,BM_GETCHECK,0,0)==BST_CHECKED;}
bool selected(pm::Endpoint (&out)[5]){
    for(int i=0;i<5;++i){
        LRESULT n=SendMessageW(app.combo[i],CB_GETCURSEL,0,0);if(n==CB_ERR)return false;
        LRESULT j=SendMessageW(app.combo[i],CB_GETITEMDATA,n,0);if(j<0||static_cast<size_t>(j)>=app.endpoints.size())return false;
        out[i]=app.endpoints[static_cast<size_t>(j)];
    }
    return true;
}
void ui_state(){
    bool idle=!app.running&&!app.closing;
    pm::Endpoint ep[5];EnableWindow(app.start,idle&&selected(ep));EnableWindow(app.stop,app.running&&!app.closing);
    EnableWindow(app.refresh,idle);EnableWindow(app.prepare,idle);EnableWindow(app.lan,idle);EnableWindow(app.local,idle&&checked(app.lan));EnableWindow(app.peer,idle&&checked(app.lan));
    for(HWND c:app.combo)EnableWindow(c,idle);
    SetWindowTextW(app.mute,app.controls.muted.load()?L"Unmute microphone":L"Mute microphone");
}
void refresh(HWND h){
    try {
        pm::Endpoint old[5];selected(old);app.endpoints=pm::endpoints();
        for(int i=0;i<5;++i){
            SendMessageW(app.combo[i],CB_RESETCONTENT,0,0);int matches=0,select=-1;
            for(size_t j=0;j<app.endpoints.size();++j){
                const auto& ep=app.endpoints[j];if(!appropriate(ep,i))continue;
                auto label=widen(ep.name);
                if(!ep.roles.empty())label+=L" ("+widen(ep.roles)+L")";
                LRESULT n=SendMessageW(app.combo[i],CB_ADDSTRING,0,reinterpret_cast<LPARAM>(label.c_str()));
                if(n<0)continue;SendMessageW(app.combo[i],CB_SETITEMDATA,n,static_cast<LPARAM>(j));++matches;
                if(ep.id==old[i].id)select=static_cast<int>(n);
            }
            if(select<0&&matches==1)select=0;
            if(select>=0)SendMessageW(app.combo[i],CB_SETCURSEL,select,0);
        }
        pm::Endpoint ep[5];SetWindowTextW(app.status,selected(ep)?L"Ready. Select virtual game and microphone devices in CS2.":L"Select physical devices and provide two virtual cable pairs; then Refresh.");
    }catch(const std::exception& e){app.endpoints.clear();for(HWND c:app.combo)SendMessageW(c,CB_RESETCONTENT,0,0);auto msg=widen(e.what());MessageBoxW(h,msg.c_str(),L"Device enumeration failed",MB_OK|MB_ICONERROR);}
    ui_state();
}
BOOL CALLBACK close_companion_window(HWND h,LPARAM pid){
    DWORD owner=0;GetWindowThreadProcessId(h,&owner);
    if(owner==static_cast<DWORD>(pid)&&IsWindowVisible(h))PostMessageW(h,WM_CLOSE,0,0);
    return TRUE;
}
void close_companion(){
    if(app.companion){
        if(WaitForSingleObject(app.companion,0)==WAIT_TIMEOUT){
            EnumWindows(close_companion_window,static_cast<LPARAM>(app.companion_pid));
        }
        CloseHandle(app.companion);app.companion=nullptr;app.companion_pid=0;
    }
}
void prepare_virtual(HWND h){
    if(app.running)return;
    if(app.companion&&WaitForSingleObject(app.companion,0)==WAIT_TIMEOUT){
        SetWindowTextW(app.status,L"Virtual Cables is already running. Approve its device UAC prompt, then Refresh.");return;
    }
    close_companion();
    wchar_t module[32768]{};
    DWORD n=GetModuleFileNameW(nullptr,module,32768);
    if(!n||n>=32768){MessageBoxW(h,L"Cannot locate installed PowerMix.",L"Dependency error",MB_OK|MB_ICONERROR);return;}
    auto exe=std::filesystem::path(module).parent_path()/L"virtual-cables"/L"virtualcables.exe";
    std::error_code ec;if(!std::filesystem::is_regular_file(exe,ec)){
        MessageBoxW(h,L"Bundled Virtual Cables is missing. Run the PowerMix installer to install the app and signed USB/IP dependency.",L"Dependency missing",MB_OK|MB_ICONWARNING);return;
    }
    if(MessageBoxW(h,L"Start the bundled Virtual Cables companion with two local cables? Approve its Windows administrator prompt to attach devices. Close any other Virtual Cables instance first.",L"Prepare virtual audio",MB_YESNO|MB_ICONQUESTION)!=IDYES)return;
    std::wstring command=L"\""+exe.wstring()+L"\" -listen 127.0.0.1:3240 -cables 2 -buffer-ms 20";
    STARTUPINFOW si{};si.cb=sizeof(si);PROCESS_INFORMATION pi{};
    if(!CreateProcessW(exe.c_str(),command.data(),nullptr,nullptr,FALSE,CREATE_NO_WINDOW,nullptr,exe.parent_path().c_str(),&si,&pi)){
        MessageBoxW(h,L"Virtual Cables could not be started.",L"Dependency error",MB_OK|MB_ICONERROR);return;
    }
    CloseHandle(pi.hThread);app.companion=pi.hProcess;app.companion_pid=pi.dwProcessId;
    app.prepare_ticks=120;
    SetWindowTextW(app.status,L"Preparing two virtual cables. Approve UAC and wait for devices, then Refresh.");
}
void start_route(HWND h){
    if(app.running||app.closing)return;
    pm::Endpoint ep[5];if(!selected(ep))return;
    if((ep[2].name.find("PowerMix")!=std::string::npos)!=(ep[3].name.find("PowerMix")!=std::string::npos)||
       (ep[2].name.find("PowerMix")!=std::string::npos)!=(ep[4].name.find("PowerMix")!=std::string::npos)){
        MessageBoxW(h,L"Use either both Virtual Cable pairs or all first-party PowerMix endpoints.",L"Invalid route",MB_OK|MB_ICONWARNING);return;
    }
    bool use_lan=checked(app.lan);pm::VoiceConfig cfg;cfg.local=text(app.local);cfg.peer=text(app.peer);cfg.seconds=0;
    if(use_lan){
        if(!pm::voice_private_ip(cfg.local)||!pm::voice_private_ip(cfg.peer)||cfg.local==cfg.peer){MessageBoxW(h,L"Enter distinct private IPv4 addresses for both PCs.",L"LAN configuration",MB_OK|MB_ICONWARNING);return;}
        if(MessageBoxW(h,L"Start microphone and unencrypted peer-to-peer voice on this trusted private LAN? No audio is sent until a peer session is established.",L"Start PowerMix LAN",MB_YESNO|MB_ICONQUESTION)!=IDYES)return;
    }
    app.prepare_ticks=0;
    app.controls.stop=false;app.controls.ready=false;app.controls.connected=false;app.running=true;ui_state();
    SetWindowTextW(app.status,L"Opening exclusive audio devices...");
    try{
        app.worker=std::thread([h,a=ep[0],b=ep[1],c=ep[2],d=ep[3],e=ep[4],cfg,use_lan]{
            std::string result;bool success=false;HRESULT hr=CoInitializeEx(nullptr,COINIT_MULTITHREADED);
            if(FAILED(hr))result="COM initialization failed.";
            else {try{result=pm::mix_session(a,b,c,d,e,use_lan?&cfg:nullptr,app.controls);success=true;}catch(const std::exception& ex){result=ex.what();}catch(...){result="Unknown audio failure.";}CoUninitialize();}
            auto p=new std::string(std::move(result));if(!PostMessageW(h,WM_ROUTE_DONE,success?1:0,reinterpret_cast<LPARAM>(p)))delete p;
        });
    }catch(const std::exception& ex){app.running=false;ui_state();MessageBoxW(h,widen(ex.what()).c_str(),L"Could not start",MB_OK|MB_ICONERROR);}
}
void levels(){
    std::atomic<unsigned>* dest[]={&app.controls.game_gain,&app.controls.chat_gain,&app.controls.master_gain,&app.controls.mic_gain};
    for(int i=0;i<4;++i){auto n=static_cast<unsigned>(SendMessageW(app.level[i],TBM_GETPOS,0,0));dest[i]->store(n);SetWindowTextW(app.value[i],(std::to_wstring(n)+L"%").c_str());}
}
void create_controls(HWND h){
    app.heading=CreateFontW(-28,0,0,0,FW_BOLD,FALSE,FALSE,FALSE,DEFAULT_CHARSET,OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,CLEARTYPE_QUALITY,DEFAULT_PITCH,L"Segoe UI");
    auto title=make(h,L"STATIC",L"PowerMix",0,24,16,620,38);if(app.heading)SendMessageW(title,WM_SETFONT,reinterpret_cast<WPARAM>(app.heading),TRUE);
    make(h,L"STATIC",L"Game audio + low-latency LAN voice",0,26,53,620,22);
    const wchar_t* labels[]={L"Physical microphone",L"Physical headphones",L"Game output (CS2)",L"Internal mic feed",L"Virtual mic (CS2)"};
    for(int i=0;i<5;++i){
        int y=91+i*34;make(h,L"STATIC",labels[i],0,24,y+4,180,22);
        app.combo[i]=make(h,L"COMBOBOX",L"",CBS_DROPDOWNLIST|WS_VSCROLL|WS_TABSTOP,205,y,443,220,200+i);
    }
    app.lan=make(h,L"BUTTON",L"Enable trusted LAN voice",BS_AUTOCHECKBOX|WS_TABSTOP,24,269,220,24,ID_LAN);
    make(h,L"STATIC",L"This PC IPv4",0,24,302,100,22);app.local=make(h,L"EDIT",L"",WS_BORDER|WS_TABSTOP|ES_AUTOHSCROLL,126,299,170,26);
    make(h,L"STATIC",L"Peer IPv4",0,330,302,100,22);app.peer=make(h,L"EDIT",L"",WS_BORDER|WS_TABSTOP|ES_AUTOHSCROLL,432,299,216,26);
    const wchar_t* names[]={L"Game",L"Chat",L"Master",L"Microphone"};
    int init[]={100,100,75,100};
    for(int i=0;i<4;++i){int y=343+i*38;make(h,L"STATIC",names[i],0,24,y+6,110,23);
        app.level[i]=make(h,TRACKBAR_CLASSW,L"",TBS_AUTOTICKS|WS_TABSTOP,132,y,440,30,ID_GAME+i);
        SendMessageW(app.level[i],TBM_SETRANGE,TRUE,MAKELPARAM(0,i==2?100:200));SendMessageW(app.level[i],TBM_SETTICFREQ,25,0);SendMessageW(app.level[i],TBM_SETPOS,TRUE,init[i]);
        app.value[i]=make(h,L"STATIC",L"",0,590,y+6,60,24);}
    app.mute=make(h,L"BUTTON",L"Mute microphone",WS_TABSTOP,24,505,150,32,ID_MUTE);
    app.refresh=make(h,L"BUTTON",L"Refresh",WS_TABSTOP,184,505,82,32,ID_REFRESH);
    app.prepare=make(h,L"BUTTON",L"Prepare virtual audio",WS_TABSTOP,276,505,144,32,ID_PREPARE);
    app.start=make(h,L"BUTTON",L"Start",WS_TABSTOP|BS_DEFPUSHBUTTON,430,505,105,32,ID_START);
    app.stop=make(h,L"BUTTON",L"Stop",WS_TABSTOP,545,505,103,32,ID_STOP);
    app.status=make(h,L"STATIC",L"",0,24,553,624,45);
    levels();refresh(h);SetTimer(h,1,250,nullptr);
}
LRESULT CALLBACK proc(HWND h,UINT m,WPARAM w,LPARAM l){
    switch(m){
        case WM_CREATE:create_controls(h);return 0;
        case WM_HSCROLL:levels();return 0;
        case WM_TIMER:if(!app.running && app.prepare_ticks){
            --app.prepare_ticks;
            if(app.prepare_ticks%4==0){
                refresh(h);
                if(SendMessageW(app.combo[2],CB_GETCURSEL,0,0)!=CB_ERR &&
                   SendMessageW(app.combo[3],CB_GETCURSEL,0,0)!=CB_ERR &&
                   SendMessageW(app.combo[4],CB_GETCURSEL,0,0)!=CB_ERR)app.prepare_ticks=0;
                else if(app.prepare_ticks)SetWindowTextW(app.status,L"Waiting for virtual devices. Approve the companion's UAC prompt.");
            }
        }
        if(app.running&&!app.closing&&!app.controls.stop.load()){
            SetWindowTextW(app.status,app.controls.ready.load()?(checked(app.lan)?(app.controls.connected.load()?L"Running: game + LAN voice":L"Running: local audio; waiting for LAN peer"):L"Running: local game and microphone"):L"Opening exclusive audio devices...");
        }return 0;
        case WM_COMMAND:
            if(app.closing)return 0;
            switch(LOWORD(w)){
                case ID_START:start_route(h);break;
                case ID_STOP:app.controls.stop=true;SetWindowTextW(app.status,L"Stopping...");break;
                case ID_REFRESH:if(!app.running)refresh(h);break;
                case ID_PREPARE:prepare_virtual(h);break;
                case ID_MUTE:app.controls.muted=!app.controls.muted.load();break;
            }ui_state();return 0;
        case WM_ROUTE_DONE:{
            std::unique_ptr<std::string> result(reinterpret_cast<std::string*>(l));if(app.worker.joinable())app.worker.join();app.running=false;
            if(app.closing){DestroyWindow(h);return 0;}
            ui_state();SetWindowTextW(app.status,w?L"Stopped. Physical devices released.":L"Audio route failed. Check devices and retry.");
            if(w&&result){
                try{
                    wchar_t path[32768]{};DWORD n=GetEnvironmentVariableW(L"LOCALAPPDATA",path,32768);
                    if(n&&n<32768){
                        auto dir=std::filesystem::path(path)/L"PowerMix";std::filesystem::create_directories(dir);
                        std::ofstream report(dir/L"last-mix-report.json",std::ios::binary|std::ios::trunc);report<<*result;
                        if(report)SetWindowTextW(app.status,L"Stopped. Report saved in %LOCALAPPDATA%\\PowerMix.");
                    }
                }catch(...){}
            }
            if(!w&&result)MessageBoxW(h,widen(*result).c_str(),L"PowerMix audio error",MB_OK|MB_ICONERROR);return 0;}
        case WM_CLOSE:if(app.running){app.closing=true;app.controls.stop=true;ui_state();SetWindowTextW(app.status,L"Stopping before closing...");}else DestroyWindow(h);return 0;
        case WM_DESTROY:KillTimer(h,1);app.controls.stop=true;if(app.worker.joinable())app.worker.join();close_companion();if(app.heading)DeleteObject(app.heading);PostQuitMessage(0);return 0;
    }return DefWindowProcW(h,m,w,l);
}
}
int WINAPI wWinMain(HINSTANCE instance,HINSTANCE,LPWSTR,int show){
    HRESULT hr=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);if(FAILED(hr))return 1;
    INITCOMMONCONTROLSEX common{sizeof(common),ICC_BAR_CLASSES};InitCommonControlsEx(&common);
    WNDCLASSW wc{};wc.lpfnWndProc=proc;wc.hInstance=instance;wc.lpszClassName=L"PowerMixDesktop";wc.hCursor=LoadCursorW(nullptr,IDC_ARROW);wc.hbrBackground=reinterpret_cast<HBRUSH>(COLOR_WINDOW+1);
    if(!RegisterClassW(&wc)){CoUninitialize();return 1;}
    RECT r{0,0,672,610};DWORD style=WS_OVERLAPPED|WS_CAPTION|WS_SYSMENU|WS_MINIMIZEBOX;AdjustWindowRect(&r,style,FALSE);
    HWND h=CreateWindowW(wc.lpszClassName,L"PowerMix 0.5.0",style,CW_USEDEFAULT,CW_USEDEFAULT,r.right-r.left,r.bottom-r.top,nullptr,nullptr,instance,nullptr);
    if(!h){CoUninitialize();return 1;}ShowWindow(h,show);UpdateWindow(h);
    MSG msg{};while(GetMessageW(&msg,nullptr,0,0)>0){if(!IsDialogMessageW(h,&msg)){TranslateMessage(&msg);DispatchMessageW(&msg);}}CoUninitialize();return static_cast<int>(msg.wParam);
}
