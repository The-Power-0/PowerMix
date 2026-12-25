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
    bool unsafe=false,plain_verified=false,lead_verified=false,precision_verified=false,spin_verified=false,large_verified=false;
    bool cap_verified[4]={};
    WaveProfile cap_profiles[4]={};
    WaveProfile capture_profile=WaveProfile::hybrid;
    const char* sizes[]={"5ms","2ms","1ms","0.5ms"};
    auto run_safe=[&](const std::string& label,int id,int duration){
        auto r=run(label,id,duration);
        if(!safe_to_continue(r))unsafe=true;
        return r;
    };
    auto trial=[&](const std::string& label,int base,WaveProfile profile,int duration){
        return run_safe(label+"_"+wave_profile_name(profile),wave_stage_id(base,profile),duration);
    };
    // Reproduce the verified PCM16 traditional cyclic render and compare
    // read-only paired driver queries against the control without extra IOCTLs.
    auto plain=run_safe("render_plain_cyclic_control_pcm16",plain_render_stage(0),seconds);
    plain_verified=pass(plain)&&!unsafe;
    if(!unsafe){
        auto lead=run_safe("render_plain_cyclic_shadow_lead_pcm16",plain_lead_stage,std::max(10,seconds));
        lead_verified=pass(lead)&&!unsafe;
    }
    if(plain_verified&&!unsafe){
        auto r=run_safe("render_precision_shadow_lead_pcm16",precision_lead_stage,std::max(10,seconds));
        precision_verified=pass(r)&&!unsafe;
        if(!unsafe){
            r=run_safe("render_spin_shadow_lead_pcm16",spin_lead_stage,10);
            spin_verified=pass(r)&&!unsafe;
        }
    }
    bool mixed_strict=false,mixed_functional=false,mixed_long_functional=false;
    if(plain_verified&&!unsafe){
        auto r=run_safe("wasapi_capture_native_render_precision",wasapi_precision_stage,10);
        mixed_strict=pass(r)&&!unsafe;
        mixed_functional=(pass(r)||exploratory(r))&&!unsafe;
        if(!unsafe){
            auto lr=run_safe("wasapi_capture_native_render_watchdog_reliability",wasapi_watchdog_stage,std::max(20,seconds));
            mixed_long_functional=(pass(lr)||exploratory(lr))&&!unsafe;
            mixed_strict=mixed_strict||(pass(lr)&&!unsafe);
        }
        if(spin_verified&&!unsafe){
            auto sr=run_safe("wasapi_capture_native_render_spin_control",wasapi_spin_stage,10);
            mixed_functional=mixed_functional||((pass(sr)||exploratory(sr))&&!unsafe);
            mixed_strict=mixed_strict||(pass(sr)&&!unsafe);
        }
    }
    for(int i=0;i<4&&!unsafe;i++){
        auto label=std::string("capture_")+sizes[i];
        auto r=trial(label,1+i,capture_profile,seconds);
        bool candidate=exploratory(r);
        WaveProfile candidate_profile=capture_profile;
        if(!pass(r)&&!unsafe){
            auto alternate=capture_profile==WaveProfile::spin_affinity?WaveProfile::hybrid:WaveProfile::spin_affinity;
            r=trial(label+"_retry",1+i,alternate,seconds);
            if(pass(r))capture_profile=alternate;
            else if(exploratory(r)){candidate=true;candidate_profile=alternate;}
        }
        if(unsafe)break;
        if(pass(r)){
            best_capture=i;cap_verified[i]=true;cap_profiles[i]=capture_profile;
            best_capture_exploratory=i;
        }else if(candidate){
            // At least 99% observed-time coverage, nominal segment progress
            // and DMA event rate. No missing-lap inference; discovery only.
            best_capture_exploratory=i;capture_profile=candidate_profile;
        }else break;
    }
    bool direct_pair=false,long_pair=false,large_duplex_verified=false;
    int pair_capture=-1;
    if(best_capture>=0&&plain_verified&&!unsafe){
        // Only strictly verified capture sizes are retried. Render always
        // uses a yielding watchdog; spin is bounded to ten-second capture.
        for(int cap=best_capture;cap>=0&&!unsafe&&!direct_pair;--cap){
            if(!cap_verified[cap])continue;
            const bool spin=cap_profiles[cap]==WaveProfile::spin_affinity;
            auto pair=[&](bool use_spin){
                return run_safe(std::string("duplex_plain_cyclic_")+sizes[cap]+
                    (use_spin?"_capture_spin":"_capture_hybrid"),
                    mixed_duplex_stage(cap,use_spin),10);
            };
            auto r=pair(spin);
            if(!pass(r)&&!unsafe)r=pair(!spin);
            if(pass(r)&&!unsafe){direct_pair=true;pair_capture=cap;}
        }
        // A separate longer low-CPU check never extrapolates a spin pass.
        if(direct_pair&&!unsafe){
            auto r=run_safe(std::string("duplex_plain_cyclic_reliability_")+sizes[pair_capture]+"_capture_hybrid",
                mixed_duplex_stage(pair_capture,false),std::max(20,seconds));
            long_pair=pass(r)&&!unsafe;
        }
    }
    if(!direct_pair&&plain_verified&&!unsafe){
        auto r=run_safe("capture_larger_ring_control",large_capture_stage,seconds);
        large_verified=pass(r)&&!unsafe;
        if(large_verified&&!unsafe){
            auto lr=run_safe("native_duplex_larger_ring_precision_reliability",large_duplex_stage,std::max(20,seconds));
            large_duplex_verified=pass(lr)&&!unsafe;
        }
    }
    bool fallback=!direct_pair&&!large_duplex_verified&&!mixed_long_functional;
    if(fallback&&!unsafe)run("wasapi_exclusive_high_mmcss_fallback",1,std::max(10,seconds),L"--schedule-stage");
    const int frames[]={240,96,48,24};
    o<<"],\"best_capture_requested_frames\":"<<(best_capture<0?"null":std::to_string(frames[best_capture]))
      <<",\"best_capture_exploratory_requested_frames\":"<<(best_capture_exploratory<0?"null":std::to_string(frames[best_capture_exploratory]))
      <<",\"best_render_requested_frames\":null"
      <<",\"best_render_container_bits\":"<<(plain_verified?"16":"null")
      <<",\"plain_cyclic_pcm16_control_verified\":"<<(plain_verified?"true":"false")
      <<",\"plain_cyclic_pcm24in32_control_verified\":null"
      <<",\"plain_cyclic_lead_stream_verified\":"<<(lead_verified?"true":"false")
      <<",\"precision_render_stream_verified\":"<<(precision_verified?"true":"false")
      <<",\"spin_render_stream_verified\":"<<(spin_verified?"true":"false")
      <<",\"wasapi_native_short_functional\":"<<(mixed_functional?"true":"false")
      <<",\"wasapi_native_strict_any\":"<<(mixed_strict?"true":"false")
      <<",\"wasapi_native_long_watchdog_functional\":"<<(mixed_long_functional?"true":"false")
      <<",\"larger_capture_control_verified\":"<<(large_verified?"true":"false")
      <<",\"larger_native_duplex_verified\":"<<(large_duplex_verified?"true":"false")
      <<",\"best_plain_render_requested_frames\":"<<(plain_verified?"480":"null")
      <<",\"verified_duplex_longer_low_cpu_profile\":"<<(long_pair?"true":"false")
      <<",\"verified_duplex\":"<<(direct_pair?"true":"false")
      <<",\"duplex_capture_requested_frames\":"<<(pair_capture<0?"null":std::to_string(frames[pair_capture]))
      <<",\"duplex_render_requested_frames\":"<<(direct_pair?"480":"null")
      <<",\"duplex_render_buffer_interface\":"<<(direct_pair?q("plain_cyclic"):"null")
      <<",\"stopped_allocation_sweep_skipped\":true"
      <<",\"direct_trials_stopped_for_safety\":"<<(unsafe?"true":"false")
      <<",\"wasapi_fallback_attempted\":"<<(fallback&&!unsafe?"true":"false")
      <<",\"note\":\"Diagnostic only: validated read-only position register or IOCTL, capture packet metadata and silent render, no recorded/monitored voice or game audio. Mixed WASAPI capture discards all PCM; its functional and strict outcomes are distinct from native duplex. Plain PCM16 cyclic playback seeds mixed duplex only after a verified control, with notification capture from a strictly verified size. Paired driver cursors and shadow targets are separate from stream progression; no live PCM writes. Longer hybrid test is separately graded. Buffer duration is not acoustic latency. No new driver or system configuration changes.\"}";
    return o.str();
}

}
