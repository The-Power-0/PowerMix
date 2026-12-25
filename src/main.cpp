#include "audio.hpp"
#include "advanced.hpp"
#include "lowlevel.hpp"
#include "schedule_supervisor.hpp"
#include "network.hpp"
#include "voice.hpp"
#include "virtual_audio.hpp"
#include "core.hpp"
#include <windows.h>
#include <objbase.h>
#include <chrono>
#include <ctime>
#include <filesystem>
#include <iostream>
#include <locale>
#include <iterator>

namespace {
struct COM {
    HRESULT hr=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
    COM(){if(FAILED(hr))throw std::runtime_error("COM initialization failed");}
    ~COM(){CoUninitialize();}
};
bool start_bundled_virtual_cables() {
    static HANDLE owned = nullptr;
    if (owned && WaitForSingleObject(owned, 0) != WAIT_OBJECT_0) { std::wcout << L"Companion started by this PowerMix instance is still running.\n"; return false; }
    if (owned) { CloseHandle(owned); owned = nullptr; }
    wchar_t module[32768]{};
    DWORD n = GetModuleFileNameW(nullptr, module, 32768);
    if (!n || n >= 32768) { std::wcout << L"Cannot locate PowerMix executable.\n"; return false; }
    auto exe = std::filesystem::path(module).parent_path() / L"virtual-cables" / L"virtualcables.exe";
    std::error_code ec;
    if (!std::filesystem::is_regular_file(exe, ec)) { std::wcout << L"Bundled companion not found.\n"; return false; }
    STARTUPINFOW si{}; si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(exe.c_str(), nullptr, nullptr, nullptr, FALSE, CREATE_NEW_CONSOLE, nullptr, exe.parent_path().c_str(), &si, &pi)) { std::wcout << L"Companion launch failed: " << GetLastError() << L"\n"; return false; }
    CloseHandle(pi.hThread);
    owned = pi.hProcess;
    return true;
}

void banner(){
    HANDLE h=GetStdHandle(STD_OUTPUT_HANDLE);CONSOLE_SCREEN_BUFFER_INFO c{};
    bool console=GetConsoleScreenBufferInfo(h,&c)!=0;
    if(console)SetConsoleTextAttribute(h,FOREGROUND_RED|FOREGROUND_INTENSITY);
    std::cout<<"POWERMIX  |  LAN VOICE + AUDIO LAB  v0.4.0\n";
    if(console)SetConsoleTextAttribute(h,c.wAttributes);
    std::cout<<"Measure first. Optimize second.\n\n";
}
void help(){
    std::cout<<"PowerMix 0.4.0 - native Windows LAN voice and audio diagnostics\n"
             <<"  PowerMix.exe                 Interactive diagnostic menu\n"
             <<"  PowerMix.exe --voice MIC HEADPHONES LOCAL_IPV4 PEER_IPV4 [SECONDS; 0 = persistent] [--stable] --talk  LAN voice\n"
             <<"  PowerMix.exe --scan          Query all active audio endpoints (no streams)\n"
             <<"  PowerMix.exe --probe INDEX [SECONDS]  Run explicit four-mode audio benchmark\n"
             <<"  PowerMix.exe --listen LOCAL_IPV4 [SECONDS]  Temporary LAN UDP echo listener\n"
             <<"  PowerMix.exe --ping PEER_IPV4  100 UDP round-trip probes\n"
             <<"  PowerMix.exe --correlate FILE.wav  Estimate delay between L/reference and R/received\n"
             <<"  PowerMix.exe --advanced MIC HEADPHONES [SECONDS]  Exclusive and paired diagnostics\n"
             <<"  PowerMix.exe --tune MIC HEADPHONES [SWEEP_SECONDS] [VERIFY_SECONDS] [WORKERS]  Fine period search\n"
             <<"  PowerMix.exe --lowlevel MIC HEADPHONES [SWEEP_SECONDS] [VERIFY_SECONDS]  Timer-driven lab\n"
             <<"  PowerMix.exe --ks-scan MIC HEADPHONES [--allocate]  KS topology + WaveRT allocation\n"
             <<"  PowerMix.exe --wavert MIC HEADPHONES [SECONDS] --run  Isolated active WaveRT lab\n"
             <<"  PowerMix.exe --schedule MIC HEADPHONES [SECONDS] [--experimental-clock]  Isolated scheduling lab\n"
             <<"  Interactive option 8: exclusive tuning, no virtual cable\n"
             <<"  Interactive option 13: opt-in local acoustic chirp calibration\n"
             <<"  Interactive option 7: opt-in VB-Cable game bridge (audible)\n"
             <<"  PowerMix.exe --self-test      Portable logic smoke test\n"
             <<"  PowerMix.exe --help           Show commands\n"
             <<"Probe length: 1-120 seconds per mode (default 5); listener: 10-600 seconds (default 120).\n"
             <<"Reports are local. Voice mode sends live PCM only to the selected LAN peer; diagnostics send no voice.\n";
}
int bounded(const std::wstring& str,int minimum,int maximum) {
    size_t used=0;long n=std::stol(str,&used);
    if(used!=str.size()||n<minimum||n>maximum)throw std::runtime_error("Number is outside the permitted range");
    return int(n);
}
std::string ascii(const std::wstring& s) {
    std::string r;for(wchar_t c:s){if(c>127||c<0)throw std::runtime_error("Expected ASCII input");r.push_back(char(c));}return r;
}
std::wstring ask(const wchar_t* prompt) {
    std::wcout<<prompt<<std::flush;std::wstring s;
    if(!std::getline(std::wcin,s))throw std::runtime_error("Input closed");
    return s;
}
void list_audio(const std::vector<pm::Endpoint>& eps) {
    if(eps.empty())std::cout<<"No active audio endpoints found.\n";
    for(size_t i=0;i<eps.size();i++)
        std::cout<<"  "<<i+1<<". ["<<eps[i].direction<<"] "<<eps[i].name
                 <<(eps[i].roles.empty()?"":"  ("+eps[i].roles+")")<<"\n";
}
std::filesystem::path prefs_path(){
    wchar_t base[32768]{};DWORD n=GetEnvironmentVariableW(L"LOCALAPPDATA",base,DWORD(std::size(base)));
    if(!n||n>=std::size(base))throw std::runtime_error("LOCALAPPDATA unavailable");
    return std::filesystem::path(base)/L"PowerMix"/L"voice.conf";
}
bool load_preferences(pm::VoicePreferences& p){
    try{
        auto path=prefs_path();if(!std::filesystem::exists(path))return false;
        if(std::filesystem::file_size(path)>20000)throw std::runtime_error("Profile too large");
        std::ifstream in(path,std::ios::binary);
        std::string data((std::istreambuf_iterator<char>(in)),{});
        if(!in.bad()&&pm::decode_voice_preferences(data,p))return true;
        throw std::runtime_error("Invalid profile");
    }catch(...){std::cout<<"Saved profile unreadable; choose devices again.\n";return false;}
}
void save_preferences(const pm::VoicePreferences& p){
    try{
        if(!pm::voice_valid_preferences(p))throw std::runtime_error("Invalid profile");
        auto path=prefs_path();std::filesystem::create_directories(path.parent_path());auto temp=path;temp+=L".tmp";
        {std::ofstream out(temp,std::ios::binary|std::ios::trunc);out<<pm::encode_voice_preferences(p);out.close();if(!out)throw std::runtime_error("Write failed");}
        if(!MoveFileExW(temp.c_str(),path.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)){
            std::filesystem::remove(temp);throw std::runtime_error("Replace failed");
        }
        std::cout<<"Voice preferences saved locally.\n";
    }catch(...){std::cout<<"Could not save voice preferences; session can continue.\n";}
}
const pm::Endpoint* find_voice_endpoint(const std::vector<pm::Endpoint>& eps,const std::wstring& id,bool capture){
    for(const auto& e:eps)if(e.id==id&&e.capture==capture)return &e;
    return nullptr;
}
// Small formatter only for our generated JSON; string escapes are preserved.
std::string pretty(const std::string& s) {
    std::string o;int depth=0;bool quoted=false,escaped=false;
    auto line=[&]{o+='\n';o.append(size_t(std::max(0,depth))*2,' ');};
    for(char c:s){
        if(quoted){o+=c;if(escaped)escaped=false;else if(c=='\\')escaped=true;else if(c=='"')quoted=false;continue;}
        if(c=='"'){quoted=true;o+=c;}
        else if(c=='{'||c=='['){o+=c;++depth;line();}
        else if(c=='}'||c==']'){--depth;line();o+=c;}
        else if(c==','){o+=c;line();}
        else if(c==':'){o+=": ";}
        else o+=c;
    }
    return o;
}
void report(const std::string& kind,const std::string& data) {
    auto now=std::chrono::system_clock::now();auto t=std::chrono::system_clock::to_time_t(now);
    std::tm utc{};gmtime_s(&utc,&t);
    auto sub=std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count()%1000;
    std::ostringstream name;name<<"PowerMix-report-"<<kind<<"-"<<std::put_time(&utc,"%Y%m%dT%H%M%S")<<"-"<<sub<<"Z.json";
    std::ostringstream date;date<<std::put_time(&utc,"%Y-%m-%dT%H:%M:%SZ");
    auto json=pretty("{\"version\":\"0.4.0\",\"kind\":"+pm::q(kind)+",\"utc\":"+pm::q(date.str())+",\"result\":"+data+"}");
    std::cout<<json<<"\n";
    std::ofstream out(name.str(),std::ios::binary);
    if(!out)throw std::runtime_error("Unable to write report in current folder");
    out<<json<<"\n";out.close();
    if(!out)throw std::runtime_error("Report write failed");
    std::cout<<"\nSaved: "<<name.str()<<"\n";
}
void correlation(const std::filesystem::path& path) {
    std::ifstream in(path,std::ios::binary);
    if(!in)throw std::runtime_error("Unable to open WAV file");
    auto c=pm::correlate(pm::read_wav(in));
    report("acoustic", "{\"signed_right_minus_left_ms\":"+pm::number(c.lag_ms)+
        ",\"correlation_coefficient\":"+pm::number(c.coefficient)+",\"runner_up_abs_correlation\":"+pm::number(c.runner_up)+
        ",\"reliable_candidate\":"+(c.reliable?"true":"false")+
        ",\"method\":\"Stereo relative arrival offset; not automatic absolute microphone-to-headphone latency\"}");
}
void probe(const std::vector<pm::Endpoint>& eps,int index,int seconds) {
    if(index<1||size_t(index)>eps.size())throw std::runtime_error("Endpoint index invalid; run --scan");
    const auto& ep=eps[size_t(index-1)];
    std::cout<<"Selected: "<<ep.name<<" ("<<ep.direction<<")\n";
    if(ep.capture)std::cout<<"Microphone will be opened; samples are immediately discarded.\n";
    else std::cout<<"Only silence is rendered; shared mode allows existing audio to continue.\n";
    report("probe",pm::probe_audio(ep,seconds));
}
const pm::Endpoint& select_endpoint(const std::vector<pm::Endpoint>& eps,const wchar_t* prompt,bool capture) {
    auto i=bounded(ask(prompt),1,int(eps.size()));
    const auto& ep=eps[size_t(i-1)];
    if(ep.capture!=capture)throw std::runtime_error(capture?"Select a capture device":"Select a playback device");
    std::cout<<"Selected: "<<ep.name<<"\n";
    return ep;
}
void advanced(const pm::Endpoint& mic,const pm::Endpoint& headphones,int seconds){
    std::cout<<"Exclusive tests temporarily reserve audio devices. Close other audio apps for the first run.\n"
             <<"Mic samples discarded; headphones play silence. Tests may take several minutes.\n"<<std::flush;
    report("advanced",pm::advanced_audio(mic,headphones,seconds));
}
void menu() {
    for(;;) {
        std::cout<<"\n1  Scan audio devices\n2  Test a selected audio device\n3  Listen for LAN benchmark\n"
                 <<"4  Send LAN benchmark\n5  Analyze stereo acoustic recording\n6  Advanced mic + headphones (exclusive and shared)\n7  Experimental VB-Cable game bridge + mic (optional)\n8  Exclusive latency tuning\n9  Low-level timer audio lab\n10 Kernel Streaming topology + WaveRT probe (recommended)\n11 Scheduling and driver clock lab\n12 Final audio validation lab (experimental)\n13 Local acoustic chirp calibration (optional, audible)\n14 LIVE LAN VOICE (experimental)\n15 PowerMix virtual endpoint routing (driver required, local only)\n0  Exit\n";
        try {
            auto choice=ask(L"Select: ");
            if(choice==L"0")return;
            if(choice==L"1"){auto eps=pm::endpoints();list_audio(eps);report("scan",pm::scan_audio(eps));}
            else if(choice==L"2"){auto eps=pm::endpoints();list_audio(eps);
                if(eps.empty())continue;
                int i=bounded(ask(L"Endpoint number: "),1,int(eps.size()));
                auto s=ask(L"Seconds per mode [5]: ");probe(eps,i,s.empty()?5:bounded(s,1,120));
            } else if(choice==L"3"){
                auto ip=ascii(ask(L"Local Ethernet IPv4 (ipconfig): "));
                auto s=ask(L"Listen seconds [120]: ");pm::listen_lan(ip,s.empty()?120:bounded(s,10,600));
            } else if(choice==L"4")report("lan",pm::ping_lan(ascii(ask(L"Other PC Ethernet IPv4: "))));
            else if(choice==L"5")correlation(std::filesystem::path(ask(L"Stereo PCM16 WAV path: ")));
            else if(choice==L"6"){
                auto eps=pm::endpoints();list_audio(eps);if(eps.empty())continue;
                const auto& mic=select_endpoint(eps,L"Headset microphone number: ",true);
                const auto& hp=select_endpoint(eps,L"Headphones number: ",false);
                auto sec=ask(L"Seconds per successful stream trial [5]: ");
                if(ask(L"Exclusive mode temporarily locks these devices. Type YES to proceed: ")==L"YES")
                    advanced(mic,hp,sec.empty()?5:bounded(sec,1,60));
            }else if(choice==L"7"){
                auto eps=pm::endpoints();list_audio(eps);if(eps.empty())continue;
                const auto& hp=select_endpoint(eps,L"Physical headphones number: ",false);
                const auto& mic=select_endpoint(eps,L"Physical headset microphone number: ",true);
                const auto& cable=select_endpoint(eps,L"CABLE Output recording endpoint number: ",true);
                auto sec=ask(L"Bridge duration in seconds [60]: ");
                auto gain=ask(L"Output gain percent [20, maximum 100]: ");
                std::cout<<"Manually select CABLE Input in CS2/Windows app audio routing. Disable Windows Listen to this device.\n";
                if(ask(L"Audible game audio, exclusive headphones; type YES to start: ")==L"YES")
                    report("bridge",pm::bridge_audio(cable,hp,mic,sec.empty()?60:bounded(sec,5,300),gain.empty()?20:bounded(gain,0,100)));
            }
            else if(choice==L"8"){
                auto eps=pm::endpoints();list_audio(eps);if(eps.empty())continue;
                const auto& mic=select_endpoint(eps,L"Physical headset microphone number: ",true);
                const auto& hp=select_endpoint(eps,L"Physical headphones number: ",false);
                auto sweep=ask(L"Seconds per short sweep trial [3]: ");
                auto verify=ask(L"Seconds per verification phase [30]: ");
                auto workers=ask(L"CPU stress workers [1; 0 disables; max 4]: ");
                std::cout<<"Close other audio applications. Exclusive mode temporarily takes over selected devices.\n"
                         <<"Playback is silent and microphone samples discarded. May take several minutes.\n";
                if(ask(L"Type YES to start tuning: ")==L"YES")
                    report("tuning",pm::tune_audio(mic,hp,sweep.empty()?3:bounded(sweep,2,10),
                        verify.empty()?30:bounded(verify,5,120),workers.empty()?1:bounded(workers,0,4)));
            }
            else if(choice==L"15"){
                auto eps=pm::endpoints();list_audio(eps);
            auto backend=ask(L"Backend [1 Virtual Cables (experimental), 2 PowerMix driver; default 1]: ");
                if(!backend.empty() && backend!=L"1" && backend!=L"2"){std::cout<<"Invalid backend.\n";continue;}
                const bool cables=backend!=L"2";
                auto unique=[&](const char* name,bool capture)->const pm::Endpoint* {const pm::Endpoint* found=nullptr;for(const auto& ep:eps)if(ep.name==name && ep.capture==capture){if(found)return nullptr;found=&ep;}return found;};
                const auto* vc_game=unique("Speakers (Virtual Cable 01)",false);
                const auto* vc_feed=unique("Speakers (Virtual Cable 02)",false);
                const auto* vc_mic=unique("Microphone (Virtual Cable 02)",true);
                if(cables && (!vc_game || !vc_feed || !vc_mic)){
                    std::cout<<"Virtual Cables 01/02 endpoints missing or ambiguous; restore their original names and retry.\n";
                    bool any_vc=false;
                    for(const auto& ep:eps) if(ep.name.find("Virtual Cable ")!=std::string::npos) any_vc=true;
                    if(!any_vc){
                        std::wcout<<L"Experimental: USBip must already be installed. Starting the companion may request elevation and change Windows audio defaults. Do not start if it is already running. PowerMix does not install or stop it. Do not use the companion's driver download.\n";
                        if(ask(L"Type START to open the bundled companion, or Enter to cancel: ")==L"START" && start_bundled_virtual_cables()) std::wcout<<L"Wait for devices, then choose option 15 again. Close the companion yourself when done.\n";
                    }
                    continue;
                }
                if(!cables){unsigned count=0;for(const auto& ep:eps)if(ep.name.find("PowerMix")!=std::string::npos)++count;if(count<3){std::cout<<"PowerMix driver endpoints not found.\n";continue;}}
                const auto& mic=select_endpoint(eps,L"Physical headset mic number: ",true);
                const auto& hp=select_endpoint(eps,L"Physical headphones number: ",false);
                const auto& game=cables?*vc_game:select_endpoint(eps,L"PowerMix Game playback number: ",false);
                const auto& feed=cables?*vc_feed:select_endpoint(eps,L"PowerMix Mic Feed playback number (internal): ",false);
                const auto& vmic=cables?*vc_mic:select_endpoint(eps,L"PowerMix Microphone capture number: ",true);
                auto sec=ask(L"Test seconds [120; max 600]: ");auto gain=ask(L"Game volume percent [20]: ");
            std::cout<<"Set game output to "<<game.name<<" and recording input to "<<vmic.name<<". Never use "<<feed.name<<" as default or game output. Physical devices are opened exclusively; the virtual mic is accessible to apps. Lower volume.\n";
                if(ask(L"Type ROUTE to begin: ")==L"ROUTE")report("virtual-route",pm::virtual_audio_test(mic,hp,game,feed,vmic,sec.empty()?120:bounded(sec,10,600),gain.empty()?20:unsigned(bounded(gain,0,100))));
            }
            else if(choice==L"14"){
                auto eps=pm::endpoints();if(eps.empty())continue;
                pm::VoicePreferences prefs;const pm::Endpoint* mic=nullptr;const pm::Endpoint* hp=nullptr;
                bool reuse=false,save=false;
                if(load_preferences(prefs)){
                    mic=find_voice_endpoint(eps,prefs.mic,true);hp=find_voice_endpoint(eps,prefs.headphones,false);
                    if(mic&&hp){
                        std::cout<<"Saved profile: "<<mic->name<<" -> "<<hp->name<<" | "<<prefs.config.local<<" <-> "<<prefs.config.peer
                                 <<" | "<<(prefs.config.stable?"stable":"low latency")<<" | "<<prefs.config.seconds<<" seconds (0 = until stopped) | volume "<<prefs.config.gain<<"%\n";
                        auto action=ask(L"Enter to reuse, E to edit, D to forget, X to cancel: ");
                        if(action==L"X"||action==L"x")continue;
                        reuse=action.empty();
                        if(action==L"D"||action==L"d"){
                            try{std::filesystem::remove(prefs_path());std::cout<<"Saved profile removed.\n";}
                            catch(...){std::cout<<"Could not remove saved profile.\n";}
                        }
                    }else std::cout<<"Saved physical device is no longer active; choose devices again.\n";
                }
                auto& cfg=prefs.config;
                if(!reuse){
                    list_audio(eps);prefs={};
                    mic=&select_endpoint(eps,L"Physical headset microphone number: ",true);
                    hp=&select_endpoint(eps,L"Physical headphones number: ",false);
                    prefs.mic=mic->id;prefs.headphones=hp->id;
                    cfg.local=ascii(ask(L"Your Ethernet IPv4 (ipconfig): "));
                    cfg.peer=ascii(ask(L"Other PC Ethernet IPv4 (Enter to discover): "));
                    if(cfg.peer.empty()){
                        const auto peers=pm::discover_voice_peers(cfg.local);
                        if(peers.empty())std::cout<<"No peers discovered. Enter the other PC's IPv4 manually.\n";
                        else for(size_t i=0;i<peers.size();i++)std::cout<<"  "<<i+1<<". "<<peers[i]<<"\n";
                        auto selection=ask(L"Peer number or IPv4 (Enter cancels): ");
                        if(selection.empty())continue;
                        if(selection.find(L'.')==std::wstring::npos)cfg.peer=peers.at(size_t(bounded(selection,1,int(peers.size()))-1));
                        else cfg.peer=ascii(selection);
                    }
                    auto profile=ask(L"Profile: 1 low latency (default), 2 stable: ");
                    cfg.stable=!profile.empty()&&bounded(profile,1,2)==2;
                    auto sec=ask(L"Session seconds [0 = until stopped, or 10-3600]: ");cfg.seconds=sec.empty()?0:bounded(sec,0,3600);
                    auto gain=ask(L"Remote voice volume percent [40]: ");cfg.gain=gain.empty()?40:unsigned(bounded(gain,0,100));
                    if(!pm::voice_valid_preferences(prefs))throw std::runtime_error("Invalid voice configuration");
                    auto consent=ask(L"Save device/IP/voice preferences locally? [Y/n]: ");save=consent.empty()||consent==L"Y"||consent==L"y";
                }
                std::cout<<"Trusted private LAN only: unencrypted microphone PCM to "<<cfg.peer<<". No recordings. Physical devices stay exclusive while waiting/reconnecting; voice resumes automatically when the peer returns. Close CS2/Mumble. Lower headphone volume.\n";
                if(ask(L"Type TALK to begin live voice: ")==L"TALK"){
                    if(save)save_preferences(prefs);
                    report("voice",pm::voice_session(*mic,*hp,cfg));
                }
            }
            else if(choice==L"13"){
                auto eps=pm::endpoints();list_audio(eps);if(eps.empty())continue;
                const auto& mic=select_endpoint(eps,L"Physical headset microphone number: ",true);
                const auto& hp=select_endpoint(eps,L"Physical headphones number: ",false);
                std::cout<<"Remove headphones from your ears; place the boom microphone next to an earcup. Lower volume, disable Windows Listen to this device. Close other audio apps. Five quiet synthetic chirps; no mic audio is played or saved.\n";
                if(ask(L"Type CHIRP to proceed: ")==L"CHIRP")report("acoustic-calibration",pm::acoustic_supervised(mic,hp));
            }
            else if(choice==L"9"||choice==L"10"||choice==L"11"||choice==L"12"){
                auto eps=pm::endpoints();list_audio(eps);if(eps.empty())continue;
                const auto& mic=select_endpoint(eps,L"Physical headset microphone number: ",true);
                const auto& hp=select_endpoint(eps,L"Physical headphones number: ",false);
                if(choice==L"9"){
                    auto sweep=ask(L"Seconds per short trial [5]: ");
                    auto verify=ask(L"Seconds per simultaneous verification [30]: ");
                    std::cout<<"Close other audio applications. Tests reserve the physical endpoints and play silence. May take several minutes.\n";
                    if(ask(L"Type YES to begin: ")==L"YES")
                        report("lowlevel",pm::lowlevel_audio(mic,hp,sweep.empty()?5:bounded(sweep,2,15),
                            verify.empty()?30:bounded(verify,5,120)));
                }else if(choice==L"12"){
                    auto seconds=ask(L"Seconds for initial control [5]: ");
                    std::cout<<"Experimental native WaveRT RUN. Close CS2, Mumble and other audio apps. Lower headphone volume.\n"
                        <<"Validated driver-mapped position registers may be read. Capture PCM is never read or saved; playback is zero-filled.\n"
                        <<"Final trials run 30 seconds idle and 45 seconds under bounded synthetic CPU pressure. Allow about four minutes. A driver fault could still affect Windows despite isolated workers.\n";
                    if(ask(L"Type RUN to proceed: ")==L"RUN")
                        report("wavert",pm::wavert_supervised(mic,hp,seconds.empty()?5:bounded(seconds,3,30)));
                }else if(choice==L"11"){
                    auto seconds=ask(L"Seconds per scheduling profile [20]: ");
                    std::cout<<"Five isolated paired profiles, silent playback and discarded capture. Shared hardware-clock probe is disabled by default. Close other audio apps before starting.\n";
                    if(ask(L"Type YES to begin: ")==L"YES")
                        report("schedule",pm::scheduling_supervised(mic,hp,seconds.empty()?20:bounded(seconds,5,120),false));
                }else{
                    std::cout<<"Read-only KS topology, interface alias and pin enumeration. Optional stopped-pin allocation requires an unique directional endpoint-to-host-pin mapping.\n"
                             <<"Allocation can temporarily reserve the audio device. No stream is started, no mapped data is accessed.\n";
                    bool allocate=ask(L"Type ALLOCATE to include experimental stopped-pin allocation, or Enter for inventory only: ")==L"ALLOCATE";
                    report("ks",pm::ks_inventory(mic,hp,allocate));
                }
            }
            else std::cout<<"Unknown choice.\n";
        } catch(const std::exception& e){if(!std::wcin)return;std::cerr<<"Error: "<<e.what()<<"\n";}
    }
}
}
int wmain(int argc,wchar_t** argv) {
    SetConsoleOutputCP(CP_UTF8);
    try {
        if(argc==1){COM com;banner();menu();return 0;}
        std::wstring cmd=argv[1];
        if(cmd==L"--help"&&argc==2){help();return 0;}
        if(cmd==L"--self-test"&&argc==2) {
            if(pm::ms(48,48000)!=1.0||pm::percentile({3,1,2},.5)!=2||pm::q("\n")!="\"\\n\"")return 1;
            std::cout<<"Smoke test passed.\n";return 0;
        }
        if(cmd==L"--self-test-voice"&&argc==2){if(!pm::voice_udp_selftest())return 1;std::cout<<"Voice UDP loopback test passed.\n";return 0;}
        if(cmd==L"--self-test-supervisor"&&argc==2){
            pm::Endpoint mock{};
            auto bad=pm::schedule_detail::child(mock,mock,5,7);
            auto good=pm::schedule_detail::child(mock,mock,5,8);
            if(bad.ok||bad.json.find("0xE0000123")==std::string::npos||!good.ok||good.json!="{\"test\":true}")return 1;
            std::cout<<"Worker isolation test passed.\n";return 0;
        }
        if(cmd==L"--scan"&&argc==2){COM com;auto eps=pm::endpoints();list_audio(eps);report("scan",pm::scan_audio(eps));}
        else if(cmd==L"--probe"&&(argc==3||argc==4)){
            COM com;auto eps=pm::endpoints();probe(eps,bounded(argv[2],1,10000),argc==4?bounded(argv[3],1,120):5);
        }
        else if(cmd==L"--voice"&&argc>=7&&argc<=9&&std::wstring(argv[argc-1])==L"--talk"){
            COM com;auto eps=pm::endpoints();list_audio(eps);
            auto m=bounded(argv[2],1,int(eps.size())),r=bounded(argv[3],1,int(eps.size()));
            pm::VoiceConfig cfg;cfg.local=ascii(argv[4]);cfg.peer=ascii(argv[5]);
            bool duration=false;
            for(int i=6;i<argc-1;i++){
                if(std::wstring(argv[i])==L"--stable")cfg.stable=true;
                else if(!duration){cfg.seconds=bounded(argv[i],0,3600);duration=true;}
                else throw std::runtime_error("Unexpected voice argument");
            }
            std::cout<<"Live unencrypted microphone PCM to selected trusted LAN peer. No recording.\n";
            report("voice",pm::voice_session(eps[size_t(m-1)],eps[size_t(r-1)],cfg));
        }
        else if(cmd==L"--advanced"&&(argc==4||argc==5)){
            COM com;auto eps=pm::endpoints();list_audio(eps);
            if(eps.empty())throw std::runtime_error("No endpoints");
            int m=bounded(argv[2],1,int(eps.size())),r=bounded(argv[3],1,int(eps.size()));
            advanced(eps[size_t(m-1)],eps[size_t(r-1)],argc==5?bounded(argv[4],1,60):5);
        }
        else if(cmd==L"--tune"&&argc>=4&&argc<=7){
            COM com;auto eps=pm::endpoints();list_audio(eps);
            if(eps.empty())throw std::runtime_error("No endpoints");
            int m=bounded(argv[2],1,int(eps.size())),r=bounded(argv[3],1,int(eps.size()));
            report("tuning",pm::tune_audio(eps[size_t(m-1)],eps[size_t(r-1)],
                argc>=5?bounded(argv[4],2,10):3,argc>=6?bounded(argv[5],5,120):30,
                argc>=7?bounded(argv[6],0,4):1));
        }
        else if(cmd==L"--lowlevel"&&argc>=4&&argc<=6){
            COM com;auto eps=pm::endpoints();list_audio(eps);
            if(eps.empty())throw std::runtime_error("No endpoints");
            int m=bounded(argv[2],1,int(eps.size())),r=bounded(argv[3],1,int(eps.size()));
            report("lowlevel",pm::lowlevel_audio(eps[size_t(m-1)],eps[size_t(r-1)],
                argc>=5?bounded(argv[4],2,15):5,argc>=6?bounded(argv[5],5,120):30));
        }
        else if((cmd==L"--schedule-stage"||cmd==L"--wavert-stage")&&argc==7){
            SetErrorMode(SEM_FAILCRITICALERRORS|SEM_NOGPFAULTERRORBOX|SEM_NOOPENFILEERRORBOX);
            // Synthetic worker exit/success: CI validates isolation without hardware.
            if(cmd==L"--schedule-stage"&&std::wstring(argv[5])==L"7")ExitProcess(0xE0000123u);
            if(cmd==L"--schedule-stage"&&std::wstring(argv[5])==L"8"){
                std::ofstream result(std::filesystem::path(argv[6]),std::ios::binary|std::ios::trunc);
                result<<"{\"test\":true}";result.close();return result?0:1;
            }
            COM com;auto eps=pm::endpoints();
            const pm::Endpoint* mic=nullptr;const pm::Endpoint* hp=nullptr;
            for(const auto& ep:eps){if(ep.id==argv[2]&&ep.capture)mic=&ep;if(ep.id==argv[3]&&!ep.capture)hp=&ep;}
            if(!mic||!hp)throw std::runtime_error("Selected endpoint no longer active");
            auto json=cmd==L"--wavert-stage"?pm::wavert_stage(*mic,*hp,bounded(argv[4],3,60),bounded(argv[5],0,pm::max_wave_stage)):
                pm::scheduling_stage(*mic,*hp,bounded(argv[4],5,120),bounded(argv[5],0,6));
            std::ofstream result(std::filesystem::path(argv[6]),std::ios::binary|std::ios::trunc);
            if(!result)throw std::runtime_error("Worker output unavailable");
            result<<json;result.close();if(!result)throw std::runtime_error("Worker report write failed");
        }
        else if(cmd==L"--schedule"&&(argc==4||argc==5||(argc==6&&std::wstring(argv[5])==L"--experimental-clock"))){
            COM com;auto eps=pm::endpoints();list_audio(eps);
            if(eps.empty())throw std::runtime_error("No endpoints");
            int m=bounded(argv[2],1,int(eps.size())),r=bounded(argv[3],1,int(eps.size()));
            report("schedule",pm::scheduling_supervised(eps[size_t(m-1)],eps[size_t(r-1)],argc>=5?bounded(argv[4],5,120):20,argc==6));
        }
        else if(cmd==L"--wavert"&&((argc==5&&std::wstring(argv[4])==L"--run")||(argc==6&&std::wstring(argv[5])==L"--run"))){
            COM com;auto eps=pm::endpoints();list_audio(eps);
            if(eps.empty())throw std::runtime_error("No endpoints");
            int m=bounded(argv[2],1,int(eps.size())),r=bounded(argv[3],1,int(eps.size()));
            report("wavert",pm::wavert_supervised(eps[size_t(m-1)],eps[size_t(r-1)],argc==6?bounded(argv[4],3,30):5));
        }
        else if(cmd==L"--ks-scan"&&(argc==4||(argc==5&&std::wstring(argv[4])==L"--allocate"))){
            COM com;auto eps=pm::endpoints();list_audio(eps);
            if(eps.empty())throw std::runtime_error("No endpoints");
            int m=bounded(argv[2],1,int(eps.size())),r=bounded(argv[3],1,int(eps.size()));
            report("ks",pm::ks_inventory(eps[size_t(m-1)],eps[size_t(r-1)],argc==5));
        }
        else if(cmd==L"--listen"&&(argc==3||argc==4))pm::listen_lan(ascii(argv[2]),argc==4?bounded(argv[3],10,600):120);
        else if(cmd==L"--ping"&&argc==3)report("lan",pm::ping_lan(ascii(argv[2])));
        else if(cmd==L"--correlate"&&argc==3)correlation(std::filesystem::path(argv[2]));
        else {help();return 2;}
        return 0;
    } catch(const std::exception& e){std::cerr<<"Error: "<<e.what()<<"\n";return 1;}
}

