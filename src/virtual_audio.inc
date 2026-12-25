// Included in audio.cpp after the existing WASAPI helpers.
#include "virtual_audio.hpp"
#include "mix_processor.hpp"
#include <conio.h>
namespace pm {
namespace {
bool pm_endpoint(const Endpoint& ep){return ep.name.find("PowerMix")!=std::string::npos || ep.name.find("Virtual Cable")!=std::string::npos;}
std::unique_ptr<Stream> open_pm_game_loopback(const Endpoint& ep){
    auto s=std::make_unique<Stream>();s->client=client_for(ep,false,AudioCategory_Other);
    s->shared_format=mix_format(s->client.Get());auto* w=s->fmt();
    if(!bridge_format(w)||w->nSamplesPerSec!=48000)throw std::runtime_error("PowerMix Game must use 48 kHz stereo");
    check(s->client->GetDevicePeriod(&s->default_device,&s->min_device),"Game GetDevicePeriod");
    check(s->client->Initialize(AUDCLNT_SHAREMODE_SHARED,AUDCLNT_STREAMFLAGS_LOOPBACK|AUDCLNT_STREAMFLAGS_EVENTCALLBACK,
        0,0,w,nullptr),"PowerMix Game loopback initialize");
    Endpoint capture=ep;capture.capture=true;s->init_services(capture);return s;
}
std::unique_ptr<Stream> open_pm_feed(const Endpoint& ep){
    auto f=candidate(48000,2,16,16,false,true);
    auto c=client_for(ep,false);REFERENCE_TIME normal=0,minimum=0;
    check(c->GetDevicePeriod(&normal,&minimum),"Mic Feed GetDevicePeriod");
    return open_exclusive(ep,f,std::max<REFERENCE_TIME>(minimum,50000),true);
}
void pm_local_capture(Stream& s,BridgeQueue& queue,uint64_t& frames,uint64_t& discontinuities,bool microphone, MixProcessor* processor=nullptr, VoiceState* voice=nullptr, HANDLE wake=nullptr, VoiceBlock* packet=nullptr, unsigned* offset=nullptr, uint64_t* epoch=nullptr){
    auto* w=s.fmt();
    for(unsigned j=0;j<64;j++){
        if(!s.exclusive){UINT32 next=0;check(s.capture->GetNextPacketSize(&next),"Virtual capture next packet");if(!next)break;}
        BYTE* data=nullptr;UINT32 n=0;DWORD flags=0;UINT64 frame=0,ts=0;
        auto hr=s.capture->GetBuffer(&data,&n,&flags,&frame,&ts);if(hr==AUDCLNT_S_BUFFER_EMPTY)break;
        check(hr,"Virtual capture buffer");
        if(frames&&(flags&AUDCLNT_BUFFERFLAGS_DATA_DISCONTINUITY)){++discontinuities;queue.read=queue.count=0;if(offset)*offset=0;}
        for(UINT32 i=0;i<n;i++){
            StereoFrame f{};
            if(data&&!(flags&AUDCLNT_BUFFERFLAGS_SILENT)){
                const BYTE* p=data+size_t(i)*w->nBlockAlign;f[0]=decode(p,w);f[1]=w->nChannels==2?decode(p+w->wBitsPerSample/8,w):f[0];
                if(!std::isfinite(f[0]))f[0]=0;if(!std::isfinite(f[1]))f[1]=0;
                if(microphone)f[0]=f[1]=.5f*(f[0]+f[1]);
            }
            if(processor) f[0]=f[1]=processor->microphone(f[0]);
            if(voice && packet && offset && epoch){
                bool live=voice->connected.load();
                auto current=voice->epoch.load();
                if(!live || *epoch!=current){*offset=0;packet->seq=0;*epoch=current;}
                if(live){
                    packet->pcm[(*offset)++]=int16_t(std::clamp(std::lround(f[0]*32767.f),-32768L,32767L));
                    if(*offset==voice_frames){
                        packet->epoch=*epoch;packet->local_time_us=voice_now_us();
                        if(!voice->outgoing.push(*packet))++voice->capture_drop;else SetEvent(wake);
                        ++packet->seq;*offset=0;
                    }
                }
            }
            queue.push(f);
        }
        frames+=n;check(s.capture->ReleaseBuffer(n),"Virtual capture release");
        if(s.exclusive)break;
    }
}
void pm_local_render(Stream& s,BridgeQueue& queue,uint64_t& rendered,float gain,bool muted,MixProcessor* processor=nullptr,StereoGain* game_processor=nullptr){
    const UINT32 n=s.frames;BYTE* data=nullptr;auto* w=s.fmt();
    // Prefer newest frames; never allow game or microphone backlog to grow.
    while(queue.count>size_t(n)*2)queue.pop(),++queue.dropped;
    check(s.render->GetBuffer(n,&data),"Virtual route render buffer");
    for(UINT32 i=0;i<n;i++){
        auto f=queue.pop();if(processor){processor->set_muted(muted);f[0]=f[1]=processor->microphone(f[0]);}if(game_processor){auto g=game_processor->process({f[0],f[1]});f[0]=g.left;f[1]=g.right;}auto* p=data+size_t(i)*w->nBlockAlign;
        encode(p,w,muted?0.f:f[0]*gain);encode(p+w->wBitsPerSample/8,w,muted?0.f:f[1]*gain);
    }
    check(s.render->ReleaseBuffer(n,0),"Virtual route render release");rendered+=n;
}
}
std::string virtual_audio_test(const Endpoint& mic,const Endpoint& headphones,const Endpoint& game,const Endpoint& feed,const Endpoint& virtual_mic,int seconds,unsigned gain, LocalRouteControls* controls,VoiceState* voice,void* wake){
    const bool legacy=game.name.find("PowerMix Game")!=std::string::npos && feed.name.find("PowerMix Mic Feed")!=std::string::npos && virtual_mic.name.find("PowerMix Microphone")!=std::string::npos;
    const bool cables=game.name=="Speakers (Virtual Cable 01)" && feed.name=="Speakers (Virtual Cable 02)" && virtual_mic.name=="Microphone (Virtual Cable 02)";
    if(!mic.capture || headphones.capture || game.capture || feed.capture || !virtual_mic.capture || pm_endpoint(mic) || pm_endpoint(headphones) || !(legacy || cables) || game.id==feed.id || mic.id==virtual_mic.id || headphones.id==game.id || headphones.id==feed.id || seconds<10 || seconds>600 || gain>100)
    throw std::runtime_error("Select two physical devices and a supported, distinct virtual route");
    auto mc=survey(mic),hc=survey(headphones);
    auto m=open_exclusive(mic,best_low_format(mc,true,48000),std::max<REFERENCE_TIME>(mc.minimum,30000),false);
    auto hp_format=best_low_format(hc,false,48000);
    auto hp_period=std::max<REFERENCE_TIME>(hc.minimum,50000);
    std::unique_ptr<Stream> hp;
    try{hp=open_exclusive(headphones,hp_format,hp_period,true);}
    catch(const std::exception&){if(hp_period>=100000)throw;hp=open_exclusive(headphones,hp_format,100000,true);}
    auto game_in=open_pm_game_loopback(game);auto mic_out=open_pm_feed(feed);
    // CLI lab checks the virtual mic; desktop leaves the capture endpoint for CS2.
    std::unique_ptr<Stream> check_mic;
    if(!controls)check_mic=open_shared(virtual_mic,false,AudioCategory_Communications);
    if(m->fmt()->nSamplesPerSec!=48000||m->fmt()->nChannels<1||m->fmt()->nChannels>2||
        (!pcm_format(m->fmt()) && !floating_format(m->fmt())) || !bridge_format(hp->fmt()) || hp->fmt()->nSamplesPerSec!=48000 ||
        (check_mic && (check_mic->fmt()->nSamplesPerSec!=48000 || (check_mic->fmt()->nChannels!=1 && check_mic->fmt()->nChannels!=2) ||
        (!pcm_format(check_mic->fmt())&&!floating_format(check_mic->fmt())))))
        throw std::runtime_error("Virtual route requires 48 kHz physical devices and a mono or stereo virtual microphone");
    BridgeQueue game_queue(1920),mic_queue(1920);
    Mmcss priority;voice_high_priority(priority);
    // Independent microphone and game routes; only remote mono voice enters headphones.
    hp->start();mic_out->start();game_in->start();m->start();if(check_mic)check_mic->start();
    HANDLE handles[]={hp->event.h,mic_out->event.h,game_in->event.h,m->event.h,check_mic?check_mic->event.h:nullptr};
    uint64_t game_frames=0,mic_frames=0,hp_frames=0,feed_frames=0,game_discont=0,mic_discont=0,monitor_frames=0,monitor_signal=0;
    auto end=Clock::now()+std::chrono::seconds(seconds);bool muted=false;unsigned mic_gain=100;MixProcessor mic_processor;
    StereoGain game_processor; game_processor.set_gain(float(gain)/100.f);
    MixProcessor headphone_mix;
    VoicePlayout playout(std::clamp((hp->frames+voice_frames-1)/voice_frames+1,2u,4u));
    VoiceRateAdapter rate; VoiceBlock outgoing; unsigned offset=0; uint64_t capture_epoch=0,render_epoch=0;
    auto last_hp=Clock::now(),last_mic=last_hp,last_feed=last_hp;
    if(voice){voice->capture_ms=ms(m->frames,voice_rate);voice->render_ms=ms(hp->frames,voice_rate);voice->capture_ready=true;voice->render_ready=true;}
    if(controls)controls->ready=true;
    std::cout<<"Routing game to physical headphones and physical mic to "<<virtual_mic.name<<". Q stops, M mutes mic, -/+ adjusts mic gain (console local mode).\n"<<std::flush;
    while((controls || Clock::now()<end) && (!controls || !controls->stop.load()) && (!voice || !voice->stop.load())){
        if(controls)controls->connected=voice && voice->connected.load();
        if(Clock::now()-last_hp>std::chrono::seconds(2)||Clock::now()-last_mic>std::chrono::seconds(2)||Clock::now()-last_feed>std::chrono::seconds(2))throw std::runtime_error("Exclusive audio event stalled; check device connection");
        const bool was_muted=muted;
    if(controls) game_processor.set_gain(float(controls->game_gain.load())/100.f);
        if(controls){muted=controls->muted.load();mic_processor.set_mic_gain(float(controls->mic_gain.load())/100.f);}else if(_kbhit()){auto k=_getch();if(k=='-'||k=='+'||k=='='){if(k=='-')mic_gain=mic_gain>=10?mic_gain-10:0;else mic_gain=mic_gain<=190?mic_gain+10:200;mic_processor.set_mic_gain(float(mic_gain)/100.f);std::cout<<"Mic gain "<<mic_gain<<"%\n"<<std::flush;}if(k=='q'||k=='Q')break;if(k=='m'||k=='M'){muted=!muted;mic_queue.read=mic_queue.count=0;std::cout<<(muted?"Mic muted\n":"Mic live\n");}}
        mic_processor.set_muted(muted);
        if(muted && !was_muted){mic_queue.read=mic_queue.count=0;offset=0;}
        if(voice)voice->muted=muted;
        auto wait=WaitForMultipleObjects(check_mic?5:4,handles,FALSE,100);
        if(wait==WAIT_FAILED)throw std::runtime_error("Virtual route event wait failed");
        if(wait==WAIT_TIMEOUT)continue;
        switch(wait-WAIT_OBJECT_0){
            case 1:pm_local_render(*mic_out,mic_queue,feed_frames,1.f,muted);last_feed=Clock::now();break;
            case 0:{
                last_hp=Clock::now();
                if(!controls){pm_local_render(*hp,game_queue,hp_frames,1.f,false,nullptr,&game_processor);break;}
                bool live=voice && voice->connected.load();
                auto epoch=voice?voice->epoch.load():0;
                if(!live || epoch!=render_epoch){playout.clear();playout.target=playout.initial_target;rate.reset();render_epoch=epoch;}
                if(voice){VoiceBlock in;while(voice->incoming.pop(in)){if(live && in.epoch==epoch && !voice_stale(in,voice_now_us(),30000))playout.insert(in);}}
                if(live){playout.begin_render();rate.update(playout.queued_frames(),playout.target);}
                headphone_mix.set_levels(controls->game_gain.load()/100.f,controls->chat_gain.load()/100.f,controls->master_gain.load()/100.f);
                while(game_queue.count>size_t(hp->frames)*2)game_queue.pop(),++game_queue.dropped;
                BYTE* data=nullptr;auto* fmt=hp->fmt();check(hp->render->GetBuffer(hp->frames,&data),"Mix headphone buffer");
                for(UINT32 i=0;i<hp->frames;++i){
                    auto game=game_queue.pop();float chat=live?rate.sample(playout)/32768.f:0.f;
                    auto f=headphone_mix.mix({game[0],game[1]},chat);
                    auto* p=data+size_t(i)*fmt->nBlockAlign;encode(p,fmt,f.left);encode(p+fmt->wBitsPerSample/8,fmt,f.right);
                }
                check(hp->render->ReleaseBuffer(hp->frames,0),"Mix headphone release");hp_frames+=hp->frames;
                if(voice){voice->render_frames=hp_frames;voice->queue_frames=playout.queued_frames();voice->concealed=playout.concealed;}
                break;}
            case 2:pm_local_capture(*game_in,game_queue,game_frames,game_discont,false);break;
            case 3:pm_local_capture(*m,mic_queue,mic_frames,mic_discont,true,&mic_processor,voice,static_cast<HANDLE>(wake),&outgoing,&offset,&capture_epoch);
                last_mic=Clock::now();if(muted)mic_queue.read=mic_queue.count=0;if(voice)voice->capture_frames=mic_frames;break;
            case 4:
                for(unsigned i=0;i<64;i++){
                    UINT32 n=0;check(check_mic->capture->GetNextPacketSize(&n),"Virtual mic monitor");if(!n)break;
                    BYTE* data=nullptr;DWORD flags=0;UINT64 pos=0,ts=0;
                    auto hr=check_mic->capture->GetBuffer(&data,&n,&flags,&pos,&ts);if(hr==AUDCLNT_S_BUFFER_EMPTY)break;check(hr,"Virtual mic monitor buffer");
                    if(data&&!(flags&AUDCLNT_BUFFERFLAGS_SILENT)){
                        auto* w=check_mic->fmt();for(UINT32 j=0;j<n;j++)if(std::abs(decode(data+size_t(j)*w->nBlockAlign,w))>.005f)++monitor_signal;
                    }
                    monitor_frames+=n;check(check_mic->capture->ReleaseBuffer(n),"Virtual mic monitor release");
                }break;
        }
    }
    if(controls){controls->ready=false;controls->connected=false;}
    if(check_mic)check_mic->stop();m->stop();game_in->stop();mic_out->stop();hp->stop();
    std::ostringstream o;o<<"{\"game_frames\":"<<game_frames<<",\"physical_mic_frames\":"<<mic_frames
        <<",\"headphones_frames\":"<<hp_frames<<",\"mic_feed_frames\":"<<feed_frames<<",\"virtual_mic_monitor_frames\":"<<monitor_frames
        <<",\"virtual_mic_non_silent_frames\":"<<monitor_signal<<",\"game_discontinuities\":"<<game_discont<<",\"mic_discontinuities\":"<<mic_discont
        <<",\"game_queue_drops\":"<<game_queue.dropped<<",\"mic_queue_drops\":"<<mic_queue.dropped<<",\"game_queue_missing\":"<<game_queue.missing
        <<",\"mic_queue_missing\":"<<mic_queue.missing<<",\"physical_mic\":"<<m->info()<<",\"physical_headphones\":"<<hp->info()
        <<",\"game_loopback\":"<<game_in->info()<<",\"mic_feed\":"<<mic_out->info()<<",\"virtual_mic\":"<<(check_mic?check_mic->info():"null")
        <<",\"note\":\"Frame counts are not proof of acoustic latency or source correlation; confirm audible game and real microphone in a local app.\"}";
    return o.str();
}
}
