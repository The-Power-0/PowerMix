#pragma once
// Only used by main.cpp on Windows.
#include "audio.hpp"
#include "core.hpp"
#include "wavert_math.hpp"
#include <windows.h>
#include <filesystem>
#include <iostream>
#include <chrono>
namespace pm {
namespace schedule_detail {
struct Handle {
    HANDLE h{};
    ~Handle(){if(h&&h!=INVALID_HANDLE_VALUE)CloseHandle(h);}
};
struct Temp {
    std::filesystem::path path;
    ~Temp(){if(!path.empty()){std::error_code ignored;std::filesystem::remove(path,ignored);}}
};
// Windows command-line quote rules: double backslashes immediately before
// quote characters or the closing quote. No shell is used.
inline std::wstring quote_windows_arg(const std::wstring& arg){
    std::wstring out=L"\"";size_t slash=0;
    for(wchar_t c:arg){
        if(c==L'\\'){++slash;continue;}
        if(c==L'"'){out.append(slash*2+1,L'\\');out+=c;}
        else{out.append(slash,L'\\');out+=c;}
        slash=0;
    }
    out.append(slash*2,L'\\');out+=L'"';return out;
}
struct ChildResult { bool ok=false;std::string json; };
inline ChildResult child(const Endpoint& mic,const Endpoint& hp,int seconds,int stage,const wchar_t* worker=L"--schedule-stage"){
    auto fail=[](const std::string& msg,DWORD error){return ChildResult{false,"{\"error\":"+q(msg)+",\"win32_error\":"+std::to_string(error)+"}"};};
    wchar_t dir[MAX_PATH]{},file[MAX_PATH]{};
    auto len=GetTempPathW(MAX_PATH,dir);
    if(!len||len>=MAX_PATH)return fail("Temporary path unavailable",GetLastError());
    if(!GetTempFileNameW(dir,L"PMX",0,file))return fail("Create temporary file failed",GetLastError());
    Temp temp{file};
    std::wstring exe(32768,L'\0');
    DWORD n=GetModuleFileNameW(nullptr,exe.data(),DWORD(exe.size()));
    if(!n||n>=exe.size())return fail("Executable path unavailable",GetLastError());
    exe.resize(n);
    std::wstring command=quote_windows_arg(exe)+L" "+worker+L" "+quote_windows_arg(mic.id)+L" "+quote_windows_arg(hp.id)+L" "+
        std::to_wstring(seconds)+L" "+std::to_wstring(stage)+L" "+quote_windows_arg(temp.path.wstring());
    // Keep the worker lifetime scoped to the parent so closing PowerMix also
    // closes an active worker. Do not launch when that guarantee is unavailable.
    Handle job{CreateJobObjectW(nullptr,nullptr)};
    if(!job.h)return fail("Create worker job failed",GetLastError());
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags=JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if(!SetInformationJobObject(job.h,JobObjectExtendedLimitInformation,&limits,sizeof(limits)))
        return fail("Configure worker job failed",GetLastError());
    STARTUPINFOW si{};si.cb=sizeof(si);PROCESS_INFORMATION pi{};
    if(!CreateProcessW(exe.c_str(),command.data(),nullptr,nullptr,FALSE,
            CREATE_NO_WINDOW|CREATE_SUSPENDED,nullptr,nullptr,&si,&pi))return fail("Create worker process failed",GetLastError());
    Handle process{pi.hProcess},thread{pi.hThread};
    if(!AssignProcessToJobObject(job.h,process.h)){
        auto error=GetLastError();TerminateProcess(process.h,1);WaitForSingleObject(process.h,5000);
        return fail("Assign worker job failed",error);
    }
    if(ResumeThread(thread.h)==DWORD(-1))return fail("Resume worker process failed",GetLastError());
    auto wait=WaitForSingleObject(process.h,DWORD((seconds*2+30)*1000));
    if(wait!=WAIT_OBJECT_0){
        auto error=wait==WAIT_TIMEOUT?ERROR_TIMEOUT:GetLastError();
        TerminateJobObject(job.h,1);WaitForSingleObject(process.h,5000);
        return fail("Worker timed out or wait failed",error);
    }
    DWORD code=0;
    if(!GetExitCodeProcess(process.h,&code))return fail("Read worker exit code failed",GetLastError());
    std::ostringstream hex;hex<<"0x"<<std::uppercase<<std::hex<<code;
    if(code!=0)return {false,"{\"error\":\"Worker exited unsuccessfully\",\"exit_code\":"+std::to_string(code)+",\"exit_code_hex\":"+q(hex.str())+"}"};
    std::error_code ec;auto size=std::filesystem::file_size(temp.path,ec);
    if(ec||size<2||size>1024*1024)return fail("Missing or invalid worker report",ERROR_INVALID_DATA);
    std::ifstream in(temp.path,std::ios::binary);
    std::string payload((std::istreambuf_iterator<char>(in)),std::istreambuf_iterator<char>());
    if(payload.size()!=size||payload.front()!='{'||payload.back()!='}')return fail("Incomplete worker report",ERROR_INVALID_DATA);
    return {true,std::move(payload)};
}
}
inline std::string scheduling_supervised(const Endpoint& mic,const Endpoint& hp,int seconds,bool experimental_clock){
    if(!mic.capture||hp.capture||seconds<5||seconds>120)throw std::runtime_error("Invalid scheduling endpoints or duration");
    std::ostringstream filename;filename<<"PowerMix-schedule-progress-"
        <<std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count()
        <<"-"<<GetCurrentProcessId()<<".jsonl";
    std::ofstream journal(filename.str(),std::ios::binary|std::ios::trunc);
    if(!journal)throw std::runtime_error("Cannot create scheduling progress log");
    auto checkpoint=[&](const std::string& line){journal<<line<<"\n"<<std::flush;if(!journal)throw std::runtime_error("Cannot write scheduling progress log");};
    std::cout<<"Progress log: "<<filename.str()<<"\n"<<std::flush;
    const char* names[]={"event_normal","event_high","event_high_distinct_logical_cpus","event_high_hybrid_clock_poll",
        "event_high_distinct_logical_cpus_hybrid","shared_device_clock_capture","shared_device_clock_render"};
    std::ostringstream o;o<<"{\"microphone\":"<<q(mic.name)<<",\"headphones\":"<<q(hp.name)
        <<",\"seconds_per_trial\":"<<seconds<<",\"worker_process_isolation\":true,\"experimental_clock_opt_in\":"
        <<(experimental_clock?"true":"false")<<",\"journal\":"<<q(filename.str())<<",\"stages\":[";
    bool first=true,exclusive_crash=false,clock_crash=false;
    for(int stage=0;stage<7;stage++){
        if(!first)o<<",";first=false;
        std::string key="{\"stage\":"+q(names[stage]);
        if((stage>=5&&!experimental_clock)||(stage<5&&exclusive_crash)||(stage==6&&clock_crash)){
            auto reason=stage>=5&&!experimental_clock?"Experimental shared hardware clock disabled by default":"Prior worker failed; related stages skipped";
            auto line=key+",\"status\":\"skipped\",\"reason\":"+q(reason)+"}";
            o<<line;checkpoint(line);continue;
        }
        std::cout<<"  "<<names[stage]<<" ... "<<std::flush;
        checkpoint(key+",\"status\":\"started\"}");
        auto r=schedule_detail::child(mic,hp,seconds,stage);
        auto line=key+",\"status\":"+q(r.ok?"completed":"worker_failed")+",\"result\":"+r.json+"}";
        o<<line;checkpoint(line);
        std::cout<<(r.ok?"completed":"worker failed; report preserved")<<"\n"<<std::flush;
        if(!r.ok){if(stage<5)exclusive_crash=true;else clock_crash=true;}
    }
    o<<"],\"note\":\"Exclusive event scheduling first. Shared device-position probe is opt-in, isolated and last. No mapped KS buffer streaming, acoustic latency, or game load measurement.\"}";
    return o.str();
}
// Active WaveRT tests use the same process boundary and per-stage checkpointing
// as the proven v0.1.5 scheduling recovery. No guessed pin IDs or paths cross it.
inline std::string wavert_supervised(const Endpoint& mic,const Endpoint& hp,int seconds){
    if(!mic.capture||hp.capture||seconds<3||seconds>30)throw std::runtime_error("Invalid WaveRT endpoints or duration");
    std::ostringstream filename;filename<<"PowerMix-wavert-progress-"
        <<std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count()
        <<"-"<<GetCurrentProcessId()<<".jsonl";
    std::ofstream journal(filename.str(),std::ios::binary|std::ios::trunc);
    if(!journal)throw std::runtime_error("Cannot create WaveRT progress log");
    auto checkpoint=[&](const std::string& line){journal<<line<<"\n"<<std::flush;if(!journal)throw std::runtime_error("Cannot write WaveRT progress log");};
    std::cout<<"Progress log: "<<filename.str()<<"\n"<<std::flush;
    std::ostringstream o;o<<"{\"microphone\":"<<q(mic.name)<<",\"headphones\":"<<q(hp.name)<<",\"seconds_per_trial\":"<<seconds
        <<",\"worker_process_isolation\":true,\"journal\":"<<q(filename.str())<<",\"stages\":[";
    bool first=true;
    auto run=[&](const std::string& label,int stage,int duration,const wchar_t* worker=L"--wavert-stage"){
        if(!first)o<<",";first=false;
        auto key="{\"stage\":"+q(label);
        std::cout<<"  "<<label<<" ... "<<std::flush;
        checkpoint(key+",\"status\":\"started\"}");
        auto r=schedule_detail::child(mic,hp,duration,stage,worker);
        auto line=key+",\"status\":"+q(r.ok?"completed":"worker_failed")+",\"result\":"+r.json+"}";
        o<<line;checkpoint(line);
        std::cout<<(r.ok?"completed":"worker failed; report preserved")<<"\n"<<std::flush;
        return r;
    };
    // Only explicit top-level grades influence the sweep. Discovery-only
    // capture is not an active verified result and cannot seed duplex.
    auto pass=[](const schedule_detail::ChildResult& r){
        return r.ok&&r.json.starts_with("{\"active_verified\":true,");
    };
    auto exploratory=[](const schedule_detail::ChildResult& r){
        return r.ok&&r.json.starts_with("{\"active_verified\":false,\"active_discovery_candidate\":true,");
    };
    auto safe_to_continue=[](const schedule_detail::ChildResult& r){
        if(!r.ok)return false;
        // The worker emits these flags before any hardware data.
        auto end=r.json.find(",\"stage\":");
        return end!=std::string::npos&&r.json.substr(0,end).ends_with(",\"active_safe_to_continue\":true");
    };
    int best_capture=-1,best_capture_exploratory=-1;
    bool unsafe=false;
    auto run_safe=[&](const std::string& label,int id,int duration){
        auto r=run(label,id,duration);
        if(!safe_to_continue(r))unsafe=true;
        return r;
    };
    auto functional=[&](const schedule_detail::ChildResult& r){return pass(r)||exploratory(r);};
    auto shadow=[](const schedule_detail::ChildResult& r){
        const std::string key="\"shadow_candidate_mask\":";
        auto at=r.json.find(key);
        if(!r.ok||at==std::string::npos)return 0;
        at+=key.size();
        if(at>=r.json.size()||r.json[at]<'0'||r.json[at]>'9')return 0;
        int value=0;
        for(;at<r.json.size()&&r.json[at]>='0'&&r.json[at]<='9';at++){
            value=value*10+(r.json[at]-'0');if(value>8191)return 0;
        }
        return value;
    };
    auto control=run_safe("native_cyclic_control",plain_render_stage(0),seconds);
    const bool native=pass(control)&&!unsafe;
    struct FinalGrade{bool functional=false,strict=false;int shadow_ms=0;};
    auto grade=[&](const char* label,int stage,int duration){
        FinalGrade g;if(unsafe)return g;
        auto r=run_safe(label,stage,duration);
        g.functional=functional(r)&&!unsafe;g.strict=pass(r)&&!unsafe;
        if(g.functional)g.shadow_ms=shadow(r);
        return g;
    };
    FinalGrade watchdog_idle,precision_idle,watchdog_load,precision_load;
    if(native&&!unsafe){
        watchdog_idle=grade("mixed_watchdog_idle",final_watchdog_idle,30);
        precision_idle=grade("mixed_precision_idle",final_precision_idle,30);
        watchdog_load=grade("mixed_watchdog_cpu_pressure",final_watchdog_load,45);
        precision_load=grade("mixed_precision_cpu_pressure",final_precision_load,45);
    }
    auto wi=grade("wasapi_exclusive_duplex_idle",final_wasapi_idle,30);
    auto wl=grade("wasapi_exclusive_duplex_cpu_pressure",final_wasapi_load,45);
    auto combined=[](const FinalGrade& a,const FinalGrade& b){
        if(!a.functional||!b.functional)return 0;
        auto common=a.shadow_ms&b.shadow_ms;
        for(int ms=1;ms<=12;ms++)if(common&(1<<ms))return ms;
        return 0;
    };
    int watchdog=combined(watchdog_idle,watchdog_load),precision=combined(precision_idle,precision_load);
    auto num=[](int v){return v?std::to_string(v):"null";};
    o<<"],\"final_validation\":true,\"native_cyclic_control_verified\":"<<(native?"true":"false")
      <<",\"mixed_watchdog_idle_functional\":"<<(watchdog_idle.functional?"true":"false")
      <<",\"mixed_watchdog_load_functional\":"<<(watchdog_load.functional?"true":"false")
      <<",\"mixed_precision_idle_functional\":"<<(precision_idle.functional?"true":"false")
      <<",\"mixed_precision_load_functional\":"<<(precision_load.functional?"true":"false")
      <<",\"mixed_watchdog_minimum_shadow_both_ms\":"<<num(watchdog)
      <<",\"mixed_precision_minimum_shadow_both_ms\":"<<num(precision)
      <<",\"supported_wasapi_idle_functional\":"<<(wi.functional?"true":"false")
      <<",\"supported_wasapi_load_functional\":"<<(wl.functional?"true":"false")
      <<",\"supported_wasapi_idle_strict\":"<<(wi.strict?"true":"false")
      <<",\"supported_wasapi_load_strict\":"<<(wl.strict?"true":"false")
      <<",\"direct_trials_stopped_for_safety\":"<<(unsafe?"true":"false")
      <<",\"note\":\"Final validation: fixed 30 second idle and 45 second synthetic CPU pressure trials. Shadow targets are not live DMA writes or acoustic latency. No voice engine or networking. Synthetic arithmetic pressure is not a CS2 benchmark.\"}";
    return o.str();
}

inline std::string acoustic_supervised(const Endpoint& mic,const Endpoint& hp){
    auto r=schedule_detail::child(mic,hp,8,acoustic_stage,L"--wavert-stage");
    return "{\"worker_completed\":"+std::string(r.ok?"true":"false")+",\"calibration\":"+r.json+"}";
}

}
