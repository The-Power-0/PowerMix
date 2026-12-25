// Included inside ks_probe.cpp's anonymous namespace. Active trials run only
// inside an isolated process and only on a newly resolved host streaming pin.
using RtClock=std::chrono::steady_clock;
struct ActiveResult{
    bool functional=false,strict=false,started=false,discovery=false,safe=true;
    unsigned best_shadow_ms=0,shadow_mask=0;
    RtClock::time_point start{},end{};
    std::string json;
};
struct ActiveIo {
    KsHandle completion{CreateEventW(nullptr,TRUE,FALSE,nullptr)};
    IoResult call(HANDLE handle,void* request,DWORD request_size,void* data,DWORD size){
        if(!completion.valid())return {false,0,GetLastError()};
        ResetEvent(completion.h);OVERLAPPED ov{};ov.hEvent=completion.h;DWORD bytes=0;
        if(DeviceIoControl(handle,IOCTL_KS_PROPERTY,request,request_size,data,size,&bytes,&ov))return {true,bytes,0};
        DWORD error=GetLastError();if(error!=ERROR_IO_PENDING)return {false,bytes,error};
        auto wait=WaitForSingleObject(completion.h,1500);
        if(wait==WAIT_OBJECT_0){
            BOOL ok=GetOverlappedResult(handle,&ov,&bytes,FALSE);
            return {ok!=FALSE,bytes,ok?0:GetLastError()};
        }
        CancelIoEx(handle,&ov);GetOverlappedResult(handle,&ov,&bytes,TRUE);
        return {false,0,static_cast<DWORD>(wait==WAIT_TIMEOUT?ERROR_TIMEOUT:ERROR_OPERATION_ABORTED)};
    }
    template<class T> IoResult get(HANDLE h,const GUID& set,ULONG id,T& value){
        auto p=prop(set,id);return call(h,&p,sizeof(p),&value,sizeof(value));
    }
    template<class T> IoResult set(HANDLE h,const GUID& set,ULONG id,T& value){
        auto p=prop(set,id);p.Flags=KSPROPERTY_TYPE_SET;return call(h,&p,sizeof(p),&value,sizeof(value));
    }
};
struct ActivePin {
    // Close pin before the notification handle. A driver must never retain a
    // registered user event whose handle has already been closed.
    KsHandle notification{CreateEventW(nullptr,FALSE,FALSE,nullptr)},filter,pin;
    ActiveIo io;
    KSSTATE state=KSSTATE_STOP;
    bool registered=false;
    bool state_confirmed=false;
    DWORD cleanup_error=0;
    IoResult transition(KSSTATE next){
        auto value=next;auto r=io.set(pin.h,KSPROPSETID_Connection,KSPROPERTY_CONNECTION_STATE,value);
        if(r.ok)state=next;return r;
    }
    IoResult register_event(bool enable){
        KSRTAUDIO_NOTIFICATION_EVENT_PROPERTY p{};
        p.Property=prop(KSPROPSETID_RtAudio,enable?KSPROPERTY_RTAUDIO_REGISTER_NOTIFICATION_EVENT:KSPROPERTY_RTAUDIO_UNREGISTER_NOTIFICATION_EVENT);
        p.NotificationEvent=notification.h;
        auto r=io.call(pin.h,&p,sizeof(p),nullptr,0);
        if(r.ok)registered=enable;return r;
    }
    void cleanup(){
        if(!pin.valid())return;
        if(state_confirmed)while(state>KSSTATE_STOP){
            auto r=transition(static_cast<KSSTATE>(int(state)-1));
            if(!r.ok){cleanup_error=r.error?r.error:ERROR_INVALID_STATE;break;}
        }
        if(registered&&state==KSSTATE_STOP){
            auto r=register_event(false);if(!r.ok&&!cleanup_error)cleanup_error=r.error?r.error:ERROR_INVALID_STATE;
        }
        // Close regardless of state/registration result, which also releases the mapped ring.
        CloseHandle(pin.h);pin.h=INVALID_HANDLE_VALUE;registered=false;
    }
    ~ActivePin(){cleanup();}
};
struct RtPriority {
    HANDLE h{};bool high=false;
    RtPriority(){DWORD task=0;h=AvSetMmThreadCharacteristicsW(L"Pro Audio",&task);if(h)high=AvSetMmThreadPriority(h,AVRT_PRIORITY_HIGH)!=FALSE;}
    ~RtPriority(){if(h)AvRevertMmThreadCharacteristics(h);}
};
struct WaveAffinity {
    DWORD_PTR previous=0,mask=0;
    explicit WaveAffinity(DWORD_PTR requested):mask(requested){if(mask)previous=SetThreadAffinityMask(GetCurrentThread(),mask);}
    ~WaveAffinity(){if(previous)SetThreadAffinityMask(GetCurrentThread(),previous);}
};
bool safe_silence_mapping(void* address,size_t bytes){
    if(!address||!bytes)return false;
    auto start=reinterpret_cast<uintptr_t>(address);
    if(bytes>std::numeric_limits<uintptr_t>::max()-start)return false;
    auto end=start+bytes;
    for(auto cursor=start;cursor<end;){
        MEMORY_BASIC_INFORMATION info{};
        if(VirtualQuery(reinterpret_cast<void*>(cursor),&info,sizeof(info))!=sizeof(info)||
            info.State!=MEM_COMMIT||(info.Protect&PAGE_GUARD))return false;
        auto protection=info.Protect&0xffu;
        if(protection!=PAGE_READWRITE&&protection!=PAGE_WRITECOPY)return false;
        auto base=reinterpret_cast<uintptr_t>(info.BaseAddress);
        if(info.RegionSize>std::numeric_limits<uintptr_t>::max()-base||base+info.RegionSize<=cursor)return false;
        cursor=std::min(end,base+info.RegionSize);
    }
    return true;
}
// Never dereference a user-supplied address or a PCM mapping. The driver
// owns the register mapping for this pin's lifetime; query it only once.
bool safe_register_mapping(const KSRTAUDIO_HWREGISTER& reg,const KSRTAUDIO_BUFFER& ring){
    auto address=reinterpret_cast<uintptr_t>(reg.Register);
    if(!position_register_range(address,reg.Width,reinterpret_cast<uintptr_t>(ring.BufferAddress),ring.ActualBufferSize)||
        !position_register_accuracy(reg.Accuracy,ring.ActualBufferSize))return false;
    if(reg.Width==64&&sizeof(void*)!=8)return false;
    MEMORY_BASIC_INFORMATION info{};
    if(VirtualQuery(reg.Register,&info,sizeof(info))!=sizeof(info)||info.State!=MEM_COMMIT||
       (info.Protect&PAGE_GUARD))return false;
    auto protection=info.Protect&0xffu;
    if(protection!=PAGE_READONLY&&protection!=PAGE_READWRITE&&protection!=PAGE_WRITECOPY)return false;
    auto base=reinterpret_cast<uintptr_t>(info.BaseAddress);
    return address>=base&&info.RegionSize>=reg.Width/8&&address-base<=info.RegionSize-reg.Width/8;
}
// Small leaf function: no C++ objects that need unwinding in the SEH scope.
// Never write the register, and never use an atomic read-modify-write on MMIO.
bool read_position_register(const KSRTAUDIO_HWREGISTER& reg,uint64_t& value){
#if defined(_MSC_VER)
    __try{
        MemoryBarrier();
        if(reg.Width==32)value=*static_cast<volatile const uint32_t*>(reg.Register);
        else if(reg.Width==64&&sizeof(void*)==8)value=*static_cast<volatile const uint64_t*>(reg.Register);
        else return false;
        MemoryBarrier();
        return true;
    }__except(EXCEPTION_EXECUTE_HANDLER){return false;}
#else
    // On builds without structured exception handling keep the IOCTL path.
    (void)reg;(void)value;return false;
#endif
}
uint64_t thread_cpu_ticks(){
    FILETIME created{},exited{},kernel{},user{};
    if(!GetThreadTimes(GetCurrentThread(),&created,&exited,&kernel,&user))return 0;
    auto ticks=[](FILETIME t){return (uint64_t(t.dwHighDateTime)<<32)|t.dwLowDateTime;};
    return ticks(kernel)+ticks(user);
}
struct PacketMonitor {
    bool seen=false;uint32_t first_value=0,last=0;uint64_t progressed=0,skipped=0,repeated=0,invalid=0,samples=0;
    RtClock::time_point first{},previous{};
    void add(uint32_t value,RtClock::time_point now,unsigned frames){
        ++samples;
        if(!seen){seen=true;first_value=last=value;first=previous=now;return;}
        auto delta=packet_delta(value,last);
        auto elapsed=std::chrono::duration<double>(now-previous).count();
        if(!sane_packet_delta(delta,frames,elapsed,48000)){++invalid;last=value;previous=now;return;}
        if(delta==0)++repeated;
        else{progressed+=delta;skipped+=delta-1;}
        last=value;previous=now;
    }
    double ratio(unsigned frames)const{return packet_progress(progressed,frames,48000,std::chrono::duration<double>(previous-first).count());}
    std::string json(unsigned frames)const{
        return "{\"samples\":"+std::to_string(samples)+",\"first_value\":"+std::to_string(first_value)+
            ",\"last_value\":"+std::to_string(last)+",\"progressed_packets\":"+std::to_string(progressed)+
            ",\"coalesced_or_skipped_packets\":"+std::to_string(skipped)+",\"repeated\":"+std::to_string(repeated)+
            ",\"invalid_deltas\":"+std::to_string(invalid)+",\"frame_progress_ratio\":"+number(ratio(frames))+"}";
    }
};
bool unsupported_property(DWORD err){
    return err==ERROR_NOT_SUPPORTED||err==ERROR_INVALID_FUNCTION||err==ERROR_NOT_FOUND||err==ERROR_SET_NOT_FOUND;
}
ActiveResult active_trial(const Filter& filter,const CandidatePin& p,unsigned requested,int seconds,WaveProfile profile,DWORD_PTR affinity_mask,
    unsigned render_bits=16,bool render_notify=true,bool lead_analysis=false){
    ActiveResult result;std::ostringstream o;
    const bool notify=p.capture||render_notify;
    o<<"{\"direction\":"<<q(p.capture?"capture":"render")<<",\"filter_index\":"<<p.filter+1<<",\"pin_id\":"<<p.pin
     <<",\"requested_frames\":"<<requested<<",\"requested_buffer_ms\":"<<number(ms(requested,48000))
     <<",\"profile\":"<<q(wave_profile_name(profile))
     <<",\"buffer_interface\":"<<q(notify?"notification":"plain_cyclic");
    ActivePin s;
    auto finish=[&](const std::string& phase,DWORD error){
        s.cleanup();
        if(s.cleanup_error||phase=="mapped_position_read"||phase=="exception"){
            result.safe=false;result.functional=result.strict=result.discovery=false;
        }
        o<<",\"phase\":"<<q(phase)<<",\"error_code\":"<<error<<",\"cleanup_error\":"<<s.cleanup_error
         <<",\"stream_started\":"<<(result.started?"true":"false")<<",\"functional_candidate\":"<<(result.functional?"true":"false")
         <<",\"strict_candidate\":"<<(result.strict?"true":"false")
         <<",\"discovery_candidate\":"<<(result.discovery?"true":"false")
         <<",\"safe_to_continue\":"<<(result.safe?"true":"false")<<"}";result.json=o.str();return result;
    };
    try{
        if(!s.notification.valid()||!s.io.completion.valid())return finish("create_event",GetLastError());
        s.filter.h=CreateFileW(filter.path.c_str(),GENERIC_READ|GENERIC_WRITE,FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_EXISTING,FILE_FLAG_OVERLAPPED,nullptr);
        if(!s.filter.valid())return finish("filter_open",GetLastError());
        unsigned bits=p.capture?32u:render_bits;
        if(bits!=16&&bits!=32)return finish("unsupported_requested_format",ERROR_INVALID_PARAMETER);
        auto request=pin_request(p,bits);auto& w=request.wave.Format;
        const unsigned requested_bytes=requested*w.nBlockAlign;
        o<<",\"format\":{\"rate_hz\":48000,\"channels\":2,\"container_bits\":"<<bits
         <<",\"valid_bits\":"<<(bits==32?24:16)<<"}"
         <<",\"requested_buffer_bytes\":"<<requested_bytes;
        auto error=make_pin(s.filter.h,request,p.capture,s.pin);
        o<<",\"pin_create_initial_error\":"<<error;
        // Retry a resource-busy failure once on a freshly reopened filter.
        // No audio service restart, endpoint disablement, or driver changes.
        bool retry=error==ERROR_NO_SYSTEM_RESOURCES||error==ERROR_BUSY||error==ERROR_SHARING_VIOLATION;
        o<<",\"pin_create_resource_retry\":"<<(retry?"true":"false");
        if(retry){
            s.cleanup();CloseHandle(s.filter.h);s.filter.h=INVALID_HANDLE_VALUE;
            std::this_thread::sleep_for(std::chrono::milliseconds(750));
            s.filter.h=CreateFileW(filter.path.c_str(),GENERIC_READ|GENERIC_WRITE,FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_EXISTING,FILE_FLAG_OVERLAPPED,nullptr);
            if(!s.filter.valid())return finish("filter_reopen",GetLastError());
            error=make_pin(s.filter.h,request,p.capture,s.pin);
            o<<",\"pin_create_retry_error\":"<<error;
        }
        if(error||!s.pin.valid())return finish("pin_create",error?error:ERROR_INVALID_HANDLE);
        KSSTATE initial{};
        auto r=s.io.get(s.pin.h,KSPROPSETID_Connection,KSPROPERTY_CONNECTION_STATE,initial);
        if(!r.ok||r.bytes<sizeof(initial)||initial!=KSSTATE_STOP)return finish("confirm_stop",r.error?r.error:ERROR_INVALID_STATE);
        s.state_confirmed=true;
        KSRTAUDIO_BUFFER ring{};
        if(notify){
            BOOL supports=FALSE;r=s.io.get(s.pin.h,KSPROPSETID_RtAudio,KSPROPERTY_RTAUDIO_QUERY_NOTIFICATION_SUPPORT,supports);
            if(!r.ok||r.bytes<sizeof(supports)||!supports)return finish("notification_support",r.error?r.error:ERROR_NOT_SUPPORTED);
            KSRTAUDIO_BUFFER_PROPERTY_WITH_NOTIFICATION bp{};
            bp.Property=prop(KSPROPSETID_RtAudio,KSPROPERTY_RTAUDIO_BUFFER_WITH_NOTIFICATION);
            bp.RequestedBufferSize=requested_bytes;bp.NotificationCount=2;
            r=s.io.call(s.pin.h,&bp,sizeof(bp),&ring,sizeof(ring));
        }else{
            // Distinct documented non-notification allocation. Do not call
            // packet/notification interfaces on the traditional cyclic control.
            KSRTAUDIO_BUFFER_PROPERTY bp{};
            bp.Property=prop(KSPROPSETID_RtAudio,KSPROPERTY_RTAUDIO_BUFFER);
            bp.RequestedBufferSize=requested_bytes;
            r=s.io.call(s.pin.h,&bp,sizeof(bp),&ring,sizeof(ring));
        }
        if(!r.ok||r.bytes<sizeof(ring)||!ring.BufferAddress||
           !(notify?valid_notification_ring(ring.ActualBufferSize,w.nBlockAlign,requested_bytes,w.nAvgBytesPerSec):
                    valid_cyclic_ring(ring.ActualBufferSize,w.nBlockAlign,requested_bytes,w.nAvgBytesPerSec)))
            return finish(notify?"notification_buffer":"plain_cyclic_buffer",r.error?r.error:ERROR_INVALID_DATA);
        unsigned actual_frames=ring.ActualBufferSize/w.nBlockAlign;
        unsigned frames=notify?actual_frames/2:actual_frames;
        o<<",\"actual_buffer_bytes\":"<<ring.ActualBufferSize<<",\"actual_buffer_ms\":"<<number(ms(actual_frames,48000))
         <<",\"exact_size_match\":"<<(ring.ActualBufferSize==requested_bytes?"true":"false")
         <<",\"allocated_minus_requested_bytes\":"<<(ring.ActualBufferSize-requested_bytes)
         <<",\"nominal_notification_ms\":"<<(notify?number(ms(frames,48000)):"null")
         <<",\"frames_per_notification\":"<<(notify?std::to_string(frames):"null")
         <<",\"memory_barrier_required\":"<<(ring.CallMemoryBarrier?"true":"false");
        KSRTAUDIO_HWLATENCY latency{};auto lr=s.io.get(s.pin.h,KSPROPSETID_RtAudio,KSPROPERTY_RTAUDIO_HWLATENCY,latency);
        if(lr.ok&&lr.bytes>=sizeof(latency))o<<",\"fifo_duration_ms\":"<<number(double(latency.FifoSize)*1000.0/w.nAvgBytesPerSec)
            <<",\"codec_delay_ms\":"<<number(latency.CodecDelay/10000.0);
        if(!p.capture){
            if(!safe_silence_mapping(ring.BufferAddress,ring.ActualBufferSize))return finish("validate_render_mapping",ERROR_INVALID_ADDRESS);
            // The entire cyclic buffer is zeroed before DMA starts. Do not
            // write into a live DMA region or read any captured audio.
            std::memset(ring.BufferAddress,0,ring.ActualBufferSize);MemoryBarrier();
        }
        KSRTAUDIO_HWREGISTER_PROPERTY rp{};rp.Property=prop(KSPROPSETID_RtAudio,KSPROPERTY_RTAUDIO_POSITIONREGISTER);
        KSRTAUDIO_HWREGISTER reg{};auto rr=s.io.call(s.pin.h,&rp,sizeof(rp),&reg,sizeof(reg));
        bool mapped_valid=rr.ok&&rr.bytes>=sizeof(reg)&&safe_register_mapping(reg,ring);
        o<<",\"position_register_query_error\":"<<rr.error
         <<",\"position_register_width_bits\":"<<reg.Width
         <<",\"position_register_accuracy_bytes\":"<<reg.Accuracy
         <<",\"position_register_mapping_valid\":"<<(mapped_valid?"true":"false");
        if(notify){r=s.register_event(true);if(!r.ok)return finish("register_dma_event",r.error);}
        for(KSSTATE next:{KSSTATE_ACQUIRE,KSSTATE_PAUSE}){
            r=s.transition(next);if(!r.ok)return finish(next==KSSTATE_ACQUIRE?"acquire":"pause",r.error);
        }
        uint64_t paused_register=0;
        // Read once in PAUSE, before RUN, to reject obviously malformed values.
        bool use_mapped=mapped_valid&&read_position_register(reg,paused_register)&&paused_register<=ring.ActualBufferSize;
        o<<",\"position_register_preflight_pass\":"<<(use_mapped?"true":"false");
        if(use_mapped)o<<",\"position_register_paused_bytes\":"<<paused_register;
        bool packet_write=false;
        auto write=[&](ULONG packet){
            KSRTAUDIO_SETWRITEPACKET_INFO data{};data.PacketNumber=packet;
            // All packets in the ring already contain silence.
            MemoryBarrier();
            return s.io.set(s.pin.h,KSPROPSETID_RtAudio,KSPROPERTY_RTAUDIO_SETWRITEPACKET,data);
        };
        if(!p.capture&&notify){
            auto p0=write(0);
            o<<",\"initial_setwritepacket_error\":"<<p0.error;
            if(p0.ok){
                packet_write=true; // Packet 1 is committed only after RUN.
            }else if(!unsupported_property(p0.error))return finish("prime_first_packet",p0.error);
        }
        o<<",\"packetized_silent_render\":"<<(packet_write?"true":"false");
        std::vector<double> gaps,packet_age;
        struct WriteObservation{double elapsed_ms;uint32_t current,next;DWORD error;};
        std::vector<WriteObservation> startup_writes;startup_writes.reserve(16);
        gaps.reserve(size_t(seconds)*4000);packet_age.reserve(size_t(seconds)*4000);
        WaveAffinity affinity(affinity_mask);
        o<<",\"affinity_requested\":"<<(affinity.mask?"true":"false")
         <<",\"affinity_applied\":"<<(affinity.previous?"true":"false");
        RtPriority priority;
        LARGE_INTEGER qpf{};QueryPerformanceFrequency(&qpf);
        // One-shot high-resolution timer supplies cursor observations even
        // between notifications. No global timer resolution or priority changes.
        KsHandle timer{CreateWaitableTimerExW(nullptr,nullptr,0x00000002,TIMER_ALL_ACCESS)};
        // Three isolated scheduling profiles: bounded full spin, hybrid
        // timer + short spin tail, and event/notification plus watchdog timer.
        // All render profiles independently poll the authoritative packet count.
        const bool can_spin=use_mapped&&priority.high&&seconds<=10;
        const bool precision=!notify&&profile==WaveProfile::precision;
        const double ring_duration=double(ring.ActualBufferSize)/w.nAvgBytesPerSec;
        const double base_poll=precision?std::min(.0005,ring_duration/8.0):profile==WaveProfile::event_watchdog?
            std::min(.001,ring_duration/4.0):
            (use_mapped?mapped_poll_interval(ring.ActualBufferSize,w.nAvgBytesPerSec):std::min(.001,ring_duration/8.0));
        const double packet_poll=count_poll_interval(ring.ActualBufferSize/2,w.nAvgBytesPerSec);
        const double poll_seconds=p.capture||!notify?base_poll:std::min(base_poll,packet_poll);
        const double spin_tail=precision&&priority.high?std::min(.00020,poll_seconds*.4):can_spin&&profile==WaveProfile::hybrid?std::min(.00006,poll_seconds*.30):0;
        const bool mapped_spin=can_spin&&profile==WaveProfile::spin_affinity;
        const auto poll_interval=std::chrono::duration_cast<RtClock::duration>(std::chrono::duration<double>(poll_seconds));
        const auto tail_interval=std::chrono::duration_cast<RtClock::duration>(std::chrono::duration<double>(spin_tail));
        auto arm_poll=[&](RtClock::time_point next){
            double delay=std::chrono::duration<double>(next-RtClock::now()).count()-spin_tail;
            LARGE_INTEGER due{};due.QuadPart=-std::max<LONGLONG>(1,static_cast<LONGLONG>(delay*10000000.0));
            return timer.valid()&&SetWaitableTimer(timer.h,&due,0,nullptr,nullptr,FALSE)!=FALSE;
        };
        bool timer_ok=!mapped_spin&&timer.valid();
        o<<",\"high_resolution_cursor_timer\":"<<(timer_ok?"true":"false")
         <<",\"cursor_poll_target_ms\":"<<number(poll_seconds*1000.0)
         <<",\"render_packet_poll_target_ms\":"<<(p.capture||!notify?"null":number(packet_poll*1000.0))
         <<",\"cursor_source\":"<<q(use_mapped?"mapped_position_register":"audio_position_ioctl")
         <<",\"bounded_spin_polling\":"<<(mapped_spin?"true":"false")
         <<",\"hybrid_spin_tail_us\":"<<number(spin_tail*1e6);
        if(!notify&&!timer_ok&&!mapped_spin)return finish("plain_poll_timer",ERROR_NOT_SUPPORTED);
        if(notify)ResetEvent(s.notification.h);
        const bool lead_enabled=lead_analysis&&!notify&&!p.capture;
        CyclicLeadPlanner lead{ring.ActualBufferSize,w.nAvgBytesPerSec,w.nBlockAlign};
        std::vector<double> reserved_ms,guard_ms,lead_intervals,lead_queries;
        if(lead_enabled){reserved_ms.reserve(size_t(seconds)*5000);guard_ms.reserve(size_t(seconds)*5000);lead_intervals.reserve(size_t(seconds)*5000);lead_queries.reserve(size_t(seconds)*5000);}
        auto run_begin=RtClock::now();
        r=s.transition(KSSTATE_RUN);if(!r.ok)return finish("run",r.error);
        result.started=true;result.start=RtClock::now();
        const auto cpu_start=thread_cpu_ticks();
        auto previous=result.start,last_event=result.start,last_progress=result.start;
        uint64_t independent_count_polls=0;
        bool notification_starved=false;
        double max_no_progress_ms=0;
        uint64_t events=0,wait_timeouts=0,read_errors=0,write_errors=0,count_errors=0,position_errors=0,read_backlog=0,timestamp_errors=0;
        uint64_t presentation_samples=0,presentation_regressions=0;
        UINT64 presentation_first=0,presentation_last=0,qpc_first=0,qpc_last=0;
        DWORD last_read_error=0,last_write_error=0,last_count_error=0,last_position_error=0;
        CursorProgress cursor{ring.ActualBufferSize,w.nAvgBytesPerSec};
        bool count_supported=notify,read_supported=p.capture,presentation_supported=!p.capture&&notify,position_supported=true;
        bool stalled=false,render_cursor_anchor=false,render_using_cursor=false;
        PacketMonitor counts,reads;
        ULONG last_committed=0;
        uint64_t committed_packets=0;
        const uint64_t packet_bytes=ring.ActualBufferSize/2;
        auto time_since_run=[&](RtClock::time_point t){return std::chrono::duration<double>(t-result.start).count();};
        auto sample_cursor=[&](){
            if(!position_supported)return;
            if(use_mapped){
                uint64_t value=0;auto begin=RtClock::now();
                bool ok=read_position_register(reg,value);auto end=RtClock::now();
                if(ok&&value<=ring.ActualBufferSize){cursor.add(value,time_since_run(begin),time_since_run(end));}
                else{++position_errors;last_position_error=ok?ERROR_INVALID_DATA:ERROR_READ_FAULT;position_supported=false;}
                return;
            }
            KSAUDIO_POSITION pos{};
            auto begin=RtClock::now();
            auto cr=s.io.get(s.pin.h,KSPROPSETID_Audio,KSPROPERTY_AUDIO_POSITION,pos);
            auto end=RtClock::now();
            if(cr.ok&&cr.bytes>=sizeof(pos)){
                cursor.add(pos.PlayOffset,time_since_run(begin),time_since_run(end));
            }else{
                last_position_error=cr.error;
                if(!cursor.seen&&unsupported_property(cr.error))position_supported=false;
                else ++position_errors;
            }
        };
        bool lead_supported=true;
        double previous_lead_begin=-1;
        auto sample_lead=[&](){
            if(!lead_enabled||!lead_supported)return;
            KSAUDIO_POSITION pos{};
            auto begin=RtClock::now();
            auto lr=s.io.get(s.pin.h,KSPROPSETID_Audio,KSPROPERTY_AUDIO_POSITION,pos);
            auto end=RtClock::now();
            uint64_t reserved=0,guard=0;
            double at=time_since_run(begin);
            if(lead_queries.size()<lead_queries.capacity())
                lead_queries.push_back(std::chrono::duration<double,std::milli>(end-begin).count());
            if(previous_lead_begin>=0&&lead_intervals.size()<lead_intervals.capacity())
                lead_intervals.push_back((at-previous_lead_begin)*1000);
            previous_lead_begin=at;
            if(!lr.ok||lr.bytes<sizeof(pos)){++lead.query_errors;lead.reject();if(!lead.valid&&unsupported_property(lr.error))lead_supported=false;return;}
            if(lead.add(pos.PlayOffset,pos.WriteOffset,time_since_run(begin),time_since_run(end),reserved,guard)){
                if(reserved_ms.size()<reserved_ms.capacity()){
                    reserved_ms.push_back(1000.0*reserved/w.nAvgBytesPerSec);
                    guard_ms.push_back(1000.0*guard/w.nAvgBytesPerSec);
                }
            }
        };
        const auto count_interval=std::chrono::duration_cast<RtClock::duration>(
            std::chrono::duration<double>(count_poll_interval(static_cast<unsigned>(packet_bytes),w.nAvgBytesPerSec)));
        auto next_count=result.start;
        auto sample_count=[&](){
            if(!count_supported)return false;
            ULONG count=0;
            auto c=s.io.get(s.pin.h,KSPROPSETID_RtAudio,KSPROPERTY_RTAUDIO_PACKETCOUNT,count);
            auto observed=RtClock::now();next_count=observed+count_interval;
            if(c.ok&&c.bytes>=sizeof(count)){
                auto before=counts.progressed;counts.add(count,observed,frames);
                if(counts.progressed>before)last_progress=observed;
                return true;
            }
            last_count_error=c.error;
            if(!counts.seen&&unsupported_property(c.error))count_supported=false;else ++count_errors;
            return false;
        };
        // Start service immediately on RUN, not at the first DMA notification.
        // A count of zero identifies packet zero in flight. If count is not
        // implemented, require a fresh start anchor before using the cursor:
        // the entire transition + first position query must fit in one packet.
        bool initial_count=sample_count();
        if(!initial_count&&packet_write){
            sample_cursor();
            render_cursor_anchor=cursor.observable()&&cursor.first_offset<packet_bytes&&
                (!use_mapped||paused_register==0||paused_register==ring.ActualBufferSize)&&
                std::chrono::duration<double>(RtClock::now()-run_begin).count()*w.nAvgBytesPerSec<packet_bytes;
        }
        const char* render_failure="none";
        auto service_render=[&](bool got_count){
            if(!packet_write)return true;
            uint32_t current=0;
            if(got_count&&!render_using_cursor){
                if(counts.invalid){render_failure="invalid_packet_count";return false;}
                current=counts.last;
            }else if(!count_supported&&render_cursor_anchor&&cursor.observable()&&!position_errors){
                render_using_cursor=true;
                current=static_cast<uint32_t>((cursor.first_offset+cursor.advanced)/packet_bytes);
            }else {render_failure="no_safe_packet_position";return false;}
            uint32_t next=0;
            if(!next_render_packet(current,last_committed,next)){render_failure="missed_packet_deadline";return false;}
            if(next==last_committed)return true;
            auto wr=write(next);
            if(startup_writes.size()<16)startup_writes.push_back({
                std::chrono::duration<double,std::milli>(RtClock::now()-result.start).count(),current,next,wr.error});
            if(!wr.ok){last_write_error=wr.error;render_failure="driver_rejected_packet";return false;}
            last_committed=next;++committed_packets;return true;
        };
        if(!service_render(initial_count)){++write_errors;}
        if(!cursor.seen)sample_cursor();
        sample_lead();
        auto next_presentation=result.start;
        auto next_poll=RtClock::now()+poll_interval;
        if(timer_ok)timer_ok=arm_poll(next_poll);
        if(!notify&&!timer_ok&&!mapped_spin)return finish("plain_poll_timer",ERROR_NOT_SUPPORTED);
        const auto deadline=result.start+std::chrono::seconds(seconds);
        while(!write_errors&&!(use_mapped&&position_errors)&&RtClock::now()<deadline){
            DWORD wait=WAIT_TIMEOUT;
            if(mapped_spin){
                auto until=std::min(next_poll,deadline);
                while(RtClock::now()<until)YieldProcessor();
                wait=notify?WaitForSingleObject(s.notification.h,0):WAIT_TIMEOUT;
            }else{
                if(!notify&&!timer_ok)return finish("plain_poll_timer",ERROR_NOT_SUPPORTED);
                HANDLE handles[]={s.notification.h,timer.h};
                // Plain cyclic mode waits only on the timer.
                wait=notify?WaitForMultipleObjects(timer_ok?2:1,handles,FALSE,50):WaitForSingleObject(timer.h,50);
                if(!notify&&wait==WAIT_OBJECT_0)wait=WAIT_OBJECT_0+1;
                if(wait==WAIT_OBJECT_0+1&&spin_tail>0){
                    // Bound the spin tail even if the timer was signaled early.
                    auto until=std::min({next_poll,deadline,RtClock::now()+tail_interval});
                    while(RtClock::now()<until)YieldProcessor();
                }
            }
            auto now=RtClock::now();
            if(wait==WAIT_TIMEOUT){if(!mapped_spin)++wait_timeouts;}
            else if(wait!=WAIT_OBJECT_0&&wait!=WAIT_OBJECT_0+1)return finish("wait_dma_event",GetLastError());
            bool notified=notify&&wait==WAIT_OBJECT_0;
            // If the timer fired first, collect any DMA event already pending.
            if(notify&&!notified&&wait==WAIT_OBJECT_0+1)notified=WaitForSingleObject(s.notification.h,0)==WAIT_OBJECT_0;
            if(notified){
                last_event=now;
                if(events&&gaps.size()<gaps.capacity())gaps.push_back(std::chrono::duration<double,std::milli>(now-previous).count());
                previous=now;++events;
            }
            bool poll=mapped_spin||wait==WAIT_OBJECT_0+1||!timer_ok||now>=next_poll;
            if(poll){
                auto before=cursor.advanced;
                sample_cursor();
                sample_lead();
                if(cursor.advanced>before)last_progress=RtClock::now();
                if(precision||mapped_spin){
                    next_poll+=poll_interval;
                    if(next_poll<=RtClock::now())next_poll=RtClock::now()+poll_interval;
                }else next_poll=RtClock::now()+poll_interval;
                if(timer_ok)timer_ok=arm_poll(next_poll);
            }
            if(use_mapped&&position_errors)break;
            bool got_count=false;
            // Read packet count even when no DMA event arrived. This does not
            // fabricate a packet number or bypass driver submission rules.
            bool count_due=!p.capture&&count_supported&&RtClock::now()>=next_count;
            if(notified||count_due){
                if(count_due&&!notified)++independent_count_polls;
                got_count=sample_count();
            }
            if(!p.capture&&packet_write&&(got_count||(!count_supported&&(notified||poll)))){
                if(!count_supported&&!poll){
                    auto before=cursor.advanced;sample_cursor();
                    if(cursor.advanced>before)last_progress=RtClock::now();
                }
                if(!service_render(got_count)){++write_errors;break;}
            }
            if(count_errors&&packet_write){render_failure="packet_count_query_failed";break;}
            if(notified&&p.capture&&read_supported){
                for(unsigned i=0;i<4;i++){
                    KSRTAUDIO_GETREADPACKET_INFO info{};
                    auto rd=s.io.get(s.pin.h,KSPROPSETID_RtAudio,KSPROPERTY_RTAUDIO_GETREADPACKET,info);
                    if(!rd.ok||rd.bytes<sizeof(info)){
                        last_read_error=rd.error;
                        if(!reads.seen&&unsupported_property(rd.error))read_supported=false;else ++read_errors;
                        break;
                    }
                    auto before=reads.progressed;
                    reads.add(info.PacketNumber,RtClock::now(),frames);
                    if(reads.progressed>before)last_progress=RtClock::now();
                    LARGE_INTEGER at{};QueryPerformanceCounter(&at);
                    if(qpf.QuadPart>0&&info.PerformanceCounterValue&&info.PerformanceCounterValue<=static_cast<UINT64>(at.QuadPart)){
                        if(packet_age.size()<packet_age.capacity())packet_age.push_back(double(static_cast<UINT64>(at.QuadPart)-info.PerformanceCounterValue)*1000.0/qpf.QuadPart);
                    }else ++timestamp_errors;
                    if(!info.MoreData)break;
                    if(i==3)++read_backlog;
                }
            }
            if(now>=next_presentation&&presentation_supported){
                next_presentation=now+std::chrono::milliseconds(100);
                KSAUDIO_PRESENTATION_POSITION pos2{};
                auto pr=s.io.get(s.pin.h,KSPROPSETID_RtAudio,KSPROPERTY_RTAUDIO_PRESENTATION_POSITION,pos2);
                if(pr.ok&&pr.bytes>=sizeof(pos2)&&pos2.u64QPCPosition){
                    if(!presentation_samples){presentation_first=pos2.u64PositionInBlocks;qpc_first=pos2.u64QPCPosition;}
                    else if(pos2.u64PositionInBlocks<presentation_last||pos2.u64QPCPosition<qpc_last)++presentation_regressions;
                    else if(pos2.u64PositionInBlocks>presentation_last)last_progress=RtClock::now();
                    presentation_last=pos2.u64PositionInBlocks;qpc_last=pos2.u64QPCPosition;++presentation_samples;
                }else if(!presentation_samples&&unsupported_property(pr.error))presentation_supported=false;
            }
            auto checked=RtClock::now();
            max_no_progress_ms=std::max(max_no_progress_ms,std::chrono::duration<double,std::milli>(checked-last_progress).count());
            // A missing notification is not proof that DMA stopped. Watch
            // independent position/packet progress, and record starvation.
            if(notify&&checked-last_event>=std::chrono::milliseconds(250))notification_starved=true;
            if(checked-last_progress>=std::chrono::milliseconds(250)){stalled=true;break;}
        }
        if(timer.valid())CancelWaitableTimer(timer.h);
        result.end=RtClock::now();
        const auto cpu_end=thread_cpu_ticks();
        double elapsed=std::chrono::duration<double>(result.end-result.start).count();
        double presentation_ratio=presentation_samples>1&&qpc_last>qpc_first&&presentation_last>=presentation_first&&qpf.QuadPart>0?
            double(presentation_last-presentation_first)/(double(qpc_last-qpc_first)/qpf.QuadPart*48000.0):
            std::numeric_limits<double>::quiet_NaN();
        bool count_pass=counts.samples>2&&!counts.invalid&&realtime_packet_progress(counts.ratio(frames));
        bool read_pass=reads.samples>2&&!reads.invalid&&realtime_packet_progress(reads.ratio(frames));
        bool presentation_pass=presentation_samples>2&&!presentation_regressions&&realtime_packet_progress(presentation_ratio);
        bool cursor_pass=!position_errors&&cursor.verified(elapsed);
        const char* cursor_grade_source=use_mapped?"mapped_register":"legacy_cursor";
        // Prefer independent absolute packet/presentation counters, using a
        // complete unambiguous, real-time cursor trace only as legacy fallback.
        bool progression=p.capture?(read_pass||count_pass||cursor_pass):(count_pass||presentation_pass||cursor_pass);
        const double event_ratio=double(events)*frames/(double(48000)*elapsed);
        bool read_consistent=!reads.seen||(read_pass&&!reads.skipped&&!reads.repeated&&!timestamp_errors);
        bool render_consistent=!packet_write||(committed_packets>0&&
            (render_using_cursor?cursor_pass:(count_pass&&!counts.skipped)));
        bool healthy=elapsed>=seconds*.95&&(!notify||events>2)&&!stalled&&!notification_starved&&!wait_timeouts&&!read_errors&&!write_errors&&!count_errors&&
            !read_backlog&&!(use_mapped&&position_errors)&&read_consistent&&render_consistent;
        bool mapped_consistent=!use_mapped||cursor_pass||
            (cursor.discovery_candidate(elapsed)&&realtime_packet_progress(event_ratio));
        result.functional=healthy&&(notify?(progression&&mapped_consistent&&
            ((p.capture?(read_pass||count_pass):(count_pass||presentation_pass))||realtime_packet_progress(event_ratio))):
            cursor_pass);
        // A segment-only grade may guide subsequent capture experiments.
        // It never certifies playback, continuous progression or duplex.
        bool segment_pass=p.capture&&!position_errors&&cursor.discovery_candidate(elapsed)&&realtime_packet_progress(event_ratio);
        result.discovery=result.functional||(healthy&&segment_pass&&!counts.seen&&!reads.seen);
        result.strict=result.functional&&priority.high&&(!affinity.mask||affinity.previous)&&(!use_mapped||cursor_pass)&&!counts.skipped&&!reads.skipped&&
            (!notify||realtime_packet_progress(event_ratio));
        // Snapshot the connection state and both driver cursors after the
        // measured interval, before stopping. This isolates a true RUN stall
        // from a state transition or discrepancy between position sources.
        if(!p.capture){
            KSSTATE exit_state{};auto state_result=s.io.get(s.pin.h,KSPROPSETID_Connection,KSPROPERTY_CONNECTION_STATE,exit_state);
            KSAUDIO_POSITION exit_pos{};auto exit_pos_result=s.io.get(s.pin.h,KSPROPSETID_Audio,KSPROPERTY_AUDIO_POSITION,exit_pos);
            bool state_ok=state_result.ok&&state_result.bytes>=sizeof(exit_state);
            bool pos_ok=exit_pos_result.ok&&exit_pos_result.bytes>=sizeof(exit_pos);
            o<<",\"exit_state_query_error\":"<<state_result.error
             <<",\"exit_ks_state\":"<<(state_ok?std::to_string(int(exit_state)):"null")
             <<",\"exit_position_query_error\":"<<exit_pos_result.error
             <<",\"exit_driver_play_offset_bytes\":"<<(pos_ok?std::to_string(exit_pos.PlayOffset):"null")
             <<",\"exit_driver_write_offset_bytes\":"<<(pos_ok?std::to_string(exit_pos.WriteOffset):"null");
            if(state_ok&&exit_state!=KSSTATE_RUN)result.functional=result.strict=result.discovery=false;
        }
        s.cleanup();
        if(s.cleanup_error){result.strict=result.functional=result.discovery=result.safe=false;}
        if(lead_enabled){
            const bool trace=result.functional&&lead.verified(elapsed);
            o<<",\"shadow_write_lead\":{\"live_pcm_writes\":false,\"trace_verified\":"<<(trace?"true":"false")
             <<",\"valid_pairs\":"<<lead.valid<<",\"rejected_pairs\":"<<lead.rejected
             <<",\"query_errors\":"<<lead.query_errors
             <<",\"driver_play_progress_ratio\":"<<number(lead.play.ratio())
             <<",\"driver_write_progress_ratio\":"<<number(lead.write.ratio())
             <<",\"play_ambiguous\":"<<lead.play.ambiguous<<",\"write_ambiguous\":"<<lead.write.ambiguous
             <<",\"play_invalid\":"<<lead.play.invalid<<",\"write_invalid\":"<<lead.write.invalid
             <<",\"max_pair_gap_ms\":"<<number(lead.play.max_gap*1000)
             <<",\"max_pair_query_ms\":"<<number(lead.play.max_query*1000)
             <<",\"pair_query_p95_ms\":"<<number(percentile(lead_queries,.95))
             <<",\"pair_interval_p50_ms\":"<<number(percentile(lead_intervals,.5))
             <<",\"pair_interval_p95_ms\":"<<number(percentile(lead_intervals,.95))
             <<",\"pair_interval_p99_ms\":"<<number(percentile(lead_intervals,.99))
             <<",\"pair_interval_max_ms\":"<<number(percentile(lead_intervals,1))
             <<",\"reserved_lead_min_ms\":"<<number(percentile(reserved_ms,0))
             <<",\"reserved_lead_p50_ms\":"<<number(percentile(reserved_ms,.5))
             <<",\"reserved_lead_p95_ms\":"<<number(percentile(reserved_ms,.95))
             <<",\"reserved_lead_max_ms\":"<<number(percentile(reserved_ms,1))
             <<",\"modeled_guard_p95_ms\":"<<number(percentile(guard_ms,.95))
             <<",\"modeled_guard_max_ms\":"<<number(percentile(guard_ms,1))
             <<",\"targets\":[";
            bool first_target=true;
            for(const auto& t:lead.targets){
                if(!first_target)o<<",";first_target=false;
                bool candidate=trace&&t.eligible==lead.valid&&!t.blocked&&!t.rebases&&!t.deadline_misses;
                if(candidate){if(!result.best_shadow_ms)result.best_shadow_ms=t.ms;result.shadow_mask|=1u<<t.ms;}
                o<<"{\"target_ms\":"<<t.ms<<",\"eligible_pairs\":"<<t.eligible<<",\"blocked_pairs\":"<<t.blocked
                 <<",\"modeled_reserved_boundary_misses\":"<<t.deadline_misses<<",\"shadow_rebases\":"<<t.rebases<<",\"shadow_gap_bytes\":"<<t.gap_bytes
                 <<",\"planned_bytes\":"<<t.planned_bytes<<",\"shadow_candidate\":"<<(candidate?"true":"false")<<"}";
            }
            o<<"],\"note\":\"Read-only shadow planning; guard is current query duration plus 0.5 ms; observed service intervals are reported separately, not a certified hardware write boundary. No live writes or latency measurement.\"}";
        }
        o<<",\"elapsed_seconds\":"<<number(elapsed)<<",\"mmcss_high\":"<<(priority.high?"true":"false")
         <<",\"audio_thread_cpu_percent_one_logical_processor\":"<<number(cpu_end>=cpu_start&&elapsed>0?
             double(cpu_end-cpu_start)/100000.0/elapsed:std::numeric_limits<double>::quiet_NaN())
         <<",\"dma_notifications\":"<<events<<",\"wait_timeouts\":"<<wait_timeouts<<",\"stalled\":"<<(stalled?"true":"false")
         <<",\"notification_starved\":"<<(notification_starved?"true":"false")
         <<",\"max_no_progress_ms\":"<<number(max_no_progress_ms)
         <<",\"independent_packet_count_polls\":"<<independent_count_polls
         <<",\"notification_gap_p50_ms\":"<<number(percentile(gaps,.5))<<",\"notification_gap_p95_ms\":"<<number(percentile(gaps,.95))
         <<",\"notification_gap_max_ms\":"<<number(percentile(gaps,1))
         <<",\"packet_count\":"<<counts.json(frames)<<",\"capture_read_packets\":"<<reads.json(frames)
         <<",\"capture_packet_timestamp_age_p50_ms\":"<<number(percentile(packet_age,.5))
         <<",\"capture_packet_timestamp_age_p95_ms\":"<<number(percentile(packet_age,.95))
         <<",\"read_packet_errors\":"<<read_errors<<",\"last_read_error\":"<<last_read_error<<",\"timestamp_errors\":"<<timestamp_errors<<",\"read_backlog\":"<<read_backlog
         <<",\"write_packet_errors\":"<<write_errors<<",\"last_write_error\":"<<last_write_error
         <<",\"packet_count_errors\":"<<count_errors<<",\"last_count_error\":"<<last_count_error
         <<",\"position_query_errors\":"<<position_errors<<",\"last_position_error\":"<<last_position_error
         <<",\"cursor_samples\":"<<cursor.samples<<",\"cursor_changed\":"<<(cursor.advanced?"true":"false")
         <<",\"first_cursor_bytes\":"<<cursor.first_offset<<",\"last_cursor_bytes\":"<<cursor.last_offset
         <<",\"cursor_progress_bytes\":"<<cursor.advanced<<",\"cursor_wraps\":"<<cursor.wraps
         <<",\"cursor_ambiguous_gaps\":"<<cursor.ambiguous<<",\"cursor_invalid_deltas\":"<<cursor.invalid
         <<",\"cursor_max_observation_gap_ms\":"<<number(cursor.max_gap*1000.0)
         <<",\"cursor_max_query_ms\":"<<number(cursor.max_query*1000.0)
         <<",\"cursor_progress_ratio\":"<<number(cursor.ratio())<<",\"cursor_verified\":"<<(cursor_pass?"true":"false")
         <<",\"cursor_covered_fraction\":"<<number(cursor.covered_ratio(elapsed))
         <<",\"cursor_ambiguous_seconds\":"<<number(cursor.ambiguous_seconds)
         <<",\"cursor_segment_progress_ratio\":"<<number(cursor.segment_ratio())
         <<",\"cursor_segment_discovery_grade\":"<<(segment_pass?"true":"false")
         <<",\"cursor_timer_operational\":"<<(timer_ok?"true":"false")
         <<",\"notification_progress_ratio\":"<<(notify?number(event_ratio):"null")
         <<",\"render_cursor_start_anchor\":"<<(render_cursor_anchor?"true":"false")
         <<",\"render_using_cursor\":"<<(render_using_cursor?"true":"false")
         <<",\"render_packets_committed_after_run\":"<<committed_packets
         <<",\"render_service_failure\":"<<q(render_failure)
         <<",\"progression_source\":"<<q(p.capture?(read_pass?"read_packet":count_pass?"packet_count":cursor_pass?cursor_grade_source:"unverified"):
            (count_pass?"packet_count":presentation_pass?"presentation_position":cursor_pass?cursor_grade_source:"unverified"))
         <<",\"presentation_samples\":"<<presentation_samples<<",\"presentation_progress_ratio\":"<<number(presentation_ratio)
         <<",\"presentation_regressions\":"<<presentation_regressions
         <<",\"mapped_register_consistent\":"<<(mapped_consistent?"true":"false")
         <<",\"render_startup_submissions\":[";
        for(size_t i=0;i<startup_writes.size();i++){
            if(i)o<<",";
            const auto& w=startup_writes[i];
            o<<"{\"elapsed_ms\":"<<number(w.elapsed_ms)<<",\"current_packet\":"<<w.current
             <<",\"submitted_packet\":"<<w.next<<",\"error\":"<<w.error<<"}";
        }
        o<<"]";
        return finish(write_errors?"render_packet_service":use_mapped&&position_errors?"mapped_position_read":
            packet_write&&count_errors?"packet_count_query":stalled?"progress_stalled":"complete",
            write_errors?last_write_error:use_mapped&&position_errors?last_position_error:packet_write&&count_errors?last_count_error:0);
    }catch(const std::exception& e){
        result.functional=result.strict=false;result.end=RtClock::now();o<<",\"exception\":"<<q(e.what());return finish("exception",ERROR_GEN_FAILURE);
    }
}
