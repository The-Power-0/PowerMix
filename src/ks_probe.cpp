#include "lowlevel.hpp"
#include "core.hpp"
#include "ks_graph.hpp"
#include "wavert_math.hpp"
#include <chrono>
#include <thread>
#include <atomic>
#include <optional>
#include <map>
#include <iostream>
#include <windows.h>
#include <avrt.h>
#include <winioctl.h>
#include <mmreg.h>
#include <initguid.h>
#include <ks.h>
#include <ksmedia.h>
#include <ksproxy.h>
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
struct Anchor{std::wstring path;ULONG pin;std::wstring adapter_id;};
struct EndpointTopology{
    std::set<std::wstring> paths;
    std::vector<Anchor> anchors;
};
EndpointTopology topology_paths(const Endpoint& ep){
    EndpointTopology result;
    ComPtr<IMMDeviceEnumerator> en;ComPtr<IMMDevice> d;
    ComPtr<IDeviceTopology> topology;
    if(FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator),nullptr,CLSCTX_ALL,IID_PPV_ARGS(en.GetAddressOf())))||
       FAILED(en->GetDevice(ep.id.c_str(),d.GetAddressOf()))||
       FAILED(d->Activate(__uuidof(IDeviceTopology),CLSCTX_ALL,nullptr,reinterpret_cast<void**>(topology.GetAddressOf()))))return result;
    UINT n=0;if(FAILED(topology->GetConnectorCount(&n)))return result;
    for(UINT i=0;i<std::min(n,32u);++i){
        ComPtr<IConnector> conn,other;
        ComPtr<IPart> part;ComPtr<IDeviceTopology> connected;
        if(FAILED(topology->GetConnector(i,conn.GetAddressOf())))continue;
        LPWSTR raw=nullptr;std::wstring connected_path;
        if(SUCCEEDED(conn->GetDeviceIdConnectedTo(&raw))&&raw){
            connected_path=normalize(raw);result.paths.insert(connected_path);CoTaskMemFree(raw);raw=nullptr;
        }
        if(SUCCEEDED(conn->GetConnectedTo(other.GetAddressOf()))&&SUCCEEDED(other.As(&part))&&
           SUCCEEDED(part->GetTopologyObject(connected.GetAddressOf()))){
            UINT id=0;
            if(SUCCEEDED(connected->GetDeviceId(&raw))&&raw){
                std::wstring adapter_id=raw;auto path=normalize(raw);CoTaskMemFree(raw);
                result.paths.insert(path);
                // The connector part's low 16 bits contain the KS pin factory ID
                // (see Microsoft's SysVAD APO samples). Anchor only the connected part.
                PartType type{};
                if(SUCCEEDED(part->GetPartType(&type))&&type==Connector&&SUCCEEDED(part->GetLocalId(&id))){
                    result.anchors.push_back({path,id&0xffffu,adapter_id});
                    if(!connected_path.empty()&&connected_path!=path)result.anchors.push_back({connected_path,id&0xffffu,adapter_id});
                }
            }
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
    std::set<std::wstring> aliases;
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
        Filter f{path,name.empty()?"Unnamed KS filter":narrow(name),{key}};
        // SetupAPI validates the same PnP device and reference string across
        // interface classes. Never remove arbitrary GUIDs or compare names.
        for(const GUID* category:{&KSCATEGORY_TOPOLOGY,&KSCATEGORY_RENDER,&KSCATEGORY_CAPTURE,&KSCATEGORY_REALTIME}){
            SP_DEVICE_INTERFACE_DATA alias{};alias.cbSize=sizeof(alias);
            if(!SetupDiGetDeviceInterfaceAlias(info.h,&iface,category,&alias))continue;
            DWORD needed=0;SetupDiGetDeviceInterfaceDetailW(info.h,&alias,nullptr,0,&needed,nullptr);
            if(needed<sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W)||needed>65536)continue;
            std::vector<BYTE> ab(needed);
            auto* ad=reinterpret_cast<SP_DEVICE_INTERFACE_DETAIL_DATA_W*>(ab.data());ad->cbSize=sizeof(*ad);
            if(SetupDiGetDeviceInterfaceDetailW(info.h,&alias,ad,needed,nullptr,nullptr))
                f.aliases.insert(normalize(ad->DevicePath));
        }
        for(const auto& alias:f.aliases){f.mic=f.mic||mic.contains(alias);f.render=f.render||render.contains(alias);}
        result.push_back(std::move(f));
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
    bool available=false;
};
std::string pin_json(HANDLE h,ULONG pin,size_t index,std::vector<CandidatePin>& options,KSPIN_DATAFLOW& flow_out,bool& flow_ok){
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
    flow_out=flow;flow_ok=df.ok;
    // Track busy and non-looped hosts too, so they cannot disappear from the
    // ambiguity check. Only a unique available looped-streaming pin is opened.
    bool eligible=df.ok&&co.ok&&(comm==KSPIN_COMMUNICATION_SINK||comm==KSPIN_COMMUNICATION_BOTH)&&
        (looped||standard)&&medium&&(flow==KSPIN_DATAFLOW_IN||flow==KSPIN_DATAFLOW_OUT);
    if(eligible)options.push_back({index,pin,flow==KSPIN_DATAFLOW_OUT,looped?*looped:*standard,*medium,
        ci.ok&&instances.CurrentCount<instances.PossibleCount});
    std::ostringstream o;o<<"{\"pin_id\":"<<pin
      <<",\"dataflow\":"<<(df.ok?q(flow==KSPIN_DATAFLOW_IN?"in":flow==KSPIN_DATAFLOW_OUT?"out":"unknown"):"null")
      <<",\"communication\":"<<(co.ok?std::to_string(int(comm)):"null")
      <<",\"possible_instances\":"<<(ci.ok?std::to_string(instances.PossibleCount):"null")
      <<",\"current_instances\":"<<(ci.ok?std::to_string(instances.CurrentCount):"null")
      <<",\"standard_streaming\":"<<(standard?"true":"false")<<",\"looped_streaming\":"<<(looped?"true":"false")
      <<",\"standard_medium\":"<<(medium?"true":"false")<<",\"eligible_host_pin\":"<<(eligible?"true":"false")<<"}";
    return o.str();
}
struct PhysicalLink{KsVertex source;std::wstring path;ULONG pin=0;};
struct EngineRole {ULONG node;KSAUDIOENGINE_DESCRIPTOR descriptor;};
struct FilterGraph{
    std::vector<EngineRole> engines;
    ULONG pins=0;
    DWORD topology_error=0;
    std::vector<KSTOPOLOGY_CONNECTION> connections;
    std::vector<KSPIN_DATAFLOW> flow;
    std::vector<bool> known;
};
std::vector<size_t> match_path(const std::vector<Filter>& fs,const std::wstring& path){
    std::vector<size_t> found;
    for(size_t i=0;i<fs.size();i++)if(fs[i].aliases.contains(path))found.push_back(i);
    return found;
}
std::string engine_roles(HANDLE h,FilterGraph& g){
    std::vector<BYTE> data(65536);auto p=prop(KSPROPSETID_Topology,KSPROPERTY_TOPOLOGY_NODES);
    auto r=property(h,&p,sizeof(p),data.data(),DWORD(data.size()));
    std::ostringstream o;o<<"{\"node_query_error\":"<<r.error<<",\"descriptors\":[";
    KSMULTIPLE_ITEM header{};
    if(r.ok&&r.bytes>=sizeof(header)&&r.bytes<=data.size()){
        std::memcpy(&header,data.data(),sizeof(header));
        if(header.Size>=sizeof(header)&&header.Size<=r.bytes&&header.Count<1024&&header.Count<=(header.Size-sizeof(header))/sizeof(GUID)){
            bool first=true;
            for(ULONG i=0;i<header.Count;i++){
                GUID type{};std::memcpy(&type,data.data()+sizeof(header)+size_t(i)*sizeof(GUID),sizeof(type));
                if(!IsEqualGUID(type,KSNODETYPE_AUDIO_ENGINE))continue;
                KSNODEPROPERTY node{};node.Property=prop(KSPROPSETID_AudioEngine,KSPROPERTY_AUDIOENGINE_DESCRIPTOR);
                node.Property.Flags|=KSPROPERTY_TYPE_TOPOLOGY;node.NodeId=i;
                KSAUDIOENGINE_DESCRIPTOR desc{};auto d=property(h,&node,sizeof(node),&desc,sizeof(desc));
                if(!first)o<<",";first=false;
                o<<"{\"node\":"<<i<<",\"query_error\":"<<d.error;
                if(d.ok&&d.bytes>=sizeof(desc)){
                    o<<",\"host_pin\":"<<desc.nHostPinId<<",\"offload_pin\":"<<desc.nOffloadPinId<<",\"loopback_pin\":"<<desc.nLoopbackPinId;
                    if(desc.nHostPinId<g.pins&&desc.nOffloadPinId<g.pins&&desc.nLoopbackPinId<g.pins&&
                      desc.nHostPinId!=desc.nOffloadPinId&&desc.nHostPinId!=desc.nLoopbackPinId&&desc.nOffloadPinId!=desc.nLoopbackPinId)
                        g.engines.push_back({i,desc});
                }
                o<<"}";
            }
        }
    }
    o<<"]}";return o.str();
}
std::vector<KSTOPOLOGY_CONNECTION> topology_connections(HANDLE h,DWORD& error){
    std::vector<BYTE> data(65536);
    auto p=prop(KSPROPSETID_Topology,KSPROPERTY_TOPOLOGY_CONNECTIONS);
    auto r=property(h,&p,sizeof(p),data.data(),DWORD(data.size()));error=r.error;
    if(!r.ok)return {};
    KSMULTIPLE_ITEM header{};
    if(r.bytes<sizeof(header)||r.bytes>data.size()){error=ERROR_INVALID_DATA;return {};}
    std::memcpy(&header,data.data(),sizeof(header));
    if(header.Size<sizeof(header)||header.Size>r.bytes||header.Count>(header.Size-sizeof(header))/sizeof(KSTOPOLOGY_CONNECTION)||header.Count>4096){
        error=ERROR_INVALID_DATA;return {};
    }
    std::vector<KSTOPOLOGY_CONNECTION> result(header.Count);
    if(!result.empty())std::memcpy(result.data(),data.data()+sizeof(header),result.size()*sizeof(result[0]));
    return result;
}
bool parse_physical(const std::vector<BYTE>& data,ULONG bytes,std::wstring& path,ULONG& other){
    constexpr size_t start=offsetof(KSPIN_PHYSICALCONNECTION,SymbolicLinkName);
    if(bytes<start+sizeof(wchar_t)||bytes>data.size())return false;
    ULONG size=0;std::memcpy(&size,data.data(),sizeof(size));
    std::memcpy(&other,data.data()+sizeof(ULONG),sizeof(other));
    if(size>bytes||size<start+sizeof(wchar_t)||(size-start)%sizeof(wchar_t))return false;
    path.assign((size-start)/sizeof(wchar_t),L'\0');
    std::memcpy(path.data(),data.data()+start,path.size()*sizeof(wchar_t));
    auto end=path.find(L'\0');if(end==std::wstring::npos||end==0)return false;
    path.resize(end);path=normalize(path);return true;
}
void physical_link(HANDLE h,size_t filter,ULONG pin,std::vector<PhysicalLink>& links){
    auto p=pin_prop(KSPROPERTY_PIN_PHYSICALCONNECTION,pin);
    std::vector<BYTE> data(65536);
    auto r=property(h,&p,sizeof(p),data.data(),DWORD(data.size()));
    std::wstring path;ULONG other=0;
    if(r.ok&&parse_physical(data,r.bytes,path,other))links.push_back({{filter,pin,true},path,other});
}
std::set<KsVertex> resolve_anchors(const EndpointTopology& ep,const std::vector<Filter>& fs,const std::vector<FilterGraph>& fg){
    std::set<KsVertex> out;
    for(const auto& anchor:ep.anchors){
        auto found=match_path(fs,anchor.path);
        if(found.size()==1&&anchor.pin<fg[found[0]].pins)out.insert({found[0],anchor.pin,true});
    }
    return out;
}
// A topology DeviceId is an opaque MMDevice adapter identifier, not necessarily
// a KS symbolic link. Reopen the exact adapter through MMDevice, then compare
// driver-reported physical connection identities and pin counts. Never match
// friendly names or invent an interface path.
struct AdapterResolution{
    std::set<KsVertex> anchors;
    std::string diagnostic="[]";
};
AdapterResolution adapter_anchors(const EndpointTopology& ep,const std::vector<Filter>& fs,
                                  const std::vector<FilterGraph>& fg,const std::vector<PhysicalLink>& physical){
    AdapterResolution result;std::ostringstream o;o<<"[";bool first=true;
    std::set<std::pair<std::wstring,ULONG>> seen;
    for(const auto& a:ep.anchors){
        if(!seen.insert({a.adapter_id,a.pin}).second)continue;
        if(!first)o<<",";first=false;
        o<<"{\"connector_pin\":"<<a.pin;
        ComPtr<IMMDeviceEnumerator> en;ComPtr<IMMDevice> adapter;ComPtr<IKsControl> control;
        auto hr=CoCreateInstance(__uuidof(MMDeviceEnumerator),nullptr,CLSCTX_ALL,IID_PPV_ARGS(en.GetAddressOf()));
        if(SUCCEEDED(hr))hr=en->GetDevice(a.adapter_id.c_str(),adapter.GetAddressOf());
        // IKsControl IID from Windows SDK ksuuids.h; local value avoids an import-library dependency.
        constexpr GUID ks_control_iid{0x28F54685,0x06FD,0x11D2,{0xB2,0x7A,0x00,0xA0,0xC9,0x22,0x31,0x96}};
        if(SUCCEEDED(hr))hr=adapter->Activate(ks_control_iid,CLSCTX_ALL,nullptr,reinterpret_cast<void**>(control.GetAddressOf()));
        o<<",\"activate_hresult\":"<<static_cast<uint32_t>(hr);
        if(FAILED(hr)||!control){o<<"}";continue;}
        auto count_prop=prop(KSPROPSETID_Pin,KSPROPERTY_PIN_CTYPES);
        ULONG pins=0,returned=0;
        hr=control->KsProperty(&count_prop,sizeof(count_prop),&pins,sizeof(pins),&returned);
        o<<",\"pin_count_hresult\":"<<static_cast<uint32_t>(hr);
        if(FAILED(hr)||returned<sizeof(pins)||!pins||pins>64||a.pin>=pins){o<<"}";continue;}
        KSPIN_DATAFLOW anchor_flow{};auto fp=pin_prop(KSPROPERTY_PIN_DATAFLOW,a.pin);returned=0;
        auto fr=control->KsProperty(&fp.Property,sizeof(fp),&anchor_flow,sizeof(anchor_flow),&returned);
        bool flow_ok=SUCCEEDED(fr)&&returned>=sizeof(anchor_flow);
        o<<",\"pin_count\":"<<pins<<",\"anchor_flow_verified\":"<<(flow_ok?"true":"false");
        // Resolve exact target filter + target pin for all successfully read
        // physical links. Every fingerprint element has to match the same source.
        struct Link{ULONG source;size_t target;ULONG pin;};std::vector<Link> signature;
        bool unresolved=false;unsigned queried_links=0;
        for(ULONG pin=0;pin<pins;pin++){
            auto pp=pin_prop(KSPROPERTY_PIN_PHYSICALCONNECTION,pin);std::vector<BYTE> data(65536);returned=0;
            auto pr=control->KsProperty(&pp.Property,sizeof(pp),data.data(),ULONG(data.size()),&returned);
            if(FAILED(pr))continue;
            std::wstring path;ULONG other=0;
            if(!parse_physical(data,returned,path,other)){unresolved=true;continue;}
            ++queried_links;auto found=match_path(fs,path);
            if(found.size()!=1){unresolved=true;continue;}
            signature.push_back({pin,found.front(),other});
        }
        o<<",\"queried_physical_links\":"<<queried_links<<",\"unresolved_link\":"<<(unresolved?"true":"false")<<",\"matches\":[";
        std::vector<size_t> found;
        if(flow_ok&&!signature.empty()&&!unresolved)for(size_t i=0;i<fg.size();i++){
            if(fg[i].pins!=pins||!fg[i].known[a.pin]||fg[i].flow[a.pin]!=anchor_flow)continue;
            unsigned links=0;
            for(const auto& p:physical)if(p.source.filter==i)++links;
            if(links!=signature.size())continue;
            bool all=true;
            for(auto link:signature){
                bool matched=false;
                for(const auto& p:physical)if(p.source.filter==i&&p.source.index==link.source&&p.pin==link.pin&&fs[link.target].aliases.contains(p.path)){
                    matched=true;break;
                }
                if(!matched){all=false;break;}
            }
            if(all)found.push_back(i);
        }
        for(size_t i=0;i<found.size();i++){if(i)o<<",";o<<found[i]+1;}
        o<<"]}";
        if(found.size()==1)result.anchors.insert({found.front(),a.pin,true});
    }
    o<<"]";result.diagnostic=o.str();return result;
}
struct PinRequest{
    KSPIN_CONNECT connect{};
    KSDATAFORMAT data{};
    WAVEFORMATEXTENSIBLE wave{};
};
static_assert(offsetof(PinRequest,data)==sizeof(KSPIN_CONNECT));
static_assert(offsetof(PinRequest,wave)==sizeof(KSPIN_CONNECT)+sizeof(KSDATAFORMAT));
PinRequest pin_request(const CandidatePin& p,unsigned bits){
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
    return request;
 }
struct KsModule { HMODULE h=LoadLibraryExW(L"ksuser.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);~KsModule(){if(h)FreeLibrary(h);} };
DWORD make_pin(HANDLE filter,PinRequest& request,bool capture,KsHandle& pin){
    KsModule module;
    using CreatePin=DWORD (WINAPI*)(HANDLE,PKSPIN_CONNECT,ACCESS_MASK,PHANDLE);
    auto create=module.h?reinterpret_cast<CreatePin>(GetProcAddress(module.h,"KsCreatePin")):nullptr;
    return create?create(filter,&request.connect,capture?GENERIC_READ:GENERIC_WRITE,&pin.h):ERROR_PROC_NOT_FOUND;
}
std::string allocation_trial(const Filter& filter,const CandidatePin& p,unsigned frames,unsigned bits,bool notify){
    KsHandle fh{CreateFileW(filter.path.c_str(),GENERIC_READ|GENERIC_WRITE,FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_EXISTING,FILE_FLAG_OVERLAPPED,nullptr)};
    if(!fh.valid())return "{\"filter_open_error\":"+std::to_string(GetLastError())+"}";
    auto request=pin_request(p,bits);auto& w=request.wave.Format;
    KsHandle pin;DWORD err=make_pin(fh.h,request,p.capture,pin);
    std::ostringstream o;o<<"{\"requested_frames\":"<<frames<<",\"requested_buffer_ms\":"<<number(ms(frames,48000))
      <<",\"notification_buffer\":"<<(notify?"true":"false")<<",\"format\":{\"rate_hz\":48000,\"channels\":2,\"container_bits\":"<<bits
      <<",\"valid_bits\":"<<(bits==32?24:bits)<<"},\"pin_create_error\":"<<err;
    if(err!=ERROR_SUCCESS||!pin.valid()){o<<"}";return o.str();}
    // A freshly created pin is checked to be stopped. No state changes are issued.
    KSSTATE state{};auto sp=prop(KSPROPSETID_Connection,KSPROPERTY_CONNECTION_STATE);
    auto sr=property(pin.h,&sp,sizeof(sp),&state,sizeof(state));
    o<<",\"state_query_error\":"<<sr.error<<",\"stopped\":"<<(sr.ok&&state==KSSTATE_STOP?"true":"false");
    if(!sr.ok||sr.bytes<sizeof(state)||state!=KSSTATE_STOP){o<<",\"skipped\":\"STOP state not confirmed\"}";return o.str();}
    BOOL notification=FALSE;auto np=prop(KSPROPSETID_RtAudio,KSPROPERTY_RTAUDIO_QUERY_NOTIFICATION_SUPPORT);
    auto nr=property(pin.h,&np,sizeof(np),&notification,sizeof(notification));
    o<<",\"notification_supported\":"<<(nr.ok?(notification?"true":"false"):"null")<<",\"notification_query_error\":"<<nr.error;
    if(notify&&(!nr.ok||nr.bytes<sizeof(notification)||!notification)){o<<",\"skipped\":\"Notification support not confirmed\"}";return o.str();}
    KSRTAUDIO_BUFFER buffer{};IoResult br;
    if(notify){
        KSRTAUDIO_BUFFER_PROPERTY_WITH_NOTIFICATION bp{};
        bp.Property=prop(KSPROPSETID_RtAudio,KSPROPERTY_RTAUDIO_BUFFER_WITH_NOTIFICATION);
        bp.BaseAddress=nullptr;bp.RequestedBufferSize=frames*w.nBlockAlign;bp.NotificationCount=2;
        br=property(pin.h,&bp,sizeof(bp),&buffer,sizeof(buffer));
    }else{
        KSRTAUDIO_BUFFER_PROPERTY bp{};bp.Property=prop(KSPROPSETID_RtAudio,KSPROPERTY_RTAUDIO_BUFFER);
        bp.BaseAddress=nullptr;bp.RequestedBufferSize=frames*w.nBlockAlign;
        br=property(pin.h,&bp,sizeof(bp),&buffer,sizeof(buffer));
    }
    o<<",\"buffer_allocation_error\":"<<br.error;
    if(br.ok&&br.bytes>=sizeof(buffer)&&buffer.BufferAddress&&buffer.ActualBufferSize&&buffer.ActualBufferSize<=w.nAvgBytesPerSec){
        o<<",\"mapping_available\":true,\"actual_buffer_bytes\":"<<buffer.ActualBufferSize
         <<",\"actual_buffer_ms\":"<<number(double(buffer.ActualBufferSize)*1000.0/w.nAvgBytesPerSec)
         <<",\"memory_barrier_required\":"<<(buffer.CallMemoryBarrier?"true":"false");
        KSRTAUDIO_HWLATENCY latency{};auto lp=prop(KSPROPSETID_RtAudio,KSPROPERTY_RTAUDIO_HWLATENCY);
        auto lr=property(pin.h,&lp,sizeof(lp),&latency,sizeof(latency));
        o<<",\"hardware_latency_query_error\":"<<lr.error;
        if(lr.ok&&lr.bytes>=sizeof(latency))o<<",\"hardware_fifo_bytes\":"<<latency.FifoSize
                 <<",\"fifo_duration_ms\":"<<number(double(latency.FifoSize)*1000.0/w.nAvgBytesPerSec)
                 <<",\"chipset_delay_ms\":"<<number(latency.ChipsetDelay/10000.0)
                 <<",\"codec_delay_ms\":"<<number(latency.CodecDelay/10000.0);
        KSRTAUDIO_HWREGISTER_PROPERTY rp{};rp.Property=prop(KSPROPSETID_RtAudio,KSPROPERTY_RTAUDIO_POSITIONREGISTER);
        KSRTAUDIO_HWREGISTER reg{};auto rr=property(pin.h,&rp,sizeof(rp),&reg,sizeof(reg));
        o<<",\"position_register_query_error\":"<<rr.error
         <<",\"position_register_mapped\":"<<(rr.ok&&rr.bytes>=sizeof(reg)&&reg.Register?"true":"false");
        if(rr.ok&&rr.bytes>=sizeof(reg)&&reg.Register)o<<",\"position_register_width_bits\":"<<reg.Width<<",\"position_accuracy_bytes\":"<<reg.Accuracy;
    }else o<<",\"mapping_available\":false";
    // Mapping is owned by the driver and released on pin close. Never read/write it,
    // read a register, set RUN, or register a DMA notification in this diagnostic.
    o<<",\"stream_started\":false}";return o.str();
}
#include "wavert_active.inc"

}
namespace {
unsigned final_pressure_count(){return std::min(4u,std::max(1u,std::thread::hardware_concurrency()/2));}
struct FinalPressure {
    std::vector<std::jthread> threads;
    static inline std::atomic<uint64_t> sink{0};
    explicit FinalPressure(unsigned count){
        for(unsigned i=0;i<count;i++)threads.emplace_back([i](std::stop_token stop){
            uint64_t v=0x9e3779b97f4a7c15ULL+i;
            while(!stop.stop_requested()){
                for(unsigned j=0;j<8192;j++){v^=v<<13;v^=v>>7;v^=v<<17;}
                sink.fetch_xor(v,std::memory_order_relaxed);
            }
        });
    }
    ~FinalPressure(){for(auto& t:threads)t.request_stop();threads.clear();}
};
}
static std::string ks_impl(const Endpoint& mic,const Endpoint& hp,bool allocate,int active_capture,int active_render,int seconds,bool& verified,bool& discovery,bool& safe,WaveProfile profile,unsigned render_bits=16,bool render_notify=true,bool lead_analysis=false,WaveProfile plain_render_profile=WaveProfile::event_watchdog,bool wasapi_capture=false,bool stress=false,unsigned* shadow_best=nullptr,unsigned* shadow_mask=nullptr){
    if(!mic.capture||hp.capture)throw std::runtime_error("Select physical capture and render endpoints");
    auto mp=topology_paths(mic),rp=topology_paths(hp);
    auto fs=filters(mp.paths,rp.paths);
    std::vector<CandidatePin> options;
    std::vector<FilterGraph> fg(fs.size());
    std::vector<PhysicalLink> physical;
    KsGraph graph;
    std::ostringstream o;o<<"{\"capture_topology_id_count\":"<<mp.paths.size()<<",\"render_topology_id_count\":"<<rp.paths.size()
      <<",\"capture_connector_count\":"<<mp.anchors.size()<<",\"render_connector_count\":"<<rp.anchors.size()
      <<",\"filter_count\":"<<fs.size()<<",\"filters\":[";
    for(size_t i=0;i<fs.size();i++){
        auto& f=fs[i];auto& g=fg[i];if(i)o<<",";
        o<<"{\"index\":"<<i+1<<",\"name\":"<<q(f.name)<<",\"alias_count\":"<<f.aliases.size()
         <<",\"exact_capture_match\":"<<(f.mic?"true":"false")<<",\"exact_render_match\":"<<(f.render?"true":"false");
        KsHandle h{CreateFileW(f.path.c_str(),GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_EXISTING,FILE_FLAG_OVERLAPPED,nullptr)};
        if(!h.valid()){o<<",\"open_error\":"<<GetLastError()<<"}";continue;}
        ULONG pins=0;auto p=prop(KSPROPSETID_Pin,KSPROPERTY_PIN_CTYPES);
        auto cr=property(h.h,&p,sizeof(p),&pins,sizeof(pins));
        if(cr.ok&&pins<=64)g.pins=pins;
        g.flow.resize(g.pins);g.known.resize(g.pins);
        g.connections=topology_connections(h.h,g.topology_error);
        o<<",\"pin_count_error\":"<<cr.error<<",\"pin_count\":"<<(cr.ok?std::to_string(pins):"null")
         <<",\"topology_query_error\":"<<g.topology_error<<",\"audio_engine_roles\":"<<engine_roles(h.h,g)<<",\"internal_connections\":[";
        bool first=true;
        for(auto c:g.connections){
            if(!first)o<<",";first=false;
            o<<"["<<c.FromNode<<","<<c.FromNodePin<<","<<c.ToNode<<","<<c.ToNodePin<<"]";
            bool from_pin=c.FromNode==KSFILTER_NODE,to_pin=c.ToNode==KSFILTER_NODE;
            if((from_pin&&c.FromNodePin>=g.pins)||(to_pin&&c.ToNodePin>=g.pins))continue;
            ks_edge(graph,{i,from_pin?c.FromNodePin:c.FromNode,from_pin},{i,to_pin?c.ToNodePin:c.ToNode,to_pin});
        }
        o<<"],\"pins\":[";
        for(ULONG j=0;j<g.pins;j++){
            if(j)o<<",";bool known=false;
            o<<pin_json(h.h,j,i,options,g.flow[j],known);g.known[j]=known;
            physical_link(h.h,i,j,physical);
        }
        o<<"]}";
    }
    o<<"],\"physical_connections\":[";
    bool first=true;
    for(auto& link:physical){
        if(!first)o<<",";first=false;
        auto found=match_path(fs,link.path);auto a=link.source;
        o<<"{\"filter\":"<<a.filter+1<<",\"pin\":"<<a.index<<",\"target_match_count\":"<<found.size()<<",\"target_pin\":"<<link.pin;
        if(found.size()==1&&link.pin<fg[found[0]].pins){
            auto b=KsVertex{found[0],link.pin,true};
            o<<",\"target_filter\":"<<b.filter+1;
            auto& ga=fg[a.filter];auto& gb=fg[b.filter];
            if(ga.known[a.index]&&gb.known[b.index]&&ga.flow[a.index]!=gb.flow[b.index]){
                if(ga.flow[a.index]==KSPIN_DATAFLOW_OUT)ks_edge(graph,a,b);else ks_edge(graph,b,a);
                o<<",\"direction_verified\":true";
            }
        }
        o<<"}";
    }
    auto anchors_m=resolve_anchors(mp,fs,fg),anchors_r=resolve_anchors(rp,fs,fg);
    AdapterResolution ar_m,ar_r;
    if(anchors_m.empty()){ar_m=adapter_anchors(mp,fs,fg,physical);anchors_m=ar_m.anchors;}
    if(anchors_r.empty()){ar_r=adapter_anchors(rp,fs,fg,physical);anchors_r=ar_r.anchors;}
    // Mic: follow the signal towards a host capture sink. Headphones:
    // traverse against the signal to a host render source.
    o<<"],\"adapter_resolution\":{\"capture\":"<<ar_m.diagnostic<<",\"render\":"<<ar_r.diagnostic
      <<"},\"allocation_opt_in\":"<<(allocate?"true":"false")<<",\"endpoint_mapping\":[";
    std::optional<CandidatePin> active_m,active_r;
    first=true;
    for(bool capture:{true,false}){
        if(!first)o<<",";first=false;
        auto& anchors=capture?anchors_m:anchors_r;
        auto reached=ks_reachable(graph,anchors,!capture);
        std::vector<CandidatePin> eligible;
        for(auto p:options)if(p.capture==capture&&reached.contains({p.filter,p.pin,true}))eligible.push_back(p);
        o<<"{\"direction\":"<<q(capture?"capture":"render")<<",\"anchors\":[";
        bool f=true;for(auto a:anchors){if(!f)o<<",";f=false;o<<"["<<a.filter+1<<","<<a.index<<"]";}
        o<<"],\"reachable_pin_count\":"<<std::count_if(reached.begin(),reached.end(),[](auto v){return v.external;})
         <<",\"candidate_count\":"<<eligible.size()<<",\"candidate_pins\":[";
        f=true;for(auto p:eligible){if(!f)o<<",";f=false;o<<"{\"filter\":"<<p.filter+1<<",\"pin\":"<<p.pin
            <<",\"available\":"<<(p.available?"true":"false")<<",\"looped\":"<<(p.interface_id.Id==KSINTERFACE_STANDARD_LOOPED_STREAMING?"true":"false")<<"}";}
        o<<"]";
        // A reachable explicit engine host descriptor can distinguish host from
        // offload. Require every other render candidate to be explicitly described
        // as offload on the same filter; otherwise retain the ambiguity.
        if(!capture&&eligible.size()>1){
            std::vector<CandidatePin> hosts;
            for(auto p:eligible)for(const auto& e:fg[p.filter].engines){
                const auto& d=e.descriptor;
                if(p.pin!=d.nHostPinId||!reached.contains({p.filter,e.node,false}))continue;
                bool all=std::all_of(eligible.begin(),eligible.end(),[&](const CandidatePin& other){
                    return other.filter==p.filter&&(other.pin==d.nHostPinId||other.pin==d.nOffloadPinId);
                });
                if(all)hosts.push_back(p);
            }
            if(hosts.size()==1){eligible=hosts;o<<",\"role_resolution\":\"audio_engine_descriptor_host_pin\"";}
        }
        o<<",\"resolved_candidate_count\":"<<eligible.size();
        if(anchors.size()==1&&eligible.size()==1&&eligible[0].available&&eligible[0].interface_id.Id==KSINTERFACE_STANDARD_LOOPED_STREAMING){
            if(capture)active_m=eligible[0];else active_r=eligible[0];
            o<<",\"resolved_filter\":"<<eligible[0].filter+1<<",\"resolved_pin\":"<<eligible[0].pin;
        }
        if(!allocate){o<<"}";continue;}
        if(anchors.size()!=1||eligible.size()!=1){
            o<<",\"skipped\":\"No unique anchored directional host pin; no guessed pin opened\"}";continue;
        }
        auto p=eligible.front();
        if(!p.available||p.interface_id.Id!=KSINTERFACE_STANDARD_LOOPED_STREAMING){
            o<<",\"skipped\":\"Unique pin unavailable or not looped streaming\"}";continue;
        }
        o<<",\"filter_index\":"<<p.filter+1<<",\"pin_id\":"<<p.pin<<",\"trials\":[";
        bool first_trial=true;
        for(bool notify:{false,true})for(unsigned frames:ks_probe_frames()){
            if(!first_trial)o<<",";first_trial=false;
            std::cout<<"  "<<(capture?"Capture":"Render")<<" "<<ms(frames,48000)<<" ms "<<(notify?"notification":"plain")<<" buffer...\n"<<std::flush;
            o<<allocation_trial(fs[p.filter],p,frames,capture?32u:16u,notify);
        }
        o<<"]}";
    }
    o<<"]";
    if(active_capture>0||active_render>0){
        ActiveResult m,r;
        const unsigned pressure_workers=stress?final_pressure_count():0;
        FinalPressure pressure(pressure_workers);
        o<<",\"synthetic_cpu_workers\":"<<pressure_workers;
        DWORD_PTR process_mask=0,system_mask=0,first_cpu=0,second_cpu=0;
        if((profile==WaveProfile::spin_affinity||plain_render_profile!=WaveProfile::event_watchdog||wasapi_capture)&&GetProcessAffinityMask(GetCurrentProcess(),&process_mask,&system_mask)){
            for(unsigned i=0;i<sizeof(DWORD_PTR)*8;i++){
                DWORD_PTR bit=DWORD_PTR(1)<<i;
                if(!(process_mask&bit))continue;
                if(!first_cpu)first_cpu=bit;else{second_cpu=bit;break;}
            }
        }
        o<<",\"distinct_affinity_available\":"<<(second_cpu?"true":"false");
        auto run=[&](const std::optional<CandidatePin>& pin,int frames,ActiveResult& out){
            if(frames<=0){out.json="{\"skipped\":\"Direction not requested\"}";return;}
            if(!pin){out.json="{\"skipped\":\"No unique, available host pin\"}";return;}
            DWORD_PTR mask=0;
            if(pin->capture&&profile==WaveProfile::spin_affinity)mask=first_cpu;
            if(!pin->capture&&(profile==WaveProfile::spin_affinity||plain_render_profile!=WaveProfile::event_watchdog||wasapi_capture)){
                mask=active_capture>0?second_cpu:first_cpu;
            }
            const auto actual_profile=!pin->capture&&!render_notify?plain_render_profile:profile;
            out=active_trial(fs[pin->filter],*pin,unsigned(frames),seconds,actual_profile,mask,render_bits,render_notify,lead_analysis);
        };
        if(active_capture>0&&active_render>0){
            std::jthread a([&]{
                if(!wasapi_capture){run(active_m,active_capture,m);return;}
                auto capture=wasapi_capture_diagnostic(mic,seconds,static_cast<uintptr_t>(first_cpu));
                m.functional=capture.functional;m.strict=capture.strict;m.safe=capture.safe;
                m.start=capture.start;m.end=capture.end;m.started=m.start!=RtClock::time_point{}&&m.end>m.start;
                m.json=std::move(capture.json);
            });
            std::jthread b([&]{run(active_r,active_render,r);});
            a.join();b.join();
        }else if(active_capture>0)run(active_m,active_capture,m);else run(active_r,active_render,r);
        double overlap=0;
        if(m.started&&r.started)overlap=std::max(0.0,std::chrono::duration<double>(std::min(m.end,r.end)-std::max(m.start,r.start)).count());
        verified=(active_capture<=0||m.functional)&&(active_render<=0||r.functional)&&
            (!(active_capture>0&&active_render>0)||overlap>=seconds*.9);
        bool functional=verified;
        bool strict=verified&&(active_capture<=0||m.strict)&&(active_render<=0||r.strict);
        if(lead_analysis&&active_capture>0&&active_render>0)verified=strict;
        if(active_capture>0&&active_render<=0)verified=m.strict;
        discovery=(active_capture>0&&active_render<=0&&m.discovery)||verified||(wasapi_capture&&functional);
        safe=m.safe&&r.safe;
        if(shadow_best)*shadow_best=r.best_shadow_ms;
        if(shadow_mask)*shadow_mask=r.shadow_mask;
        o<<",\"active\":{\"capture\":"<<(m.json.empty()?"null":m.json)<<",\"render\":"<<(r.json.empty()?"null":r.json)
         <<",\"overlap_seconds\":"<<number(overlap)<<",\"functional\":"<<(functional?"true":"false")<<",\"strict\":"<<(strict?"true":"false")<<"}";
    }
    o<<",\"note\":"<<q(active_capture>0||active_render>0?
        "WaveRT RUN experiment: capture packet metadata only, PCM zero playback, no microphone playback, no stored samples. Validated driver-mapped position register read-only or IOCTL fallback. Position and packets are hardware-driver observations, not acoustic latency.":
        "Directional KS topology and exact adapter physical-link resolution; read-only inventory or stopped-pin allocation. Ambiguous routes are skipped.")<<"}";
    return o.str();
}
std::string ks_inventory(const Endpoint& mic,const Endpoint& hp,bool allocate){
    bool verified=false,discovery=false,safe=true;
    return ks_impl(mic,hp,allocate,0,0,0,verified,discovery,safe,WaveProfile::hybrid);
}
std::string wavert_stage(const Endpoint& mic,const Endpoint& hp,int seconds,int stage){
    WaveStage trial;
    if(seconds<3||seconds>60||!decode_wave_stage(stage,trial)||(stage<final_precision_idle&&seconds>30))throw std::runtime_error("Invalid WaveRT diagnostic stage");
    bool verified=false,discovery=false,safe=true;
    unsigned shadow_best=0,shadow_mask=0;
    std::string payload;
    if(trial.acoustic)return acoustic_calibration(mic,hp);
    if(trial.wasapi_only){
        auto result=final_wasapi_diagnostic(mic,hp,seconds,trial.stress?int(final_pressure_count()):0);
        verified=result.strict;discovery=result.functional;safe=result.safe;payload=result.json;
    }else payload=ks_impl(mic,hp,stage==0,int(trial.capture),int(trial.render),seconds,verified,discovery,safe,trial.profile,trial.render_bits,trial.render_notify,trial.lead_analysis,trial.plain_render_profile,trial.wasapi_capture,trial.stress,&shadow_best,&shadow_mask);
    return "{\"active_verified\":"+std::string(verified?"true":"false")+
        ",\"active_discovery_candidate\":"+(discovery?"true":"false")+
        ",\"active_safe_to_continue\":"+(safe?"true":"false")+
        ",\"stage\":"+std::to_string(stage)+",\"profile\":"+q(wave_profile_name(trial.profile))+
        ",\"minimum_shadow_candidate_ms\":"+(shadow_best?std::to_string(shadow_best):"null")+
        ",\"shadow_candidate_mask\":"+std::to_string(shadow_mask)+
        ",\"capture_backend\":"+q(trial.wasapi_capture?"wasapi_exclusive_event":"wavert_notification")+
        ",\"plain_render_profile\":"+q(wave_profile_name(trial.plain_render_profile))+
        ",\"capture_requested_frames\":"+std::to_string(trial.capture)+
        ",\"render_requested_frames\":"+std::to_string(trial.render)+
        ",\"render_container_bits\":"+(trial.render?std::to_string(trial.render_bits):"null")+
        ",\"render_buffer_interface\":"+(trial.wasapi_only?q("wasapi_exclusive_event"):trial.render?q(trial.render_notify?"notification":"plain_cyclic"):"null")+
        ",\"diagnostics\":"+payload+"}";
}
}
