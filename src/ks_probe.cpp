#include "lowlevel.hpp"
#include "core.hpp"
#include <windows.h>
#include <winioctl.h>
#include <mmreg.h>
#include <initguid.h>
#include <ks.h>
#include <ksmedia.h>
#include <setupapi.h>
#include <mmdeviceapi.h>
#include <devicetopology.h>
#include <wrl/client.h>
#include <cstring>
#include <cwctype>
#include <cstddef>
#include <limits>
#include <set>
#include <sstream>
using Microsoft::WRL::ComPtr;
namespace pm {
namespace {
struct KsHandle{
    HANDLE h=INVALID_HANDLE_VALUE;
    ~KsHandle(){if(h!=INVALID_HANDLE_VALUE&&h)CloseHandle(h);}
    bool valid()const{return h!=INVALID_HANDLE_VALUE&&h;}
};
struct Devices{
    HDEVINFO h=INVALID_HANDLE_VALUE;
    ~Devices(){if(h!=INVALID_HANDLE_VALUE)SetupDiDestroyDeviceInfoList(h);}
};
std::string narrow(const std::wstring& s){
    if(s.empty())return {};
    int n=WideCharToMultiByte(CP_UTF8,0,s.data(),int(s.size()),nullptr,0,nullptr,nullptr);
    if(n<=0)return "Unknown";
    std::string r(size_t(n),'\0');
    WideCharToMultiByte(CP_UTF8,0,s.data(),int(s.size()),r.data(),n,nullptr,nullptr);
    return r;
}
std::wstring normalize(std::wstring s){
    if(s.rfind(L"\\??\\",0)==0)s.replace(0,4,L"\\\\?\\");
    for(auto& ch:s)ch=static_cast<wchar_t>(std::towlower(ch));
    return s;
}
std::set<std::wstring> topology_paths(const Endpoint& ep){
    std::set<std::wstring> result;
    ComPtr<IMMDeviceEnumerator> en;ComPtr<IMMDevice> d;
    ComPtr<IDeviceTopology> topology;
    if(FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator),nullptr,CLSCTX_ALL,IID_PPV_ARGS(en.GetAddressOf())))||
       FAILED(en->GetDevice(ep.id.c_str(),d.GetAddressOf()))||
       FAILED(d->Activate(__uuidof(IDeviceTopology),CLSCTX_ALL,nullptr,reinterpret_cast<void**>(topology.GetAddressOf()))))return result;
    auto add=[&](LPWSTR raw){if(raw){result.insert(normalize(raw));CoTaskMemFree(raw);}};
    UINT n=0;if(FAILED(topology->GetConnectorCount(&n)))return result;
    for(UINT i=0;i<std::min(n,32u);++i){
        ComPtr<IConnector> conn;
        if(FAILED(topology->GetConnector(i,conn.GetAddressOf())))continue;
        LPWSTR path=nullptr;if(SUCCEEDED(conn->GetDeviceIdConnectedTo(&path)))add(path);
        ComPtr<IConnector> other;ComPtr<IPart> part;ComPtr<IDeviceTopology> connected;
        if(SUCCEEDED(conn->GetConnectedTo(other.GetAddressOf()))&&SUCCEEDED(other.As(&part))&&
           SUCCEEDED(part->GetTopologyObject(connected.GetAddressOf()))){
            path=nullptr;if(SUCCEEDED(connected->GetDeviceId(&path)))add(path);
        }
    }
    return result;
}
std::wstring reg_name(HDEVINFO info,SP_DEVINFO_DATA& dev,DWORD prop){
    wchar_t name[512]{};DWORD type=0,needed=0;
    if(SetupDiGetDeviceRegistryPropertyW(info,&dev,prop,&type,reinterpret_cast<BYTE*>(name),sizeof(name),&needed)){
        name[511]=0;
        if(type==REG_SZ)return name;
    }return {};
}
struct Filter{
    std::wstring path;std::string name;
    bool mic=false,render=false;
};
std::vector<Filter> filters(const std::set<std::wstring>& mic,const std::set<std::wstring>& render){
    Devices info{SetupDiGetClassDevsW(&KSCATEGORY_AUDIO,nullptr,nullptr,DIGCF_PRESENT|DIGCF_DEVICEINTERFACE)};
    if(info.h==INVALID_HANDLE_VALUE)throw std::runtime_error("SetupDiGetClassDevsW: "+std::to_string(GetLastError()));
    std::vector<Filter> result;
    std::set<std::wstring> seen;
    for(DWORD i=0;i<128;i++){
        SP_DEVICE_INTERFACE_DATA iface{};iface.cbSize=sizeof(iface);
        if(!SetupDiEnumDeviceInterfaces(info.h,nullptr,&KSCATEGORY_AUDIO,i,&iface)){
            if(GetLastError()==ERROR_NO_MORE_ITEMS)break;
            continue;
        }
        DWORD size=0;SetupDiGetDeviceInterfaceDetailW(info.h,&iface,nullptr,0,&size,nullptr);
        if(size<sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W)||size>65536)continue;
        std::vector<BYTE> bytes(size);
        auto* detail=reinterpret_cast<SP_DEVICE_INTERFACE_DETAIL_DATA_W*>(bytes.data());
        detail->cbSize=sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W);
        SP_DEVINFO_DATA dev{};dev.cbSize=sizeof(dev);
        if(!SetupDiGetDeviceInterfaceDetailW(info.h,&iface,detail,size,nullptr,&dev))continue;
        std::wstring path=detail->DevicePath,key=normalize(path);
        if(!seen.insert(key).second)continue;
        auto name=reg_name(info.h,dev,SPDRP_FRIENDLYNAME);
        if(name.empty())name=reg_name(info.h,dev,SPDRP_DEVICEDESC);
        result.push_back({path,name.empty()?"Unnamed KS filter":narrow(name),mic.contains(key),render.contains(key)});
    }
    return result;
}
struct IoResult{bool ok=false;DWORD bytes=0,error=0;};
IoResult property(HANDLE handle,void* input,DWORD in_size,void* output,DWORD out_size){
    KsHandle event{CreateEventW(nullptr,TRUE,FALSE,nullptr)};
    if(!event.valid())return {false,0,GetLastError()};
    OVERLAPPED ov{};ov.hEvent=event.h;DWORD n=0;
    BOOL ok=DeviceIoControl(handle,IOCTL_KS_PROPERTY,input,in_size,output,out_size,&n,&ov);
    if(ok)return {true,n,0};
    DWORD error=GetLastError();
    if(error!=ERROR_IO_PENDING)return {false,n,error};
    DWORD wait=WaitForSingleObject(event.h,1500);
    if(wait==WAIT_OBJECT_0){
        ok=GetOverlappedResult(handle,&ov,&n,FALSE);
        return {ok!=FALSE,n,ok?0:GetLastError()};
    }
    // Never free a request buffer while an asynchronous driver request is pending.
    CancelIoEx(handle,&ov);GetOverlappedResult(handle,&ov,&n,TRUE);
    return {false,0,static_cast<DWORD>(wait==WAIT_TIMEOUT?ERROR_TIMEOUT:ERROR_OPERATION_ABORTED)};
}
KSPROPERTY prop(const GUID& set,ULONG id){return {set,id,KSPROPERTY_TYPE_GET};}
KSP_PIN pin_prop(ULONG id,ULONG pin){
    KSP_PIN p{};p.Property=prop(KSPROPSETID_Pin,id);p.PinId=pin;return p;
}
template<class T> IoResult pin_value(HANDLE h,ULONG id,ULONG pin,T& out){
    auto p=pin_prop(id,pin);return property(h,&p,sizeof(p),&out,sizeof(out));
}
std::vector<KSIDENTIFIER> pin_list(HANDLE h,ULONG id,ULONG pin){
    auto p=pin_prop(id,pin);std::vector<BYTE> bytes(16384);
    auto r=property(h,&p,sizeof(p),bytes.data(),DWORD(bytes.size()));
    if(!r.ok||r.bytes<sizeof(KSMULTIPLE_ITEM)||r.bytes>bytes.size())return {};
    KSMULTIPLE_ITEM head{};std::memcpy(&head,bytes.data(),sizeof(head));
    if(head.Count>128||head.Size>r.bytes||head.Size<sizeof(head)||head.Count>(head.Size-sizeof(head))/sizeof(KSIDENTIFIER))return {};
    std::vector<KSIDENTIFIER> result(head.Count);
    if(!result.empty())std::memcpy(result.data(),bytes.data()+sizeof(head),result.size()*sizeof(KSIDENTIFIER));
    return result;
}
struct CandidatePin{
    size_t filter=0;ULONG pin=0;bool capture=false;
    KSIDENTIFIER interface_id{},medium{};
};
std::string pin_json(HANDLE h,ULONG pin,size_t index,const Filter& filter,std::vector<CandidatePin>& options){
    KSPIN_DATAFLOW flow{};KSPIN_COMMUNICATION comm{};KSPIN_CINSTANCES instances{};
    auto df=pin_value(h,KSPROPERTY_PIN_DATAFLOW,pin,flow);auto co=pin_value(h,KSPROPERTY_PIN_COMMUNICATION,pin,comm);
    auto ci=pin_value(h,KSPROPERTY_PIN_CINSTANCES,pin,instances);
    auto interfaces=pin_list(h,KSPROPERTY_PIN_INTERFACES,pin),mediums=pin_list(h,KSPROPERTY_PIN_MEDIUMS,pin);
    const KSIDENTIFIER* looped=nullptr;const KSIDENTIFIER* standard=nullptr;
    for(const auto& k:interfaces){
        if(IsEqualGUID(k.Set,KSINTERFACESETID_Standard)){
            if(k.Id==KSINTERFACE_STANDARD_LOOPED_STREAMING)looped=&k;
            if(k.Id==KSINTERFACE_STANDARD_STREAMING)standard=&k;
        }
    }
    const KSIDENTIFIER* medium=nullptr;
    for(const auto& k:mediums)if(IsEqualGUID(k.Set,KSMEDIUMSETID_Standard)){medium=&k;break;}
    bool eligible=df.ok&&co.ok&&(comm==KSPIN_COMMUNICATION_SINK||comm==KSPIN_COMMUNICATION_BOTH)&&
        (looped||standard)&&medium&&(!ci.ok||instances.CurrentCount<instances.PossibleCount);
    // Only open a host pin when the filter was matched to the exact selected
    // endpoint's connected topology identity. Never infer match by friendly name.
    if(eligible){
        if(flow==KSPIN_DATAFLOW_OUT&&filter.mic)options.push_back({index,pin,true,looped?*looped:*standard,*medium});
        if(flow==KSPIN_DATAFLOW_IN&&filter.render)options.push_back({index,pin,false,looped?*looped:*standard,*medium});
    }
    std::ostringstream o;o<<"{\"pin_id\":"<<pin
      <<",\"dataflow\":"<<(df.ok?q(flow==KSPIN_DATAFLOW_IN?"in":flow==KSPIN_DATAFLOW_OUT?"out":"unknown"):"null")
      <<",\"communication\":"<<(co.ok?std::to_string(int(comm)):"null")
      <<",\"possible_instances\":"<<(ci.ok?std::to_string(instances.PossibleCount):"null")
      <<",\"current_instances\":"<<(ci.ok?std::to_string(instances.CurrentCount):"null")
      <<",\"standard_streaming\":"<<(standard?"true":"false")<<",\"looped_streaming\":"<<(looped?"true":"false")
      <<",\"standard_medium\":"<<(medium?"true":"false")<<",\"eligible_host_pin\":"<<(eligible?"true":"false")<<"}";
    return o.str();
}
struct PinRequest{
    KSPIN_CONNECT connect{};
    KSDATAFORMAT data{};
    WAVEFORMATEXTENSIBLE wave{};
};
static_assert(offsetof(PinRequest,data)==sizeof(KSPIN_CONNECT));
static_assert(offsetof(PinRequest,wave)==sizeof(KSPIN_CONNECT)+sizeof(KSDATAFORMAT));
std::string allocation_trial(const Filter& filter,const CandidatePin& p,unsigned frames,unsigned bits){
    KsHandle fh{CreateFileW(filter.path.c_str(),GENERIC_READ|GENERIC_WRITE,FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_EXISTING,FILE_FLAG_OVERLAPPED,nullptr)};
    if(!fh.valid())return "{\"filter_open_error\":"+std::to_string(GetLastError())+"}";
    PinRequest request{};
    request.connect.Interface=p.interface_id;request.connect.Medium=p.medium;request.connect.PinId=p.pin;
    request.connect.Priority.PriorityClass=KSPRIORITY_NORMAL;request.connect.Priority.PrioritySubClass=1;
    request.data.FormatSize=sizeof(KSDATAFORMAT)+sizeof(WAVEFORMATEXTENSIBLE);
    request.data.MajorFormat=KSDATAFORMAT_TYPE_AUDIO;request.data.SubFormat=KSDATAFORMAT_SUBTYPE_PCM;
    request.data.Specifier=KSDATAFORMAT_SPECIFIER_WAVEFORMATEX;
    auto& w=request.wave.Format;
    w.wFormatTag=WAVE_FORMAT_EXTENSIBLE;w.nChannels=2;w.nSamplesPerSec=48000;w.wBitsPerSample=WORD(bits);
    w.nBlockAlign=WORD(2*(bits/8));w.nAvgBytesPerSec=w.nBlockAlign*w.nSamplesPerSec;w.cbSize=22;
    request.wave.SubFormat=KSDATAFORMAT_SUBTYPE_PCM;request.wave.dwChannelMask=SPEAKER_FRONT_LEFT|SPEAKER_FRONT_RIGHT;
    request.wave.Samples.wValidBitsPerSample=WORD(bits==32?24:bits);
    request.data.SampleSize=w.nBlockAlign;
    // Resolve the documented user-mode entry point from System32. No third-party library.
    struct KsModule { HMODULE h=LoadLibraryExW(L"ksuser.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);~KsModule(){if(h)FreeLibrary(h);} } module;
    KsHandle pin;
    using CreatePin=DWORD (WINAPI*)(HANDLE,PKSPIN_CONNECT,ACCESS_MASK,PHANDLE);
    auto create=module.h?reinterpret_cast<CreatePin>(GetProcAddress(module.h,"KsCreatePin")):nullptr;
    DWORD err=create?create(fh.h,&request.connect,p.capture?GENERIC_READ:GENERIC_WRITE,&pin.h):ERROR_PROC_NOT_FOUND;
    std::ostringstream o;o<<"{\"requested_frames\":"<<frames<<",\"requested_buffer_ms\":"<<number(ms(frames,48000))
      <<",\"format\":{\"rate_hz\":48000,\"channels\":2,\"container_bits\":"<<bits
      <<",\"valid_bits\":"<<(bits==32?24:bits)<<"},\"pin_create_error\":"<<err;
    if(err!=ERROR_SUCCESS||!pin.valid()){o<<"}";return o.str();}
    // A freshly created pin is checked to be stopped. No state changes are issued.
    KSSTATE state{};auto sp=prop(KSPROPSETID_Connection,KSPROPERTY_CONNECTION_STATE);
    auto sr=property(pin.h,&sp,sizeof(sp),&state,sizeof(state));
    o<<",\"state_query_error\":"<<sr.error<<",\"stopped\":"<<(sr.ok&&state==KSSTATE_STOP?"true":"false");
    if(!sr.ok||state!=KSSTATE_STOP){o<<",\"skipped\":\"STOP state not confirmed\"}";return o.str();}
    BOOL notification=FALSE;auto np=prop(KSPROPSETID_RtAudio,KSPROPERTY_RTAUDIO_QUERY_NOTIFICATION_SUPPORT);
    auto nr=property(pin.h,&np,sizeof(np),&notification,sizeof(notification));
    o<<",\"notification_supported\":"<<(nr.ok?(notification?"true":"false"):"null")<<",\"notification_query_error\":"<<nr.error;
    KSRTAUDIO_BUFFER_PROPERTY bp{};bp.Property=prop(KSPROPSETID_RtAudio,KSPROPERTY_RTAUDIO_BUFFER);
    bp.BaseAddress=nullptr;bp.RequestedBufferSize=frames*w.nBlockAlign;
    KSRTAUDIO_BUFFER buffer{};
    auto br=property(pin.h,&bp,sizeof(bp),&buffer,sizeof(buffer));
    o<<",\"buffer_allocation_error\":"<<br.error;
    if(br.ok&&br.bytes>=sizeof(buffer)&&buffer.BufferAddress&&buffer.ActualBufferSize&&buffer.ActualBufferSize<=w.nAvgBytesPerSec){
        o<<",\"mapping_available\":true,\"actual_buffer_bytes\":"<<buffer.ActualBufferSize
         <<",\"actual_buffer_ms\":"<<number(double(buffer.ActualBufferSize)*1000.0/w.nAvgBytesPerSec)
         <<",\"memory_barrier_required\":"<<(buffer.CallMemoryBarrier?"true":"false");
        KSRTAUDIO_HWLATENCY latency{};auto lp=prop(KSPROPSETID_RtAudio,KSPROPERTY_RTAUDIO_HWLATENCY);
        auto lr=property(pin.h,&lp,sizeof(lp),&latency,sizeof(latency));
        o<<",\"hardware_latency_query_error\":"<<lr.error;
        if(lr.ok)o<<",\"hardware_fifo_bytes\":"<<latency.FifoSize
                 <<",\"fifo_duration_ms\":"<<number(double(latency.FifoSize)*1000.0/w.nAvgBytesPerSec)
                 <<",\"chipset_delay_ms\":"<<number(latency.ChipsetDelay/10000.0)
                 <<",\"codec_delay_ms\":"<<number(latency.CodecDelay/10000.0);
        KSRTAUDIO_HWREGISTER_PROPERTY rp{};rp.Property=prop(KSPROPSETID_RtAudio,KSPROPERTY_RTAUDIO_POSITIONREGISTER);
        KSRTAUDIO_HWREGISTER reg{};auto rr=property(pin.h,&rp,sizeof(rp),&reg,sizeof(reg));
        o<<",\"position_register_query_error\":"<<rr.error
         <<",\"position_register_mapped\":"<<(rr.ok&&reg.Register?"true":"false");
        if(rr.ok&&reg.Register)o<<",\"position_register_width_bits\":"<<reg.Width<<",\"position_accuracy_bytes\":"<<reg.Accuracy;
    }else o<<",\"mapping_available\":false";
    // Mapping is owned by the driver and released on pin close. Never read/write it,
    // read a register, set RUN, or register a DMA notification in this diagnostic.
    o<<",\"stream_started\":false}";return o.str();
}
}
std::string ks_inventory(const Endpoint& mic,const Endpoint& hp,bool allocate){
    if(!mic.capture||hp.capture)throw std::runtime_error("Select physical capture and render endpoints");
    auto mp=topology_paths(mic),rp=topology_paths(hp);
    auto fs=filters(mp,rp);
    std::vector<CandidatePin> options;
    std::ostringstream o;o<<"{\"capture_topology_id_count\":"<<mp.size()<<",\"render_topology_id_count\":"<<rp.size()
      <<",\"filter_count\":"<<fs.size()<<",\"filters\":[";
    for(size_t i=0;i<fs.size();i++){
        auto& f=fs[i];if(i)o<<",";
        o<<"{\"index\":"<<i+1<<",\"name\":"<<q(f.name)<<",\"exact_capture_match\":"<<(f.mic?"true":"false")
         <<",\"exact_render_match\":"<<(f.render?"true":"false");
        KsHandle h{CreateFileW(f.path.c_str(),GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_EXISTING,FILE_FLAG_OVERLAPPED,nullptr)};
        if(!h.valid()){o<<",\"open_error\":"<<GetLastError()<<"}";continue;}
        ULONG pins=0;auto p=prop(KSPROPSETID_Pin,KSPROPERTY_PIN_CTYPES);
        auto cr=property(h.h,&p,sizeof(p),&pins,sizeof(pins));
        o<<",\"pin_count_error\":"<<cr.error<<",\"pin_count\":"<<(cr.ok?std::to_string(pins):"null")<<",\"pins\":[";
        if(cr.ok)for(ULONG j=0;j<std::min(pins,64ul);j++){if(j)o<<",";o<<pin_json(h.h,j,i,f,options);}
        o<<"]}";
    }
    o<<"],\"allocation_opt_in\":"<<(allocate?"true":"false")<<",\"allocation_trials\":[";
    bool first=true;
    if(allocate)for(bool capture:{true,false}){
        std::vector<CandidatePin> eligible;
        for(auto p:options)if(p.capture==capture)eligible.push_back(p);
        if(!first)o<<",";first=false;
        o<<"{\"direction\":"<<q(capture?"capture":"render")<<",\"exact_eligible_pin_count\":"<<eligible.size();
        if(eligible.size()!=1){
            o<<",\"skipped\":"<<q("No unique exact endpoint-to-filter host pin match; no guessed pin opened")<<"}";continue;
        }
        auto p=eligible.front();o<<",\"filter_index\":"<<p.filter+1<<",\"pin_id\":"<<p.pin<<",\"trials\":[";
        bool first_trial=true;
        for(unsigned frames:{48u,96u,144u,240u,480u}){
            if(!first_trial)o<<",";first_trial=false;
            o<<allocation_trial(fs[p.filter],p,frames,capture?32u:16u);
        }
        o<<"]}";
    }
    o<<"],\"note\":"<<q("Read-only filter enumeration and opt-in stopped-pin WaveRT allocation only. No register dereference, audio streaming, data access, device changes, or private device identifiers exported.")<<"}";
    return o.str();
}
}
