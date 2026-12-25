// Latency Lab 0.1.2. User-mode, no virtual endpoints or microphone monitoring.
namespace pm {
namespace {
struct ProgressClock {
    ComPtr<IAudioClock> clock;
    UINT64 frequency=0,first_position=0,last_position=0;
    UINT64 first_qpc=0,last_qpc=0;
    unsigned samples=0,failures=0,regressions=0;
    unsigned unchanged=0;
    std::vector<double> position_steps_ms,change_intervals_ms;
    UINT64 last_change_qpc=0;
    explicit ProgressClock(Stream* s,int seconds=0) {
        if(s&&seconds>0){position_steps_ms.reserve(size_t(seconds)*2000);change_intervals_ms.reserve(size_t(seconds)*2000);}
        if(s&&SUCCEEDED(s->client->GetService(IID_PPV_ARGS(clock.GetAddressOf())))){
            if(FAILED(clock->GetFrequency(&frequency))||!frequency)clock.Reset();
        }
    }
    void sample(){
        if(!clock)return;
        UINT64 pos=0,t=0;
        if(clock->GetPosition(&pos,&t)!=S_OK||!t){++failures;return;}
        if(samples&&(pos<last_position||t<last_qpc))++regressions;
        if(!samples){first_position=pos;first_qpc=t;last_change_qpc=t;}
        else if(pos==last_position)++unchanged;
        else if(pos>last_position&&t>=last_change_qpc){
            if(position_steps_ms.size()<position_steps_ms.capacity()){
                position_steps_ms.push_back(double(pos-last_position)*1000.0/double(frequency));
                change_intervals_ms.push_back(double(t-last_change_qpc)/10000.0);
            }
            last_change_qpc=t;
        }
        last_position=pos;last_qpc=t;++samples;
    }
    bool readable()const{return samples>=2&&last_qpc>first_qpc&&last_qpc-first_qpc>=10000000;}
    double ratio()const{
        if(!readable()||last_position<first_position)return std::numeric_limits<double>::quiet_NaN();
        return (double(last_position-first_position)/double(frequency))/(double(last_qpc-first_qpc)/1e7);
    }
    bool passes()const{return readable()&&!regressions&&progression_ok(ratio());}
    std::string json()const{
        return "{\"available\":"+std::string(clock?"true":"false")+",\"verified\":"+(passes()?"true":"false")+
          ",\"frequency\":"+std::to_string(frequency)+",\"samples\":"+std::to_string(samples)+
          ",\"query_failures\":"+std::to_string(failures)+",\"position_regressions\":"+std::to_string(regressions)+
          ",\"position_vs_qpc_ratio\":"+number(ratio())+
          ",\"unchanged_position_samples\":"+std::to_string(unchanged)+
          ",\"position_step_p50_ms\":"+number(percentile(position_steps_ms,.5))+
          ",\"position_step_p95_ms\":"+number(percentile(position_steps_ms,.95))+
          ",\"position_change_interval_p50_ms\":"+number(percentile(change_intervals_ms,.5))+
          ",\"position_change_interval_p95_ms\":"+number(percentile(change_intervals_ms,.95))+"}";
    }
};
struct StressWorkers {
    std::vector<std::jthread> workers;
    static inline std::atomic<uint64_t> sink{0};
    explicit StressWorkers(int n){
        workers.reserve(size_t(n));
        for(int i=0;i<n;i++){
            workers.emplace_back([i](std::stop_token stop){
                // Normal-priority arithmetic pressure, no disk/network/GPU work.
                uint64_t x=0x9e3779b97f4a7c15ull+uint64_t(i);
                while(!stop.stop_requested()){
                    for(unsigned j=0;j<8192;j++){
                        x^=x<<13;x^=x>>7;x^=x<<17;
                    }
                    sink.fetch_xor(x,std::memory_order_relaxed);
                }
            });
        }
    }
    void stop(){for(auto& t:workers)t.request_stop();workers.clear();}
    ~StressWorkers(){stop();}
};
struct TuneResult { bool functional=false,strict=false,clocks_verified=false; std::string json; Clock::time_point start{},end{}; };
struct ScheduleConfig { bool high=false,hybrid=false,detailed_clock=false; };
TuneResult tune_run(Stream* mic,Stream* out,int seconds,int workers,ScheduleConfig schedule={}){

    EventStats a(seconds),b(seconds);
    ProgressClock ac(mic,schedule.detailed_clock?seconds:0),bc(out,schedule.detailed_clock?seconds:0);
    HANDLE handles[2]{};Stream* streams[2]{};DWORD count=0;
    if(out){handles[count]=out->event.h;streams[count++]=out;}
    if(mic){handles[count]=mic->event.h;streams[count++]=mic;}
    if(!count)throw std::runtime_error("No endpoints selected");
    StressWorkers pressure(workers);
    Mmcss mmcss;bool unused=false;
    bool high_applied=schedule.high&&mmcss.h&&AvSetMmThreadPriority(mmcss.h,AVRT_PRIORITY_HIGH);
    uint64_t hybrid_polls=0;
    if(mic)mic->start();
    if(out)out->start();
    auto start=Clock::now();auto cpu0=threadtime();
    auto next_clock=start;
    uint64_t waits=0;
    bool early_stall=false;
    while(Clock::now()-start<std::chrono::seconds(seconds)){
        DWORD r=WaitForMultipleObjects(count,handles,FALSE,schedule.hybrid?1:50);
        auto now=Clock::now();
        if(r==WAIT_TIMEOUT){if(schedule.hybrid)++hybrid_polls;else ++waits;}
        else {
            if(r>=WAIT_OBJECT_0+count)throw std::runtime_error("Audio wait failed");
            if(streams[r-WAIT_OBJECT_0]==out)render_event(*out,b,nullptr,0.0f,unused);
            else capture_event(*mic,a,nullptr);
        }
        if(schedule.detailed_clock||now>=next_clock){ac.sample();bc.sample();next_clock=now+std::chrono::milliseconds(50);}
        // In duplex, the other endpoint can keep the overall wait alive even if one stalls.
        // Abort only after a sustained per-endpoint stall (not a single late callback).
        auto dead=[&](Stream* s,const EventStats& st){
            if(!s)return false;
            auto last=st.events?st.last:start;
            return now-last>=std::chrono::milliseconds(500);
        };
        if(dead(mic,a)||dead(out,b)){early_stall=true;break;}
    }
    ac.sample();bc.sample();
    auto end=Clock::now();auto elapsed=std::chrono::duration<double>(end-start).count();auto cpu1=threadtime();
    if(out)out->stop();
    if(mic)mic->stop();
    pressure.stop();
    auto rate_ratio=[&](Stream* s,const EventStats& st){return s?frame_progress_ratio(st.frames,s->fmt()->nSamplesPerSec,elapsed):0.0;};
    auto functional=[&](Stream* s,const EventStats& st,const ProgressClock& clock){
        // A driver that exposes a readable clock must demonstrate correct progression.
        // If no usable clock timestamps are supplied, frame-based evidence is still
        // reported but cannot qualify for a clock-verified recommendation.
        return !s||(st.events>1&&progression_ok(rate_ratio(s,st))&&!st.discontinuities&&!st.timestamp_errors&&
            !st.zero_padding&&!clock.regressions&&(!clock.readable()||clock.passes()));
    };
    bool good=!early_stall&&!waits&&functional(mic,a,ac)&&functional(out,b,bc);
    bool strict=good&&!a.late&&!b.late&&mmcss.h&&(!schedule.high||high_applied);
    bool clocks=(!mic||ac.passes())&&(!out||bc.passes());
    if(schedule.detailed_clock){
        auto verified=[&](Stream* stream,const EventStats& stats,const ProgressClock& clock){
            return !stream||(clock.passes()&&!clock.failures&&realtime_progress(clock.ratio())&&realtime_progress(rate_ratio(stream,stats)));
        };
        clocks=verified(mic,a,ac)&&verified(out,b,bc);
        good=good&&clocks;strict=strict&&clocks;
    }
    std::ostringstream o;o<<"{\"functional_candidate\":"<<(good?"true":"false")
      <<",\"strict_candidate\":"<<(strict?"true":"false")<<",\"clocks_verified\":"<<(clocks?"true":"false")
      <<",\"early_stream_stall\":"<<(early_stall?"true":"false")<<",\"elapsed_seconds\":"<<number(elapsed)
      <<",\"stress_workers\":"<<workers<<",\"mmcss_active\":"<<(mmcss.h?"true":"false")
      <<",\"mmcss_high_requested\":"<<(schedule.high?"true":"false")<<",\"mmcss_high_applied\":"<<(high_applied?"true":"false")
      <<",\"hybrid_clock_polls\":"<<hybrid_polls<<",\"wait_timeouts\":"<<waits<<",\"audio_thread_cpu_percent_one_logical_processor\":"<<number(cpu1>=cpu0?double(cpu1-cpu0)/1e7/elapsed*100:0)
      <<",\"capture_frame_progress_ratio\":"<<(mic?number(rate_ratio(mic,a)):"null")
      <<",\"render_frame_progress_ratio\":"<<(out?number(rate_ratio(out,b)):"null")
      <<",\"capture\":"<<(mic?a.json():"null")<<",\"render\":"<<(out?b.json():"null")
      <<",\"capture_clock\":"<<(mic?ac.json():"null")<<",\"render_clock\":"<<(out?bc.json():"null")<<"}";
    return {good,strict,clocks,o.str(),start,end};
}
struct TunedChoice {
    NativeFormat format;
    REFERENCE_TIME requested=0;
    unsigned frames=0,rank=0;
    bool explicit_zeros=false,strict=false,clocks=false;
    double period_ms()const{return ms(frames,format.get()->nSamplesPerSec);}
};
std::vector<NativeFormat> preferred_formats(const Supported& support,unsigned rate,bool capture){
    std::vector<NativeFormat> list;
    // Prefer native 16-bit; also test unique PCM container/valid bits.
    // Alternate basic/extensible representations are equivalent for this sweep;
    // prefer the driver's first supported representation.
    std::set<std::tuple<unsigned,unsigned,unsigned,bool>> seen;
    for(auto f:support.ok){
        auto* w=f.get();
        if(w->nSamplesPerSec!=rate)continue;
        unsigned valid=w->wFormatTag==WAVE_FORMAT_EXTENSIBLE?f.wave.Samples.wValidBitsPerSample:w->wBitsPerSample;
        auto key=std::make_tuple(unsigned(w->nChannels),unsigned(w->wBitsPerSample),valid,floating_format(w));
        if(seen.insert(key).second)list.push_back(f);
        if(list.size()>=(capture?2u:3u))break;
    }
    return list;
}
std::string choice_json(const TunedChoice& x){
    return "{\"format\":"+format_json(x.format.get())+",\"requested_period_ms\":"+number(x.requested/10000.0)+
      ",\"buffer_frames\":"+std::to_string(x.frames)+",\"buffer_ms\":"+number(x.period_ms())+
      ",\"explicit_zero_pcm\":"+(x.explicit_zeros?"true":"false")+
      ",\"individual_strict_candidate\":"+(x.strict?"true":"false")+
      ",\"individual_clock_verified\":"+(x.clocks?"true":"false")+"}";
}
struct SweepResult {std::vector<TunedChoice> choices;std::string json;};
SweepResult sweep(const Endpoint& ep,const Supported& support,unsigned rate,int seconds){
    SweepResult result;std::ostringstream o;o<<"[";bool first=true;
    auto fs=preferred_formats(support,rate,ep.capture);
    unsigned format_rank=0;
    // Once each format/method has two working periods, stop testing it.
    // Preserve a faster and a more conservative candidate for duplex verification.
    for(const auto& f:fs){
        for(bool zeros:{false,true}){
            if(ep.capture&&zeros)continue;
            // Flagged silence for every format; explicit PCM zeros on first format
            // detects drivers which stop signalling on silent render packets.
            if(zeros&&format_rank!=0)continue;
            unsigned working=0;
            std::set<unsigned> seen;
            for(auto period:tuning_periods(support.minimum,support.normal)){
                if(!first)o<<",";first=false;
                o<<"{\"requested_period_ms\":"<<number(period/10000.0)
                  <<",\"format\":"<<format_json(f.get())<<",\"explicit_zero_pcm\":"<<(zeros?"true":"false");
                try{
                    auto s=open_exclusive(ep,f,period,zeros);
                    o<<",\"stream\":"<<s->info();
                    if(!seen.insert(s->frames).second){
                        o<<",\"duplicate_aligned_buffer_skipped\":true}";
                        continue;
                    }
                    std::cout<<"  "<<ep.direction<<" "<<s->frames<<" frames ("<<ms(s->frames,rate)<<" ms), "
                             <<f.get()->wBitsPerSample<<"-bit"<<(zeros?" explicit zeros":"")<<"... "<<std::flush;
                    auto run=tune_run(ep.capture?s.get():nullptr,ep.capture?nullptr:s.get(),seconds,0);
                    o<<",\"run\":"<<run.json;
                    std::cout<<(run.strict?"strict pass":run.functional?"functional pass / timing warning":"fail")<<"\n"<<std::flush;
                    if(run.functional){
                        result.choices.push_back({f,period,s->frames,format_rank,zeros,run.strict,run.clocks_verified});
                        if(++working>=2) {o<<"}";break;}
                    }
                }catch(const std::exception& e){o<<",\"error\":"<<q(e.what());}
                o<<"}";
            }
        }
        ++format_rank;
    }
    o<<"]";result.json=o.str();return result;
}
struct Pair {
    TunedChoice mic,out;
    PairRank rank()const{return {mic.period_ms(),out.period_ms(),mic.rank+out.rank+(out.explicit_zeros?1u:0u)};}
};
}
std::string tune_audio(const Endpoint& mic,const Endpoint& out,int sweep_seconds,int verify_seconds,int workers){
    if(!mic.capture||out.capture)throw std::runtime_error("Select physical headset microphone and headphones");
    if(sweep_seconds<2||sweep_seconds>10||verify_seconds<5||verify_seconds>120||workers<0||workers>4)
        throw std::runtime_error("Invalid tuning duration or stress count");
    auto hw=std::thread::hardware_concurrency();
    if(hw>0)workers=std::min(workers,int(hw>1?hw-1:0));
    std::ostringstream o;o<<"{\"microphone\":"<<q(mic.name)<<",\"headphones\":"<<q(out.name)
      <<",\"sweep_seconds\":"<<sweep_seconds<<",\"verification_seconds_per_phase\":"<<verify_seconds
      <<",\"stress_workers\":"<<workers<<",\"note\":"<<q("Silent hardware experiment only; no microphone audio saved/monitored or network audio; no acoustic or game latency measurement");
    auto m=survey(mic),r=survey(out);
    unsigned rate=0;
    for(unsigned hz:{48000u,44100u,96000u}){
        if(!preferred_formats(m,hz,true).empty()&&!preferred_formats(r,hz,false).empty()){rate=hz;break;}
    }
    o<<",\"common_sample_rate_hz\":"<<rate;
    if(!rate){o<<",\"recommendation\":null,\"error\":"<<q("No common supported exclusive format rate")<<"}";return o.str();}
    std::cout<<"Fine-tuning "<<rate<<" Hz capture. No mic audio is retained.\n"<<std::flush;
    auto msweep=sweep(mic,m,rate,sweep_seconds);o<<",\"capture_sweep\":"<<msweep.json;
    std::cout<<"Fine-tuning "<<rate<<" Hz playback. Silence only.\n"<<std::flush;
    auto rsweep=sweep(out,r,rate,sweep_seconds);o<<",\"render_sweep\":"<<rsweep.json;
    std::vector<Pair> pairs;
    for(const auto& a:msweep.choices)for(const auto& b:rsweep.choices)pairs.push_back({a,b});
    std::stable_sort(pairs.begin(),pairs.end(),[](const Pair& a,const Pair& b){return rank_less(a.rank(),b.rank());});
    // Verify at most 6 pairs. Deduplicate timing/method across equivalent formats
    // when possible; include slower options if the very fastest combinations fail.
    std::vector<Pair> verify;
    std::set<std::tuple<unsigned,unsigned,bool,unsigned,unsigned>> distinct;
    for(auto p:pairs){
        auto key=std::make_tuple(p.mic.frames,p.out.frames,p.out.explicit_zeros,p.mic.rank,p.out.rank);
        if(distinct.insert(key).second)verify.push_back(p);
    }
    // Focus on four lowest-latency pairs and two progressively more conservative options.
    if(verify.size()>6){
        auto middle=verify[verify.size()/2],last=verify.back();
        verify.resize(4);verify.push_back(middle);verify.push_back(last);
        std::stable_sort(verify.begin(),verify.end(),[](const Pair& a,const Pair& b){return rank_less(a.rank(),b.rank());});
    }
    o<<",\"candidate_pair_count\":"<<pairs.size()<<",\"verification_trials\":[";
    bool first=true,verified=false;
    std::string recommendation="null",functional_backup="null";
    for(const auto& p:verify){
        if(!first)o<<",";first=false;
        std::cout<<"Duplex verify: "<<p.mic.period_ms()<<" ms capture / "<<p.out.period_ms()
                 <<" ms playback ("<<verify_seconds<<" seconds idle"<<(workers?", then CPU stress":"")<<")...\n"<<std::flush;
        o<<"{\"capture_choice\":"<<choice_json(p.mic)<<",\"render_choice\":"<<choice_json(p.out);
        try{
            auto a=open_exclusive(mic,p.mic.format,p.mic.requested);
            auto b=open_exclusive(out,p.out.format,p.out.requested,p.out.explicit_zeros);
            o<<",\"capture_stream\":"<<a->info()<<",\"render_stream\":"<<b->info();
            if(a->frames!=p.mic.frames||b->frames!=p.out.frames)throw std::runtime_error("Driver aligned buffer changed; candidate needs resweep");
            auto idle=tune_run(a.get(),b.get(),verify_seconds,0);
            o<<",\"idle\":"<<idle.json;
            a.reset();b.reset();
            TuneResult stress{true,true,true,"null"};
            if(workers&&idle.functional){
                a=open_exclusive(mic,p.mic.format,p.mic.requested);
                b=open_exclusive(out,p.out.format,p.out.requested,p.out.explicit_zeros);
                if(a->frames!=p.mic.frames||b->frames!=p.out.frames)throw std::runtime_error("Driver aligned buffer changed under reopen");
                stress=tune_run(a.get(),b.get(),verify_seconds,workers);
                o<<",\"stress\":"<<stress.json;
            }
            bool functional=idle.functional&&stress.functional;
            bool strict=functional&&idle.strict&&stress.strict&&idle.clocks_verified&&stress.clocks_verified;
            o<<",\"verified_strict\":"<<(strict?"true":"false");
            auto rec="{\"capture\":"+choice_json(p.mic)+",\"render\":"+choice_json(p.out)+
               ",\"combined_nominal_period_ms\":"+number(p.mic.period_ms()+p.out.period_ms())+
               ",\"stress_tested\":"+(workers?"true":"false")+"}";
            if(functional&&functional_backup=="null")functional_backup=rec;
            if(strict){recommendation=rec;verified=true;}
            std::cout<<(strict?"Verified clean and clock-checked.":functional?"Functional; timing or clock warning.":"Failed sustained progression.")<<"\n"<<std::flush;
        }catch(const std::exception& e){o<<",\"error\":"<<q(e.what());}
        o<<"}";
        if(verified)break;
    }
    o<<"],\"strict_recommendation\":"<<recommendation<<",\"functional_candidate_for_review\":"<<functional_backup
      <<",\"search_scope\":"<<q("Bounded search of selected common sample rate and supported format variants; lowest verified tested pair, not proof of a global minimum")<<"}";
    return o.str();
}
}
