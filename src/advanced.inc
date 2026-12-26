// Compiled in audio.cpp to share device and COM helpers.
namespace pm {
namespace {
// WAVEFORMATEXTENSIBLE PCM and IEEE-float subtype GUIDs from mmreg/KS format specification.
// Local constants avoid kernel-streaming header dependencies in the user-mode application.
constexpr GUID pcm_subtype{0x00000001,0x0000,0x0010,{0x80,0x00,0x00,0xAA,0x00,0x38,0x9B,0x71}};
constexpr GUID float_subtype{0x00000003,0x0000,0x0010,{0x80,0x00,0x00,0xAA,0x00,0x38,0x9B,0x71}};
struct NativeFormat {
    WAVEFORMATEXTENSIBLE wave{};
    bool extended=true;
    WAVEFORMATEX* get(){return &wave.Format;}
    const WAVEFORMATEX* get()const{return &wave.Format;}
};
NativeFormat candidate(unsigned rate,unsigned channels,unsigned bits,unsigned valid,bool floating,bool extended) {
    NativeFormat f;f.extended=extended;
    auto& w=f.wave.Format;
    w.wFormatTag=extended?WAVE_FORMAT_EXTENSIBLE:(floating?WAVE_FORMAT_IEEE_FLOAT:WAVE_FORMAT_PCM);
    w.nChannels=WORD(channels);w.nSamplesPerSec=rate;w.wBitsPerSample=WORD(bits);
    w.nBlockAlign=WORD(channels*(bits/8));w.nAvgBytesPerSec=rate*w.nBlockAlign;
    w.cbSize=extended?22:0;
    f.wave.Samples.wValidBitsPerSample=WORD(valid);
    f.wave.dwChannelMask=channels==1?0x4u:0x3u;
    f.wave.SubFormat=floating?float_subtype:pcm_subtype;
    return f;
}
bool floating_format(const WAVEFORMATEX* w) {
    return w->wFormatTag==WAVE_FORMAT_IEEE_FLOAT ||
        (w->wFormatTag==WAVE_FORMAT_EXTENSIBLE && w->cbSize>=22 &&
         IsEqualGUID(reinterpret_cast<const WAVEFORMATEXTENSIBLE*>(w)->SubFormat,float_subtype));
}
bool pcm_format(const WAVEFORMATEX* w) {
    return w->wFormatTag==WAVE_FORMAT_PCM ||
        (w->wFormatTag==WAVE_FORMAT_EXTENSIBLE && w->cbSize>=22 &&
         IsEqualGUID(reinterpret_cast<const WAVEFORMATEXTENSIBLE*>(w)->SubFormat,pcm_subtype));
}
bool bridge_format(const WAVEFORMATEX* w) {
    return w->nChannels==2 && (w->nSamplesPerSec==48000 || w->nSamplesPerSec==44100) &&
      w->nBlockAlign==2*(w->wBitsPerSample/8) &&
      ((floating_format(w)&&w->wBitsPerSample==32) ||
       (pcm_format(w)&&(w->wBitsPerSample==16||w->wBitsPerSample==24||w->wBitsPerSample==32)));
}
std::string format_json(const WAVEFORMATEX* w) {
    unsigned valid=w->wBitsPerSample;
    if(w->wFormatTag==WAVE_FORMAT_EXTENSIBLE && w->cbSize>=22)
        valid=reinterpret_cast<const WAVEFORMATEXTENSIBLE*>(w)->Samples.wValidBitsPerSample;
    return "{\"rate_hz\":"+std::to_string(w->nSamplesPerSec)+",\"channels\":"+std::to_string(w->nChannels)+
        ",\"container_bits\":"+std::to_string(w->wBitsPerSample)+",\"valid_bits\":"+std::to_string(valid)+
        ",\"encoding\":"+q(floating_format(w)?"float":pcm_format(w)?"pcm":"other")+
        ",\"extensible\":"+(w->wFormatTag==WAVE_FORMAT_EXTENSIBLE?"true":"false")+"}";
}
std::vector<NativeFormat> formats(const Endpoint& ep) {
    std::vector<NativeFormat> result;
    const std::vector<unsigned> channels=ep.capture?std::vector<unsigned>{1,2}:std::vector<unsigned>{2};
    for(unsigned rate:{48000u,44100u,96000u}) for(auto ch:channels) {
        for(auto config:std::array<std::array<unsigned,3>,5>{{{16,16,0},{32,24,0},{24,24,0},{32,32,0},{32,32,1}}}) {
            result.push_back(candidate(rate,ch,config[0],config[1],config[2]!=0,true));
            if(config[0]==config[1])result.push_back(candidate(rate,ch,config[0],config[1],config[2]!=0,false));
        }
    }
    return result;
}
struct Stream {
    Handle event{CreateEventW(nullptr,FALSE,FALSE,nullptr)};
    ComPtr<IAudioClient3> client;
    ComPtr<IAudioCaptureClient> capture;
    ComPtr<IAudioRenderClient> render;
    Format shared_format;
    NativeFormat native{};
    bool exclusive=false,raw=false,started=false,explicit_zeros=false,timer_driven=false;
    UINT32 frames=0,period_frames=0,timer_target=0;
    REFERENCE_TIME requested=0,aligned=0,min_device=0,default_device=0,latency=0;
    bool latency_ok=false;
    WAVEFORMATEX* fmt(){return exclusive?native.get():shared_format.get();}
    ~Stream(){if(started)client->Stop();}
    void start(){check(client->Start(),"Start");started=true;}
    void stop(){if(started){check(client->Stop(),"Stop");started=false;}}
    void init_services(const Endpoint& ep) {
        if(!timer_driven){if(!event.h)throw std::runtime_error("CreateEvent failed");
            check(client->SetEventHandle(event.h),"SetEventHandle");}
        check(client->GetBufferSize(&frames),"GetBufferSize");
        if(!frames||frames>fmt()->nSamplesPerSec)throw std::runtime_error("Unexpected buffer size");
        latency_ok=SUCCEEDED(client->GetStreamLatency(&latency));
        if(ep.capture)check(client->GetService(IID_PPV_ARGS(capture.GetAddressOf())),"Get capture service");
        else {
            check(client->GetService(IID_PPV_ARGS(render.GetAddressOf())),"Get render service");
            const UINT32 prime=timer_driven?std::min(frames,timer_target):frames;
            if(timer_driven)timer_target=prime;
            BYTE* b=nullptr;check(render->GetBuffer(prime,&b),"Prime render");
            if(explicit_zeros)std::memset(b,0,size_t(prime)*fmt()->nBlockAlign);
            check(render->ReleaseBuffer(prime,explicit_zeros?0:AUDCLNT_BUFFERFLAGS_SILENT),"Prime silence");
        }
    }
    std::string info() {
        return "{\"mode\":"+q(timer_driven?"exclusive_timer":exclusive?"exclusive":raw?"shared_raw":"shared_standard")+
          ",\"format\":"+format_json(fmt())+
          ",\"requested_period_ms\":"+(exclusive?number(requested/10000.0):"null")+
          ",\"aligned_period_ms\":"+(aligned?number(aligned/10000.0):"null")+
          ",\"driver_min_period_ms\":"+number(min_device/10000.0)+
          ",\"driver_default_period_ms\":"+number(default_device/10000.0)+
          ",\"active_shared_period_ms\":"+(!exclusive&&period_frames?number(ms(period_frames,fmt()->nSamplesPerSec)):"null")+
          ",\"timer_target_frames\":"+(timer_driven?std::to_string(timer_target):"null")+
          ",\"timer_target_ms\":"+(timer_driven?number(ms(timer_target,fmt()->nSamplesPerSec)):"null")+
          ",\"buffer_frames\":"+std::to_string(frames)+",\"buffer_ms\":"+number(ms(frames,fmt()->nSamplesPerSec))+
          ",\"driver_reported_stream_latency_ms\":"+(latency_ok?number(latency/10000.0):"null")+"}";
    }
};
std::unique_ptr<Stream> open_exclusive(const Endpoint& ep,const NativeFormat& format,REFERENCE_TIME period,bool explicit_zeros=false) {
    auto s=std::make_unique<Stream>();s->exclusive=true;s->native=format;s->explicit_zeros=explicit_zeros;s->client=client_for(ep,false);
    check(s->client->GetDevicePeriod(&s->default_device,&s->min_device),"GetDevicePeriod");
    s->requested=period;auto* w=s->fmt();
    auto hr=s->client->Initialize(AUDCLNT_SHAREMODE_EXCLUSIVE,AUDCLNT_STREAMFLAGS_EVENTCALLBACK,
         period,period,w,nullptr);
    if(hr==AUDCLNT_E_BUFFER_SIZE_NOT_ALIGNED) {
        UINT32 frames=0;check(s->client->GetBufferSize(&frames),"Aligned GetBufferSize");
        s->aligned=static_cast<REFERENCE_TIME>(std::llround(10000000.0*frames/w->nSamplesPerSec));
        s->client.Reset();s->client=client_for(ep,false);
        hr=s->client->Initialize(AUDCLNT_SHAREMODE_EXCLUSIVE,AUDCLNT_STREAMFLAGS_EVENTCALLBACK,
             s->aligned,s->aligned,w,nullptr);
    }
    check(hr,"Exclusive Initialize");s->init_services(ep);return s;
}
std::unique_ptr<Stream> open_shared(const Endpoint& ep,bool raw,AUDIO_STREAM_CATEGORY category) {
    auto s=std::make_unique<Stream>();s->raw=raw;s->client=client_for(ep,raw,category);
    s->shared_format=mix_format(s->client.Get());auto p=periods(s->client.Get(),s->fmt());
    check(s->client->GetDevicePeriod(&s->default_device,&s->min_device),"GetDevicePeriod");
    check(s->client->InitializeSharedAudioStream(AUDCLNT_STREAMFLAGS_EVENTCALLBACK,p.minimum,s->fmt(),nullptr),
          "Shared minimum Initialize");
    WAVEFORMATEX* cur=nullptr;UINT32 frames=0;
    if(SUCCEEDED(s->client->GetCurrentSharedModeEnginePeriod(&cur,&frames)))s->period_frames=frames;
    CoTaskMemFree(cur);s->init_services(ep);return s;
}
struct Supported { std::vector<NativeFormat> ok; REFERENCE_TIME minimum=0,normal=0; std::string report; };
Supported survey(const Endpoint& ep) {
    Supported result;std::ostringstream o;o<<"{\"endpoint\":"<<q(ep.name)<<",\"formats\":[";
    auto c=client_for(ep,false);
    check(c->GetDevicePeriod(&result.normal,&result.minimum),"GetDevicePeriod");
    bool first=true;
    for(auto f:formats(ep)) {
        HRESULT hr=c->IsFormatSupported(AUDCLNT_SHAREMODE_EXCLUSIVE,f.get(),nullptr);
        if(!first)o<<",";first=false;
        o<<"{\"format\":"<<format_json(f.get())<<",\"supported\":"<<(hr==S_OK?"true":"false")<<",\"hresult\":"<<q(hrstr(hr))<<"}";
        if(hr==S_OK)result.ok.push_back(f);
    }
    o<<"],\"device_min_ms\":"<<number(result.minimum/10000.0)<<",\"device_default_ms\":"<<number(result.normal/10000.0);
    o<<",\"shared_categories\":[";first=true;
    for(auto category:{AudioCategory_Other,AudioCategory_Communications,AudioCategory_GameChat,AudioCategory_GameMedia})for(bool raw:{false,true}) {
        if(!first)o<<",";first=false;
        o<<"{\"category\":"<<int(category)<<",\"raw\":"<<(raw?"true":"false");
        try {auto a=client_for(ep,raw,category);auto f=mix_format(a.Get());auto p=periods(a.Get(),f.get());
            o<<",\"format\":"<<format_json(f.get())<<",\"min_period_ms\":"<<number(ms(p.minimum,f->nSamplesPerSec))
             <<",\"default_period_ms\":"<<number(ms(p.normal,f->nSamplesPerSec));
        }catch(const std::exception& e){o<<",\"error\":"<<q(e.what());}
        o<<"}";
    }
    o<<"]}";result.report=o.str();return result;
}
std::vector<REFERENCE_TIME> trial_periods(REFERENCE_TIME minimum,REFERENCE_TIME normal) {
    std::vector<REFERENCE_TIME> p;
    for(auto v:{minimum,REFERENCE_TIME(30000),REFERENCE_TIME(50000),normal,REFERENCE_TIME(100000)})
        if(v>=minimum&&v>0&&v<=200000)p.push_back(v);
    std::sort(p.begin(),p.end());p.erase(std::unique(p.begin(),p.end()),p.end());return p;
}
struct EventStats {
    uint64_t events=0,frames=0,packets=0,non_silent_packets=0,discontinuities=0,timestamp_errors=0,late=0,zero_padding=0;
    Clock::time_point last{};
    std::vector<double> gaps,packet_ages;
    explicit EventStats(int seconds){gaps.reserve(size_t(seconds)*2000);packet_ages.reserve(size_t(seconds)*2000);}
    void callback(double expected) {
        const auto now=Clock::now();
        if(events){auto gap=std::chrono::duration<double,std::milli>(now-last).count();
            if(gaps.size()<gaps.capacity())gaps.push_back(gap);
            if(expected>0 && gap>expected*1.75)++late;
        }last=now;++events;
    }
    std::string json(){
        return "{\"events\":"+std::to_string(events)+",\"frames\":"+std::to_string(frames)+
         ",\"packets\":"+std::to_string(packets)+",\"non_silent_flag_packets\":"+std::to_string(non_silent_packets)+",\"capture_discontinuities\":"+std::to_string(discontinuities)+
         ",\"timestamp_errors\":"+std::to_string(timestamp_errors)+",\"late_callback_indicators\":"+std::to_string(late)+
         ",\"shared_zero_padding_indicators\":"+std::to_string(zero_padding)+
         ",\"gap_p50_ms\":"+number(percentile(gaps,.5))+",\"gap_p95_ms\":"+number(percentile(gaps,.95))+
         ",\"gap_max_ms\":"+number(percentile(gaps,1))+
         ",\"capture_packet_age_p50_ms\":"+number(percentile(packet_ages,.5))+
         ",\"capture_packet_age_p95_ms\":"+number(percentile(packet_ages,.95))+"}";
    }
};
double expected_ms(Stream& s) {
    return ms(s.exclusive?s.frames:s.period_frames,s.fmt()->nSamplesPerSec);
}
float decode(const BYTE* p,const WAVEFORMATEX* w) {
    if(floating_format(w)){float f;std::memcpy(&f,p,4);return std::isfinite(f)?std::clamp(f,-1.0f,1.0f):0.0f;}
    if(w->wBitsPerSample==16){int16_t x;std::memcpy(&x,p,2);return float(x)/32768.0f;}
    if(w->wBitsPerSample==24){
        int32_t x=int32_t(p[0])|(int32_t(p[1])<<8)|(int32_t(p[2])<<16);
        if(x&0x800000)x-=0x1000000;return float(x)/8388608.0f;
    }
    int32_t x;std::memcpy(&x,p,4);return float(double(x)/2147483648.0);
}
void encode(BYTE* p,const WAVEFORMATEX* w,float x){
    x=std::clamp(x,-1.0f,1.0f);
    if(floating_format(w)){std::memcpy(p,&x,4);return;}
    unsigned bits=w->wBitsPerSample,valid=bits;
    if(w->wFormatTag==WAVE_FORMAT_EXTENSIBLE && w->cbSize>=22)
        valid=reinterpret_cast<const WAVEFORMATEXTENSIBLE*>(w)->Samples.wValidBitsPerSample;
    if(!valid||valid>bits)valid=bits;
    int64_t scale=int64_t(1)<<(valid-1);
    int64_t n=std::clamp<int64_t>(std::llround(double(x)*double(scale)),-scale,scale-1);
    uint32_t packed=static_cast<uint32_t>(n*(int64_t(1)<<(bits-valid)));
    for(unsigned i=0;i<bits/8;i++)p[i]=static_cast<BYTE>(packed>>(8*i));
}
uint64_t qpc_100ns(){
    LARGE_INTEGER q{},f{};QueryPerformanceCounter(&q);QueryPerformanceFrequency(&f);
    return static_cast<uint64_t>(double(q.QuadPart)/double(f.QuadPart)*1e7);
}
void capture_event(Stream& s,EventStats& st,BridgeQueue* queue){
    st.callback(expected_ms(s));
    auto* w=s.fmt();
    // Exclusive event-driven capture supplies one complete packet per event.
    for(unsigned i=0;i<64;i++){
        UINT32 next=0;
        if(!s.exclusive){check(s.capture->GetNextPacketSize(&next),"GetNextPacketSize");if(!next)break;}
        BYTE* b=nullptr;UINT32 n=0;DWORD flags=0;UINT64 device=0,timestamp=0;
        auto hr=s.capture->GetBuffer(&b,&n,&flags,&device,&timestamp);
        if(hr==AUDCLNT_S_BUFFER_EMPTY)break;
        check(hr,"Capture GetBuffer");
        if(st.packets&&(flags&AUDCLNT_BUFFERFLAGS_DATA_DISCONTINUITY))++st.discontinuities;
        if(flags&AUDCLNT_BUFFERFLAGS_TIMESTAMP_ERROR)++st.timestamp_errors;
        else if(timestamp&&st.packet_ages.size()<st.packet_ages.capacity()){
            auto now=qpc_100ns();
            if(now>=timestamp)st.packet_ages.push_back(double(now-timestamp)/10000.0);
        }
        if(queue){
            for(UINT32 j=0;j<n;j++){
                StereoFrame frame{};
                if(!(flags&AUDCLNT_BUFFERFLAGS_SILENT)&&b){
                    auto p=b+size_t(j)*w->nBlockAlign;
                    frame={decode(p,w),decode(p+w->wBitsPerSample/8,w)};
                }
                queue->push(frame);
            }
        }
        if(!(flags&AUDCLNT_BUFFERFLAGS_SILENT))++st.non_silent_packets;
        ++st.packets;st.frames+=n;check(s.capture->ReleaseBuffer(n),"Capture ReleaseBuffer");
        if(s.exclusive)break;
    }
}
void render_event(Stream& s,EventStats& st,BridgeQueue* queue,float gain,bool& primed){
    st.callback(expected_ms(s));
    UINT32 n=s.frames;
    if(!s.exclusive){
        UINT32 padding=0;check(s.client->GetCurrentPadding(&padding),"GetCurrentPadding");
        if(padding>s.frames)throw std::runtime_error("Invalid render padding");
        if(st.events>1&&!padding)++st.zero_padding;n-=padding;
    }
    if(!n)return;
    BYTE* b=nullptr;check(s.render->GetBuffer(n,&b),"Render GetBuffer");
    DWORD flags=AUDCLNT_BUFFERFLAGS_SILENT;
    if(queue){
        if(!primed&&queue->count>=n)primed=true;
        if(primed){
            auto* w=s.fmt();flags=0;
            for(UINT32 j=0;j<n;j++){
                auto frame=queue->pop();auto p=b+size_t(j)*w->nBlockAlign;
                encode(p,w,frame[0]*gain);encode(p+w->wBitsPerSample/8,w,frame[1]*gain);
            }
        }
    }
    if(flags==AUDCLNT_BUFFERFLAGS_SILENT&&s.explicit_zeros){std::memset(b,0,size_t(n)*s.fmt()->nBlockAlign);flags=0;}
    check(s.render->ReleaseBuffer(n,flags),"Render ReleaseBuffer");st.frames+=n;
}
std::string run_streams(Stream* mic,Stream* out,Stream* cable,int seconds,int gain_percent) {
    EventStats mic_st(seconds),out_st(seconds),cable_st(seconds);
    std::unique_ptr<BridgeQueue> queue;
    if(cable){
        if(!out||!bridge_format(out->fmt())||!bridge_format(cable->fmt())||
           out->fmt()->nSamplesPerSec!=cable->fmt()->nSamplesPerSec)
            throw std::runtime_error("Bridge requires matching 44.1 or 48 kHz stereo PCM/float formats");
        const size_t source_period=cable->period_frames?cable->period_frames:cable->frames;
        queue=std::make_unique<BridgeQueue>(source_period+size_t(out->frames)*2);
    }
    // Render is first in wait order, so a game packet cannot hold up a pending physical output.
    HANDLE handles[3]{};Stream* streams[3]{};EventStats* stats[3]{};DWORD count=0;
    auto add=[&](Stream* s,EventStats* st){if(s){handles[count]=s->event.h;streams[count]=s;stats[count++]=st;}};
    add(out,&out_st);add(mic,&mic_st);add(cable,&cable_st);
    if(!count)throw std::runtime_error("No streams");
    Mmcss priority;bool primed=false;
    // Start capture first, then playback. Never monitor the microphone.
    if(mic)mic->start();if(cable)cable->start();if(out)out->start();
    auto start=Clock::now();auto cpu0=threadtime();uint64_t waits=0;
    while(Clock::now()-start<std::chrono::seconds(seconds)){
        auto r=WaitForMultipleObjects(count,handles,FALSE,100);
        if(r==WAIT_TIMEOUT){++waits;continue;}
        if(r>=WAIT_OBJECT_0+count)throw std::runtime_error("Audio event wait failed");
        DWORD idx=r-WAIT_OBJECT_0;
        auto* s=streams[idx];auto& st=*stats[idx];
        if(s->render)render_event(*s,st,queue.get(),gain_percent/100.0f,primed);
        else capture_event(*s,st,s==cable?queue.get():nullptr);
    }
    const auto elapsed=std::chrono::duration<double>(Clock::now()-start).count();auto cpu1=threadtime();
    if(out)out->stop();if(cable)cable->stop();if(mic)mic->stop();
    auto stable=[&](Stream* s,EventStats& st){return !s||(st.events>1&&st.frames>0&&!st.discontinuities&&!st.timestamp_errors&&!st.zero_padding&&!st.late);};
    std::ostringstream o;o<<"{\"completed\":true,\"elapsed_seconds\":"<<number(elapsed)
      <<",\"all_stream_wait_timeouts\":"<<waits<<",\"mmcss_active\":"<<(priority.h?"true":"false")
      <<",\"audio_thread_cpu_percent\":"<<(cpu1>=cpu0?number(double(cpu1-cpu0)/1e7/elapsed*100):"null")
      <<",\"microphone\":"<<(mic?mic_st.json():"null")<<",\"render\":"<<(out?out_st.json():"null")
      <<",\"cable\":"<<(cable?cable_st.json():"null");
    bool queue_stable=true;
    if(queue){
        queue_stable=primed&&!queue->dropped&&!queue->missing;
        o<<",\"bridge_queue_capacity_frames\":"<<queue->ring.size()<<",\"bridge_queue_peak_ms\":"<<number(ms(unsigned(queue->peak),out->fmt()->nSamplesPerSec))
         <<",\"bridge_dropped_oldest_frames\":"<<queue->dropped<<",\"bridge_missing_render_frames\":"<<queue->missing
         <<",\"bridge_primed\":"<<(primed?"true":"false")<<",\"gain_percent\":"<<gain_percent;
    }
    o<<",\"strict_stable_candidate\":"<<(!waits&&stable(mic,mic_st)&&stable(out,out_st)&&stable(cable,cable_st)&&queue_stable?"true":"false")<<"}";
    return o.str();
}
struct Choice { NativeFormat format;REFERENCE_TIME period=0; };
struct ProbeResult { std::vector<Choice> choices;std::string json; };
ProbeResult probe_exclusive(const Endpoint& ep,const Supported& support,int seconds){
    ProbeResult result;std::ostringstream o;o<<"[";bool first=true;
    // Try up to one working format per sample rate, prioritizing 48 kHz and minimum period.
    for(auto rate:{48000u,44100u,96000u}){
        bool rate_worked=false;unsigned streamed_attempts=0;
        for(auto period:trial_periods(support.minimum,support.normal)){
            bool streamed_this_period=false;
            for(const auto& f:support.ok){
                if(f.get()->nSamplesPerSec!=rate)continue;
                if(!first)o<<",";first=false;
                o<<"{\"format\":"<<format_json(f.get())<<",\"requested_ms\":"<<number(period/10000.0);
                try{
                    auto s=open_exclusive(ep,f,period);
                    o<<",\"stream\":"<<s->info();
                    ++streamed_attempts;streamed_this_period=true;
                    auto run=run_streams(ep.capture?s.get():nullptr,ep.capture?nullptr:s.get(),nullptr,seconds,0);
                    o<<",\"run\":"<<run;
                    if(run.find("\"strict_stable_candidate\":true")!=std::string::npos){
                        result.choices.push_back({f,period});rate_worked=true;
                    }
                }catch(const std::exception& e){o<<",\"error\":"<<q(e.what());}
                o<<"}";if(rate_worked||streamed_this_period||streamed_attempts>=3)break;
            }
            if(rate_worked||streamed_attempts>=3)break;
        }
    }
    o<<"]";result.json=o.str();return result;
}
}
std::string advanced_audio(const Endpoint& mic,const Endpoint& out,int seconds){
    if(!mic.capture||out.capture)throw std::runtime_error("Select one recording endpoint and one playback endpoint");
    std::ostringstream o;o<<"{\"microphone\":"<<q(mic.name)<<",\"headphones\":"<<q(out.name)
        <<",\"note\":\"No microphone samples saved or played. Buffer periods and packet ages are not acoustic latency.\"";
    std::cout<<"Checking exclusive formats and shared categories...\n"<<std::flush;
    auto m=survey(mic),r=survey(out);o<<",\"capture_capabilities\":"<<m.report<<",\"render_capabilities\":"<<r.report;
    std::cout<<"Testing exclusive capture (silently discarding samples)...\n"<<std::flush;
    auto mp=probe_exclusive(mic,m,seconds);o<<",\"capture_exclusive_trials\":"<<mp.json;
    std::cout<<"Testing exclusive playback (silence only)...\n"<<std::flush;
    auto rp=probe_exclusive(out,r,seconds);o<<",\"render_exclusive_trials\":"<<rp.json;
    o<<",\"paired_trials\":[";
    bool first=true;
    for(int mode=0;mode<5;mode++){
        if(!first)o<<",";first=false;
        const bool mx=mode==2||mode==4,rx=mode>=3,raw=mode!=0;
        const char* name=mode==0?"shared_standard":mode==1?"shared_raw":mode==2?"exclusive_capture_shared_render":mode==3?"shared_capture_exclusive_render":"exclusive_duplex";
        std::cout<<"Testing simultaneous "<<name<<"...\n"<<std::flush;
        o<<"{\"mode\":"<<q(name);
        try{
            if((mx&&mp.choices.empty())||(rx&&rp.choices.empty()))throw std::runtime_error("No strict stable exclusive candidate from individual trials");
            auto a=mx?open_exclusive(mic,mp.choices[0].format,mp.choices[0].period):open_shared(mic,raw,AudioCategory_Communications);
            auto b=rx?open_exclusive(out,rp.choices[0].format,rp.choices[0].period):open_shared(out,raw,AudioCategory_Other);
            o<<",\"capture_stream\":"<<a->info()<<",\"render_stream\":"<<b->info();
            auto run=run_streams(a.get(),b.get(),nullptr,seconds,0);o<<",\"run\":"<<run;
        }catch(const std::exception& e){o<<",\"error\":"<<q(e.what());}
        o<<"}";
    }
    o<<"]}";return o.str();
}
std::string bridge_audio(const Endpoint& cable,const Endpoint& out,const Endpoint& mic,int seconds,int gain_percent){
    if(!mic.capture||mic.id==cable.id||mic.name.find("CABLE")!=std::string::npos)throw std::runtime_error("Select physical headset mic separately from CABLE Output");
    if(!cable.capture||out.capture||cable.name.find("CABLE Output")==std::string::npos)
        throw std::runtime_error("Choose CABLE Output (VB-Audio) as capture and physical headphones as render; microphone monitoring is not allowed");
    if(out.name.find("CABLE")!=std::string::npos)throw std::runtime_error("Render may not be a virtual CABLE endpoint");
    auto source=open_shared(cable,false,AudioCategory_Other);
    if(!bridge_format(source->fmt()))throw std::runtime_error("Set CABLE Output to 44.1 or 48 kHz stereo PCM/float, then retry");
    auto support=survey(out);
    std::ostringstream o;o<<"{\"source\":"<<q(cable.name)<<",\"destination\":"<<q(out.name)
      <<",\"source_stream\":"<<source->info()<<",\"exclusive_open_attempts\":[";
    std::unique_ptr<Stream> dest;bool first=true;
    for(auto period:trial_periods(support.minimum,support.normal)){
        for(auto& f:support.ok){
            if(f.get()->nSamplesPerSec!=source->fmt()->nSamplesPerSec||!bridge_format(f.get()))continue;
            if(!first)o<<",";first=false;
            o<<"{\"format\":"<<format_json(f.get())<<",\"period_ms\":"<<number(period/10000.0);
            try{dest=open_exclusive(out,f,period);o<<",\"opened\":true";}
            catch(const std::exception& e){o<<",\"opened\":false,\"error\":"<<q(e.what());}
            o<<"}";if(dest)break;
        }if(dest)break;
    }
    o<<"]";
    if(!dest){o<<",\"completed\":false,\"error\":\"No matching exclusive output opened. No Windows device settings changed.\"}";return o.str();}
    o<<",\"render_stream\":"<<dest->info();
    std::unique_ptr<Stream> input;
    auto msupport=survey(mic);
    for(auto period:trial_periods(msupport.minimum,msupport.normal)){
        for(auto& f:msupport.ok){
            try{input=open_exclusive(mic,f,period);break;}
            catch(const std::exception&){}
        }
        if(input)break;
    }
    if(!input){
        try{input=open_shared(mic,true,AudioCategory_Communications);}
        catch(const std::exception&){try{input=open_shared(mic,false,AudioCategory_Other);}catch(const std::exception& e){o<<",\"microphone_error\":"<<q(e.what());}}
    }
    o<<",\"microphone_name\":"<<q(mic.name)
      <<",\"microphone_stream\":"<<(input?input->info():"null")
      <<",\"microphone_active\":"<<(input?"true":"false");
    std::cout<<"Bridge active for "<<seconds<<" seconds. Set CS2 output to CABLE Input before this test.\n"
        <<"Keep listening volume low; no microphone is monitored. Ctrl+C stops the application.\n"<<std::flush;
    try{auto run=run_streams(input.get(),dest.get(),source.get(),seconds,gain_percent);o<<",\"run\":"<<run;}
    catch(const std::exception& e){o<<",\"error\":"<<q(e.what());}
    o<<",\"note\":"<<q("Bounded game FIFO only; no network voice, no resampling, no acoustic latency measurement.")<<"}";return o.str();
}
}
