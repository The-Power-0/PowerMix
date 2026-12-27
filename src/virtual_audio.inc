// Included in audio.cpp after the existing WASAPI helpers.
#include "virtual_audio.hpp"
#include "mix_processor.hpp"
#include "mic_processor.hpp"
#include "playback_health.hpp"
#include "route_buffer.hpp"
#include "connection_health.hpp"
#include "competitive.hpp"
#include <conio.h>
#include <mutex>
namespace pm {
namespace {
bool pm_endpoint(const Endpoint& ep){return cable_role(ep)!=CableRole::none || ep.name.find("PowerMix")!=std::string::npos || ep.name.find("Virtual Cable")!=std::string::npos;}
std::unique_ptr<Stream> open_pm_virtual(const Endpoint& ep,bool loopback){
    auto s=std::make_unique<Stream>();s->client=client_for(ep,false,AudioCategory_Other);
    s->shared_format=mix_format(s->client.Get());auto* w=s->fmt();
    if(!bridge_format(w)||w->nSamplesPerSec!=48000)throw std::runtime_error("Virtual cable playback must use 48 kHz stereo");
    check(s->client->GetDevicePeriod(&s->default_device,&s->min_device),"Virtual GetDevicePeriod");
    const DWORD flags=AUDCLNT_STREAMFLAGS_EVENTCALLBACK|(loopback?AUDCLNT_STREAMFLAGS_LOOPBACK:0);
    check(s->client->Initialize(AUDCLNT_SHAREMODE_SHARED,flags,0,0,w,nullptr),"Virtual shared initialize");
    WAVEFORMATEX* current=nullptr;UINT32 period=0;
    if(SUCCEEDED(s->client->GetCurrentSharedModeEnginePeriod(&current,&period)))s->period_frames=period;
    CoTaskMemFree(current);
    Endpoint routed=ep;routed.capture=loopback;s->init_services(routed);return s;
}
// Non-event exclusive playback uses the previously tested padding-aware
// WASAPI strategy and a high-resolution one-shot timer. Limit the fill target
// to 6 ms even if WASAPI allocates a larger capacity; no new LAN/game buffering.
std::unique_ptr<Stream> open_pm_timer_render(const Endpoint& ep,const NativeFormat& format,REFERENCE_TIME minimum){
    auto s=std::make_unique<Stream>();s->exclusive=true;s->timer_driven=true;s->explicit_zeros=true;
    s->native=format;s->client=client_for(ep,false);
    check(s->client->GetDevicePeriod(&s->default_device,&s->min_device),"Timer render GetDevicePeriod");
    s->requested=std::max<REFERENCE_TIME>(minimum,s->min_device);
    const REFERENCE_TIME capacity=std::max<REFERENCE_TIME>(120000,2*s->requested);
    auto hr=s->client->Initialize(AUDCLNT_SHAREMODE_EXCLUSIVE,0,capacity,s->requested,s->fmt(),nullptr);
    if(hr==AUDCLNT_E_BUFFER_SIZE_NOT_ALIGNED){
        UINT32 frames=0;check(s->client->GetBufferSize(&frames),"Timer aligned capacity");
        s->aligned=static_cast<REFERENCE_TIME>(std::llround(1e7*frames/48000.0));
        s->client.Reset();s->client=client_for(ep,false);
        hr=s->client->Initialize(AUDCLNT_SHAREMODE_EXCLUSIVE,0,s->aligned,s->requested,s->fmt(),nullptr);
    }
    check(hr,"Timer exclusive render Initialize");s->timer_target=std::max(288u,static_cast<unsigned>(std::ceil(s->requested*48000.0/1e7)));
    s->init_services(ep);return s;
}
struct RoutePipe {
    RouteBuffer buffer;
    std::mutex mutex;
    RoutePipe(size_t capacity,size_t base,size_t ceiling,bool sparse=false):buffer(capacity,base,ceiling,sparse){}
    void write(const StereoFrame* data,size_t n){std::lock_guard lock(mutex);buffer.write(data,n);}
    void read(StereoFrame* data,size_t n){std::lock_guard lock(mutex);buffer.read(data,n);}
    bool try_read(StereoFrame* data,size_t n){
        std::unique_lock lock(mutex,std::try_to_lock);
        if(!lock.owns_lock()){std::fill_n(data,n,StereoFrame{});return false;}
        buffer.read(data,n);return true;
    }
    void clear(){std::lock_guard lock(mutex);buffer.clear();}
};
struct RouteStats {
    uint64_t frames=0,packets=0,events=0,discontinuities=0,timestamp_errors=0,non_silent=0,max_packet=0;
    double max_gap_ms=0,max_packet_gap_ms=0,elapsed_ms=0;
    uint64_t render_lock_misses=0,monitor_lock_misses=0,mic_clipped=0,mic_gated=0; float raw_mic_max=0;
    uint64_t silent_packets=0,signal_frames=0,packet_gaps_over_25ms=0,position_gaps=0,position_gap_frames=0,position_backtracks=0,last_position_end=0;
    bool position_seen=false;
    Clock::time_point begun{},last_event{},last_packet{};
    std::string format="null";
    void start(){begun=last_event=last_packet=Clock::now();}
    void event(){
        auto now=Clock::now();max_gap_ms=std::max(max_gap_ms,std::chrono::duration<double,std::milli>(now-last_event).count());
        last_event=now;++events;
    }
    void packet(UINT32 n,DWORD flags=0){
        if(packets&&(flags&AUDCLNT_BUFFERFLAGS_DATA_DISCONTINUITY))++discontinuities;
        if(flags&AUDCLNT_BUFFERFLAGS_TIMESTAMP_ERROR)++timestamp_errors;
        const auto now=Clock::now();
        if(packets){
            const double gap=std::chrono::duration<double,std::milli>(now-last_packet).count();
            max_packet_gap_ms=std::max(max_packet_gap_ms,gap);
            if(gap>25)++packet_gaps_over_25ms;
        }
        frames+=n;++packets;max_packet=std::max<uint64_t>(max_packet,n);last_packet=now;
    }
    void capture_packet(UINT32 n,DWORD flags,UINT64 position,uint64_t signal){
        if(!signal)++silent_packets;
        signal_frames+=signal;
        if(flags&AUDCLNT_BUFFERFLAGS_TIMESTAMP_ERROR)position_seen=false;
        else{
            if(position_seen){
                if(position>last_position_end){++position_gaps;position_gap_frames+=position-last_position_end;}
                else if(position<last_position_end)++position_backtracks;
            }
            last_position_end=position+n;position_seen=true;
        }
        packet(n,flags);
    }
    void finish(){elapsed_ms=std::chrono::duration<double,std::milli>(Clock::now()-begun).count();}
    std::string json() const {
        std::ostringstream o;o<<"{\"frames\":"<<frames<<",\"packets\":"<<packets<<",\"events\":"<<events
            <<",\"discontinuities\":"<<discontinuities<<",\"timestamp_errors\":"<<timestamp_errors
            <<",\"max_packet_frames\":"<<max_packet<<",\"max_event_gap_ms\":"<<number(max_gap_ms)
            <<",\"max_packet_gap_ms\":"<<number(max_packet_gap_ms)<<",\"packet_gaps_over_25ms\":"<<packet_gaps_over_25ms
            <<",\"silent_capture_packets\":"<<silent_packets<<",\"capture_signal_frames\":"<<signal_frames
            <<",\"capture_position_gaps\":"<<position_gaps<<",\"capture_position_gap_frames\":"<<position_gap_frames
            <<",\"capture_position_backtracks\":"<<position_backtracks
            <<",\"render_lock_misses\":"<<render_lock_misses<<",\"monitor_lock_misses\":"<<monitor_lock_misses
            <<",\"elapsed_ms\":"<<number(elapsed_ms)<<",\"effective_frames_per_second\":"<<number(elapsed_ms>0?frames*1000.0/elapsed_ms:0)<<"}";
        return o.str();
    }
};
struct RouteRun {
    std::atomic<bool> stop{false},go{false};
    std::atomic<unsigned> prepared{0},started{0};
    std::mutex mutex;std::string error;
    void fail(const std::string& s){std::lock_guard lock(mutex);if(error.empty())error=s;stop=true;}
    bool start(Stream& s,RouteStats& stats){
        stats.format=s.info();++prepared;
        while(!go.load()&&!stop.load())std::this_thread::sleep_for(std::chrono::milliseconds(1));
        if(stop.load())return false;
        s.start();stats.start();++started;return true;
    }
    bool wait(Stream& s,RouteStats& stats,bool may_idle){
        auto result=WaitForSingleObject(s.event.h,s.exclusive?100:10);
        if(result==WAIT_OBJECT_0){stats.event();return true;}
        if(result!=WAIT_TIMEOUT)throw std::runtime_error("Audio endpoint wait failed");
        if(!may_idle&&Clock::now()-stats.last_packet>std::chrono::seconds(2))throw std::runtime_error("Audio endpoint stalled for two seconds");
        return false;
    }
    void check_progress(RouteStats& stats){
        if(Clock::now()-stats.last_packet>std::chrono::seconds(2))throw std::runtime_error("Audio endpoint made no frame progress for two seconds");
    }
};
// Peak-only telemetry: nonblocking, no allocation, sampled once per audio block.
void publish_peak(std::atomic<unsigned>& dst,float peak){
    const unsigned v=static_cast<unsigned>(std::clamp(peak,0.f,1.f)*1000.f);auto old=dst.load(std::memory_order_relaxed);
    while(old<v&&!dst.compare_exchange_weak(old,v,std::memory_order_relaxed)){}
}
void route_capture(Stream& s,RouteRun& run,RouteStats& stats,RoutePipe* pipe,LocalRouteControls& settings,bool microphone,bool monitor,VoiceState* voice,HANDLE wake,RoutePipe* sidetone=nullptr){
    auto* w=s.fmt();
    if(w->nSamplesPerSec!=48000||(w->nChannels!=1&&w->nChannels!=2)||(w->nBlockAlign!=w->nChannels*(w->wBitsPerSample/8))||
       !((floating_format(w)&&w->wBitsPerSample==32)||(pcm_format(w)&&(w->wBitsPerSample==16||w->wBitsPerSample==24||w->wBitsPerSample==32))))
        throw std::runtime_error("Capture requires 48 kHz mono/stereo PCM or float");
    std::vector<StereoFrame> scratch(48000);
    MicProcessor processor;StudioEq<1> mic_eq;VoiceBlock packet;unsigned offset=0;uint64_t epoch=0;bool was_muted=settings.muted.load(), was_monitoring=false;
    Mmcss priority;voice_high_priority(priority);
    if(!run.start(s,stats))return;
    if(microphone&&voice){voice->capture_ms=ms(s.frames,voice_rate);voice->capture_ready=true;}
    while(!run.stop.load()){
        const bool signaled=run.wait(s,stats,!microphone);
        // Shared loopback may be idle or give sparse notifications. Poll only
        // its packet availability at a low rate; exclusive capture only on events.
        if(s.exclusive&&!signaled)continue;
        for(unsigned j=0;j<64&&!run.stop.load();++j){
            if(!s.exclusive){UINT32 next=0;check(s.capture->GetNextPacketSize(&next),"Capture packet size");if(!next)break;}
            BYTE* data=nullptr;UINT32 n=0;DWORD flags=0;UINT64 pos=0,ts=0;
            auto hr=s.capture->GetBuffer(&data,&n,&flags,&pos,&ts);
            if(hr==AUDCLNT_S_BUFFER_EMPTY)break;
            check(hr,"Route capture buffer");
            if(n>scratch.size()){s.capture->ReleaseBuffer(n);throw std::runtime_error("Unexpected oversized capture packet");}
            bool muted=microphone&&settings.muted.load();
            const bool raw_bypass=microphone&&settings.mic_bypass.load();
            if(microphone){
                if(muted||raw_bypass)mic_eq.reset();else mic_eq.configure(settings.mic_eq.load());
                processor.configure({raw_bypass,settings.mic_gate.load(),settings.mic_tone.load(),settings.gate_db.load(),settings.mic_gain.load()/100.f});
                const bool monitoring=settings.mic_monitor.load()&&!muted;
                if(sidetone&&monitoring!=was_monitoring){sidetone->clear();was_monitoring=monitoring;}
                if(muted!=was_muted){if(pipe)pipe->clear();offset=0;was_muted=muted;}
            }
            const bool show_meter=microphone&&settings.meters_enabled.load(std::memory_order_relaxed);
            uint64_t signal=0;float mic_peak=0,raw_peak=0;
            for(UINT32 i=0;i<n;++i){
                StereoFrame f{};
                if(data&&!(flags&AUDCLNT_BUFFERFLAGS_SILENT)){
                    auto* p=data+size_t(i)*w->nBlockAlign;f[0]=decode(p,w);f[1]=w->nChannels==2?decode(p+w->wBitsPerSample/8,w):f[0];
                }
                if(microphone){
                    const float raw=.5f*(f[0]+f[1]);
                    if(!muted){stats.raw_mic_max=std::max(stats.raw_mic_max,std::abs(raw));if(std::abs(raw)>=.999f)++stats.mic_clipped;}
                    f[0]=f[1]=processor.process(raw,muted);
                    if(!muted&&!raw_bypass)f[0]=f[1]=mix_sample(mic_eq.process({f[0]})[0]);
                    if(show_meter){raw_peak=std::max(raw_peak,processor.detector());mic_peak=std::max(mic_peak,std::abs(f[0]));}
                    if(!muted&&!processor.gate_open())++stats.mic_gated;
                }
                if(std::abs(f[0])>.00001f||std::abs(f[1])>.00001f)++signal;
                if(monitor&&(std::abs(f[0])>.005f||std::abs(f[1])>.005f))++stats.non_silent;
                scratch[i]=f;
            }
            check(s.capture->ReleaseBuffer(n),"Route capture release");
            if(microphone){if(show_meter){publish_peak(settings.mic_peak,mic_peak);publish_peak(settings.raw_mic_peak,raw_peak);}settings.gate_open=!muted&&processor.gate_open();
                if(sidetone&&was_monitoring&&n&&!settings.muted.load())sidetone->write(scratch.data(),n);}
            if(n)stats.capture_packet(n,flags,pos,signal);
            if(microphone&&n&&(stats.packets==1||stats.packets%16==0)){
                settings.mic_live_frames.store(stats.frames,std::memory_order_relaxed);
                settings.mic_live_discontinuities.store(stats.discontinuities,std::memory_order_relaxed);
                settings.mic_progress_ms.store(steady_millis(),std::memory_order_release);
            }
            // A flagged capture packet is still usable. Count discontinuities
            // but don't discard previously queued good samples.
            if(pipe&&n&&!muted)pipe->write(scratch.data(),n);
            if(microphone&&voice){
                const bool live=voice->connected.load();const auto current=voice->epoch.load();
                if(!live||current!=epoch){offset=0;packet.seq=0;epoch=current;}
                voice->muted=muted;
                for(UINT32 i=0;live&&i<n;++i){
                    const float f=(muted||settings.muted.load())?0:scratch[i][0];
                    packet.pcm[offset++]=int16_t(std::clamp(std::lround(f*32767.f),-32768L,32767L));
                    if(offset==voice_frames){
                        packet.epoch=epoch;packet.local_time_us=voice_now_us();
                        if(!voice->outgoing.push(packet))++voice->capture_drop;else SetEvent(wake);
                        ++packet.seq;offset=0;
                    }
                }
                voice->capture_frames=stats.frames;voice->capture_discontinuities=stats.discontinuities;
            }
            if(s.exclusive)break;
        }
        if(microphone)run.check_progress(stats);
    }
    stats.finish();s.stop();
}
struct HeadphoneAttempt {
    std::string mode,format="null",reason="completed";
    double requested_ms=0,clock_ratio=std::numeric_limits<double>::quiet_NaN(),elapsed_ms=0,submit_ratio=0;
    unsigned clock_samples=0,clock_errors=0,clock_regressions=0;uint64_t submitted=0,zero_padding=0;
    PlaybackCadence cadence;
    std::string json()const{
        std::ostringstream o;o<<"{\"mode\":"<<q(mode)<<",\"requested_ms\":"<<number(requested_ms)<<",\"stream\":"<<format
            <<",\"reason\":"<<q(reason)<<",\"elapsed_ms\":"<<number(elapsed_ms)<<",\"submitted_frames\":"<<submitted
            <<",\"submission_ratio\":"<<number(submit_ratio)<<",\"cadence_windows\":"<<cadence.windows<<",\"bad_windows\":"<<cadence.bad_windows
            <<",\"minimum_window_ratio\":"<<number(cadence.min_ratio)<<",\"maximum_window_ratio\":"<<number(cadence.max_ratio)
            <<",\"hardware_clock_vs_qpc_ratio\":"<<number(clock_ratio)<<",\"clock_samples\":"<<clock_samples
            <<",\"clock_errors\":"<<clock_errors<<",\"clock_regressions\":"<<clock_regressions<<",\"zero_padding\":"<<zero_padding<<"}";
        return o.str();
    }
};
struct HeadphoneRun { bool registered=false,started=false; std::vector<HeadphoneAttempt> attempts; };
bool route_render(Stream& s,RouteRun& run,RouteStats& stats,RoutePipe& pipe,LocalRouteControls& settings,bool headphone,VoiceState* voice,RoutePipe* sidetone=nullptr,HeadphoneRun* hp=nullptr,HeadphoneAttempt* attempt=nullptr){
    auto* w=s.fmt();
    if(w->nSamplesPerSec!=48000||!bridge_format(w))throw std::runtime_error("Render requires 48 kHz stereo PCM or float");
    std::vector<StereoFrame> scratch(s.frames),monitor_scratch(sidetone?s.frames:0);
    MixProcessor mix;StudioEq<2> game_eq;StudioEq<1> chat_eq;
    const unsigned quantum=s.timer_driven?s.timer_target:s.frames;
    VoicePlayout playout(std::clamp((quantum+voice_frames-1)/voice_frames+1,2u,4u));
    VoiceRateAdapter rate;uint64_t epoch=0;JitterGuard jitter_guard;auto next_jitter=Clock::now();
    const bool fast_pcm16=pcm_format(w)&&w->wBitsPerSample==16;
    const uint64_t base_concealed=voice?voice->concealed.load():0,base_late=voice?voice->late.load():0,
        base_duplicates=voice?voice->duplicates.load():0,base_trimmed=voice?voice->trimmed.load():0,
        base_resync=voice?voice->resync.load():0,base_held=voice?voice->held_frames.load():0,base_hold_events=voice?voice->hold_events.load():0;
    Handle timer{};
    if(s.timer_driven){timer.h=CreateWaitableTimerExW(nullptr,nullptr,0x00000002,TIMER_ALL_ACCESS);if(!timer.h)throw std::runtime_error("High-resolution render timer unavailable");}
    std::unique_ptr<LocalClock> clock;
    if(attempt)clock=std::make_unique<LocalClock>(s.client.Get());
    Mmcss priority;voice_high_priority(priority);
    if(hp){
        if(!hp->registered){hp->registered=true;++run.prepared;while(!run.go.load()&&!run.stop.load())std::this_thread::sleep_for(std::chrono::milliseconds(1));}
        if(run.stop.load())return true;
        s.start();stats.format=s.info();
        if(!hp->started){hp->started=true;stats.start();++run.started;}
        else stats.last_event=stats.last_packet=Clock::now();
        settings.playback_period_us=static_cast<unsigned>(ms(quantum,voice_rate)*1000);
        settings.playback_timer=s.timer_driven;
        settings.playback_recovering=false;settings.render_cadence_permille=0;settings.render_progress_ms=0;
    }else if(!run.start(s,stats))return true;
    if(headphone&&voice){voice->render_ms=ms(quantum,voice_rate);voice->render_ready=true;}
    const auto begun=Clock::now();auto next_clock=begun;bool unhealthy=false;
    uint64_t last_zero_padding=0;unsigned padding_bad_windows=0;
    if(attempt){attempt->format=s.info();attempt->cadence.observe(0,0);}
    auto health=[&]{
        if(!attempt)return false;
        const auto now=Clock::now();
        const double elapsed=std::chrono::duration<double>(now-begun).count();
        if(now>=next_clock){clock->sample();next_clock=now+std::chrono::milliseconds(100);}
        attempt->elapsed_ms=elapsed*1000;
        attempt->submit_ratio=elapsed>0?attempt->submitted/(elapsed*voice_rate):0;
        attempt->clock_ratio=clock->ratio();attempt->clock_samples=clock->samples;attempt->clock_errors=clock->errors;attempt->clock_regressions=clock->regressions;
        const auto windows=attempt->cadence.windows;
        const bool unhealthy_cadence=attempt->cadence.observe(elapsed,attempt->submitted);
        if(attempt->cadence.windows!=windows)
            settings.render_cadence_permille.store(static_cast<unsigned>(std::clamp(attempt->cadence.last_ratio,0.,10.)*1000.),std::memory_order_relaxed);
        if(unhealthy_cadence){attempt->reason="unsustainable_submission_cadence";return true;}
        if(s.timer_driven&&attempt->cadence.windows!=windows){
            const auto empty=attempt->zero_padding-last_zero_padding;last_zero_padding=attempt->zero_padding;
            padding_bad_windows=empty>=3?padding_bad_windows+1:0;
            if(padding_bad_windows>=2){attempt->reason="repeated_empty_render_padding";return true;}
        }
        return false;
    };
    while(!run.stop.load()){
        if(s.timer_driven){
            LARGE_INTEGER due{};due.QuadPart=-10000;
            if(!SetWaitableTimer(timer.h,&due,0,nullptr,nullptr,FALSE))throw std::runtime_error("Render timer setup failed");
            const auto wake=WaitForSingleObject(timer.h,100);
            if(wake!=WAIT_OBJECT_0){if(wake!=WAIT_TIMEOUT)throw std::runtime_error("Render timer wait failed");if(health()){unhealthy=true;break;}continue;}
            stats.event();
        }else if(!run.wait(s,stats,false)&&s.exclusive){if(health()){unhealthy=true;break;}continue;}
        UINT32 n=s.frames;
        if(!s.exclusive||s.timer_driven){
            UINT32 padding=0;check(s.client->GetCurrentPadding(&padding),"Route render padding");
            if(padding>s.frames)throw std::runtime_error("Unexpected render padding");
            const UINT32 target=s.timer_driven?s.timer_target:s.frames;
            if(attempt&&s.timer_driven&&!padding&&Clock::now()-begun>std::chrono::milliseconds(100))++attempt->zero_padding;
            n=playback_fill(s.frames,padding,target);
            if(!n){if(health()){unhealthy=true;break;}run.check_progress(stats);continue;}
        }
        bool live=false;bool protect=false;
        if(headphone){
            live=voice&&voice->connected.load();auto current=voice?voice->epoch.load():0;
            if(!live||current!=epoch){playout.clear();playout.target=playout.initial_target;playout.set_jitter_extra(0);jitter_guard.reset();next_jitter=Clock::now()+std::chrono::seconds(1);rate.reset();epoch=current;}
            if(voice){VoiceBlock in;const auto now=voice_now_us();while(voice->incoming.pop(in)){if(live&&in.epoch==epoch){if(voice_stale(in,now,30000))++voice->stale_receive;else playout.insert(in);}}}
            if(live){const auto now=Clock::now();if(now>=next_jitter){playout.set_jitter_extra(jitter_guard.observe(voice->jitter_ms.load()));next_jitter=now+std::chrono::seconds(1);}playout.begin_render();rate.update(playout.queued_frames(),playout.target);}
            game_eq.configure(settings.game_eq.load());
            if(!live)chat_eq.reset();else chat_eq.configure(settings.chat_eq.load());
            protect=settings.peak_protection.load();
            mix.set_advanced_levels(settings.game_gain.load()/100.f,settings.chat_gain.load()/100.f,settings.master_gain.load()/100.f,settings.balance.load()/100.f,settings.peer_gain.load()/100.f);
            mix.set_duck(settings.duck_depth.load()/100.f);
        }
        const bool muted=!headphone&&settings.muted.load();
        if(muted){pipe.clear();std::fill_n(scratch.begin(),n,StereoFrame{});}
        else if(headphone){if(!pipe.try_read(scratch.data(),n))++stats.render_lock_misses;}
        else pipe.read(scratch.data(),n);
        const bool monitor_on=sidetone&&settings.mic_monitor.load()&&!settings.muted.load();
        if(monitor_on&&!sidetone->try_read(monitor_scratch.data(),n))++stats.monitor_lock_misses;
        BYTE* data=nullptr;check(s.render->GetBuffer(n,&data),"Route render buffer");
        const bool show_meter=headphone&&settings.meters_enabled.load(std::memory_order_relaxed);
        float gp=0,cp=0,op=0;
        for(UINT32 i=0;i<n;++i){
            auto f=scratch[i];
            if(headphone){const float chat=live?chat_eq.process({rate.sample(playout)/32768.f})[0]:0;f=game_eq.process(f);if(show_meter){gp=std::max(gp,std::max(std::abs(f[0]),std::abs(f[1])));cp=std::max(cp,std::abs(chat));}auto mixed=mix.mix({f[0],f[1]},chat,protect);f={mixed.left,mixed.right};if(monitor_on&&!settings.muted.load()&&settings.mic_monitor.load()){const float side=monitor_scratch[i][0]*.18f;f={mix_sample(f[0]+side),mix_sample(f[1]+side)};}if(show_meter)op=std::max(op,std::max(std::abs(f[0]),std::abs(f[1])));}
            else if(muted||settings.muted.load())f={};
            auto* p=data+size_t(i)*w->nBlockAlign;
            if(fast_pcm16){const int16_t pcm[2]={playback_pcm16(f[0]),playback_pcm16(f[1])};std::memcpy(p,pcm,sizeof pcm);}
            else {encode(p,w,f[0]);encode(p+w->wBitsPerSample/8,w,f[1]);}
        }
        check(s.render->ReleaseBuffer(n,0),"Route render release");stats.packet(n);
        if(show_meter){publish_peak(settings.game_peak,gp);publish_peak(settings.chat_peak,cp);publish_peak(settings.output_peak,op);}
        if(headphone&&(stats.packets==1||stats.packets%16==0)){
            settings.render_live_frames.store(stats.frames,std::memory_order_relaxed);
            settings.render_live_lock_misses.store(stats.render_lock_misses,std::memory_order_relaxed);
            settings.render_progress_ms.store(steady_millis(),std::memory_order_release);
        }
        if(headphone&&voice){
            voice->render_frames=stats.frames;voice->queue_frames=playout.queued_frames();voice->concealed=base_concealed+playout.concealed;
            voice->target_packets=playout.target;voice->late=base_late+playout.late;voice->duplicates=base_duplicates+playout.duplicate;
            voice->trimmed=base_trimmed+playout.trimmed;voice->resync=base_resync+playout.resync;voice->held_frames=base_held+playout.held_frames;voice->hold_events=base_hold_events+playout.hold_events;
            // Preserve the last connected-session correction for stop-time reports.
            if(live)voice->rate_ppm=(rate.step-1)*1e6;
        }
        if(attempt){attempt->submitted+=n;if(health()){unhealthy=true;break;}}
    }
    if(attempt&&clock){clock->sample();attempt->clock_ratio=clock->ratio();attempt->clock_samples=clock->samples;attempt->clock_errors=clock->errors;attempt->clock_regressions=clock->regressions;}
    s.stop();
    if(!unhealthy)stats.finish();
    return !unhealthy;
}
void route_headphones(const Endpoint& ep,RouteRun& run,RouteStats& stats,RoutePipe& pipe,LocalRouteControls& settings,VoiceState* voice,RoutePipe* sidetone,HeadphoneRun& hp){
    const auto capabilities=survey(ep);const auto format=best_low_format(capabilities,false,48000);
    // Keep the 0.2.0 proven 5ms event profile first. On real cadence failure
    // try the 6ms padding-aware profile from the earlier duplex diagnostics,
    // then bounded event periods. All keep 48 kHz and existing packet sizes.
    REFERENCE_TIME previous_event=0;std::string last_error;
    for(const auto c:playback_profiles){
        if(run.stop.load()||settings.stop.load())break;
        const auto period=std::max<REFERENCE_TIME>(capabilities.minimum,static_cast<REFERENCE_TIME>(c.period_100ns));
        if(!c.timer&&period==previous_event)continue;
        if(!c.timer)previous_event=period;
        hp.attempts.emplace_back();auto& a=hp.attempts.back();a.mode=c.timer?"exclusive_timer":"exclusive_event";a.requested_ms=period/10000.0;
        try{
            auto stream=c.timer?open_pm_timer_render(ep,format,capabilities.minimum):open_exclusive(ep,format,period,true);
            a.format=stream->info();
            if(route_render(*stream,run,stats,pipe,settings,true,voice,sidetone,&hp,&a)){settings.playback_recovering=false;return;}
            last_error=a.reason;
        }catch(const std::exception& e){a.reason=e.what();last_error=e.what();}
        if(run.stop.load()||settings.stop.load())break;
        // Discard stale local output once when reopening, not continuously.
        // Network capture, room session and mic feed remain live.
        settings.playback_recovering=true;++settings.playback_recoveries;
        pipe.clear();if(sidetone)sidetone->clear();if(voice)voice->queue_frames=0;
    }
    settings.playback_recovering=false;if(hp.started)stats.finish();
    if(!run.stop.load()&&!settings.stop.load()){
        std::ostringstream error;error<<"No sustainable exclusive headphone profile: "<<last_error;
        for(const auto& a:hp.attempts)error<<" | "<<a.mode<<" "<<a.requested_ms<<"ms: "<<a.reason<<" ("<<a.cadence.last_ratio*100<<"% cadence)";
        throw std::runtime_error(error.str());
    }
}
// Maintain an active ordinary shared render session on the game cable.
// These are digital zero samples, mixed by Windows with the game's own audio.
// Keeping the endpoint clock running across quiet intervals avoids power/
// stream transitions and lets loopback see a contiguous source timeline.
void route_game_keepalive(Stream& s,RouteRun& run,RouteStats& stats){
    if(s.exclusive||s.fmt()->nSamplesPerSec!=48000||!bridge_format(s.fmt()))throw std::runtime_error("Game keepalive requires shared 48 kHz stereo");
    Mmcss priority;voice_high_priority(priority);
    if(!run.start(s,stats))return;
    while(!run.stop.load()){
        run.wait(s,stats,false);
        if(run.stop.load())break;
        UINT32 padding=0;check(s.client->GetCurrentPadding(&padding),"Game keepalive padding");
        if(padding>s.frames)throw std::runtime_error("Unexpected game keepalive padding");
        const UINT32 n=s.frames-padding;
        if(!n){run.check_progress(stats);continue;}
        BYTE* data=nullptr;check(s.render->GetBuffer(n,&data),"Game keepalive buffer");
        std::memset(data,0,size_t(n)*s.fmt()->nBlockAlign);
        check(s.render->ReleaseBuffer(n,0),"Game keepalive release");stats.packet(n);
    }
    stats.finish();s.stop();
}

std::string route_buffer_json(const RouteBuffer& b){
    std::ostringstream o;o<<"{\"dropped_frames\":"<<b.dropped<<",\"missing_frames\":"<<b.missing
        <<",\"waiting_frames\":"<<b.waiting<<",\"underruns\":"<<b.underruns<<",\"starts\":"<<b.restarts
        <<",\"consumed_frames\":"<<b.consumed<<",\"intentional_reset_frames\":"<<b.reset_frames
        <<",\"peak_frames\":"<<b.peak<<",\"remaining_frames\":"<<b.count()<<",\"target_frames\":"<<b.target()
        <<",\"max_packet_frames\":"<<b.max_packet()<<",\"rate_correction_ppm\":"<<number(b.ppm())
        <<",\"sparse_source_policy\":"<<(b.sparse()?"true":"false")<<",\"idle_or_long_gap_frames\":"<<b.idle_waiting
        <<",\"idle_transitions\":"<<b.idle_transitions<<",\"short_burst_starts\":"<<b.short_starts
        <<",\"priming_or_rebuffer_waiting_frames\":"<<b.rebuffer_waiting<<"}";return o.str();
}
}
std::string virtual_audio_test(const Endpoint& mic,const Endpoint& headphones,const Endpoint& game,const Endpoint& feed,const Endpoint& virtual_mic,int seconds,unsigned gain,LocalRouteControls* controls,VoiceState* voice,void* wake){
    const bool cables=cable_role(game)==CableRole::game&&cable_role(feed)==CableRole::feed&&cable_role(virtual_mic)==CableRole::microphone;
    if(!mic.capture||headphones.capture||game.capture||feed.capture||!virtual_mic.capture||pm_endpoint(mic)||pm_endpoint(headphones)||!cables||game.id==feed.id||mic.id==virtual_mic.id||headphones.id==game.id||headphones.id==feed.id||seconds<10||seconds>600||gain>100)
        throw std::runtime_error("Select two physical devices and a supported, distinct virtual route");
    LocalRouteControls cli;cli.game_gain=gain;cli.master_gain=100;cli.mic_gate=false;
    auto& settings=controls?*controls:cli;
    settings.mic_progress_ms=0;settings.render_progress_ms=0;settings.render_cadence_permille=0;
    settings.mic_live_frames=0;settings.render_live_frames=0;settings.mic_live_discontinuities=0;settings.render_live_lock_misses=0;
    settings.playback_recoveries=0;settings.playback_period_us=0;settings.playback_recovering=false;settings.playback_timer=false;
    RouteRun run;RoutePipe game_pipe(4800,1200,2400,true),mic_pipe(2880,480,1440),sidetone(1440,240,720);
    RouteStats game_stats,keepalive_stats,mic_stats,hp_stats,feed_stats,monitor_stats;HeadphoneRun hp_run;
    std::vector<std::jthread> threads;threads.reserve(6);
    auto launch=[&](const char* label,auto job){
        threads.emplace_back([&,label,job]{
            try{WorkerCom com;job();}
            catch(const std::exception& e){run.fail(std::string(label)+": "+e.what());}
            catch(...){run.fail(std::string(label)+": unknown endpoint failure");}
        });
    };
    struct ReadyReset{LocalRouteControls* c;~ReadyReset(){if(c){c->ready=false;c->connected=false;}}} reset{controls};
    try{
        launch("Game loopback",[&]{auto s=open_pm_virtual(game,true);route_capture(*s,run,game_stats,&game_pipe,settings,false,false,nullptr,nullptr);});
        launch("Game endpoint clock",[&]{auto s=open_pm_virtual(game,false);route_game_keepalive(*s,run,keepalive_stats);});
        launch("Physical microphone",[&]{
            auto capabilities=survey(mic);auto s=open_exclusive(mic,best_low_format(capabilities,true,48000),std::max<REFERENCE_TIME>(capabilities.minimum,30000),false);
            route_capture(*s,run,mic_stats,&mic_pipe,settings,true,false,voice,static_cast<HANDLE>(wake),controls?&sidetone:nullptr);
        });
        launch("Physical headphones",[&]{
            route_headphones(headphones,run,hp_stats,game_pipe,settings,voice,controls?&sidetone:nullptr,hp_run);
        });
        launch("Virtual mic feed",[&]{auto s=open_pm_virtual(feed,false);route_render(*s,run,feed_stats,mic_pipe,settings,false,nullptr);});
        if(!controls)launch("Virtual mic monitor",[&]{auto s=open_shared(virtual_mic,false,AudioCategory_Communications);route_capture(*s,run,monitor_stats,nullptr,settings,false,true,nullptr,nullptr);});
        auto cancelled=[&]{return settings.stop.load()||(voice&&voice->stop.load());};
        const auto deadline=Clock::now()+std::chrono::seconds(15);
        while(run.prepared.load()<threads.size()&&!run.stop.load()&&!cancelled()&&Clock::now()<deadline)
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        if(!run.stop.load()&&!cancelled()){
            if(run.prepared.load()!=threads.size())run.fail("Audio endpoint preparation timed out");
            else run.go=true;
        }
        const auto begin_deadline=Clock::now()+std::chrono::seconds(5);
        while(run.started.load()<threads.size()&&!run.stop.load()&&!cancelled()&&Clock::now()<begin_deadline)
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        if(!run.stop.load()&&!cancelled()){
            if(run.started.load()!=threads.size())run.fail("Audio endpoint startup timed out");
            else {settings.ready=true;settings.audio_recovering=false;}
        }
        auto end=Clock::now()+std::chrono::seconds(seconds);auto next_telemetry=Clock::now();bool was_muted=settings.muted.load();
        std::cout<<"Independent audio routes. Q stops; M mutes; -/+ adjusts mic gain (console only).\n"<<std::flush;
        while(!run.stop.load()&&!cancelled()&&(controls||Clock::now()<end)){
            if(!controls&&_kbhit()){
                auto k=_getch();
                if(k=='q'||k=='Q')break;
                if(k=='m'||k=='M')settings.muted=!settings.muted.load();
                if(k=='-')settings.mic_gain=settings.mic_gain.load()>=10?settings.mic_gain.load()-10:0;
                if(k=='+'||k=='=')settings.mic_gain=std::min(200u,settings.mic_gain.load()+10);
            }
            const bool muted=settings.muted.load();
            if(muted!=was_muted){mic_pipe.clear();was_muted=muted;}
            if(voice){settings.connected=voice->connected.load();voice->muted=muted;
                const auto now=Clock::now();if(now>=next_telemetry){
                    settings.lan_retry_ms=voice->retry_delay_ms.load();settings.lan_failures=voice->network_failures.load();
                    settings.lan_connections=voice->connections.load();settings.lan_disconnects=voice->disconnects.load();
                    settings.lan_received=voice->unique_packets.load();settings.lan_missing=voice->confirmed_missing.load();
                    settings.lan_concealed=voice->concealed.load();settings.lan_send_drops=voice->send_drop.load();settings.lan_receive_drops=voice->receive_drop.load();
                    settings.lan_queue_frames=static_cast<unsigned>(voice->queue_frames.load());settings.lan_target_packets=static_cast<unsigned>(voice->target_packets.load());
                    settings.lan_rtt_us=voice->hello_rtt_us.load();
                    settings.lan_jitter_us=static_cast<unsigned>(std::clamp(voice->jitter_ms.load(),0.,10000.)*1000.);
                    next_telemetry=now+std::chrono::milliseconds(250);
                }
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
    }catch(...){run.stop=true;throw;}
    run.stop=true;
    for(auto& thread:threads)if(thread.joinable())thread.join();
    if(!run.error.empty())throw std::runtime_error(run.error);
    const auto& g=game_pipe.buffer;const auto& m=mic_pipe.buffer;
    std::ostringstream o;o<<"{\"version\":\"0.12.0\",\"route_workers\":"<<threads.size()
        <<",\"mic_processing\":{\"raw_peak\":"<<number(mic_stats.raw_mic_max)<<",\"clipped_samples\":"<<mic_stats.mic_clipped<<",\"gated_samples\":"<<mic_stats.mic_gated<<",\"threshold_db\":"<<settings.gate_db.load()<<",\"additional_buffer_frames\":0}"
        <<",\"advanced_mix\":{\"balance\":"<<settings.balance.load()<<",\"peer_gain_percent\":"<<settings.peer_gain.load()<<",\"duck_percent\":"<<settings.duck_depth.load()<<",\"additional_buffer_frames\":0}"
        <<",\"audio_studio\":{\"game_eq\":"<<settings.game_eq.load()<<",\"chat_eq\":"<<settings.chat_eq.load()<<",\"mic_eq\":"<<settings.mic_eq.load()<<",\"peak_protection\":"<<(settings.peak_protection.load()?"true":"false")<<",\"additional_buffer_frames\":0}"
        <<",\"competitive\":{\"active_at_stop\":"<<(settings.competitive_active.load()?"true":"false")<<",\"ui_timer_ms\":"<<settings.ui_timer_ms.load()<<",\"ui_ticks\":"<<settings.ui_ticks.load()<<",\"quiet_ticks\":"<<settings.ui_quiet_ticks.load()<<",\"meter_suspends\":"<<settings.meter_suspends.load()<<"}"
        <<",\"audio_retries\":"<<settings.audio_retries.load()<<",\"playback_recoveries\":"<<settings.playback_recoveries.load()<<",\"playback_attempts\":[";
    for(size_t i=0;i<hp_run.attempts.size();++i){if(i)o<<",";o<<hp_run.attempts[i].json();}
    o<<"]"<<",\"game_source\":\"wasapi_loopback_with_silent_keepalive\",\"game_keepalive_frames\":"<<keepalive_stats.frames
        <<",\"game_frames\":"<<game_stats.frames<<",\"physical_mic_frames\":"<<mic_stats.frames
        <<",\"headphones_frames\":"<<hp_stats.frames<<",\"mic_feed_frames\":"<<feed_stats.frames
        <<",\"virtual_mic_monitor_frames\":"<<monitor_stats.frames<<",\"virtual_mic_non_silent_frames\":"<<monitor_stats.non_silent
        <<",\"game_discontinuities\":"<<game_stats.discontinuities<<",\"mic_discontinuities\":"<<mic_stats.discontinuities
        <<",\"game_queue_drops\":"<<g.dropped<<",\"mic_queue_drops\":"<<m.dropped
        <<",\"game_queue_missing\":"<<g.missing<<",\"mic_queue_missing\":"<<m.missing
        <<",\"game_buffer\":"<<route_buffer_json(g)<<",\"mic_buffer\":"<<route_buffer_json(m)
        <<",\"physical_mic\":"<<mic_stats.format<<",\"physical_headphones\":"<<hp_stats.format
        <<",\"game_loopback\":"<<game_stats.format<<",\"mic_feed\":"<<feed_stats.format<<",\"virtual_mic\":"<<monitor_stats.format
        <<",\"timing\":{\"game\":"<<game_stats.json()<<",\"game_keepalive\":"<<keepalive_stats.json()<<",\"microphone\":"<<mic_stats.json()<<",\"headphones\":"<<hp_stats.json()
        <<",\"feed\":"<<feed_stats.json()<<",\"monitor\":"<<monitor_stats.json()<<"}"
        <<",\"note\":\"Per-endpoint frame rates and missing frames describe software continuity, not acoustic latency. Game idle/long gaps and priming are reported separately from short active-stream gaps; no packet position gap proves audible loss by itself.\"}";
    return o.str();
}
}
