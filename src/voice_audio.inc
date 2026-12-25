// Included in audio.cpp alongside the validated exclusive WASAPI helpers.
namespace pm {
namespace {
bool voice_wait_ready(VoiceState& s){
    while(!s.stop.load()&&!s.connected.load())std::this_thread::sleep_for(std::chrono::milliseconds(2));
    return !s.stop.load();
}
void voice_high_priority(Mmcss& m){if(m.h)AvSetMmThreadPriority(m.h,AVRT_PRIORITY_HIGH);}
}
void voice_capture_worker(const Endpoint& ep,VoiceState& s,void* wake){
    try{
        WorkerCom com;
        auto supported=survey(ep);auto f=best_low_format(supported,true,voice_rate);
        if(!pcm_format(f.get())&&!floating_format(f.get()))throw std::runtime_error("Unsupported voice capture format");
        auto stream=open_exclusive(ep,f,std::max<REFERENCE_TIME>(supported.minimum,30000),false);
        auto* fmt=stream->fmt();if(fmt->nSamplesPerSec!=voice_rate||(fmt->nChannels!=1&&fmt->nChannels!=2))throw std::runtime_error("Voice requires 48 kHz mono or stereo capture");
        {std::lock_guard<std::mutex> l(s.mutex);s.capture_format=stream->info();}
        s.capture_ms=ms(stream->frames,voice_rate);s.capture_ready=true;
        if(!voice_wait_ready(s))return;
        Mmcss priority;voice_high_priority(priority);stream->start();
        VoiceBlock packet;unsigned offset=0;uint64_t epoch=0;bool seen=false;auto last_capture=Clock::now();
        while(!s.stop.load()){
            auto wait=WaitForSingleObject(stream->event.h,100);
            if(wait==WAIT_TIMEOUT){if(Clock::now()-last_capture>std::chrono::seconds(1))throw std::runtime_error("Voice microphone stalled");continue;}
            if(wait!=WAIT_OBJECT_0)throw std::runtime_error("Voice capture event wait failed");
            BYTE* data=nullptr;UINT32 n=0;DWORD flags=0;UINT64 frame=0,ts=0;
            auto hr=stream->capture->GetBuffer(&data,&n,&flags,&frame,&ts);
            if(hr==AUDCLNT_S_BUFFER_EMPTY)continue;
            check(hr,"Voice capture GetBuffer");
            if(seen&&(flags&AUDCLNT_BUFFERFLAGS_DATA_DISCONTINUITY)){++s.capture_discontinuities;offset=0;}
            seen=true;if(n)last_capture=Clock::now();
            bool live=s.connected.load();
            auto current_epoch=s.epoch.load();
            if(!live||epoch!=current_epoch){offset=0;packet.seq=0;epoch=current_epoch;}
            for(UINT32 i=0;live&&i<n;i++){
                float v=0;
                if(data&&!(flags&AUDCLNT_BUFFERFLAGS_SILENT)&&!s.muted.load(std::memory_order_relaxed)){
                    auto* p=data+size_t(i)*fmt->nBlockAlign;v=decode(p,fmt);
                    if(fmt->nChannels==2)v=.5f*(v+decode(p+fmt->wBitsPerSample/8,fmt));
                }
                packet.pcm[offset++]=int16_t(std::clamp(std::lround(v*32767.f),-32768L,32767L));
                if(offset==voice_frames){
                    packet.local_time_us=voice_now_us();packet.epoch=epoch;
                    if(!s.outgoing.push(packet))++s.capture_drop;else SetEvent(static_cast<HANDLE>(wake));
                    ++packet.seq;offset=0;
                }
            }
            s.capture_frames+=n;check(stream->capture->ReleaseBuffer(n),"Voice capture ReleaseBuffer");
        }
        stream->stop();
    }catch(const std::exception& e){s.fail(std::string("Capture: ")+e.what());SetEvent(static_cast<HANDLE>(wake));}
}
void voice_render_worker(const Endpoint& ep,VoiceState& s,bool stable,unsigned gain){
    try{
        WorkerCom com;
        auto supported=survey(ep);auto f=best_low_format(supported,false,voice_rate);
        auto period=std::max<REFERENCE_TIME>(supported.minimum,stable?100000:50000);
        std::unique_ptr<Stream> stream;
        try{stream=open_exclusive(ep,f,period,true);}
        catch(const std::exception&){if(stable||period>=100000)throw;stream=open_exclusive(ep,f,std::max<REFERENCE_TIME>(supported.minimum,100000),true);}
        auto* fmt=stream->fmt();if(!bridge_format(fmt)||fmt->nSamplesPerSec!=voice_rate)throw std::runtime_error("Voice requires 48 kHz stereo playback");
        {std::lock_guard<std::mutex> l(s.mutex);s.render_format=stream->info();}
        s.render_ms=ms(stream->frames,voice_rate);s.render_ready=true;
        if(!voice_wait_ready(s))return;
        VoicePlayout playout(std::clamp((stream->frames+voice_frames-1)/voice_frames+1,stable?3u:2u,4u));VoiceRateAdapter rate_adapter;Mmcss priority;voice_high_priority(priority);stream->start();auto last_render=Clock::now();uint64_t epoch=0;
        while(!s.stop.load()){
            auto wait=WaitForSingleObject(stream->event.h,100);
            if(wait==WAIT_TIMEOUT){++s.render_waits;if(Clock::now()-last_render>std::chrono::seconds(1))throw std::runtime_error("Voice headphone stream stalled");continue;}
            if(wait!=WAIT_OBJECT_0)throw std::runtime_error("Voice render event wait failed");
            VoiceBlock packet;auto now=voice_now_us();bool live=s.connected.load();auto current_epoch=s.epoch.load();
            if(!live||current_epoch!=epoch){playout.clear();playout.target=playout.initial_target;rate_adapter.reset();epoch=current_epoch;}
            while(s.incoming.pop(packet)){
                if(!live||packet.epoch!=epoch)continue;
                if(voice_stale(packet,now,30000)){++s.stale_receive;continue;}
                playout.insert(packet);
            }
            playout.begin_render();rate_adapter.update(playout.queued_frames(),playout.target);
            BYTE* b=nullptr;check(stream->render->GetBuffer(stream->frames,&b),"Voice render GetBuffer");
            for(UINT32 i=0;i<stream->frames;i++){
                float v=(live?rate_adapter.sample(playout):0.f)/32768.f*(float(gain)/100.f);
                auto* p=b+size_t(i)*fmt->nBlockAlign;encode(p,fmt,v);encode(p+fmt->wBitsPerSample/8,fmt,v);
            }
            check(stream->render->ReleaseBuffer(stream->frames,0),"Voice render ReleaseBuffer");
            last_render=Clock::now();s.render_frames+=stream->frames;s.queue_frames=playout.queued_frames();s.target_packets=playout.target;
            s.concealed=playout.concealed;s.late=playout.late;s.duplicates=playout.duplicate;s.trimmed=playout.trimmed;s.resync=playout.resync;s.held_frames=playout.held_frames;s.hold_events=playout.hold_events;s.rate_ppm=(rate_adapter.step-1)*1e6;
        }
        stream->stop();
    }catch(const std::exception& e){s.fail(std::string("Playback: ")+e.what());}
}
}
