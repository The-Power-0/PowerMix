// Native PowerMix desktop. The UI never owns a physical audio stream.
#include <windows.h>
#include <commctrl.h>
#include <shellapi.h>
#include <objbase.h>
#include <tlhelp32.h>
#include <commdlg.h>
#include "advanced_mix.hpp"
#include "connection_health.hpp"
#include "competitive.hpp"
#include "virtual_audio.hpp"
#include "virtual_identity.hpp"
#include "room.hpp"
#include "mic_processor.hpp"
#include <array>
#include <algorithm>
#include <memory>
#include <string>
#include <string_view>
#include <thread>
#include <vector>
#include <exception>
#include <utility>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <iomanip>

namespace {
enum { ID_START=100, ID_STOP, ID_REFRESH, ID_MUTE, ID_LAN, ID_GAME, ID_CHAT, ID_MASTER, ID_MIC, ID_PREPARE, ID_REPORT, ID_ROOM_MODE, ID_NEW_ROOM, ID_GATE, ID_TONE, ID_BYPASS, ID_MONITOR, ID_CALIBRATE, ID_GATE_DB, ID_STUDIO, ID_ADVANCED, ID_BALANCE, ID_PERFORMANCE };
constexpr UINT WM_ROUTE_DONE=WM_APP+1;
struct App {
    HWND combo[2]{}, status{}, start{}, refresh{}, prepare{}, mute{}, lan{}, local{}, peer{}, room{}, room_mode{}, new_room{}, level[4]{}, value[4]{};
    std::vector<pm::Endpoint> endpoints;
    pm::LocalRouteControls controls;
    std::thread worker;
    bool running=false, closing=false, lan_enabled=false, auto_room=true;
    HWND window{}; UINT dpi=96;
    HWND advanced{},balance{},balance_value{},performance{};
    pm::CompetitiveMode perf_mode=pm::CompetitiveMode::auto_cs2;bool cs2_running=false,ui_quiet=false;unsigned timer_ms=0;
    uint64_t next_process_poll=0,next_companion_poll=0,next_health_ui=0,mix_save_due=0;std::wstring performance_text;
    pm::AdvancedMixPreferences mix_prefs;std::string active_game,active_peer;bool hotkeys_registered=false;
    HWND gate{},tone{},bypass{},monitor{},calibrate{},studio{},threshold{},threshold_value{},mic_detail{};
    unsigned cal_tick=0,raw_peak=0;bool calibrating=false;
    std::array<unsigned,30> cal_noise{},cal_speech{};
    std::wstring cal_message; unsigned message_ticks=0;
    HFONT normal{}, section{}, caption_font{};
    HBRUSH panel{}, background{}, field{};
    struct Placement { HWND h; int x,y,w,height; };
    std::vector<Placement> placements;
    std::wstring status_text,lan_text; unsigned peaks[4]{};
    unsigned prepare_ticks=0;
    HFONT heading{};
    HICON brand{}; // Shared resource, loaded once at startup.
    HANDLE companion{}, companion_input{}; bool companion_wanted=false; unsigned recovery_attempts=0;
};
App app;
std::wstring widen(const std::string& s){
    int n=MultiByteToWideChar(CP_UTF8,0,s.data(),static_cast<int>(s.size()),nullptr,0);
    std::wstring w(n,L'\0');if(n>0)MultiByteToWideChar(CP_UTF8,0,s.data(),static_cast<int>(s.size()),w.data(),n);return w;
}
std::string text(HWND h){wchar_t b[64]{};GetWindowTextW(h,b,64);std::string s;for(wchar_t ch:std::wstring(b)){if(ch>127)return {};s.push_back(char(ch));}return s;}
constexpr COLORREF bg=RGB(15,18,24), card=RGB(24,29,38), input=RGB(36,43,54), ink=RGB(239,243,249), muted=RGB(155,167,184), accent=RGB(220,31,46), green=RGB(71,209,145), border=RGB(52,62,76);
int px(int n){return MulDiv(n,static_cast<int>(app.dpi),96);}
RECT box(int x,int y,int w,int h){return {px(x),px(y),px(x+w),px(y+h)};}
void fill(HDC dc,RECT r,COLORREF c){HBRUSH b=CreateSolidBrush(c);FillRect(dc,&r,b);DeleteObject(b);}
void rounded(HDC dc,RECT r,COLORREF c,COLORREF outline,int radius=10){
    HBRUSH b=CreateSolidBrush(c);HPEN p=CreatePen(PS_SOLID,1,outline);auto ob=SelectObject(dc,b);auto op=SelectObject(dc,p);
    RoundRect(dc,r.left,r.top,r.right,r.bottom,px(radius),px(radius));SelectObject(dc,op);SelectObject(dc,ob);DeleteObject(p);DeleteObject(b);
}
void label(HDC dc,const wchar_t* txt,RECT r,HFONT font,COLORREF color,UINT flags=DT_LEFT|DT_VCENTER|DT_SINGLELINE){
    auto prev=SelectObject(dc,font);SetTextColor(dc,color);SetBkMode(dc,TRANSPARENT);DrawTextW(dc,txt,-1,&r,flags|DT_NOPREFIX|DT_END_ELLIPSIS);SelectObject(dc,prev);
}
HFONT font(int size,int weight=FW_NORMAL){return CreateFontW(-px(size),0,0,0,weight,FALSE,FALSE,FALSE,DEFAULT_CHARSET,OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,CLEARTYPE_QUALITY,DEFAULT_PITCH,L"Segoe UI");}
void fonts(){
    for(auto f:{app.heading,app.normal,app.section,app.caption_font})if(f)DeleteObject(f);
    app.heading=font(33,FW_BOLD);app.normal=font(15);app.section=font(20,FW_SEMIBOLD);app.caption_font=font(13);
}
HWND make(HWND p,LPCWSTR cls,LPCWSTR caption,DWORD style,int x,int y,int w,int h,int id=0){
    HWND c=CreateWindowExW(0,cls,caption,WS_CHILD|WS_VISIBLE|style,px(x),px(y),px(w),px(h),p,reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),GetModuleHandleW(nullptr),nullptr);
    app.placements.push_back({c,x,y,w,h});SendMessageW(c,WM_SETFONT,reinterpret_cast<WPARAM>(app.normal),TRUE);return c;
}
void status(const wchar_t* msg){if(app.status_text!=msg){app.status_text=msg;SetWindowTextW(app.status,msg);}}
std::filesystem::path data_dir(){wchar_t path[32768]{};DWORD n=GetEnvironmentVariableW(L"LOCALAPPDATA",path,32768);return n&&n<32768?std::filesystem::path(path)/L"PowerMix":std::filesystem::path{};}
void load_performance(){
    try{auto dir=data_dir();if(dir.empty())return;std::ifstream in(dir/L"competitive-settings.txt");
        std::string magic,extra;unsigned mode=0;if(in>>magic>>mode&&magic=="PMCOMP1"&&mode<=2&&!(in>>extra))app.perf_mode=static_cast<pm::CompetitiveMode>(mode);
    }catch(...){}
}
void save_performance(){
    try{auto dir=data_dir();if(dir.empty())return;std::filesystem::create_directories(dir);auto temp=dir/L"competitive.tmp",target=dir/L"competitive-settings.txt";
        std::ofstream out(temp,std::ios::trunc);out<<"PMCOMP1 "<<static_cast<unsigned>(app.perf_mode)<<'\n';out.close();if(out)MoveFileExW(temp.c_str(),target.c_str(),MOVEFILE_REPLACE_EXISTING);
    }catch(...){}
}
void update_ui_plan(HWND h){
    if(!app.performance)return;
    const HWND fg=GetForegroundWindow();
    const bool foreground=fg&&(fg==h||GetAncestor(fg,GA_ROOTOWNER)==h);
    const auto plan=pm::competitive_plan(app.perf_mode,app.cs2_running,foreground,IsIconic(h)!=FALSE,
        app.running,app.calibrating,app.prepare_ticks!=0,app.running&&!app.controls.ready.load());
    app.controls.competitive_active=plan.active;
    const bool old=app.controls.meters_enabled.load(std::memory_order_relaxed);
    if(old!=plan.meters){
        app.controls.meters_enabled.store(false,std::memory_order_relaxed);
        for(auto p:{&app.controls.game_peak,&app.controls.chat_peak,&app.controls.output_peak,&app.controls.mic_peak,&app.controls.raw_mic_peak})p->exchange(0,std::memory_order_relaxed);
        for(unsigned& peak:app.peaks)peak=0;app.raw_peak=0;
        if(plan.meters)app.controls.meters_enabled.store(true,std::memory_order_relaxed);
        else if(app.running)++app.controls.meter_suspends;
        if(!IsIconic(h))InvalidateRect(h,nullptr,FALSE);
    }
    if(app.ui_quiet!=plan.quiet){app.ui_quiet=plan.quiet;app.next_health_ui=0;
        if(plan.quiet&&app.running){app.lan_text=L"Meters paused  |  Audio engine continues";if(!IsIconic(h)){auto r=box(109,58,570,23);InvalidateRect(h,&r,FALSE);}}
    }
    if(plan.timer_ms!=app.timer_ms&&SetTimer(h,1,plan.timer_ms,nullptr)){
        app.timer_ms=plan.timer_ms;app.controls.ui_timer_ms=plan.timer_ms;
    }
    const wchar_t* caption=plan.active?(plan.quiet?L"Competitive: Quiet":L"Competitive: Active"):
        app.perf_mode==pm::CompetitiveMode::auto_cs2?L"Competitive: Auto":app.perf_mode==pm::CompetitiveMode::always?L"Competitive: On":L"Competitive: Off";
    if(app.performance_text!=caption){app.performance_text=caption;SetWindowTextW(app.performance,caption);}
}
const wchar_t* health_name(pm::AudioHealth grade){
    switch(grade){
        case pm::AudioHealth::idle:return L"Idle";
        case pm::AudioHealth::starting:return L"Starting";
        case pm::AudioHealth::recovering:return L"Recovering";
        case pm::AudioHealth::warming:return L"Measuring";
        case pm::AudioHealth::progressing:return L"Audio progressing";
        case pm::AudioHealth::delayed:return L"Progress delayed";
        case pm::AudioHealth::cadence_warning:return L"Cadence warning";
    }return L"Unknown";
}
pm::AudioHealth health_grade(){
    auto& c=app.controls;
    const auto mic=c.mic_progress_ms.load(std::memory_order_acquire),render=c.render_progress_ms.load(std::memory_order_acquire);
    return pm::audio_health(app.running,c.ready.load(),c.audio_recovering.load()||c.playback_recovering.load(),
        pm::steady_millis(),mic,render,c.render_cadence_permille.load());
}
std::wstring engine_details(){
    auto& c=app.controls;std::wostringstream out;out<<std::fixed<<std::setprecision(2);
    out<<L"Engine: "<<health_name(health_grade())<<L"\nHeadphone period: "<<c.playback_period_us.load()/1000.0<<L" ms"
       <<L"\nSubmission cadence: "<<(c.render_cadence_permille.load()?std::to_wstring(c.render_cadence_permille.load()/10.0)+L"%":L"Measuring")
       <<L"\nMicrophone / render frames: "<<c.mic_live_frames.load()<<L" / "<<c.render_live_frames.load()
       <<L"\nCapture discontinuities: "<<c.mic_live_discontinuities.load()<<L"\nRender lock misses: "<<c.render_live_lock_misses.load()
       <<L"\nHeadphone / route reopen attempts: "<<c.playback_recoveries.load()<<L" / "<<c.audio_retries.load()
       <<L"\nUI timer: "<<c.ui_timer_ms.load()<<L" ms  |  Meters: "<<(c.meters_enabled?L"Live":L"Paused")
       <<L"\nUI ticks / quiet ticks: "<<c.ui_ticks.load()<<L" / "<<c.ui_quiet_ticks.load()
       <<L"\n\nAudio progress is not measured acoustic latency or guaranteed glitch-free output.";
    return out.str();
}
// Advanced Mix persistence and process detection are UI-thread only.
pm::AdvancedMixProfile current_mix(){
    return {app.controls.game_gain.load(),app.controls.chat_gain.load(),app.controls.master_gain.load(),app.controls.duck_depth.load(),app.controls.balance.load()};
}
void remember_mix(){
    const auto p=current_mix();
    if(app.active_game.empty())app.mix_prefs.base=p;
    else if(auto it=app.mix_prefs.games.find(app.active_game);it!=app.mix_prefs.games.end())it->second=p;
    app.mix_save_due=GetTickCount64()+1000;
}
void save_advanced(){
    app.mix_save_due=0;
    try{auto dir=data_dir();if(dir.empty())return;std::filesystem::create_directories(dir);
        auto temp=dir/L"advanced-mix.tmp",target=dir/L"advanced-mix.txt";
        std::ofstream out(temp,std::ios::trunc|std::ios::binary);out<<pm::encode_advanced_mix(app.mix_prefs);
        out.close();if(out)MoveFileExW(temp.c_str(),target.c_str(),MOVEFILE_REPLACE_EXISTING);
    }catch(...){}
}
void load_advanced(){
    try{auto dir=data_dir();if(dir.empty())return;std::ifstream in(dir/L"advanced-mix.txt",std::ios::binary);
        if(!in)return;
        std::string data(16001,'\0');in.read(data.data(),static_cast<std::streamsize>(data.size()));data.resize(static_cast<size_t>(in.gcount()));
        pm::decode_advanced_mix(data,app.mix_prefs);
    }catch(...){}
}
void update_balance(){
    int b=int(SendMessageW(app.balance,TBM_GETPOS,0,0))-100;
    app.controls.balance=b;
    std::wstring caption=b==0?L"Centered":(b<0?std::wstring(L"Game +"):std::wstring(L"Voice +"))+std::to_wstring(std::abs(b));
    SetWindowTextW(app.balance_value,caption.c_str());
}
void levels();
void apply_mix(const pm::AdvancedMixProfile& p){
    SendMessageW(app.level[0],TBM_SETPOS,TRUE,p.game);
    SendMessageW(app.level[1],TBM_SETPOS,TRUE,p.chat);
    SendMessageW(app.level[2],TBM_SETPOS,TRUE,p.master);
    SendMessageW(app.balance,TBM_SETPOS,TRUE,p.balance+100);
    app.controls.duck_depth=p.duck;
    levels();update_balance();
}
std::string current_peer(){
    if(app.running)return app.active_peer;
    if(!app.lan_enabled)return {};
    return pm::mix_peer_key(app.auto_room,text(app.auto_room?app.room:app.peer));
}
unsigned saved_peer_gain(const std::string& key){
    auto it=app.mix_prefs.peers.find(key);return it==app.mix_prefs.peers.end()?100:it->second;
}
std::string ascii_executable(std::wstring_view value){
    std::string out;for(auto c:value){if(c>127)return {};out.push_back(char(c));}
    return pm::mix_executable(out);
}
void ui_state();
void poll_game(){
    const bool profiles=app.mix_prefs.automatic&&!app.mix_prefs.games.empty();
    const bool detect=app.perf_mode==pm::CompetitiveMode::auto_cs2&&app.running;
    if((!profiles&&!detect)||app.closing)return;
    HANDLE snap=CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS,0);
    if(snap==INVALID_HANDLE_VALUE)return; // Never restore on an enumeration failure.
    PROCESSENTRY32W entry{};entry.dwSize=sizeof(entry);std::set<std::string> running;
    BOOL ok=Process32FirstW(snap,&entry);DWORD error=ERROR_SUCCESS;bool cs2=false;
    if(ok){do{if(lstrcmpiW(entry.szExeFile,L"cs2.exe")==0)cs2=true;if(profiles){auto name=ascii_executable(entry.szExeFile);if(app.mix_prefs.games.contains(name))running.insert(std::move(name));}}
        while(Process32NextW(snap,&entry));error=GetLastError();}
    else error=GetLastError();
    CloseHandle(snap);if(!ok||error!=ERROR_NO_MORE_FILES)return;
    app.cs2_running=cs2;update_ui_plan(app.window);if(!profiles)return;
    auto next=pm::select_mix_game(app.mix_prefs.games,running,app.active_game);
    if(next==app.active_game)return;
    remember_mix();app.active_game=next;
    apply_mix(next.empty()?app.mix_prefs.base:app.mix_prefs.games.at(next));ui_state();
}
void enable_auto(bool on){
    if(!on&&!app.active_game.empty()){remember_mix();app.active_game.clear();apply_mix(app.mix_prefs.base);}
    app.mix_prefs.automatic=on;app.next_process_poll=0;
    if(on)poll_game();
    save_advanced();
}
constexpr int hotkey_first=1600,hotkey_count=6;
void unregister_shortcuts(HWND h){
    for(int i=0;i<hotkey_count;++i)UnregisterHotKey(h,hotkey_first+i);
    app.hotkeys_registered=false;
}
bool register_shortcuts(HWND h){
    for(int i=0;i<hotkey_count;++i)if(!RegisterHotKey(h,hotkey_first+i,MOD_CONTROL|MOD_ALT|MOD_NOREPEAT,VK_F6+i)){
        unregister_shortcuts(h);return false;
    }
    app.hotkeys_registered=true;return true;
}
void shortcut(int id){
    if(!app.hotkeys_registered||app.closing||id<hotkey_first||id>=hotkey_first+hotkey_count)return;
    const int n=id-hotkey_first;
    if(n<=1){int v=std::clamp(int(app.controls.master_gain.load())+(n==0?-5:5),0,100);SendMessageW(app.level[2],TBM_SETPOS,TRUE,v);levels();}
    else if(n<=4){int b=n==3?0:std::clamp(app.controls.balance.load()+(n==2?-10:10),-100,100);SendMessageW(app.balance,TBM_SETPOS,TRUE,b+100);update_balance();}
    else {app.controls.muted=!app.controls.muted.load();ui_state();return;}
    remember_mix();
}
std::string choose_game(HWND h){
    wchar_t path[32768]{};
    OPENFILENAMEW dlg{};dlg.lStructSize=sizeof(dlg);dlg.hwndOwner=h;dlg.lpstrFilter=L"Game executables (*.exe)\0*.exe\0\0";
    dlg.lpstrFile=path;dlg.nMaxFile=32768;dlg.Flags=OFN_FILEMUSTEXIST|OFN_PATHMUSTEXIST|OFN_NOCHANGEDIR;
    if(!GetOpenFileNameW(&dlg))return {};
    auto name=ascii_executable(std::filesystem::path(path).filename().wstring());
    if(name.empty())MessageBoxW(h,L"Use an executable with an ASCII filename containing letters, numbers, spaces, dots, hyphens or underscores.",L"Game profile",MB_OK|MB_ICONINFORMATION);
    return name;
}
std::wstring connection_details(){
    const auto& c=app.controls;
    std::wostringstream out;out<<std::fixed<<std::setprecision(2);
    out<<L"LAN: "<<(!app.running?L"Stopped":!app.lan_enabled?L"Disabled":c.connected?L"Connected":c.lan_retry_ms?L"Retrying transport":L"Waiting for peer")
       <<L"\nHello/ACK round trip: "<<(c.lan_rtt_us.load()?std::to_wstring(c.lan_rtt_us.load()/1000.0)+L" ms":L"Unavailable")
       <<L"\nArrival jitter: "<<c.lan_jitter_us.load()/1000.0<<L" ms"
       <<L"\nPlayout queue: "<<c.lan_queue_frames.load()/48.0<<L" ms (target "<<c.lan_target_packets.load()<<L" packets)"
       <<L"\nUnique received packets: "<<c.lan_received.load()<<L"\nConfirmed sequence gaps: "<<c.lan_missing.load()
       <<L"\nConcealed blocks: "<<c.lan_concealed.load()<<L"\nSend / receive queue drops: "<<c.lan_send_drops.load()<<L" / "<<c.lan_receive_drops.load()
       <<L"\nConnections / disconnects: "<<c.lan_connections.load()<<L" / "<<c.lan_disconnects.load()
       <<L"\nTransport failures: "<<c.lan_failures.load()<<L"\nAudio route reopen attempts: "<<c.audio_retries.load()
       <<L"\n\nQueue and jitter are not measured end-to-end latency.";
    return out.str();
}
void performance_menu(HWND h){
    HMENU menu=CreatePopupMenu();if(!menu)return;
    const wchar_t* modes[]={L"Off",L"Automatic when CS2 runs",L"Always during mixing"};
    for(unsigned i=0;i<3;++i)AppendMenuW(menu,MF_STRING|(static_cast<unsigned>(app.perf_mode)==i?MF_CHECKED:0),1300+i,modes[i]);
    AppendMenuW(menu,MF_SEPARATOR,0,nullptr);
    AppendMenuW(menu,MF_STRING,1310,L"Save current CS2 mixer profile");
    AppendMenuW(menu,MF_STRING|(app.mix_prefs.automatic?MF_CHECKED:0),1311,L"Auto-switch saved game mixers");
    AppendMenuW(menu,MF_STRING,1312,L"Audio engine health...");
    RECT r{};GetWindowRect(app.performance,&r);UINT cmd=TrackPopupMenu(menu,TPM_RETURNCMD|TPM_NONOTIFY|TPM_RIGHTALIGN,r.right,r.bottom,0,h,nullptr);DestroyMenu(menu);
    if(cmd>=1300&&cmd<=1302){app.perf_mode=static_cast<pm::CompetitiveMode>(cmd-1300);app.cs2_running=false;app.next_process_poll=0;
        save_performance();poll_game();}
    else if(cmd==1310){
        if(app.mix_prefs.games.size()>=16&&!app.mix_prefs.games.contains("cs2.exe")){MessageBoxW(h,L"Remove an older profile before saving CS2.",L"Game profile",MB_OK|MB_ICONINFORMATION);return;}
        app.mix_prefs.games["cs2.exe"]=current_mix();app.next_process_poll=0;save_advanced();
    }else if(cmd==1311)enable_auto(!app.mix_prefs.automatic);
    else if(cmd==1312)MessageBoxW(h,engine_details().c_str(),L"PowerMix engine health",MB_OK|MB_ICONINFORMATION);
    update_ui_plan(h);
}
void advanced_menu(HWND h){
    HMENU menu=CreatePopupMenu();if(!menu)return;
    HMENU duck=CreatePopupMenu(),peers=CreatePopupMenu(),games=CreatePopupMenu(),remove=CreatePopupMenu();
    if(!duck||!peers||!games||!remove){for(auto m:{duck,peers,games,remove,menu})if(m)DestroyMenu(m);return;}
    AppendMenuW(menu,MF_POPUP,reinterpret_cast<UINT_PTR>(duck),L"Voice ducking");
    const unsigned duck_levels[]={0,25,40,60};const wchar_t* duck_labels[]={L"Off",L"Light (25%)",L"Medium (40%)",L"Strong (60%)"};
    for(unsigned i=0;i<4;++i)AppendMenuW(duck,MF_STRING|(app.controls.duck_depth==duck_levels[i]?MF_CHECKED:0),1000+i,duck_labels[i]);
    const auto key=current_peer();const unsigned peer=saved_peer_gain(key);
    AppendMenuW(menu,MF_POPUP|(key.empty()?MF_GRAYED:0),reinterpret_cast<UINT_PTR>(peers),L"Room / peer listening volume");
    const unsigned peer_levels[]={0,25,50,75,100,125,150};
    for(unsigned i=0;i<7;++i){auto name=std::to_wstring(peer_levels[i])+L"%";AppendMenuW(peers,MF_STRING|(peer==peer_levels[i]?MF_CHECKED:0),1010+i,name.c_str());}
    AppendMenuW(menu,MF_SEPARATOR,0,nullptr);
    AppendMenuW(menu,MF_STRING|(app.mix_prefs.automatic?MF_CHECKED:0),1030,L"Auto-switch saved game mixers");
    AppendMenuW(menu,MF_STRING,1031,L"Save current mixer for CS2");
    AppendMenuW(menu,MF_STRING,1032,L"Save current mixer for another EXE...");
    std::vector<std::string> names;
    AppendMenuW(menu,MF_POPUP|(app.mix_prefs.automatic||app.mix_prefs.games.empty()?MF_GRAYED:0),reinterpret_cast<UINT_PTR>(games),L"Load saved mixer manually");
    AppendMenuW(menu,MF_POPUP|(app.mix_prefs.games.empty()?MF_GRAYED:0),reinterpret_cast<UINT_PTR>(remove),L"Remove saved game mixer");
    for(auto& [exe,p]:app.mix_prefs.games){(void)p;auto label=widen(exe);unsigned i=static_cast<unsigned>(names.size());names.push_back(exe);
        AppendMenuW(games,MF_STRING,1100+i,label.c_str());AppendMenuW(remove,MF_STRING,1200+i,label.c_str());}
    AppendMenuW(menu,MF_SEPARATOR,0,nullptr);
    AppendMenuW(menu,MF_STRING|(app.hotkeys_registered?MF_CHECKED:0),1040,L"Global keyboard shortcuts");
    AppendMenuW(menu,MF_STRING,1041,L"View shortcut keys");
    AppendMenuW(menu,MF_STRING,1042,L"Connection diagnostics...");
    RECT r{};GetWindowRect(app.advanced,&r);UINT cmd=TrackPopupMenu(menu,TPM_RETURNCMD|TPM_NONOTIFY|TPM_RIGHTALIGN,r.right,r.bottom,0,h,nullptr);DestroyMenu(menu);
    if(!cmd)return;
    if(cmd>=1000&&cmd<1004){app.controls.duck_depth=duck_levels[cmd-1000];remember_mix();}
    else if(cmd>=1010&&cmd<1017&&!key.empty()){
        if(peer_levels[cmd-1010]==100)app.mix_prefs.peers.erase(key);
        else if(app.mix_prefs.peers.size()<64||app.mix_prefs.peers.contains(key))app.mix_prefs.peers[key]=peer_levels[cmd-1010];
        else {MessageBoxW(h,L"Saved peer volume limit reached. Reset an existing peer to 100% first.",L"Peer volume",MB_OK|MB_ICONINFORMATION);return;}
        if(app.running&&key==app.active_peer)app.controls.peer_gain=saved_peer_gain(key);
    }else if(cmd==1030)enable_auto(!app.mix_prefs.automatic);
    else if(cmd==1031||cmd==1032){
        auto exe=cmd==1031?std::string("cs2.exe"):choose_game(h);
        if(exe.empty())return;
        if(app.mix_prefs.games.size()>=16&&!app.mix_prefs.games.contains(exe)){MessageBoxW(h,L"Remove an older profile before saving another.",L"Game profile",MB_OK|MB_ICONINFORMATION);return;}
        app.mix_prefs.games[exe]=current_mix();app.next_process_poll=0;
    }else if(cmd>=1100&&cmd<1100+names.size()&&!app.mix_prefs.automatic){apply_mix(app.mix_prefs.games.at(names[cmd-1100]));remember_mix();}
    else if(cmd>=1200&&cmd<1200+names.size()){
        const auto name=names[cmd-1200];if(name==app.active_game){app.active_game.clear();apply_mix(app.mix_prefs.base);}
        app.mix_prefs.games.erase(name);
    }else if(cmd==1040){
        if(app.hotkeys_registered)unregister_shortcuts(h);
        else if(!register_shortcuts(h))MessageBoxW(h,L"One or more shortcuts are already in use. No PowerMix shortcuts were registered.",L"Keyboard shortcuts",MB_OK|MB_ICONINFORMATION);
        app.mix_prefs.hotkeys=app.hotkeys_registered;
    }else if(cmd==1042){MessageBoxW(h,connection_details().c_str(),L"Connection diagnostics",MB_OK|MB_ICONINFORMATION);return;
    }else if(cmd==1041){
        MessageBoxW(h,L"Ctrl + Alt + F6 / F7: master volume down / up\nCtrl + Alt + F8 / F10: prioritize game / voice\nCtrl + Alt + F9: center balance\nCtrl + Alt + F11: toggle microphone mute\n\nEnable Global keyboard shortcuts to use these while gaming.",L"PowerMix shortcuts",MB_OK|MB_ICONINFORMATION);return;
    }
    save_advanced();ui_state();
}
void save_mic(){
    try{auto dir=data_dir();if(dir.empty())return;std::filesystem::create_directories(dir);
        std::ofstream out(dir/L"microphone-settings.txt",std::ios::trunc);
        out<<"PMMIC1 "<<app.controls.mic_gate.load()<<' '<<app.controls.mic_tone.load()<<' '<<app.controls.gate_db.load()<<' '<<app.controls.mic_gain.load()<<'\n';
    }catch(...){}
}
void load_mic(){
    try{auto dir=data_dir();if(dir.empty())return;std::ifstream in(dir/L"microphone-settings.txt");std::string magic;int gate=0,tone=0,db=0,gain=0;
        if(in>>magic>>gate>>tone>>db>>gain&&magic=="PMMIC1"&&(gate==0||gate==1)&&(tone==0||tone==1)&&db>=-65&&db<=-10&&gain>=0&&gain<=200){
            app.controls.mic_gate=gate!=0;app.controls.mic_tone=tone!=0;app.controls.gate_db=db;app.controls.mic_gain=unsigned(gain);
        }
    }catch(...){}
}
// All Studio I/O runs on the UI thread, never on an audio worker.
void save_studio(){
    try{auto dir=data_dir();if(dir.empty())return;std::filesystem::create_directories(dir);
        auto temporary=dir/L"studio.tmp", target=dir/L"studio-settings.txt";
        std::ofstream out(temporary,std::ios::trunc);
        out<<"PMSTUDIO1 "<<app.controls.game_eq.load()<<' '<<app.controls.chat_eq.load()<<' '<<app.controls.mic_eq.load()<<' '<<app.controls.peak_protection.load()<<'\n';
        out.close();if(out)MoveFileExW(temporary.c_str(),target.c_str(),MOVEFILE_REPLACE_EXISTING);
    }catch(...){}
}
void load_studio(){
    try{auto dir=data_dir();if(dir.empty())return;std::ifstream in(dir/L"studio-settings.txt");std::string magic,extra;unsigned g=0,c=0,m=0,p=0;
        if(in>>magic>>g>>c>>m>>p&&magic=="PMSTUDIO1"&&g<125&&c<125&&m<125&&p<=1&&!(in>>extra)){
            app.controls.game_eq=g;app.controls.chat_eq=c;app.controls.mic_eq=m;app.controls.peak_protection=p!=0;
        }
    }catch(...){}
}
void studio_menu(HWND h){
    HMENU menu=CreatePopupMenu();if(!menu)return;
    std::atomic<unsigned>* channels[]={&app.controls.game_eq,&app.controls.chat_eq,&app.controls.mic_eq};
    const wchar_t* names[]={L"Game EQ",L"Voice chat EQ",L"Microphone EQ"};
    const wchar_t* bands[]={L"Low / 120 Hz",L"Mid / 1 kHz",L"High / 4 kHz"};
    const wchar_t* gains[]={L"-6 dB",L"-3 dB",L"0 dB",L"+3 dB",L"+6 dB"};
    for(unsigned ch=0;ch<3;++ch){
        HMENU sub=CreatePopupMenu();if(!sub)continue;
        AppendMenuW(menu,MF_POPUP,reinterpret_cast<UINT_PTR>(sub),names[ch]);
        unsigned code=channels[ch]->load();
        AppendMenuW(sub,MF_STRING|(code==pm::studio_flat?MF_CHECKED:0),800+ch,L"Flat / bypass");
        for(unsigned band=0;band<3;++band){
            HMENU values=CreatePopupMenu();if(!values)continue;
            AppendMenuW(sub,MF_POPUP,reinterpret_cast<UINT_PTR>(values),bands[band]);
            for(unsigned i=0;i<5;++i)AppendMenuW(values,MF_STRING|(pm::studio_band(code,band)==int(i)-2?MF_CHECKED:0),900+ch*15+band*5+i,gains[i]);
        }
    }
    AppendMenuW(menu,MF_SEPARATOR,0,nullptr);
    AppendMenuW(menu,MF_STRING|(app.controls.peak_protection?MF_CHECKED:0),810,L"Game/chat peak protection");
    AppendMenuW(menu,MF_SEPARATOR,0,nullptr);
    HMENU presets=CreatePopupMenu();
    if(presets){AppendMenuW(menu,MF_POPUP,reinterpret_cast<UINT_PTR>(presets),L"Apply profile");
        AppendMenuW(presets,MF_STRING,820,L"Original / all bypassed");
        AppendMenuW(presets,MF_STRING,821,L"Competitive FPS");
        AppendMenuW(presets,MF_STRING,822,L"Voice clarity");
        AppendMenuW(presets,MF_STRING,823,L"Cinematic");
    }
    RECT r{};GetWindowRect(app.studio,&r);UINT cmd=TrackPopupMenu(menu,TPM_RETURNCMD|TPM_NONOTIFY|TPM_RIGHTALIGN,r.right,r.bottom,0,h,nullptr);DestroyMenu(menu);
    if(!cmd)return;
    if(cmd>=900&&cmd<945){unsigned n=cmd-900,ch=n/15,band=(n%15)/5;unsigned code=channels[ch]->load();
        int v[]={pm::studio_band(code,0),pm::studio_band(code,1),pm::studio_band(code,2)};v[band]=int(n%5)-2;*channels[ch]=pm::studio_code(v[0],v[1],v[2]);
    }else if(cmd>=800&&cmd<803)*channels[cmd-800]=pm::studio_flat;
    else if(cmd==810)app.controls.peak_protection=!app.controls.peak_protection.load();
    else if(cmd>=820&&cmd<=823){
        unsigned g=pm::studio_flat,c=pm::studio_flat,m=pm::studio_flat;
        if(cmd==821){g=pm::studio_code(-1,0,1);c=pm::studio_code(-1,1,1);}
        if(cmd==822){c=pm::studio_code(-1,1,1);m=pm::studio_code(-1,1,0);}
        if(cmd==823){g=pm::studio_code(1,-1,1);}
        app.controls.game_eq=g;app.controls.chat_eq=c;app.controls.mic_eq=m;app.controls.peak_protection=cmd!=820;
    }
    save_studio();
}
void open_reports(HWND h){try{auto dir=data_dir();if(dir.empty())return;std::filesystem::create_directories(dir);if(reinterpret_cast<INT_PTR>(ShellExecuteW(h,L"open",dir.c_str(),nullptr,nullptr,SW_SHOWNORMAL))<=32)status(L"Could not open report folder.");}catch(...){status(L"Could not open report folder.");}}
bool virtual_name(const pm::Endpoint& ep){return pm::cable_role(ep)!=pm::CableRole::none || ep.name.find("PowerMix")!=std::string::npos || ep.name.find("Virtual Cable")!=std::string::npos;}
bool appropriate(const pm::Endpoint& ep,int i){
    if(ep.capture!=(i==0||i==4))return false;
    if(i<2)return !virtual_name(ep);
    if(i==2)return pm::cable_role(ep)==pm::CableRole::game;
    if(i==3)return pm::cable_role(ep)==pm::CableRole::feed;
    return pm::cable_role(ep)==pm::CableRole::microphone;
}
bool checked(HWND){return app.lan_enabled;}
bool physical(int i,pm::Endpoint& out){
    LRESULT n=SendMessageW(app.combo[i],CB_GETCURSEL,0,0);if(n==CB_ERR)return false;
    LRESULT j=SendMessageW(app.combo[i],CB_GETITEMDATA,n,0);if(j<0||static_cast<size_t>(j)>=app.endpoints.size())return false;
    out=app.endpoints[static_cast<size_t>(j)];return appropriate(out,i);
}
int virtual_count(){
    int count=0;for(int i=2;i<5;++i){int n=0;for(const auto& ep:app.endpoints)if(appropriate(ep,i))++n;if(n==1)++count;}return count;
}
bool selected(pm::Endpoint (&out)[5]){
    if(!physical(0,out[0])||!physical(1,out[1]))return false;
    for(int i=2;i<5;++i){int n=0;for(const auto& ep:app.endpoints)if(appropriate(ep,i)){out[i]=ep;++n;}if(n!=1)return false;}return true;
}
void ui_state(){
    bool idle=!app.running&&!app.closing;pm::Endpoint ep[5];bool ready=selected(ep);
    EnableWindow(app.start,app.running?(!app.closing&&!app.controls.stop.load()):idle&&ready);
    SetWindowTextW(app.start,app.running?(app.controls.stop.load()?L"Stopping...":L"Stop mixing"):L"Start mixing");
    EnableWindow(app.refresh,idle);EnableWindow(app.prepare,idle&&(app.companion||virtual_count()!=3));
    SetWindowTextW(app.prepare,app.companion?L"Stop virtual audio":L"Start virtual audio");EnableWindow(app.lan,idle);
    EnableWindow(app.local,idle&&app.lan_enabled&&!app.auto_room);EnableWindow(app.peer,idle&&app.lan_enabled&&!app.auto_room);
    ShowWindow(app.local,app.auto_room?SW_HIDE:SW_SHOW);ShowWindow(app.peer,app.auto_room?SW_HIDE:SW_SHOW);
    ShowWindow(app.room,app.auto_room?SW_SHOW:SW_HIDE);ShowWindow(app.new_room,app.auto_room?SW_SHOW:SW_HIDE);
    EnableWindow(app.room,idle&&app.lan_enabled);EnableWindow(app.new_room,idle&&app.lan_enabled);
    EnableWindow(app.room_mode,idle&&app.lan_enabled);
    SetWindowTextW(app.room_mode,app.auto_room?L"Auto room":L"Manual IP");
    for(HWND c:app.combo)EnableWindow(c,idle);
    SetWindowTextW(app.mute,app.controls.muted.load()?L"Unmute mic":L"Mute mic");
    SetWindowTextW(app.lan,app.lan_enabled?L"LAN voice  |  Enabled":L"LAN voice  |  Off");
    SetWindowTextW(app.gate,app.controls.mic_gate?L"Gate: On":L"Gate: Off");
    SetWindowTextW(app.tone,app.controls.mic_tone?L"Voice tone: On":L"Voice tone: Off");
    SetWindowTextW(app.bypass,app.controls.mic_bypass?L"Raw mic":L"Processed mic");
    SetWindowTextW(app.monitor,app.controls.mic_monitor?L"Monitor: On":L"Monitor: Off");
    const auto mix_title=app.active_game.empty()?std::wstring(L"Advanced"):L"Mix: "+widen(app.active_game);
    SetWindowTextW(app.advanced,mix_title.c_str());
    SetWindowTextW(app.studio,(app.controls.game_eq!=pm::studio_flat||app.controls.chat_eq!=pm::studio_flat||app.controls.mic_eq!=pm::studio_flat||app.controls.peak_protection)?L"Studio *":L"Studio");
    EnableWindow(app.monitor,app.running&&app.controls.ready&&!app.closing);
    EnableWindow(app.calibrate,app.running&&app.controls.ready&&!app.closing&&!app.controls.muted);
    SetWindowTextW(app.calibrate,app.calibrating?L"Cancel":L"Auto calibrate");
    update_ui_plan(app.window);InvalidateRect(app.window,nullptr,FALSE);
}
void refresh(HWND h){
    try {
        pm::Endpoint old[2];for(int i=0;i<2;++i)physical(i,old[i]);app.endpoints=pm::endpoints();
        for(int i=0;i<2;++i){
            SendMessageW(app.combo[i],CB_RESETCONTENT,0,0);int matches=0,select=-1;
            for(size_t j=0;j<app.endpoints.size();++j){
                const auto& ep=app.endpoints[j];if(!appropriate(ep,i))continue;
                auto caption=widen(ep.name);
                LRESULT n=SendMessageW(app.combo[i],CB_ADDSTRING,0,reinterpret_cast<LPARAM>(caption.c_str()));
                if(n<0)continue;SendMessageW(app.combo[i],CB_SETITEMDATA,n,static_cast<LPARAM>(j));++matches;
                if(ep.id==old[i].id)select=static_cast<int>(n);
            }
            if(select<0&&matches==1)select=0;
            if(select>=0)SendMessageW(app.combo[i],CB_SETCURSEL,select,0);
        }
        pm::Endpoint ep[5];status(selected(ep)?L"Ready to mix. Set the CS2 audio devices shown above.":virtual_count()==3?L"Choose your microphone and headphones.":L"Prepare virtual audio to finish setup.");
    }catch(const std::exception& e){app.endpoints.clear();for(HWND c:app.combo)SendMessageW(c,CB_RESETCONTENT,0,0);status(L"Device enumeration failed. Refresh to retry.");MessageBoxW(h,widen(e.what()).c_str(),L"Device enumeration failed",MB_OK|MB_ICONERROR);}
    ui_state();
}
void close_companion(){
    if(app.companion_input){CloseHandle(app.companion_input);app.companion_input=nullptr;}
    if(app.companion){
        // Closing the private pipe signals graceful shutdown; also works if PowerMix crashes.
        if(WaitForSingleObject(app.companion,5000)==WAIT_TIMEOUT){
            TerminateProcess(app.companion,1);WaitForSingleObject(app.companion,1000);
        }
        CloseHandle(app.companion);app.companion=nullptr;
    }
    app.prepare_ticks=0;
}
void prepare_virtual(HWND h,bool automatic=false){
    if(app.running||app.closing)return;
    if(app.companion){if(!automatic){app.companion_wanted=false;close_companion();refresh(h);status(L"Virtual audio stopped.");}return;}
    if(virtual_count()==3&&!automatic){status(L"External virtual audio is already available; not taking ownership.");return;}
    if(virtual_count()==3&&app.recovery_attempts==0){status(L"Existing virtual audio detected; not starting another instance.");return;}
    wchar_t module[32768]{};
    DWORD n=GetModuleFileNameW(nullptr,module,32768);
    if(!n||n>=32768){status(L"Cannot locate installed PowerMix.");return;}
    auto exe=std::filesystem::path(module).parent_path()/L"virtual-cables"/L"virtualcables.exe";
    std::error_code ec;if(!std::filesystem::is_regular_file(exe,ec)){status(L"Virtual audio companion missing. Run PowerMix Setup.");return;}
    SECURITY_ATTRIBUTES sa{sizeof(sa),nullptr,TRUE};HANDLE read=nullptr,write=nullptr;
    if(!CreatePipe(&read,&write,&sa,0)){status(L"Could not create virtual audio control channel.");return;}
    if(!SetHandleInformation(write,HANDLE_FLAG_INHERIT,0)){CloseHandle(read);CloseHandle(write);status(L"Could not secure virtual audio channel.");return;}
    HANDLE output=CreateFileW(L"NUL",GENERIC_WRITE,FILE_SHARE_READ|FILE_SHARE_WRITE,&sa,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
    if(output==INVALID_HANDLE_VALUE){CloseHandle(read);CloseHandle(write);status(L"Could not open virtual audio output channel.");return;}
    std::wstring command=L"\""+exe.wstring()+L"\" -managed -listen 127.0.0.1:3240 -cables 2 -buffer-ms 20";
    // Only these two handles may be inherited; the writer remains solely in PowerMix.
    SIZE_T bytes=0;InitializeProcThreadAttributeList(nullptr,1,0,&bytes);
    std::vector<unsigned char> list(bytes);
    auto attrs=reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(list.data());
    bool init=bytes&&InitializeProcThreadAttributeList(attrs,1,0,&bytes);
    HANDLE handles[]={read,output};
    bool valid=init&&UpdateProcThreadAttribute(attrs,0,PROC_THREAD_ATTRIBUTE_HANDLE_LIST,handles,sizeof(handles),nullptr,nullptr);
    STARTUPINFOEXW si{};si.StartupInfo.cb=sizeof(si);si.StartupInfo.dwFlags=STARTF_USESTDHANDLES|STARTF_USESHOWWINDOW;
    si.StartupInfo.wShowWindow=SW_HIDE;si.StartupInfo.hStdInput=read;si.StartupInfo.hStdOutput=output;si.StartupInfo.hStdError=output;si.lpAttributeList=attrs;
    PROCESS_INFORMATION pi{};
    bool launched=valid&&CreateProcessW(exe.c_str(),command.data(),nullptr,nullptr,TRUE,CREATE_NO_WINDOW|EXTENDED_STARTUPINFO_PRESENT,nullptr,exe.parent_path().c_str(),&si.StartupInfo,&pi);
    if(init)DeleteProcThreadAttributeList(attrs);CloseHandle(read);CloseHandle(output);
    if(!launched){CloseHandle(write);status(L"Virtual audio could not be started.");return;}
    CloseHandle(pi.hThread);app.companion=pi.hProcess;app.companion_input=write;app.companion_wanted=true;
    if(!automatic)app.recovery_attempts=0;
    app.prepare_ticks=900;
    status(L"Starting virtual audio. Approve Windows administrator prompt.");
    ui_state();
}
void start_route(HWND h){
    if(app.running||app.closing)return;
    pm::Endpoint ep[5];if(!selected(ep))return;
    for(int i=0;i<5;++i)if(!appropriate(ep[i],i)){
        MessageBoxW(h,L"Select the two Virtual Cable pairs and physical endpoints.",L"Invalid route",MB_OK|MB_ICONWARNING);return;
    }
    bool use_lan=checked(app.lan);pm::VoiceConfig cfg;cfg.local=text(app.local);cfg.peer=text(app.peer);cfg.seconds=0;
    if(use_lan){
        if(app.auto_room){
            cfg.room=pm::normalize_room(text(app.room));
            if(cfg.room.empty()){MessageBoxW(h,L"Enter a room name/code (1–16 letters, digits or hyphens).",L"LAN configuration",MB_OK|MB_ICONWARNING);return;}
            SetWindowTextW(app.room,widen(cfg.room).c_str());
        }else if(!pm::voice_private_ip(cfg.local)||!pm::voice_private_ip(cfg.peer)||cfg.local==cfg.peer){MessageBoxW(h,L"Enter distinct private IPv4 addresses for both PCs.",L"LAN configuration",MB_OK|MB_ICONWARNING);return;}
        auto confirm=app.auto_room?L"Automatically connect to one other PowerMix PC using this room code? Voice is unencrypted; room codes are not authentication. Use only on a trusted private LAN.":L"Start microphone and unencrypted peer-to-peer voice on this trusted private LAN? No audio is sent until a peer session is established.";
        if(MessageBoxW(h,confirm,L"Start PowerMix LAN",MB_YESNO|MB_ICONQUESTION)!=IDYES)return;
    }
    app.active_peer=use_lan?pm::mix_peer_key(app.auto_room,app.auto_room?cfg.room:cfg.peer):std::string{};
    app.controls.peer_gain=saved_peer_gain(app.active_peer);
    app.controls.ui_ticks=0;app.controls.ui_quiet_ticks=0;app.controls.meter_suspends=0;app.next_process_poll=0;app.next_health_ui=0;
    app.controls.locked_room_ip=0;app.controls.audio_retries=0;app.controls.audio_recovering=false;
    app.controls.lan_retry_ms=app.controls.lan_failures=app.controls.lan_jitter_us=app.controls.lan_rtt_us=app.controls.lan_queue_frames=app.controls.lan_target_packets=0;
    app.controls.lan_connections=app.controls.lan_disconnects=app.controls.lan_received=app.controls.lan_missing=app.controls.lan_concealed=app.controls.lan_send_drops=app.controls.lan_receive_drops=0;
    app.prepare_ticks=0;
    for(auto p:{&app.controls.game_peak,&app.controls.chat_peak,&app.controls.output_peak,&app.controls.mic_peak})p->store(0);app.controls.raw_mic_peak=0;app.controls.gate_open=false;app.controls.mic_monitor=false;app.controls.stop=false;app.controls.room_status=0;app.controls.ready=false;app.controls.connected=false;app.running=true;ui_state();
    status(L"Opening exclusive audio devices...");
    try{
        app.worker=std::thread([h,a=ep[0],b=ep[1],c=ep[2],d=ep[3],e=ep[4],cfg,use_lan]{
            std::string result;bool success=false;HRESULT hr=CoInitializeEx(nullptr,COINIT_MULTITHREADED);
            if(FAILED(hr))result="COM initialization failed.";
            else {
                // Reopen the exact same endpoints with the previously approved peer.
                for(unsigned attempt=0;attempt<=3;++attempt){
                    if(app.controls.stop){result="{\"stopped_during_recovery\":true}";success=true;break;}
                    try{result=pm::mix_session(a,b,c,d,e,use_lan?&cfg:nullptr,app.controls);success=true;break;}
                    catch(const std::exception& ex){
                        result=ex.what();
                        if(!pm::retryable_audio_error(result)||app.controls.stop||attempt==3)break;
                        app.controls.audio_recovering=true;app.controls.audio_retries=attempt+1;
                        for(unsigned i=0;i<(20u<<attempt)&&!app.controls.stop;++i)std::this_thread::sleep_for(std::chrono::milliseconds(50));
                    }catch(...){result="Unknown audio failure.";break;}
                }
                app.controls.audio_recovering=false;CoUninitialize();
            }
            auto p=new std::string(std::move(result));if(!PostMessageW(h,WM_ROUTE_DONE,success?1:0,reinterpret_cast<LPARAM>(p)))delete p;
        });
    }catch(const std::exception& ex){app.running=false;ui_state();MessageBoxW(h,widen(ex.what()).c_str(),L"Could not start",MB_OK|MB_ICONERROR);}
}
void levels(){
    std::atomic<unsigned>* dest[]={&app.controls.game_gain,&app.controls.chat_gain,&app.controls.master_gain,&app.controls.mic_gain};
    for(int i=0;i<4;++i){auto n=static_cast<unsigned>(SendMessageW(app.level[i],TBM_GETPOS,0,0));dest[i]->store(n);SetWindowTextW(app.value[i],(std::to_wstring(n)+L"%").c_str());}
}
void update_threshold(){
    const int db=int(SendMessageW(app.threshold,TBM_GETPOS,0,0))-75;
    app.controls.gate_db=db;
    SetWindowTextW(app.threshold_value,(std::to_wstring(db)+L" dB").c_str());
}
void create_controls(HWND h){
    app.window=h;app.dpi=GetDpiForWindow(h);fonts();app.panel=CreateSolidBrush(card);app.background=CreateSolidBrush(bg);app.field=CreateSolidBrush(input);
    for(int i=0;i<2;++i){
        app.combo[i]=make(h,L"COMBOBOX",L"",CBS_DROPDOWNLIST|CBS_OWNERDRAWFIXED|CBS_HASSTRINGS|WS_VSCROLL|WS_TABSTOP,44,184+i*65,378,200,200+i);
        SendMessageW(app.combo[i],CB_SETITEMHEIGHT,static_cast<WPARAM>(-1),px(32));SendMessageW(app.combo[i],CB_SETITEMHEIGHT,0,px(29));
    }
    app.prepare=make(h,L"BUTTON",L"Prepare virtual audio",BS_OWNERDRAW|WS_TABSTOP,44,350,234,35,ID_PREPARE);
    app.refresh=make(h,L"BUTTON",L"Refresh devices",BS_OWNERDRAW|WS_TABSTOP,290,350,132,35,ID_REFRESH);
    app.lan=make(h,L"BUTTON",L"LAN voice  |  Off",BS_OWNERDRAW|WS_TABSTOP,44,410,240,36,ID_LAN);
    app.room_mode=make(h,L"BUTTON",L"Auto room",BS_OWNERDRAW|WS_TABSTOP,294,410,128,36,ID_ROOM_MODE);
    app.room=make(h,L"EDIT",L"HOME",WS_BORDER|WS_TABSTOP|ES_AUTOHSCROLL|ES_UPPERCASE,44,479,232,32);
    SendMessageW(app.room,EM_SETLIMITTEXT,16,0);
    app.new_room=make(h,L"BUTTON",L"New code",BS_OWNERDRAW|WS_TABSTOP,286,479,136,32,ID_NEW_ROOM);
    app.local=make(h,L"EDIT",L"",WS_BORDER|WS_TABSTOP|ES_AUTOHSCROLL,44,479,180,32);
    app.peer=make(h,L"EDIT",L"",WS_BORDER|WS_TABSTOP|ES_AUTOHSCROLL,242,479,180,32);
    SendMessageW(app.local,EM_SETLIMITTEXT,15,0);SendMessageW(app.peer,EM_SETLIMITTEXT,15,0);
    load_mic();load_studio();load_advanced();load_performance();auto& initial=app.mix_prefs.base;int init[]={int(initial.game),int(initial.chat),int(initial.master),int(app.controls.mic_gain.load())};
    for(int i=0;i<4;++i){int y=155+i*92;
        app.level[i]=make(h,TRACKBAR_CLASSW,L"",TBS_NOTICKS|WS_TABSTOP,478,y+38,376,35,ID_GAME+i);
        SendMessageW(app.level[i],TBM_SETRANGE,TRUE,MAKELPARAM(0,i==2?100:200));SendMessageW(app.level[i],TBM_SETPOS,TRUE,init[i]);
        app.value[i]=make(h,L"STATIC",L"",SS_RIGHT,780,y,74,24);
    }
    app.performance=make(h,L"BUTTON",L"Competitive: Auto",BS_OWNERDRAW|WS_TABSTOP,690,63,186,25,ID_PERFORMANCE);
    app.advanced=make(h,L"BUTTON",L"Advanced",BS_OWNERDRAW|WS_TABSTOP,678,108,176,32,ID_ADVANCED);
    app.balance=make(h,TRACKBAR_CLASSW,L"",TBS_NOTICKS|WS_TABSTOP,548,511,200,30,ID_BALANCE);
    SendMessageW(app.balance,TBM_SETRANGE,TRUE,MAKELPARAM(0,200));
    app.balance_value=make(h,L"STATIC",L"",SS_RIGHT,750,511,104,30);
    app.controls.duck_depth=initial.duck;
    SendMessageW(app.balance,TBM_SETPOS,TRUE,initial.balance+100);
    app.gate=make(h,L"BUTTON",L"Gate: On",BS_OWNERDRAW|WS_TABSTOP,44,612,115,32,ID_GATE);
    app.tone=make(h,L"BUTTON",L"Voice tone: Off",BS_OWNERDRAW|WS_TABSTOP,167,612,142,32,ID_TONE);
    app.bypass=make(h,L"BUTTON",L"Processed mic",BS_OWNERDRAW|WS_TABSTOP,317,612,140,32,ID_BYPASS);
    app.monitor=make(h,L"BUTTON",L"Monitor: Off",BS_OWNERDRAW|WS_TABSTOP,465,612,133,32,ID_MONITOR);
    app.studio=make(h,L"BUTTON",L"Studio",BS_OWNERDRAW|WS_TABSTOP,606,612,92,32,ID_STUDIO);
    app.calibrate=make(h,L"BUTTON",L"Auto calibrate",BS_OWNERDRAW|WS_TABSTOP,706,612,148,32,ID_CALIBRATE);
    app.threshold=make(h,TRACKBAR_CLASSW,L"",TBS_NOTICKS|WS_TABSTOP,176,651,230,30,ID_GATE_DB);
    SendMessageW(app.threshold,TBM_SETRANGE,TRUE,MAKELPARAM(10,65));
    SendMessageW(app.threshold,TBM_SETPOS,TRUE,75+app.controls.gate_db.load());
    app.threshold_value=make(h,L"STATIC",L"",SS_RIGHT,408,651,66,30);
    app.mic_detail=make(h,L"STATIC",L"Start mixing to calibrate.",SS_LEFT|SS_NOPREFIX,492,651,362,40);
    update_threshold();
    app.status=make(h,L"STATIC",L"",SS_LEFT|SS_NOPREFIX,24,726,457,44);
    app.mute=make(h,L"BUTTON",L"Mute mic",BS_OWNERDRAW|WS_TABSTOP,614,726,120,42,ID_MUTE);
    make(h,L"BUTTON",L"Reports",BS_OWNERDRAW|WS_TABSTOP,490,726,112,42,ID_REPORT);
    app.start=make(h,L"BUTTON",L"Start mixing",BS_OWNERDRAW|WS_TABSTOP,746,726,130,42,ID_START);
    levels();update_balance();refresh(h);
    if(app.mix_prefs.hotkeys&&!register_shortcuts(h)){app.mix_prefs.hotkeys=false;save_advanced();status(L"Keyboard shortcuts unavailable; enable again from Advanced.");}
    if(app.mix_prefs.automatic)poll_game();update_ui_plan(h);
}
void draw_meter(HDC dc,RECT track,unsigned peak){
    fill(dc,track,input);track.right=track.left+MulDiv(track.right-track.left,static_cast<int>(peak),1000);fill(dc,track,peak>=950?accent:green);
}
bool contains_rect(RECT outer,RECT inner){return outer.left<=inner.left&&outer.right>=inner.right&&outer.top<=inner.top&&outer.bottom>=inner.bottom;}
void paint(HWND h){
    PAINTSTRUCT ps{};HDC dc=BeginPaint(h,&ps);
    for(int i=0;i<5;++i){auto r=i==4?box(492,692,362,5):box(478,184+i*92,376,6);
        if(contains_rect(r,ps.rcPaint)){draw_meter(dc,r,i==4?app.raw_peak:app.peaks[i]);EndPaint(h,&ps);return;}}
    RECT client{};GetClientRect(h,&client);fill(dc,client,bg);
    if(app.brand)DrawIconEx(dc,px(24),px(8),app.brand,px(76),px(76),0,nullptr,DI_NORMAL);
    label(dc,L"PowerMix",box(108,12,500,45),app.heading,ink);
    label(dc,app.lan_text.empty()?L"Game audio  /  LAN voice  /  Audio Studio":app.lan_text.c_str(),box(109,58,570,23),app.normal,muted);
    pm::Endpoint ep[5];bool ready=selected(ep);
    const wchar_t* state=app.running?(app.controls.stop.load()?L"Stopping":app.controls.audio_recovering.load()&&!app.controls.ready.load()?L"Reopening audio":!app.controls.ready.load()?L"Starting":app.controls.playback_recovering.load()?L"Recovering audio":app.lan_enabled?(app.controls.connected.load()?L"LAN connected":L"Waiting for peer"):L"Mixing"):ready?L"Ready":L"Setup required";
    COLORREF state_color=app.running&&app.controls.ready.load()?green:ready?green:RGB(241,177,83);
    auto pill=box(690,27,186,34);rounded(dc,pill,card,border,16);fill(dc,box(703,40,8,8),state_color);
    label(dc,state,box(718,28,151,32),app.normal,state_color);
    rounded(dc,box(24,94,416,462),card,border,14);rounded(dc,box(456,94,420,462),card,border,14);
    label(dc,L"Devices",box(44,110,370,29),app.section,ink);
    label(dc,L"Microphone",box(44,156,370,25),app.normal,muted);
    label(dc,L"Headphones",box(44,221,370,25),app.normal,muted);
    fill(dc,box(44,293,378,1),border);
    bool cable=virtual_count()==3;
    label(dc,cable?L"Virtual audio  /  Ready":app.prepare_ticks?L"Virtual audio  /  Preparing":L"Virtual audio  /  Setup required",box(44,300,378,24),app.normal,cable?green:ink);
    bool branded=true;for(auto role:pm::cable_roles){auto p=pm::unique_cable(app.endpoints,role);if(!p||!pm::branded_endpoint(*p))branded=false;}
    label(dc,branded?L"CS2: PowerMix Headphones / Microphone":L"CS2: Cable 01 output / Cable 02 microphone",box(44,326,378,20),app.caption_font,muted);
    fill(dc,box(44,397,378,1),border);
    if(app.auto_room)label(dc,L"Room code  /  same on both PCs",box(44,453,378,23),app.caption_font,muted);
    else {label(dc,L"This PC IPv4",box(44,453,180,23),app.caption_font,muted);label(dc,L"Peer IPv4",box(242,453,180,23),app.caption_font,muted);}
    label(dc,app.auto_room?L"Automatic two-PC pairing on trusted LAN":L"Trusted private network only",box(44,520,378,21),app.caption_font,muted);
    label(dc,L"Mixer",box(478,110,180,29),app.section,ink);
    const wchar_t* names[]={L"Game",L"Voice chat",L"Master output",L"Microphone"};
    for(int i=0;i<4;++i){int y=155+i*92;
        label(dc,names[i],box(478,y,285,24),app.normal,ink);
        draw_meter(dc,box(478,y+29,376,6),app.peaks[i]);
    }
    label(dc,L"Balance",box(478,511,68,30),app.caption_font,muted);
    rounded(dc,box(24,568,852,144),card,border,14);
    label(dc,L"Microphone clarity",box(44,578,310,27),app.section,ink);
    label(dc,L"Threshold",box(44,651,128,30),app.normal,muted);
    draw_meter(dc,box(492,692,362,5),app.raw_peak);
    EndPaint(h,&ps);
}
void draw_item(const DRAWITEMSTRUCT& d){
    HDC dc=d.hDC;RECT r=d.rcItem;
    const bool disabled=(d.itemState&ODS_DISABLED)!=0, focus=(d.itemState&ODS_FOCUS)!=0;
    if(d.CtlType==ODT_COMBOBOX){
        fill(dc,r,(d.itemState&ODS_SELECTED)?RGB(53,65,84):input);
        std::wstring caption=L"Select a device";
        if(d.itemID!=static_cast<UINT>(-1)){LRESULT n=SendMessageW(d.hwndItem,CB_GETLBTEXTLEN,d.itemID,0);if(n>=0){caption.assign(static_cast<size_t>(n)+1,L'\0');SendMessageW(d.hwndItem,CB_GETLBTEXT,d.itemID,reinterpret_cast<LPARAM>(caption.data()));}}
        r.left+=px(8);r.right-=px(5);label(dc,caption.c_str(),r,app.normal,disabled?muted:ink);
        if(focus)DrawFocusRect(dc,&d.rcItem);return;
    }
    if(d.CtlType!=ODT_BUTTON)return;
    bool primary=d.CtlID==ID_START;bool active=(d.CtlID==ID_MUTE&&app.controls.muted.load())||(d.CtlID==ID_LAN&&app.lan_enabled)||(d.CtlID==ID_GATE&&app.controls.mic_gate)||(d.CtlID==ID_TONE&&app.controls.mic_tone)||(d.CtlID==ID_BYPASS&&app.controls.mic_bypass)||(d.CtlID==ID_MONITOR&&app.controls.mic_monitor);
    fill(dc,r,d.CtlID==ID_START||d.CtlID==ID_MUTE||d.CtlID==ID_REPORT||d.CtlID==ID_PERFORMANCE?bg:card);
    COLORREF color=disabled?input:primary||active?accent:input;if(d.itemState&ODS_SELECTED)color=RGB(104,48,61);
    rounded(dc,r,color,focus?ink:primary&&!disabled?accent:border,9);
    wchar_t caption[128]{};GetWindowTextW(d.hwndItem,caption,128);label(dc,caption,r,app.normal,disabled?muted:ink,DT_CENTER|DT_VCENTER|DT_SINGLELINE);
    if(focus){InflateRect(&r,-px(4),-px(4));DrawFocusRect(dc,&r);}
}
LRESULT slider_draw(NMCUSTOMDRAW* d){
    if(d->dwDrawStage!=CDDS_PREPAINT)return CDRF_DODEFAULT;
    HWND c=d->hdr.hwndFrom;HDC dc=d->hdc;RECT area{};GetClientRect(c,&area);fill(dc,area,card);
    RECT channel{},thumb{};SendMessageW(c,TBM_GETCHANNELRECT,0,reinterpret_cast<LPARAM>(&channel));SendMessageW(c,TBM_GETTHUMBRECT,0,reinterpret_cast<LPARAM>(&thumb));
    int mid=(area.top+area.bottom)/2, t=(thumb.left+thumb.right)/2;
    RECT track{channel.left,mid-px(2),channel.right,mid+px(2)};rounded(dc,track,border,border,4);track.right=std::clamp<LONG>(t,track.left,track.right);if(track.right>track.left)rounded(dc,track,accent,accent,4);
    rounded(dc,{t-px(7),mid-px(7),t+px(7),mid+px(7)},ink,ink,14);
    if(GetFocus()==c){InflateRect(&area,-2,-2);DrawFocusRect(dc,&area);}return CDRF_SKIPDEFAULT;
}
void meter_update(HWND h){
    std::atomic<unsigned>* sources[]={&app.controls.game_peak,&app.controls.chat_peak,&app.controls.output_peak,&app.controls.mic_peak};
    for(int i=0;i<4;++i){unsigned n=sources[i]->exchange(0,std::memory_order_relaxed);unsigned next=app.running?std::max(n,app.peaks[i]*2/3):0;if(i==3&&app.controls.muted.load())next=0;
        if(next!=app.peaks[i]){app.peaks[i]=next;auto r=box(478,184+i*92,376,6);InvalidateRect(h,&r,FALSE);}}
}
void timer(HWND h){
    const auto now=GetTickCount64();
    if(app.mix_save_due&&now>=app.mix_save_due)save_advanced();
    if(now>=app.next_process_poll){app.next_process_poll=now+2000;poll_game();}
    update_ui_plan(h);
    if(app.running){++app.controls.ui_ticks;if(app.ui_quiet)++app.controls.ui_quiet_ticks;}
    const bool meters=app.controls.meters_enabled.load(std::memory_order_relaxed);
    unsigned raw=0;const unsigned previous_raw=app.raw_peak;
    if(meters){meter_update(h);raw=app.controls.raw_mic_peak.exchange(0,std::memory_order_relaxed);app.raw_peak=app.running?std::max(raw,app.raw_peak*2/3):0;}
    if(app.calibrating){
        if(!app.running||!app.controls.ready||app.controls.muted||app.controls.stop){app.calibrating=false;app.cal_message=L"Calibration cancelled.";ui_state();}
        else{
            if(app.cal_tick<30)app.cal_noise[app.cal_tick]=raw;
            else if(app.cal_tick>=40&&app.cal_tick<70)app.cal_speech[app.cal_tick-40]=raw;
            ++app.cal_tick;
            if(app.cal_tick>=70){
                auto c=pm::calibrate_mic(app.cal_noise,app.cal_speech);app.calibrating=false;
                if(c.valid){
                    SendMessageW(app.threshold,TBM_SETPOS,TRUE,75+c.threshold_db);update_threshold();
                    SendMessageW(app.level[3],TBM_SETPOS,TRUE,c.gain);levels();
                    app.controls.mic_gate=true;app.controls.mic_bypass=false;
                    save_mic();app.cal_message=L"Calibrated. Speak normally to verify.";app.message_ticks=40;
                }else {app.cal_message=L"Voice/noise overlap. Try closer to mic.";app.message_ticks=80;}
                ui_state();
            }
        }
    }
    if(app.message_ticks){app.message_ticks-=std::min(app.message_ticks,std::max(1u,app.timer_ms/100u));if(!app.message_ticks)app.cal_message.clear();}
    if(!app.ui_quiet||app.calibrating){
    std::wstring detail;
    if(app.calibrating)detail=app.cal_tick<30?L"Type/click now; do not speak.":app.cal_tick<40?L"Get ready to speak...":L"Speak normally now.";
    else if(!app.cal_message.empty())detail=app.cal_message;
    else if(!app.running||!app.controls.ready)detail=L"Start mixing to calibrate.";
    else detail=app.controls.muted?L"Mic muted":app.controls.mic_bypass?L"Raw / processing bypassed":!app.controls.mic_gate?L"Gate disabled":app.controls.gate_open?L"Gate open / voice passing":L"Gate closed / noise attenuated";
    wchar_t current[128]{};GetWindowTextW(app.mic_detail,current,128);
    if(detail!=current)SetWindowTextW(app.mic_detail,detail.c_str());
    if(previous_raw!=app.raw_peak){auto meter=box(492,692,362,5);InvalidateRect(h,&meter,FALSE);}
    }
    static bool was_ready=false;bool ready=app.running&&app.controls.ready.load();
    if(ready!=was_ready){was_ready=ready;ui_state();}
    if(app.companion&&now>=app.next_companion_poll){app.next_companion_poll=now+1000;
        if(WaitForSingleObject(app.companion,0)==WAIT_OBJECT_0){close_companion();
            if(app.running){app.controls.stop=true;status(L"Virtual audio exited; stopping route.");}
            else {refresh(h);if(app.companion_wanted&&app.recovery_attempts++==0)prepare_virtual(h,true);else status(L"Virtual audio stopped unexpectedly. Press Start virtual audio.");}
        }
    }
    if(!app.running&&!app.closing&&!app.companion&&app.companion_wanted&&app.recovery_attempts==0){++app.recovery_attempts;prepare_virtual(h,true);}
    if(!app.running&&app.prepare_ticks){
        --app.prepare_ticks;if(app.prepare_ticks%10==0){refresh(h);bool branded=true;for(auto role:pm::cable_roles){auto p=pm::unique_cable(app.endpoints,role);if(!p||!pm::branded_endpoint(*p))branded=false;}
            if(branded)app.prepare_ticks=0;else if(virtual_count()==3){if(app.prepare_ticks>150)app.prepare_ticks=150;status(app.prepare_ticks?L"Virtual audio available; checking endpoint names...":L"Virtual audio ready with original names.");}else if(app.prepare_ticks)status(L"Waiting for virtual audio. Approve the administrator prompt.");else status(L"Virtual audio not detected. Stop and retry.");ui_state();}
    }
    if(!app.ui_quiet&&now>=app.next_health_ui){app.next_health_ui=now+1000;
        std::wstring line;
        if(app.running){std::wostringstream out;out<<std::fixed<<std::setprecision(1)<<health_name(health_grade());
            if(app.controls.playback_period_us)out<<L"  |  Output period "<<app.controls.playback_period_us.load()/1000.0<<L" ms";
            if(app.lan_enabled&&app.controls.connected)out<<L"  |  LAN jitter "<<app.controls.lan_jitter_us.load()/1000.0<<L" ms";
            line=out.str();
        }
        if(line!=app.lan_text){app.lan_text=std::move(line);auto r=box(109,58,570,23);InvalidateRect(h,&r,FALSE);}
    }
    if(app.running&&!app.closing&&!app.controls.stop.load()){
        const wchar_t* msg=app.controls.ready.load()?(app.lan_enabled?(app.controls.connected.load()?L"Mixing game and LAN voice.":L"Mixing locally. Waiting for LAN peer."):L"Mixing local game audio and microphone."):L"Opening exclusive audio devices...";
        if(app.controls.ready&&app.lan_enabled&&app.auto_room&&!app.controls.connected){
            switch(app.controls.room_status.load()){
                case 1:msg=L"Mixing locally. Discovering room peer...";break;
                case 2:msg=L"Multiple peers in room. Use a unique room code.";break;
                case 3:msg=L"Mixing locally. Connecting to room peer...";break;
                case 4:msg=L"Room discovery unavailable; retrying automatically.";break;
            }
        }
        if(app.controls.lan_retry_ms.load()&&!app.controls.connected)msg=L"LAN transport retrying. Local audio remains active.";
        if(app.controls.audio_recovering.load()&&!app.controls.ready.load())msg=L"Reopening the selected audio devices...";
        if(app.controls.playback_recovering.load())msg=L"Recovering headphone clock stability...";
        if(app.status_text!=msg){status(msg);auto r=box(690,27,186,34);InvalidateRect(h,&r,FALSE);}
    }
}
LRESULT CALLBACK proc(HWND h,UINT m,WPARAM w,LPARAM l){
    switch(m){
        case WM_CREATE:create_controls(h);return 0;
        case WM_ERASEBKGND:return 1;
        case WM_PAINT:paint(h);return 0;
        case WM_DRAWITEM:draw_item(*reinterpret_cast<DRAWITEMSTRUCT*>(l));return TRUE;
        case WM_MEASUREITEM:reinterpret_cast<MEASUREITEMSTRUCT*>(l)->itemHeight=px(29);return TRUE;
        case WM_CTLCOLORSTATIC:case WM_CTLCOLOREDIT:case WM_CTLCOLORLISTBOX:{
            HDC dc=reinterpret_cast<HDC>(w);bool footer=reinterpret_cast<HWND>(l)==app.status;
            HBRUSH brush=footer?app.background:m==WM_CTLCOLORSTATIC?app.panel:app.field;
            SetTextColor(dc,footer?muted:ink);SetBkColor(dc,footer?bg:m==WM_CTLCOLORSTATIC?card:input);return reinterpret_cast<LRESULT>(brush);}
        case WM_NOTIFY:{auto* n=reinterpret_cast<NMHDR*>(l);if(n->code==NM_CUSTOMDRAW&&((n->idFrom>=ID_GAME&&n->idFrom<=ID_MIC)||n->idFrom==ID_GATE_DB||n->idFrom==ID_BALANCE))return slider_draw(reinterpret_cast<NMCUSTOMDRAW*>(l));break;}
        case WM_DPICHANGED:{app.dpi=HIWORD(w);fonts();auto* r=reinterpret_cast<RECT*>(l);SetWindowPos(h,nullptr,r->left,r->top,r->right-r->left,r->bottom-r->top,SWP_NOZORDER|SWP_NOACTIVATE);
            for(const auto& p:app.placements){SetWindowPos(p.h,nullptr,px(p.x),px(p.y),px(p.w),px(p.height),SWP_NOZORDER|SWP_NOACTIVATE);SendMessageW(p.h,WM_SETFONT,reinterpret_cast<WPARAM>(app.normal),TRUE);}
            for(HWND c:app.combo){SendMessageW(c,CB_SETITEMHEIGHT,static_cast<WPARAM>(-1),px(32));SendMessageW(c,CB_SETITEMHEIGHT,0,px(29));}InvalidateRect(h,nullptr,TRUE);return 0;}
        case WM_HSCROLL:
            if(reinterpret_cast<HWND>(l)==app.threshold){update_threshold();app.cal_message.clear();}
            else if(reinterpret_cast<HWND>(l)==app.balance){update_balance();remember_mix();}
            else {levels();remember_mix();}return 0;
        case WM_HOTKEY:shortcut(static_cast<int>(w));return 0;
        case WM_ACTIVATE:case WM_SIZE:if(app.performance){app.next_health_ui=0;update_ui_plan(h);}break;
        case WM_TIMER:timer(h);return 0;
        case WM_COMMAND:
            if(app.closing)return 0;
            switch(LOWORD(w)){
                case ID_START:if(app.running){app.controls.stop=true;status(L"Stopping...");}else start_route(h);break;
                case ID_REFRESH:if(!app.running)refresh(h);break;
                case ID_PREPARE:prepare_virtual(h);break;
                case ID_MUTE:app.controls.muted=!app.controls.muted.load();break;
                case ID_GATE:app.controls.mic_gate=!app.controls.mic_gate.load();app.cal_message.clear();break;
                case ID_TONE:app.controls.mic_tone=!app.controls.mic_tone.load();app.cal_message.clear();break;
                case ID_BYPASS:app.controls.mic_bypass=!app.controls.mic_bypass.load();app.cal_message.clear();break;
                case ID_STUDIO:studio_menu(h);break;
                case ID_ADVANCED:advanced_menu(h);break;
                case ID_PERFORMANCE:performance_menu(h);break;
                case ID_MONITOR:app.controls.mic_monitor=!app.controls.mic_monitor.load();break;
                case ID_CALIBRATE:
                    if(app.calibrating){app.calibrating=false;app.cal_message=L"Calibration cancelled.";}
                    else if(app.running&&app.controls.ready&&!app.controls.muted){
                        app.cal_message.clear();app.cal_tick=0;app.cal_noise.fill(0);app.cal_speech.fill(0);
                        app.controls.raw_mic_peak=0;app.calibrating=true;
                    }break;
                case ID_LAN:app.lan_enabled=!app.lan_enabled;break;
                case ID_ROOM_MODE:if(!app.running)app.auto_room=!app.auto_room;break;
                case ID_NEW_ROOM:if(!app.running){try{SetWindowTextW(app.room,widen(pm::generate_room_code()).c_str());}catch(...){status(L"Could not generate room code.");}}break;
                case ID_REPORT:open_reports(h);break;
                case 200:case 201:if(HIWORD(w)==CBN_SELCHANGE){pm::Endpoint ep[5];status(selected(ep)?L"Ready to mix.":L"Complete device setup.");}break;
            }ui_state();return 0;
        case WM_ROUTE_DONE:{
            std::unique_ptr<std::string> result(reinterpret_cast<std::string*>(l));if(app.worker.joinable())app.worker.join();app.running=false;app.cs2_running=false;app.lan_text.clear();app.active_peer.clear();app.controls.mic_monitor=false;app.calibrating=false;app.cal_message.clear();save_mic();
            ui_state();status(w?L"Stopped. Physical devices released.":L"Audio route failed. Check devices and retry.");
            if(w&&result){try{auto dir=data_dir();if(!dir.empty()){std::filesystem::create_directories(dir);std::ofstream report(dir/L"last-mix-report.json",std::ios::binary|std::ios::trunc);report<<*result;if(report)status(L"Stopped. Session report saved.");}}catch(...){}}
            if(app.closing){DestroyWindow(h);return 0;}
            if(!w&&result)MessageBoxW(h,widen(*result).c_str(),L"PowerMix audio error",MB_OK|MB_ICONERROR);return 0;}
        case WM_CLOSE:if(app.running){app.closing=true;app.controls.stop=true;ui_state();status(L"Stopping before closing...");}else DestroyWindow(h);return 0;
        case WM_DESTROY:remember_mix();save_advanced();unregister_shortcuts(h);save_mic();KillTimer(h,1);app.controls.stop=true;if(app.worker.joinable())app.worker.join();close_companion();for(auto f:{app.heading,app.normal,app.section,app.caption_font})if(f)DeleteObject(f);for(auto b:{app.panel,app.background,app.field})if(b)DeleteObject(b);PostQuitMessage(0);return 0;
    }return DefWindowProcW(h,m,w,l);
}
}
int WINAPI wWinMain(HINSTANCE instance,HINSTANCE,LPWSTR,int show){
    HANDLE single=CreateMutexW(nullptr,FALSE,L"Local\\PowerMixDesktopManaged");
    if(!single||GetLastError()==ERROR_ALREADY_EXISTS){if(single)CloseHandle(single);return 0;}
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    HRESULT hr=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);if(FAILED(hr))return 1;
    INITCOMMONCONTROLSEX common{sizeof(common),ICC_BAR_CLASSES};InitCommonControlsEx(&common);
    WNDCLASSW wc{};wc.lpfnWndProc=proc;wc.hInstance=instance;wc.lpszClassName=L"PowerMixDesktop";wc.hCursor=LoadCursorW(nullptr,IDC_ARROW);
    wc.hIcon=LoadIconW(instance,MAKEINTRESOURCEW(101));
    app.brand=reinterpret_cast<HICON>(LoadImageW(instance,MAKEINTRESOURCEW(101),IMAGE_ICON,128,128,LR_SHARED));
    if(!RegisterClassW(&wc)){CoUninitialize();return 1;}
    app.dpi=GetDpiForSystem();RECT r=box(0,0,900,790);DWORD style=WS_OVERLAPPED|WS_CAPTION|WS_SYSMENU|WS_MINIMIZEBOX|WS_CLIPCHILDREN;AdjustWindowRectExForDpi(&r,style,FALSE,0,app.dpi);
    HWND h=CreateWindowW(wc.lpszClassName,L"PowerMix 0.12.0",style,CW_USEDEFAULT,CW_USEDEFAULT,r.right-r.left,r.bottom-r.top,nullptr,nullptr,instance,nullptr);
    if(!h){CoUninitialize();return 1;}
    if(auto dll=LoadLibraryExW(L"dwmapi.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32)){using DwmSet=HRESULT(WINAPI*)(HWND,DWORD,LPCVOID,DWORD);auto set=reinterpret_cast<DwmSet>(GetProcAddress(dll,"DwmSetWindowAttribute"));if(set){BOOL dark=TRUE;set(h,20,&dark,sizeof(dark));}FreeLibrary(dll);}
    ShowWindow(h,show);UpdateWindow(h);prepare_virtual(h,true);
    MSG msg{};while(GetMessageW(&msg,nullptr,0,0)>0){if(!IsDialogMessageW(h,&msg)){TranslateMessage(&msg);DispatchMessageW(&msg);}}CoUninitialize();CloseHandle(single);return static_cast<int>(msg.wParam);
}
