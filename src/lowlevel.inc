// Timer-driven exclusive WASAPI experiments; no virtual-audio driver needed.
namespace pm {
namespace {
struct WorkerCom {
    HRESULT hr=CoInitializeEx(nullptr,COINIT_MULTITHREADED);
    WorkerCom(){check(hr,"Worker COM");}
    ~WorkerCom(){CoUninitialize();}
};
struct TimerEndpoint {
    ComPtr<IAudioClient3> client;
    ComPtr<IAudioCaptureClient> capture;
    ComPtr<IAudioRenderClient> render;
    NativeFormat format;
    UINT32 capacity=0;
    REFERENCE_TIME requested_capacity=0,requested_period=0,aligned=0,reported_latency=0;
    bool latency_ok=false,started=false;
    explicit TimerEndpoint(const Endpoint& ep,const NativeFormat& f,REFERENCE_TIME capacity_time,REFERENCE_TIME period)
        :format(f),requested_capacity(capacity_time),requested_period(period){
        client=client_for(ep,false);
        // No event-callback flag: allow partial writes based on GetCurrentPadding.
        auto hr=client->Initialize(AUDCLNT_SHAREMODE_EXCLUSIVE,0,capacity_time,period,format.get(),nullptr);
        if(hr==AUDCLNT_E_BUFFER_SIZE_NOT_ALIGNED){
            UINT32 frames=0;check(client->GetBufferSize(&frames),"Timer aligned buffer size");
            aligned=static_cast<REFERENCE_TIME>(std::llround(10000000.0*frames/format.get()->nSamplesPerSec));
            client.Reset();client=client_for(ep,false);
            hr=client->Initialize(AUDCLNT_SHAREMODE_EXCLUSIVE,0,aligned,period,format.get(),nullptr);
        }
        check(hr,"Timer exclusive Initialize");
        check(client->GetBufferSize(&capacity),"Timer buffer capacity");
        if(!capacity||capacity>format.get()->nSamplesPerSec)throw std::runtime_error("Unexpected timer buffer capacity");
        latency_ok=SUCCEEDED(client->GetStreamLatency(&reported_latency));
        if(ep.capture)check(client->GetService(IID_PPV_ARGS(capture.GetAddressOf())),"Timer capture service");
        else check(client->GetService(IID_PPV_ARGS(render.GetAddressOf())),"Timer render service");
    }
    ~TimerEndpoint(){if(started)client->Stop();}
    void start(){check(client->Start(),"Timer Start");started=true;}
    void stop(){if(started){check(client->Stop(),"Timer Stop");started=false;}}
    unsigned padding(){UINT32 p=0;check(client->GetCurrentPadding(&p),"Timer GetCurrentPadding");if(p>capacity)throw std::runtime_error("Padding exceeds capacity");return p;}
    void zeros(unsigned n,bool silent_flag){
        if(!n)return;
        BYTE* data=nullptr;check(render->GetBuffer(n,&data),"Timer Render GetBuffer");
        if(!silent_flag)std::memset(data,0,size_t(n)*format.get()->nBlockAlign);
        check(render->ReleaseBuffer(n,silent_flag?AUDCLNT_BUFFERFLAGS_SILENT:0),"Timer Render ReleaseBuffer");
    }
    std::string json(){
        return "{\"format\":"+format_json(format.get())+",\"requested_device_period_ms\":"+number(requested_period/10000.0)+
          ",\"requested_capacity_ms\":"+number(requested_capacity/10000.0)+
          ",\"aligned_capacity_ms\":"+(aligned?number(aligned/10000.0):"null")+
          ",\"actual_capacity_frames\":"+std::to_string(capacity)+",\"actual_capacity_ms\":"+number(ms(capacity,format.get()->nSamplesPerSec))+
          ",\"driver_reported_stream_latency_ms\":"+(latency_ok?number(reported_latency/10000.0):"null")+"}";
    }
};
struct LocalClock {
    ComPtr<IAudioClock> c;UINT64 freq=0,p0=0,p1=0,q0=0,q1=0;unsigned samples=0,errors=0,regressions=0;
    explicit LocalClock(IAudioClient3* client){
        if(SUCCEEDED(client->GetService(IID_PPV_ARGS(c.GetAddressOf())))){
            if(FAILED(c->GetFrequency(&freq))||!freq)c.Reset();
        }
    }
    void sample(){
        if(!c)return;
        UINT64 p=0,q=0;
        if(c->GetPosition(&p,&q)!=S_OK||!q){++errors;return;}
        if(!samples){p0=p;q0=q;}
        else if(p<p1||q<q1)++regressions;
        p1=p;q1=q;++samples;
    }
    double ratio()const{
        if(!freq||samples<2||q1<=q0||q1-q0<10000000||p1<p0)return std::numeric_limits<double>::quiet_NaN();
        return (double(p1-p0)/double(freq))/(double(q1-q0)/1e7);
    }
    bool verified()const{return !regressions&&realtime_progress(ratio());}
    std::string json()const{
        return "{\"available\":"+std::string(c?"true":"false")+",\"samples\":"+std::to_string(samples)+
          ",\"query_failures\":"+std::to_string(errors)+",\"regressions\":"+std::to_string(regressions)+
          ",\"position_vs_qpc_ratio\":"+number(ratio())+",\"verified_1_percent\":"+(verified()?"true":"false")+"}";
    }
};
struct LowResult {
    bool functional=false,strict=false;
    double measured_p95=std::numeric_limits<double>::quiet_NaN();
    std::string json;
    Clock::time_point start{},end{};
};
struct TimerConfig {REFERENCE_TIME device_period,capacity;double target_ms,poll_ms;bool silent_flag=false;};
std::string timer_config_json(const TimerConfig& c){
    return "{\"device_period_ms\":"+number(c.device_period/10000.0)+",\"capacity_request_ms\":"+number(c.capacity/10000.0)+
      ",\"target_queue_ms\":"+number(c.target_ms)+",\"poll_interval_ms\":"+number(c.poll_ms)+
      ",\"silent_flag\":"+(c.silent_flag?"true":"false")+"}";
}
std::string samples_json(const std::vector<double>& v){
    return "{\"p05\":"+number(percentile(v,.05))+",\"p50\":"+number(percentile(v,.5))+
      ",\"p95\":"+number(percentile(v,.95))+",\"max\":"+number(percentile(v,1))+"}";
}
LowResult timer_run(const Endpoint& ep,const NativeFormat& f,const TimerConfig& cfg,int seconds){
    LowResult result;
    try {
        WorkerCom com;
        TimerEndpoint s(ep,f,cfg.capacity,cfg.device_period);
        const auto rate=f.get()->nSamplesPerSec;
        const auto target=std::clamp(duration_frames(cfg.target_ms,rate),1u,unsigned(s.capacity));
        // High resolution one-shot waitable timer, no global timer-resolution change.
        Handle timer{CreateWaitableTimerExW(nullptr,nullptr,0x00000002,TIMER_ALL_ACCESS)};
        bool highres=timer.h!=nullptr;
        if(!timer.h)timer.h=CreateWaitableTimerW(nullptr,FALSE,nullptr);
        if(!timer.h)throw std::runtime_error("Waitable timer creation failed");
        LocalClock clock(s.client.Get());
        Mmcss priority;
        EventStats data(seconds);
        std::vector<double> before,after,intervals,packet_ms;
        const size_t sample_limit=size_t(seconds)*4000;
        before.reserve(sample_limit);after.reserve(sample_limit);intervals.reserve(sample_limit);packet_ms.reserve(sample_limit);
        auto add=[&](std::vector<double>& v,double x){if(v.size()<sample_limit)v.push_back(x);};
        if(!ep.capture)s.zeros(target,cfg.silent_flag);
        s.start();result.start=Clock::now();auto cpu0=threadtime();
        auto next_clock=result.start,previous=result.start,last_progress=result.start;
        auto step=std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double,std::milli>(cfg.poll_ms));
        auto deadline=result.start+step;
        uint64_t polls=0,waits=0,zeros=0,late_wakes=0;bool stall=false;
        while(Clock::now()-result.start<std::chrono::seconds(seconds)){
            const auto now=Clock::now();
            auto remaining=std::chrono::duration_cast<std::chrono::nanoseconds>(deadline-now).count()/100;
            LARGE_INTEGER due{};due.QuadPart=-std::max<int64_t>(1,remaining);
            if(!SetWaitableTimer(timer.h,&due,0,nullptr,nullptr,FALSE))throw std::runtime_error("SetWaitableTimer failed");
            DWORD wait=WaitForSingleObject(timer.h,100);
            if(wait==WAIT_TIMEOUT){++waits;continue;}
            if(wait!=WAIT_OBJECT_0)throw std::runtime_error("Timer wait failed");
            auto wake=Clock::now();
            if(polls){
                double delta=std::chrono::duration<double,std::milli>(wake-previous).count();
                add(intervals,delta);if(delta>cfg.poll_ms*2.5)++late_wakes;
            }
            previous=wake;++polls;
            auto frames0=data.frames;
            if(ep.capture){
                // Non-event exclusive capture: inspect padding, read the complete returned packet.
                for(unsigned i=0;i<8;i++){
                    if(!s.padding())break;
                    BYTE* p=nullptr;UINT32 n=0;DWORD flags=0;UINT64 pos=0,ts=0;
                    HRESULT hr=s.capture->GetBuffer(&p,&n,&flags,&pos,&ts);
                    if(hr==AUDCLNT_S_BUFFER_EMPTY)break;
                    check(hr,"Timer capture GetBuffer");
                    if(data.packets&&(flags&AUDCLNT_BUFFERFLAGS_DATA_DISCONTINUITY))++data.discontinuities;
                    if(flags&AUDCLNT_BUFFERFLAGS_TIMESTAMP_ERROR)++data.timestamp_errors;
                    else if(ts){auto now_qpc=qpc_100ns();if(now_qpc>=ts)add(data.packet_ages,double(now_qpc-ts)/10000.0);}
                    ++data.packets;data.frames+=n;add(packet_ms,ms(n,rate));
                    check(s.capture->ReleaseBuffer(n),"Timer capture ReleaseBuffer");
                    if(!n)break;
                }
            }else{
                unsigned padding=s.padding();
                add(before,ms(padding,rate));
                // Zero padding is an underrun indicator, not proof of audible loss.
                if(!padding&&wake-result.start>std::chrono::milliseconds(100))++zeros;
                unsigned n=queue_write_frames(s.capacity,padding,target);
                if(n){s.zeros(n,cfg.silent_flag);data.frames+=n;}
                add(after,ms(s.padding(),rate));
            }
            if(data.frames!=frames0)last_progress=wake;
            if(wake-last_progress>=std::chrono::milliseconds(500)){stall=true;break;}
            if(wake>=next_clock){clock.sample();next_clock=wake+std::chrono::milliseconds(50);}
            deadline+=step;
            if(deadline<=Clock::now())deadline=Clock::now()+step;
        }
        clock.sample();result.end=Clock::now();auto cpu1=threadtime();s.stop();CancelWaitableTimer(timer.h);
        const double elapsed=std::chrono::duration<double>(result.end-result.start).count();
        double progress=frame_progress_ratio(data.frames,rate,elapsed);
        result.functional=!stall&&!waits&&!data.discontinuities&&!data.timestamp_errors&&!zeros&&realtime_progress(progress)&&clock.verified();
        // Late timer wakes alone are only a scheduling indicator: no physical starvation
        // was observed if padding and progression stay valid. Distinguish strict result.
        result.strict=result.functional&&late_wakes==0&&priority.h;
        result.measured_p95=percentile(ep.capture?packet_ms:after,.95);
        std::ostringstream o;o<<"{\"config\":"<<timer_config_json(cfg)<<",\"stream\":"<<s.json()
          <<",\"functional_candidate\":"<<(result.functional?"true":"false")<<",\"strict_candidate\":"<<(result.strict?"true":"false")
          <<",\"high_resolution_timer\":"<<(highres?"true":"false")<<",\"mmcss\":"<<(priority.h?"true":"false")
          <<",\"elapsed_seconds\":"<<number(elapsed)<<",\"poll_count\":"<<polls<<",\"timer_wait_timeouts\":"<<waits
          <<",\"late_timer_wakes\":"<<late_wakes<<",\"stalled\":"<<(stall?"true":"false")
          <<",\"frames_transferred_excluding_prefill\":"<<data.frames<<",\"frame_progress_ratio\":"<<number(progress)
          <<",\"capture_discontinuities\":"<<data.discontinuities<<",\"timestamp_errors\":"<<data.timestamp_errors
          <<",\"render_zero_padding_indicators\":"<<zeros
          <<",\"requested_queue_frames_clamped\":"<<target
          <<",\"padding_before_write_ms\":"<<samples_json(before)<<",\"padding_after_write_ms\":"<<samples_json(after)
          <<",\"capture_packet_duration_ms\":"<<samples_json(packet_ms)<<",\"capture_driver_timestamp_age_ms\":"<<samples_json(data.packet_ages)
          <<",\"poll_interval_ms\":"<<samples_json(intervals)<<",\"clock\":"<<clock.json()
          <<",\"audio_thread_cpu_percent_one_logical_processor\":"<<number(cpu1>=cpu0?double(cpu1-cpu0)/1e7/elapsed*100:0)<<"}";
        result.json=o.str();
    }catch(const std::exception& e){
        result.end=Clock::now();
        result.json="{\"config\":"+timer_config_json(cfg)+",\"functional_candidate\":false,\"error\":"+q(e.what())+"}";
    }
    return result;
}
struct ThreadAffinity {
    DWORD_PTR previous=0;
    explicit ThreadAffinity(DWORD_PTR mask){if(mask)previous=SetThreadAffinityMask(GetCurrentThread(),mask);}
    ~ThreadAffinity(){if(previous)SetThreadAffinityMask(GetCurrentThread(),previous);}
};
LowResult event_worker(const Endpoint& ep,const NativeFormat& f,REFERENCE_TIME period,int seconds,bool explicit_zeros,
                       ScheduleConfig schedule={},DWORD_PTR mask=0){
    LowResult result;
    try{
        WorkerCom com;ThreadAffinity affinity(mask);auto s=open_exclusive(ep,f,period,explicit_zeros);
        result.start=Clock::now();
        // 0.1.2's sustained check, with a dedicated worker per endpoint.
        auto r=tune_run(ep.capture?s.get():nullptr,ep.capture?nullptr:s.get(),seconds,0,schedule);
        result.end=Clock::now();
        result.measured_p95=ms(s->frames,f.get()->nSamplesPerSec);
        result.functional=r.functional&&r.clocks_verified;result.strict=r.strict&&r.clocks_verified&&(!mask||affinity.previous);
        result.json="{\"stream\":"+s->info()+",\"explicit_zero_pcm\":"+(explicit_zeros?"true":"false")+
          ",\"functional_candidate\":"+(result.functional?"true":"false")+",\"strict_candidate\":"+(result.strict?"true":"false")+
          ",\"affinity_requested\":"+(mask?"true":"false")+",\"affinity_applied\":"+(affinity.previous?"true":"false")+
          ",\"run\":"+r.json+"}";
    }catch(const std::exception& e){
        result.end=Clock::now();result.json="{\"requested_period_ms\":"+number(period/10000.0)+",\"error\":"+q(e.what())+"}";
    }
    return result;
}
NativeFormat best_low_format(const Supported& s,bool capture,unsigned rate){
    // The Lenovo's 24-valid-in-32 capture aligned exactly at 144 frames;
    // stereo PCM16 render was the best observed 5 ms functional candidate.
    for(auto f:s.ok)if(f.get()->nSamplesPerSec==rate&&f.get()->nChannels==2&&
       (capture?(f.get()->wBitsPerSample==32&&f.wave.Samples.wValidBitsPerSample==24):f.get()->wBitsPerSample==16))return f;
    for(auto f:s.ok)if(f.get()->nSamplesPerSec==rate)return f;
    throw std::runtime_error("No exclusive PCM format for selected rate");
}
template<class Work> LowResult on_worker(Work work){
    LowResult r;
    std::jthread t([&]{r=work();});t.join();return r;
}
}
MixedCaptureResult wasapi_capture_diagnostic(const Endpoint& mic,int seconds,uintptr_t mask){
    MixedCaptureResult result;
    try{
        WorkerCom com;ThreadAffinity affinity(static_cast<DWORD_PTR>(mask));
        auto mc=survey(mic);
        auto f=best_low_format(mc,true,48000);
        auto period=std::max<REFERENCE_TIME>(mc.minimum,30000);
        auto stream=open_exclusive(mic,f,period,false);
        auto run=tune_run(stream.get(),nullptr,seconds,0,{true,false,true});
        result.start=run.start;result.end=run.end;
        result.functional=run.functional&&run.clocks_verified;
        result.strict=run.strict&&run.clocks_verified&&(!mask||affinity.previous);
        result.json="{\"backend\":\"wasapi_exclusive_event\",\"stream\":"+stream->info()+
            ",\"functional_candidate\":"+(result.functional?"true":"false")+
            ",\"strict_candidate\":"+(result.strict?"true":"false")+
            ",\"affinity_applied\":"+(affinity.previous?"true":"false")+
            ",\"run\":"+run.json+"}";
    }catch(const std::exception& e){
        result.safe=false;result.json="{\"backend\":\"wasapi_exclusive_event\",\"error\":"+q(e.what())+"}";
    }
    return result;
}
MixedCaptureResult final_wasapi_diagnostic(const Endpoint& mic,const Endpoint& hp,int seconds,int workers){
    MixedCaptureResult result;
    try{
        // Caller owns COM. One event service thread, fully supported APIs.
        auto mc=survey(mic),rc=survey(hp);
        auto mf=best_low_format(mc,true,48000),rf=best_low_format(rc,false,48000);
        auto m=open_exclusive(mic,mf,std::max<REFERENCE_TIME>(mc.minimum,30000),false);
        auto r=open_exclusive(hp,rf,std::max<REFERENCE_TIME>(rc.minimum,50000),true);
        auto trial=tune_run(m.get(),r.get(),seconds,workers,{true,false,true});
        result.start=trial.start;result.end=trial.end;result.functional=trial.functional&&trial.clocks_verified;
        result.strict=trial.strict&&trial.clocks_verified;
        result.json="{\"capture_stream\":"+m->info()+",\"render_stream\":"+r->info()+",\"run\":"+trial.json+"}";
    }catch(const std::exception& e){result.safe=false;result.json="{\"error\":"+q(e.what())+"}";}
    return result;
}
std::string acoustic_calibration(const Endpoint& mic,const Endpoint& hp){
    try{
        auto mc=survey(mic),rc=survey(hp);
        auto mf=best_low_format(mc,true,48000),rf=best_low_format(rc,false,48000);
        if(!bridge_format(mf.get())||!bridge_format(rf.get())||mf.get()->nSamplesPerSec!=48000||rf.get()->nSamplesPerSec!=48000)
            throw std::runtime_error("Calibration requires 48 kHz stereo PCM/float endpoints");
        auto m=open_exclusive(mic,mf,std::max<REFERENCE_TIME>(mc.minimum,30000),false);
        auto r=open_exclusive(hp,rf,std::max<REFERENCE_TIME>(rc.minimum,50000),true);
        const auto marker=calibration_chirp();
        std::vector<float> samples;samples.reserve(48000*6);
        std::vector<uint64_t> timestamps;timestamps.reserve(48000*6);
        std::vector<uint64_t> submitted;submitted.reserve(5);
        std::vector<double> submission_query_ms;submission_query_ms.reserve(5);
        unsigned errors=0,discontinuities=0;size_t marker_pos=marker.size();
        uint64_t previous_device_end=0;bool have_device=false;
        Mmcss priority;
        HANDLE handles[]={m->event.h,r->event.h};
        m->start();r->start();auto start=Clock::now();
        auto next_marker=start+std::chrono::milliseconds(600);
        while(Clock::now()-start<std::chrono::seconds(5)){
            auto wait=WaitForMultipleObjects(2,handles,FALSE,50);
            if(wait==WAIT_TIMEOUT){++errors;continue;}
            if(wait==WAIT_OBJECT_0){
                BYTE* data=nullptr;UINT32 n=0;DWORD flags=0;UINT64 pos=0,ts=0;
                auto hr=m->capture->GetBuffer(&data,&n,&flags,&pos,&ts);
                if(hr==AUDCLNT_S_BUFFER_EMPTY)continue;
                check(hr,"Calibration capture");
                if(!ts||(flags&AUDCLNT_BUFFERFLAGS_TIMESTAMP_ERROR))++errors;
                if(have_device&&(pos!=previous_device_end||(flags&AUDCLNT_BUFFERFLAGS_DATA_DISCONTINUITY)))++discontinuities;
                previous_device_end=pos+n;have_device=true;
                if(n>samples.capacity()-samples.size()){m->capture->ReleaseBuffer(n);throw std::runtime_error("Calibration capture limit");}
                for(UINT32 i=0;i<n;i++){
                    float a=0;
                    if(data&&!(flags&AUDCLNT_BUFFERFLAGS_SILENT)){
                        auto p=data+size_t(i)*m->fmt()->nBlockAlign;
                        // Use channel 0 consistently; do not mix phase-inverted channels.
                        a=decode(p,m->fmt());
                    }
                    samples.push_back(a);timestamps.push_back(ts+uint64_t(i)*10000000/48000);
                }
                check(m->capture->ReleaseBuffer(n),"Calibration release capture");
            }else if(wait==WAIT_OBJECT_0+1){
                bool new_marker=submitted.size()<5&&marker_pos==marker.size()&&Clock::now()>=next_marker;
                if(new_marker)marker_pos=0;
                BYTE* b=nullptr;check(r->render->GetBuffer(r->frames,&b),"Calibration render");
                for(UINT32 i=0;i<r->frames;i++){
                    const float value=marker_pos<marker.size()?marker[marker_pos++]:0;
                    auto p=b+size_t(i)*r->fmt()->nBlockAlign;
                    encode(p,r->fmt(),value);encode(p+r->fmt()->wBitsPerSample/8,r->fmt(),value);
                }
                auto before=qpc_100ns();check(r->render->ReleaseBuffer(r->frames,0),"Calibration release render");auto after=qpc_100ns();
                if(new_marker){submitted.push_back(before+(after-before)/2);submission_query_ms.push_back(double(after-before)/10000);next_marker=Clock::now()+std::chrono::milliseconds(700);}
            }else throw std::runtime_error("Calibration audio wait failed");
        }
        r->stop();m->stop();
        bool clocks_ok=!errors&&!discontinuities&&std::is_sorted(timestamps.begin(),timestamps.end());
        std::vector<double> delays;
        std::ostringstream o;o<<"{\"capture_stream\":"<<m->info()<<",\"render_stream\":"<<r->info()
          <<",\"capture_timestamp_errors_or_waits\":"<<errors<<",\"capture_discontinuities\":"<<discontinuities
          <<",\"markers_submitted\":"<<submitted.size()<<",\"markers\":[";
        bool first=true;
        for(size_t i=0;i<submitted.size();i++){
            auto t=submitted[i];MarkerMatch match;
            if(clocks_ok&&!timestamps.empty()){
                size_t a=std::lower_bound(timestamps.begin(),timestamps.end(),t)-timestamps.begin();
                size_t b=std::lower_bound(timestamps.begin(),timestamps.end(),t+2000000)-timestamps.begin();
                match=find_calibration_marker(samples,marker,a,b,48000);
            }
            bool valid=clocks_ok&&match.reliable&&submission_query_ms[i]<1&&match.offset<timestamps.size();
            double delay=valid?double(timestamps[match.offset]-t)/10000:std::numeric_limits<double>::quiet_NaN();
            if(valid)delays.push_back(delay);
            if(!first)o<<",";first=false;
            o<<"{\"reliable\":"<<(valid?"true":"false")<<",\"correlation\":"<<number(match.score)
             <<",\"runner_up\":"<<number(match.runner_up)<<",\"submission_query_ms\":"<<number(submission_query_ms[i])
             <<",\"submission_to_mic_timestamp_ms\":"<<number(delay)<<"}";
        }
        o<<"],\"valid_markers\":"<<delays.size()<<",\"reliable_candidate\":"<<(delays.size()>=3?"true":"false")
          <<",\"p50_ms\":"<<number(percentile(delays,.5))<<",\"p95_ms\":"<<number(percentile(delays,.95))
          <<",\"note\":\"Local synthetic chirps only; capture PCM in memory only and discarded. Uses software render submission and microphone packet timestamps, not mouth-to-ear or LAN latency. Place mic next to earcup, keep volume low.\"}";
        return o.str();
    }catch(const std::exception& e){return "{\"error\":"+q(e.what())+"}";}
}
std::string lowlevel_audio(const Endpoint& mic,const Endpoint& hp,int sweep_seconds,int verify_seconds){
    if(!mic.capture||hp.capture)throw std::runtime_error("Select physical capture and render endpoints");
    if(sweep_seconds<2||sweep_seconds>15||verify_seconds<5||verify_seconds>120)throw std::runtime_error("Invalid low-level durations");
    auto mc=survey(mic),rc=survey(hp);
    unsigned rate=0;
    for(unsigned hz:{48000u,44100u,96000u}){
        if(!preferred_formats(mc,hz,true).empty()&&!preferred_formats(rc,hz,false).empty()){rate=hz;break;}
    }
    if(!rate)return "{\"error\":\"No common exclusive sample rate\"}";
    auto mf=best_low_format(mc,true,rate),rf=best_low_format(rc,false,rate);
    REFERENCE_TIME min_mic=std::max<REFERENCE_TIME>(mc.minimum,30000);
    REFERENCE_TIME min_render=std::max<REFERENCE_TIME>(rc.minimum,30000);
    REFERENCE_TIME event_render=std::max<REFERENCE_TIME>(rc.minimum,50000);
    std::ostringstream o;o<<"{\"microphone\":"<<q(mic.name)<<",\"headphones\":"<<q(hp.name)<<",\"rate_hz\":"<<rate
      <<",\"capture_format\":"<<format_json(mf.get())<<",\"render_format\":"<<format_json(rf.get())
      <<",\"sweep_seconds\":"<<sweep_seconds<<",\"duplex_seconds\":"<<verify_seconds;
    std::cout<<"Dedicated-thread event-driven baseline...\n"<<std::flush;
    auto base_m=on_worker([&]{return event_worker(mic,mf,min_mic,sweep_seconds,false);});
    auto base_r=on_worker([&]{return event_worker(hp,rf,event_render,sweep_seconds,true);});
    auto base_flag=on_worker([&]{return event_worker(hp,rf,event_render,sweep_seconds,false);});
    o<<",\"event_baseline\":{\"capture\":"<<base_m.json<<",\"render_zero_pcm\":"<<base_r.json<<",\"render_silent_flag\":"<<base_flag.json<<"}";
    // Avoid hundreds of wakeups per second indefinitely; bounded short sweeps only.
    std::vector<TimerConfig> c_configs={
        {min_mic,120000,3,1,false},{min_mic,120000,3,.5,false},
        {std::max<REFERENCE_TIME>(min_mic,50000),150000,5,1,false}};
    std::vector<TimerConfig> r_configs;
    for(double q:{2.,3.,4.,5.,6.,8.,10.})
        r_configs.push_back({min_render,150000,q,1,false});
    for(double q:{3.,4.,5.,8.})
        r_configs.push_back({std::max<REFERENCE_TIME>(min_render,50000),150000,q,.5,false});
    r_configs.push_back({std::max<REFERENCE_TIME>(min_render,100000),200000,10,1,false});
    std::vector<std::pair<TimerConfig,LowResult>> cap_ok,render_ok;
    auto sweep=[&](const Endpoint& ep,const NativeFormat& f,const std::vector<TimerConfig>& cfgs,
                   std::vector<std::pair<TimerConfig,LowResult>>& good){
        std::ostringstream a;a<<"[";bool first=true;
        for(auto cfg:cfgs){
            std::cout<<"  "<<ep.direction<<": "<<cfg.device_period/10000.0<<" ms device request, "<<cfg.target_ms
                     <<" ms queue, "<<cfg.poll_ms<<" ms timer... "<<std::flush;
            auto r=on_worker([&]{return timer_run(ep,f,cfg,sweep_seconds);});
            std::cout<<(r.strict?"strict pass":r.functional?"functional pass":"not verified")<<"\n"<<std::flush;
            if(!first)a<<",";first=false;a<<r.json;
            if(r.functional)good.emplace_back(cfg,std::move(r));
        }a<<"]";
        std::stable_sort(good.begin(),good.end(),[](auto& a,auto& b){return a.second.measured_p95<b.second.measured_p95;});
        return a.str();
    };
    std::cout<<"Timer-driven capture experiment...\n"<<std::flush;
    auto cap=sweep(mic,mf,c_configs,cap_ok);o<<",\"timer_capture_trials\":"<<cap;
    std::cout<<"Timer-driven partial-write playback experiment...\n"<<std::flush;
    auto ren=sweep(hp,rf,r_configs,render_ok);o<<",\"timer_render_trials\":"<<ren;
    o<<",\"duplex_trials\":[";
    // Capture preferably remains event-driven unless timer capture produced a smaller packet.
    bool use_timer_mic=!cap_ok.empty()&&(!base_m.functional||cap_ok.front().second.measured_p95<base_m.measured_p95);
    bool first=true,verified=false;
    std::string recommendation="null";
    const size_t attempts=std::min<size_t>(3,render_ok.size());
    // If no timer render result is viable, validate explicit zero event-mode at 5/10 ms instead.
    const size_t count=attempts?attempts:2;
    for(size_t i=0;i<count;i++){
        if(!first)o<<",";first=false;
        std::cout<<"Simultaneous independent-thread verification "<<i+1<<"/"<<count<<"...\n"<<std::flush;
        LowResult a,b;
        REFERENCE_TIME fallback=i?std::max<REFERENCE_TIME>(rc.minimum,100000):event_render;
        std::jthread capture([&]{a=use_timer_mic?timer_run(mic,mf,cap_ok.front().first,verify_seconds):event_worker(mic,mf,min_mic,verify_seconds,false);});
        std::jthread render([&]{b=attempts?timer_run(hp,rf,render_ok[i].first,verify_seconds):event_worker(hp,rf,fallback,verify_seconds,true);});
        capture.join();render.join();
        double overlap=0;
        if(a.start!=Clock::time_point{}&&b.start!=Clock::time_point{})
            overlap=std::max(0.0,std::chrono::duration<double>(std::min(a.end,b.end)-std::max(a.start,b.start)).count());
        bool pass=a.functional&&b.functional&&overlap>=verify_seconds*.95;
        verified=pass&&a.strict&&b.strict;
        o<<"{\"capture_backend\":"<<q(use_timer_mic?"timer":"event")<<",\"render_backend\":"<<q(attempts?"timer":"event")
         <<",\"capture\":"<<a.json<<",\"render\":"<<b.json<<",\"overlap_seconds\":"<<number(overlap)
         <<",\"functional_pair\":"<<(pass?"true":"false")<<",\"strict_pair\":"<<(verified?"true":"false")<<"}";
        if(pass&&recommendation=="null")recommendation="{\"trial_index\":"+std::to_string(i+1)+",\"strict\":"+(verified?"true":"false")+"}";
        if(verified){recommendation="{\"trial_index\":"+std::to_string(i+1)+",\"strict\":true}";break;}
    }
    o<<"],\"recommendation\":"<<recommendation<<",\"note\":"<<q("PCM zeros only, capture discarded. Queue depth and driver clock are software observations, not acoustic latency. Timer capacity/device period is requested, not necessarily the active period.")<<"}";
    return o.str();
}
namespace {
std::string device_clock_probe(const Endpoint& ep){
    try{
        WorkerCom com;
        std::unique_ptr<Stream> s;
        try{s=open_shared(ep,true,AudioCategory_Other);}
        catch(const std::exception&){s=open_shared(ep,false,AudioCategory_Other);}
        ComPtr<IAudioClock> clock;ComPtr<IAudioClock2> device;
        check(s->client->GetService(IID_PPV_ARGS(clock.GetAddressOf())),"Get IAudioClock");
        check(clock.As(&device),"Get IAudioClock2");
        std::vector<double> steps,intervals;steps.reserve(12000);intervals.reserve(12000);
        EventStats stats(5);Mmcss mmcss;
        uint64_t pos0=0,pos1=0,q0=0,q1=0,last_change=0,errors=0,samples=0,repeated=0,regressions=0;
        bool primed=false;s->start();auto start=Clock::now();
        while(Clock::now()-start<std::chrono::seconds(5)){
            DWORD wait=WaitForSingleObject(s->event.h,1);
            if(wait==WAIT_OBJECT_0){
                if(ep.capture)capture_event(*s,stats,nullptr);else render_event(*s,stats,nullptr,0.0f,primed);
            }else if(wait!=WAIT_TIMEOUT)throw std::runtime_error("Device clock wait failed");
            UINT64 p=0,qpc=0;
            if(device->GetDevicePosition(&p,&qpc)!=S_OK||!qpc){++errors;continue;}
            if(!samples){pos0=p;q0=qpc;last_change=qpc;}
            else if(p<pos1||qpc<q1)++regressions;
            else if(p==pos1)++repeated;
            else if(steps.size()<steps.capacity()){
                steps.push_back(double(p-pos1));intervals.push_back(double(qpc-last_change)/10000.0);last_change=qpc;
            }
            pos1=p;q1=qpc;++samples;
        }
        s->stop();
        double frames_per_second=samples>1&&q1>q0&&pos1>=pos0?double(pos1-pos0)/double(q1-q0)*1e7:
            std::numeric_limits<double>::quiet_NaN();
        std::ostringstream o;o<<"{\"stream\":"<<s->info()<<",\"api\":\"IAudioClock2::GetDevicePosition\",\"samples\":"<<samples<<",\"errors\":"<<errors
          <<",\"regressions\":"<<regressions<<",\"repeated_positions\":"<<repeated<<",\"observed_device_frames_per_second\":"<<number(frames_per_second)
          <<",\"position_step_frames\":"<<samples_json(steps)<<",\"observed_change_interval_ms\":"<<samples_json(intervals)
          <<",\"capture_discontinuities\":"<<stats.discontinuities<<",\"timestamp_errors\":"<<stats.timestamp_errors<<"}";
        return o.str();
    }catch(const std::exception& e){return "{\"error\":"+q(e.what())+"}";}
}
}
std::string scheduling_stage(const Endpoint& mic,const Endpoint& hp,int seconds,int stage){
    if(!mic.capture||hp.capture)throw std::runtime_error("Select physical capture and render endpoints");
    if(seconds<5||seconds>120||stage<0||stage>6)throw std::runtime_error("Invalid scheduling stage");
    if(stage>=5)return device_clock_probe(stage==5?mic:hp);
    auto mc=survey(mic),rc=survey(hp);
    unsigned rate=0;
    for(unsigned hz:{48000u,44100u,96000u})
        if(!preferred_formats(mc,hz,true).empty()&&!preferred_formats(rc,hz,false).empty()){rate=hz;break;}
    if(!rate)return "{\"error\":\"No common exclusive sample rate\"}";
    auto mf=best_low_format(mc,true,rate),rf=best_low_format(rc,false,rate);
    auto mp=std::max<REFERENCE_TIME>(mc.minimum,30000),rp=std::max<REFERENCE_TIME>(rc.minimum,50000);
    DWORD_PTR process=0,system=0,first_cpu=0,second_cpu=0;
    if(GetProcessAffinityMask(GetCurrentProcess(),&process,&system)){
        for(unsigned i=0;i<sizeof(DWORD_PTR)*8;i++){
            DWORD_PTR bit=DWORD_PTR(1)<<i;if(!(process&bit))continue;
            if(!first_cpu)first_cpu=bit;else {second_cpu=bit;break;}
        }
    }
    struct Trial{const char* name;ScheduleConfig config;bool separate;};
    std::vector<Trial> trials={
        {"event_normal",{false,false,true},false},
        {"event_high",{true,false,true},false},
        {"event_high_distinct_logical_cpus",{true,false,true},true},
        {"event_high_hybrid_clock_poll",{true,true,true},false},
        {"event_high_distinct_logical_cpus_hybrid",{true,true,true},true}
    };
    auto t=trials[size_t(stage)];
    std::ostringstream o;o<<"{\"profile\":"<<q(t.name)<<",\"rate_hz\":"<<rate
        <<",\"distinct_affinity_available\":"<<(second_cpu?"true":"false");
    if(t.separate&&!second_cpu){o<<",\"skipped\":\"Two distinct allowed logical processors unavailable\"}";return o.str();}
    LowResult cap,render;
    {std::jthread a([&]{cap=event_worker(mic,mf,mp,seconds,false,t.config,t.separate?first_cpu:0);});
     std::jthread b([&]{render=event_worker(hp,rf,rp,seconds,true,t.config,t.separate?second_cpu:0);});}
    double overlap=0;
    if(cap.start!=Clock::time_point{}&&render.start!=Clock::time_point{})
        overlap=std::max(0.0,std::chrono::duration<double>(std::min(cap.end,render.end)-std::max(cap.start,render.start)).count());
    bool functional=overlap>=seconds*.9&&cap.functional&&render.functional;
    o<<",\"capture\":"<<cap.json<<",\"render\":"<<render.json<<",\"overlap_seconds\":"<<number(overlap)
      <<",\"functional_pair\":"<<(functional?"true":"false")<<",\"strict_pair\":"<<(functional&&cap.strict&&render.strict?"true":"false")<<"}";
    return o.str();
}
}
