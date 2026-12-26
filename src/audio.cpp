#include "audio.hpp"
#include "virtual_identity.hpp"
#include "advanced.hpp"
#include "bridge.hpp"
#include "tuning.hpp"
#include "lowlevel.hpp"
#include "latency_math.hpp"
#include "calibration_math.hpp"
#include "voice.hpp"
#include <thread>
#include <atomic>
#include <set>
#include <tuple>
#include <cstring>
#include <array>
#include "core.hpp"
#include <windows.h>
#include <mmreg.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <avrt.h>
#include <functiondiscoverykeys_devpkey.h>
#include <wrl/client.h>
#include <chrono>
#include <iostream>
#include <memory>
#include <sstream>

using Microsoft::WRL::ComPtr;
namespace pm {
namespace {
using Clock=std::chrono::steady_clock;
struct TaskFree { void operator()(void* p)const noexcept {CoTaskMemFree(p);} };
using Format=std::unique_ptr<WAVEFORMATEX,TaskFree>;
std::string utf8(const std::wstring& s) {
    if(s.empty()) return {};
    int n=WideCharToMultiByte(CP_UTF8,0,s.data(),int(s.size()),nullptr,0,nullptr,nullptr);
    if(n<=0) return "(invalid name)";
    std::string r(size_t(n),'\0');
    WideCharToMultiByte(CP_UTF8,0,s.data(),int(s.size()),r.data(),n,nullptr,nullptr);
    return r;
}
std::string hrstr(HRESULT hr) {
    std::ostringstream s; s<<"0x"<<std::hex<<std::uppercase<<static_cast<uint32_t>(hr);return s.str();
}
void check(HRESULT hr,const char* where) {
    if(FAILED(hr)) throw std::runtime_error(std::string(where)+": "+hrstr(hr));
}
ComPtr<IMMDeviceEnumerator> enumerator() {
    ComPtr<IMMDeviceEnumerator> p;
    check(CoCreateInstance(__uuidof(MMDeviceEnumerator),nullptr,CLSCTX_ALL,IID_PPV_ARGS(p.GetAddressOf())),"Audio device enumeration");
    return p;
}
ComPtr<IAudioClient3> client_for(const Endpoint& ep,bool raw, AUDIO_STREAM_CATEGORY category=AudioCategory_Other) {
    auto en=enumerator(); ComPtr<IMMDevice> dev;
    check(en->GetDevice(ep.id.c_str(),dev.GetAddressOf()),"GetDevice");
    ComPtr<IAudioClient3> c;
    check(dev->Activate(__uuidof(IAudioClient3),CLSCTX_ALL,nullptr,reinterpret_cast<void**>(c.GetAddressOf())),"Activate IAudioClient3");
    AudioClientProperties p{};p.cbSize=sizeof(p);p.bIsOffload=FALSE;p.eCategory=category;
    p.Options=raw?AUDCLNT_STREAMOPTIONS_RAW:AUDCLNT_STREAMOPTIONS_NONE;
    check(c->SetClientProperties(&p),raw?"Set raw properties":"Set client properties");
    return c;
}
Format mix_format(IAudioClient3* c) {
    WAVEFORMATEX* p=nullptr;
    check(c->GetMixFormat(&p),"GetMixFormat");
    return Format(p);
}
struct Periods { UINT32 normal{},fundamental{},minimum{},maximum{}; };
Periods periods(IAudioClient3* c,WAVEFORMATEX* fmt) {
    Periods p; check(c->GetSharedModeEnginePeriod(fmt,&p.normal,&p.fundamental,&p.minimum,&p.maximum),"GetSharedModeEnginePeriod");return p;
}
std::string describe(const Endpoint& ep,bool raw) {
    std::ostringstream o;
    try {
        auto c=client_for(ep,raw);auto fmt=mix_format(c.Get());auto p=periods(c.Get(),fmt.get());
        auto r=fmt->nSamplesPerSec;
        WAVEFORMATEX* current=nullptr;UINT32 cur=0;
        auto ch=c->GetCurrentSharedModeEnginePeriod(&current,&cur);
        Format actual(current);
        REFERENCE_TIME norm=0,min=0;
        auto dh=c->GetDevicePeriod(&norm,&min);
        WAVEFORMATEX pcm{};pcm.wFormatTag=WAVE_FORMAT_PCM;pcm.nChannels=ep.capture?1:2;
        pcm.nSamplesPerSec=48000;pcm.wBitsPerSample=16;
        pcm.nBlockAlign=WORD(pcm.nChannels*2);pcm.nAvgBytesPerSec=pcm.nSamplesPerSec*pcm.nBlockAlign;
        auto x=c->IsFormatSupported(AUDCLNT_SHAREMODE_EXCLUSIVE,&pcm,nullptr);
        o<<"{\"query_ok\":true,\"mix_rate_hz\":"<<r<<",\"mix_channels\":"<<fmt->nChannels
         <<",\"mix_container_bits\":"<<fmt->wBitsPerSample<<",\"default_frames\":"<<p.normal
         <<",\"fundamental_frames\":"<<p.fundamental<<",\"min_frames\":"<<p.minimum<<",\"max_frames\":"<<p.maximum
         <<",\"default_period_ms\":"<<number(ms(p.normal,r))<<",\"min_period_ms\":"<<number(ms(p.minimum,r))
         <<",\"current_frames\":"<<(SUCCEEDED(ch)?std::to_string(cur):"null")
         <<",\"current_rate_hz\":"<<(SUCCEEDED(ch)&&actual?std::to_string(actual->nSamplesPerSec):"null")
         <<",\"current_period_ms\":"<<(SUCCEEDED(ch)&&actual?number(ms(cur,actual->nSamplesPerSec)):"null")
         <<",\"legacy_device_default_ms\":"<<(SUCCEEDED(dh)?number(norm/10000.0):"null")
         <<",\"legacy_device_min_ms\":"<<(SUCCEEDED(dh)?number(min/10000.0):"null")
         <<",\"exclusive_pcm16_48khz_format_supported\":"<<(x==S_OK?"true":"false")
         <<",\"exclusive_format_hresult\":"<<q(hrstr(x))<<"}";
    } catch(const std::exception& e){o<<"{\"query_ok\":false,\"error\":"<<q(e.what())<<"}";}
    return o.str();
}
struct Handle { HANDLE h{}; ~Handle(){if(h)CloseHandle(h);} };
struct Mmcss { HANDLE h{}; Mmcss(){DWORD task=0;h=AvSetMmThreadCharacteristicsW(L"Pro Audio",&task);}~Mmcss(){if(h)AvRevertMmThreadCharacteristics(h);} };
struct StopStream { IAudioClient3* c{}; ~StopStream(){if(c)c->Stop();} };
uint64_t filetime(FILETIME t){return uint64_t(t.dwHighDateTime)*0x100000000ull+t.dwLowDateTime;}
uint64_t threadtime(){
    FILETIME a,b,k,u;return GetThreadTimes(GetCurrentThread(),&a,&b,&k,&u)?filetime(k)+filetime(u):0;
}
std::string exercise(const Endpoint& ep,bool raw,bool minimum,int seconds) {
    std::ostringstream o;
    o<<"{\"raw\":"<<(raw?"true":"false")<<",\"requested_period\":"<<q(minimum?"minimum":"default");
    try {
        auto c=client_for(ep,raw);auto fmt=mix_format(c.Get());auto p=periods(c.Get(),fmt.get());
        const auto frames=minimum?p.minimum:p.normal;
        o<<",\"requested_frames\":"<<frames<<",\"requested_period_ms\":"<<number(ms(frames,fmt->nSamplesPerSec));
        Handle ev{CreateEventW(nullptr,FALSE,FALSE,nullptr)};
        if(!ev.h)throw std::runtime_error("CreateEvent failed");
        check(c->InitializeSharedAudioStream(AUDCLNT_STREAMFLAGS_EVENTCALLBACK,
            frames,fmt.get(),nullptr),"InitializeSharedAudioStream (another app may lock the engine period)");
        check(c->SetEventHandle(ev.h),"SetEventHandle");
        UINT32 capacity=0;check(c->GetBufferSize(&capacity),"GetBufferSize");
        REFERENCE_TIME latency=0;auto lh=c->GetStreamLatency(&latency);
        WAVEFORMATEX* cf=nullptr;UINT32 current_frames=0;
        auto ph=c->GetCurrentSharedModeEnginePeriod(&cf,&current_frames);Format current(cf);
        ComPtr<IAudioCaptureClient> capture;ComPtr<IAudioRenderClient> render;
        if(ep.capture)check(c->GetService(IID_PPV_ARGS(capture.GetAddressOf())),"Get capture service");
        else {
            check(c->GetService(IID_PPV_ARGS(render.GetAddressOf())),"Get render service");
            BYTE* b=nullptr;check(render->GetBuffer(capacity,&b),"Prime render");
            check(render->ReleaseBuffer(capacity,AUDCLNT_BUFFERFLAGS_SILENT),"Prime silence");
        }
        ComPtr<IAudioClock> clock;UINT64 freq=0;
        if(SUCCEEDED(c->GetService(IID_PPV_ARGS(clock.GetAddressOf()))))clock->GetFrequency(&freq);
        std::vector<double> gaps;gaps.reserve(size_t(seconds)*2000);
        Mmcss priority;
        check(c->Start(),"Start");StopStream stop{c.Get()};
        const auto start=Clock::now(); auto last=start;
        auto cpu0=threadtime();
        uint64_t events=0,timeouts=0,packets=0,discontinuities=0,starved=0,sample_frames=0,timestamp_errors=0;
        UINT64 first_pos=0,first_qpc=0,last_pos=0,last_qpc=0;bool first_clock=false;
        while(Clock::now()-start<std::chrono::seconds(seconds)) {
            DWORD result=WaitForSingleObject(ev.h,100);
            if(result==WAIT_TIMEOUT){++timeouts;continue;}
            if(result!=WAIT_OBJECT_0)throw std::runtime_error("Audio event wait failed");
            auto now=Clock::now();
            if(events && gaps.size()<size_t(seconds)*2000)gaps.push_back(std::chrono::duration<double,std::milli>(now-last).count());
            last=now;++events;
            if(capture) {
                UINT32 n=0;
                check(capture->GetNextPacketSize(&n),"GetNextPacketSize");
                while(n) {
                    BYTE* data=nullptr;UINT32 received=0;DWORD flags=0;
                    check(capture->GetBuffer(&data,&received,&flags,nullptr,nullptr),"Capture GetBuffer");
                    if(packets && (flags&AUDCLNT_BUFFERFLAGS_DATA_DISCONTINUITY))++discontinuities;
                    if(flags&AUDCLNT_BUFFERFLAGS_TIMESTAMP_ERROR)++timestamp_errors;
                    sample_frames+=received;++packets;
                    // No audio is saved, processed, transmitted, or played.
                    check(capture->ReleaseBuffer(received),"Capture ReleaseBuffer");
                    check(capture->GetNextPacketSize(&n),"GetNextPacketSize");
                }
            } else {
                UINT32 padding=0;check(c->GetCurrentPadding(&padding),"GetCurrentPadding");
                if(padding>capacity)throw std::runtime_error("Unexpected render padding");
                if(events>1 && padding==0)++starved;
                const auto n=capacity-padding;
                if(n) {BYTE* b=nullptr;check(render->GetBuffer(n,&b),"Render GetBuffer");check(render->ReleaseBuffer(n,AUDCLNT_BUFFERFLAGS_SILENT),"Render silence");sample_frames+=n;}
            }
            if(clock && freq) {
                UINT64 pos=0,t=0;
                if(SUCCEEDED(clock->GetPosition(&pos,&t)) && t) {
                    if(!first_clock){first_pos=pos;first_qpc=t;first_clock=true;}
                    last_pos=pos;last_qpc=t;
                }
            }
        }
        auto elapsed=std::chrono::duration<double>(Clock::now()-start).count();
        auto cpu1=threadtime();
        auto stop_result=c->Stop();stop.c=nullptr;
        const bool matches=SUCCEEDED(ph) && current && current_frames==frames && current->nSamplesPerSec==fmt->nSamplesPerSec;
        double ppm=std::numeric_limits<double>::quiet_NaN();
        if(first_clock && last_qpc>first_qpc && last_pos>=first_pos && freq)
            ppm=((double(last_pos-first_pos)/freq)/(double(last_qpc-first_qpc)/10000000.0)-1.0)*1000000.0;
        o<<",\"completed\":true,\"actual_engine_frames\":"<<(SUCCEEDED(ph)?std::to_string(current_frames):"null")
         <<",\"actual_engine_period_ms\":"<<(SUCCEEDED(ph)&&current?number(ms(current_frames,current->nSamplesPerSec)):"null")
         <<",\"actual_period_matches_request\":"<<(matches?"true":"false")
         <<",\"stop_hresult\":"<<q(hrstr(stop_result))
         <<",\"allocated_buffer_frames\":"<<capacity<<",\"allocated_buffer_ms\":"<<number(ms(capacity,fmt->nSamplesPerSec))
         <<",\"reported_max_stream_latency_ms\":"<<(SUCCEEDED(lh)?number(latency/10000.0):"null")
         <<",\"elapsed_seconds\":"<<number(elapsed)<<",\"events\":"<<events<<",\"event_timeouts\":"<<timeouts
         <<",\"frames_transferred\":"<<sample_frames<<",\"capture_packets\":"<<packets<<",\"capture_discontinuities\":"<<discontinuities
         <<",\"capture_timestamp_errors\":"<<timestamp_errors<<",\"render_zero_padding_observations\":"<<starved
         <<",\"callback_gap_p50_ms\":"<<number(percentile(gaps,.50))<<",\"callback_gap_p95_ms\":"<<number(percentile(gaps,.95))
         <<",\"callback_gap_max_ms\":"<<number(percentile(gaps,1))
         <<",\"mmcss_active\":"<<(priority.h?"true":"false")
         <<",\"test_thread_cpu_percent\":"<<(cpu1>=cpu0&&cpu0?number(double(cpu1-cpu0)/10000000.0/elapsed*100):"null")
         <<",\"device_clock_vs_qpc_ppm_estimate\":"<<number(ppm)
         <<",\"stable_candidate\":"<<(SUCCEEDED(stop_result) && matches && events>0 && sample_frames>0 && !timeouts && !discontinuities && !timestamp_errors && !starved?"true":"false");
    } catch(const std::exception& e){o<<",\"completed\":false,\"error\":"<<q(e.what());}
    o<<"}";return o.str();
}
}
std::vector<Endpoint> endpoints(){
    auto en=enumerator();std::vector<Endpoint> out;
    for(auto flow:{eRender,eCapture}) {
        std::wstring defaults[3];
        for(int i=0;i<3;i++) {
            ComPtr<IMMDevice> d;
            if(SUCCEEDED(en->GetDefaultAudioEndpoint(flow,static_cast<ERole>(i),d.GetAddressOf()))) {
                LPWSTR id=nullptr;if(SUCCEEDED(d->GetId(&id))){defaults[i]=id;CoTaskMemFree(id);}
            }
        }
        ComPtr<IMMDeviceCollection> collection;
        check(en->EnumAudioEndpoints(flow,DEVICE_STATE_ACTIVE,collection.GetAddressOf()),"EnumAudioEndpoints");
        UINT count=0;check(collection->GetCount(&count),"GetCount");
        for(UINT i=0;i<count;i++){
            ComPtr<IMMDevice> d;if(FAILED(collection->Item(i,d.GetAddressOf())))continue;
            LPWSTR id=nullptr;if(FAILED(d->GetId(&id)))continue;
            Endpoint ep;ep.id=id;CoTaskMemFree(id);ep.capture=flow==eCapture;ep.direction=ep.capture?"capture":"render";
            ComPtr<IPropertyStore> props;PROPVARIANT v;PropVariantInit(&v);
            if(SUCCEEDED(d->OpenPropertyStore(STGM_READ,props.GetAddressOf())) &&
               SUCCEEDED(props->GetValue(PKEY_Device_FriendlyName,&v)) && v.vt==VT_LPWSTR && v.pwszVal)ep.name=utf8(v.pwszVal);
            PropVariantClear(&v);
            if(props && SUCCEEDED(props->GetValue(PKEY_DeviceInterface_FriendlyName,&v)) && v.vt==VT_LPWSTR && v.pwszVal)ep.adapter=utf8(v.pwszVal);
            PropVariantClear(&v);
            if(props && SUCCEEDED(props->GetValue(PKEY_Device_DeviceDesc,&v)) && v.vt==VT_LPWSTR && v.pwszVal)ep.description=utf8(v.pwszVal);
            PropVariantClear(&v);
            if(ep.name.empty())ep.name="Unnamed endpoint";
            const char* roles[]={"console","multimedia","communications"};
            for(size_t k=0;k<3;k++)if(defaults[k]==ep.id){if(!ep.roles.empty())ep.roles+=", ";ep.roles+=roles[k];}
            out.push_back(std::move(ep));
        }
    }
    return out;
}
// The public IMMDevice property store is read-only for endpoint naming.
namespace {
// Windows audio policy interface, version-qualified; optional and unsupported.
// No default-device, format, visibility or processing settings are changed.
MIDL_INTERFACE("f8679f50-850a-41cf-9c72-430f290290c8")
EndpointNamingPolicy : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE GetMixFormat(PCWSTR,WAVEFORMATEX**) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetDeviceFormat(PCWSTR,BOOL,WAVEFORMATEX**) = 0;
    virtual HRESULT STDMETHODCALLTYPE ResetDeviceFormat(PCWSTR) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetDeviceFormat(PCWSTR,WAVEFORMATEX*,WAVEFORMATEX*) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetProcessingPeriod(PCWSTR,BOOL,REFERENCE_TIME*,REFERENCE_TIME*) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetProcessingPeriod(PCWSTR,REFERENCE_TIME*) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetShareMode(PCWSTR,void*) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetShareMode(PCWSTR,void*) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetPropertyValue(PCWSTR,BOOL,const PROPERTYKEY&,PROPVARIANT*) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetPropertyValue(PCWSTR,BOOL,const PROPERTYKEY&,PROPVARIANT*) = 0;
};
const CLSID policy_class={0x870af99c,0x171d,0x4f9e,{0xaf,0x0d,0xe6,0x3d,0xf4,0x0c,0x2b,0xc9}};
}
bool brand_virtual_endpoints(){
    ComPtr<EndpointNamingPolicy> policy;
    HRESULT policy_hr=CoCreateInstance(policy_class,nullptr,CLSCTX_ALL,IID_PPV_ARGS(policy.GetAddressOf()));
    if(FAILED(policy_hr)) std::cerr<<"Endpoint naming policy unavailable: "<<hrstr(policy_hr)<<"\n";
    for(int attempt=0;attempt<40;++attempt){
        auto eps=endpoints();bool complete=true;
        for(auto role:cable_roles){auto ep=unique_cable(eps,role);if(!ep || ep->adapter.empty()){complete=false;break;}}
        if(!complete){std::this_thread::sleep_for(std::chrono::milliseconds(250));continue;}
        for(auto role:cable_roles){
            auto ep=unique_cable(eps,role);
            if(branded_endpoint(*ep)||!policy)continue;
            std::string ascii=cable_label(role);std::wstring label(ascii.begin(),ascii.end());
            PROPVARIANT value{};value.vt=VT_LPWSTR;value.pwszVal=label.data();
            // DeviceDesc is the user-editable name shown by Windows Sound Settings.
            // FriendlyName may be synthesized from DeviceDesc and the adapter name.
            HRESULT hr=policy->SetPropertyValue(ep->id.c_str(),FALSE,PKEY_Device_DeviceDesc,&value);
            std::cerr<<ascii<<" description: "<<hrstr(hr)<<"\n";
        }
        // Re-read newly opened property stores; success requires reported names.
        for(int verify=0;verify<8;++verify){
            auto verified=endpoints();bool ok=true;
            for(auto role:cable_roles){auto ep=unique_cable(verified,role);if(!ep||!branded_endpoint(*ep))ok=false;}
            if(ok)return true;
            std::this_thread::sleep_for(std::chrono::milliseconds(250));
        }
        std::cerr<<"Endpoint names not confirmed; original routes remain available.\n";
        return false;
    }
    std::cerr<<"Unique active virtual endpoint pairs not present before timeout.\n";
    return false;
}
std::string scan_audio(const std::vector<Endpoint>& list){
    std::ostringstream o;o<<"{\"endpoints\":[";
    for(size_t i=0;i<list.size();i++){
        const auto& ep=list[i];if(i)o<<",";
        o<<"{\"index\":"<<i+1<<",\"name\":"<<q(ep.name)<<",\"direction\":"<<q(ep.direction)<<",\"default_roles\":"<<q(ep.roles)
         <<",\"standard\":"<<describe(ep,false)<<",\"raw\":"<<describe(ep,true)<<"}";
    }
    o<<"]}";return o.str();
}
std::string probe_audio(const Endpoint& ep,int seconds){
    std::ostringstream o;o<<"{\"endpoint\":"<<q(ep.name)<<",\"direction\":"<<q(ep.direction)<<",\"runs\":[";
    bool first=true;
    for(bool raw:{false,true})for(bool minimum:{false,true}) {
        std::cout<<"Testing "<<(raw?"raw":"standard")<<" / "<<(minimum?"minimum":"default")<<" period ("<<seconds<<" s)...\n"<<std::flush;
        if(!first)o<<",";first=false;o<<exercise(ep,raw,minimum,seconds);
    }
    o<<"]}";return o.str();
}
}

#include "advanced.inc"

#include "tuning.inc"

#include "lowlevel.inc"

#include "voice_audio.inc"

#include "virtual_audio.inc"
