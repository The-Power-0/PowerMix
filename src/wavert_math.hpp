#pragma once
#include <cstdint>
#include <cmath>
#include <limits>
#include <algorithm>
#include <cstddef>
#include <array>
namespace pm {
inline bool valid_cyclic_ring(unsigned bytes,unsigned align,unsigned requested_bytes,unsigned limit_bytes){
    return align&&bytes>0&&bytes>=requested_bytes&&bytes<=limit_bytes&&bytes%align==0;
}
inline bool valid_notification_ring(unsigned bytes,unsigned align,unsigned requested_bytes,unsigned limit_bytes){
    return align&&bytes>=requested_bytes&&bytes<=limit_bytes&&bytes%(align*2u)==0&&bytes/(align*2u)>0;
}
inline uint32_t packet_delta(uint32_t current,uint32_t previous){return current-previous;}
inline bool sane_packet_delta(uint32_t delta,unsigned frames_per_packet,double seconds,unsigned rate){
    if(!frames_per_packet||!rate||!std::isfinite(seconds)||seconds<0)return false;
    // Modulo arithmetic handles a real wrap; reject wildly large backward jumps.
    return double(delta)<=double(rate)*seconds/frames_per_packet+16.0;
}
inline double packet_progress(uint64_t packets,unsigned frames_per_packet,unsigned rate,double seconds){
    if(!frames_per_packet||!rate||seconds<=0||!std::isfinite(seconds))return std::numeric_limits<double>::quiet_NaN();
    return double(packets)*frames_per_packet/(double(rate)*seconds);
}
inline bool realtime_packet_progress(double ratio){return std::isfinite(ratio)&&ratio>=.99&&ratio<=1.01;}
// Only an aligned, driver-returned register wholly outside the PCM ring
// is eligible for mapping validation. All range arithmetic is checked first.
inline bool position_register_range(uintptr_t address,unsigned width,uintptr_t ring_address,std::size_t ring_bytes){
    if((width!=32&&width!=64)||!address||!ring_address||!ring_bytes)return false;
    const std::size_t bytes=width/8;
    if(address%bytes||address>std::numeric_limits<uintptr_t>::max()-bytes||
        ring_address>std::numeric_limits<uintptr_t>::max()-ring_bytes)return false;
    return address+bytes<=ring_address||ring_address+ring_bytes<=address;
}
inline bool position_register_accuracy(unsigned accuracy,unsigned ring){return ring>0&&accuracy<=ring/4;}
inline double mapped_poll_interval(unsigned ring,unsigned byte_rate){
    return ring&&byte_rate?std::min(.00025,double(ring)/byte_rate/8.0):0.0;
}
// Positions are buffer-relative for looped streaming. Polling must not
// infer a lap from elapsed time: an overdue or implausible sample invalidates
// the full trace. Times bound the IOCTL (not just its completion timestamp).
struct CursorProgress {
    uint64_t ring=0, bytes_per_second=0;
    uint64_t samples=0, advanced=0, wraps=0, ambiguous=0, invalid=0;
    uint64_t first_offset=0,last_offset=0;
    double first_mid=0,last_mid=0,last_begin=0,max_gap=0,max_query=0;
    double covered_seconds=0,ambiguous_seconds=0;
    bool seen=false;
    void add(uint64_t offset,double begin,double end){
        ++samples;
        if(!ring||!bytes_per_second||offset>ring||!std::isfinite(begin)||
           !std::isfinite(end)||end<begin){++invalid;return;}
        offset%=ring;
        double mid=begin+(end-begin)*.5;
        max_query=std::max(max_query,end-begin);
        if(!seen){
            seen=true;first_offset=last_offset=offset;first_mid=last_mid=mid;last_begin=begin;
            if((end-begin)*bytes_per_second>=ring*.5)++ambiguous;
            return;
        }
        const double envelope=end-last_begin;
        max_gap=std::max(max_gap,envelope);
        const uint64_t delta=offset>=last_offset?offset-last_offset:ring-last_offset+offset;
        // Allow cursor quantization up to a quarter ring, but never allow
        // enough time for an unobserved full revolution at nominal rate.
        if(begin<last_mid||envelope*bytes_per_second>=ring*.5){
            ++ambiguous;ambiguous_seconds+=std::max(0.0,mid-last_mid);
        }else if(double(delta)>envelope*bytes_per_second*1.1+ring*.25)++invalid;
        else {advanced+=delta;covered_seconds+=mid-last_mid;if(offset<last_offset)++wraps;}
        last_offset=offset;last_mid=mid;last_begin=begin;
    }
    bool observable() const {return seen&&!ambiguous&&!invalid;}
    double ratio() const {
        return seen&&last_mid>first_mid&&bytes_per_second?
            double(advanced)/(double(bytes_per_second)*(last_mid-first_mid)):
            std::numeric_limits<double>::quiet_NaN();
    }
    bool verified(double duration) const {
        return observable()&&samples>2&&wraps>0&&last_mid-first_mid>=duration*.95&&
            realtime_packet_progress(ratio());
    }
    double covered_ratio(double duration) const {
        return duration>0?covered_seconds/duration:0;
    }
    double segment_ratio() const {
        return covered_seconds>0&&bytes_per_second?double(advanced)/(covered_seconds*bytes_per_second):
            std::numeric_limits<double>::quiet_NaN();
    }
    // Exploration only: discard ambiguous intervals completely. This is not
    // a continuous cursor proof, and must never be used to schedule writes.
    bool discovery_candidate(double duration) const {
        return seen&&!invalid&&samples>2&&wraps>0&&covered_ratio(duration)>=.99&&
            realtime_packet_progress(segment_ratio());
    }
};
// Shadow queue only: no PCM memory access. Positions are paired in a single
// driver query. A guard models observation age, not a proven DMA safety bound.
struct LeadTarget {
    unsigned ms=0;
    uint64_t eligible=0,blocked=0,rebases=0,gap_bytes=0,planned_bytes=0,deadline_misses=0;
    uint64_t end=0;
    bool seeded=false;
};
struct CyclicLeadPlanner {
    uint64_t ring,rate,align;
    CursorProgress play,write;
    std::array<LeadTarget,10> targets{{{1},{2},{3},{4},{5},{6},{7},{8},{10},{12}}};
    uint64_t valid=0,rejected=0,query_errors=0;
    double previous_begin=0;
    bool seen=false;
    CyclicLeadPlanner(uint64_t r,uint64_t b,uint64_t a):ring(r),rate(b),align(a),play{r,b},write{r,b}{}
    void reject(){
        ++rejected;
        for(auto& target:targets)target.seeded=false;
    }
    // Returns the forward distance from playback to the driver write cursor
    // and the modeled guard in bytes. Both must be block aligned.
    bool add(uint64_t p,uint64_t w,double begin,double end,uint64_t& reserved,uint64_t& guard){
        if(!ring||!rate||!align||ring%align||p>ring||w>ring||p%align||w%align||
           !std::isfinite(begin)||!std::isfinite(end)||end<begin){reject();return false;}
        p%=ring;w%=ring;
        auto faults=play.invalid+play.ambiguous+write.invalid+write.ambiguous;
        play.add(p,begin,end);write.add(w,begin,end);
        double envelope=seen?end-previous_begin:end-begin;
        previous_begin=begin;seen=true;
        if(play.invalid+play.ambiguous+write.invalid+write.ambiguous!=faults||
           envelope<0||envelope*rate>=ring*.5||p==w){reject();return false;}
        reserved=w>=p?w-p:ring-p+w;
        // Query duration bounds the age of THIS observation. The previous
        // scheduling interval is not charged a second time at this write;
        // actual cursor movement since last service drives shadow gaps.
        guard=uint64_t(std::ceil((end-begin+.0005)*rate/align))*align;
        ++valid;
        // Local absolute timeline; any ambiguous interval invalidates the
        // trace grade. After a rejected sample, seed a new shadow segment.
        const uint64_t base=play.first_offset+play.advanced;
        for(auto& t:targets){
            const uint64_t target_bytes=(rate*t.ms/1000/align)*align;
            const uint64_t safe_start=base+reserved+guard;
            if(t.seeded&&t.end<base+reserved)++t.deadline_misses;
            if(guard>=ring||reserved>=ring-guard||target_bytes<=reserved+guard||target_bytes>=ring-guard){
                ++t.blocked;continue;
            }
            ++t.eligible;
            const uint64_t desired=base+target_bytes;
            if(!t.seeded){t.end=safe_start;t.seeded=true;}
            else if(t.end<safe_start){++t.rebases;t.gap_bytes+=safe_start-t.end;t.end=safe_start;}
            if(t.end<desired){t.planned_bytes+=desired-t.end;t.end=desired;}
        }
        return true;
    }
    bool verified(double duration)const{
        return !query_errors&&!rejected&&valid>2&&play.verified(duration)&&write.verified(duration);
    }
};
enum class WaveProfile { hybrid=0,event_watchdog=1,spin_affinity=2,precision=3 };
inline const char* wave_profile_name(WaveProfile profile){
    switch(profile){
        case WaveProfile::hybrid:return "hybrid";
        case WaveProfile::event_watchdog:return "event_watchdog";
        case WaveProfile::spin_affinity:return "spin_affinity";
        case WaveProfile::precision:return "precision";
    }
    return "invalid";
}
struct WaveStage {
    unsigned capture=0,render=0;
    WaveProfile profile=WaveProfile::hybrid;
    unsigned render_bits=16;
    bool render_notify=true;
    bool lead_analysis=false;
    WaveProfile plain_render_profile=WaveProfile::event_watchdog;
    bool wasapi_capture=false;
    bool stress=false,wasapi_only=false,acoustic=false;
};
// Keep the original stage IDs intact. Architecture stages add exact frame
// requests, 16-bit or 24-valid-in-32 PCM, plain cyclic controls and duplex.
inline constexpr unsigned arch_render_frames[]={480,256,192,96,64,32};
inline constexpr unsigned capture_sweep_frames[]={240,96,48,24};
inline constexpr int arch_render_start=73,plain_render_start=97,arch_duplex_start=99,plain_lead_stage=195,mixed_duplex_start=196,precision_lead_stage=204,spin_lead_stage=205,wasapi_precision_stage=206,wasapi_watchdog_stage=207,wasapi_spin_stage=208,large_capture_stage=209,large_duplex_stage=210,final_precision_idle=211,final_watchdog_idle=212,final_precision_load=213,final_watchdog_load=214,final_wasapi_idle=215,final_wasapi_load=216,acoustic_stage=217,max_wave_stage=217;
inline int aligned_render_stage(int format,int size,bool spin=false){
    return arch_render_start+(format*6+size)*2+int(spin);
}
inline int plain_render_stage(int format){return plain_render_start+format;}
inline int aligned_duplex_stage(int capture,int format,int size,bool spin=false){
    return arch_duplex_start+((capture*2+format)*6+size)*2+int(spin);
}
inline int mixed_duplex_stage(int capture,bool spin){return mixed_duplex_start+capture*2+int(spin);}
inline bool decode_wave_stage(int stage,WaveStage& out){
    out={};if(stage<0||stage>max_wave_stage)return false;
    if(!stage)return true;
    if(stage<=72){
        const int base=(stage-1)%24+1;
        out.profile=static_cast<WaveProfile>((stage-1)/24);
        if(base<=4)out.capture=capture_sweep_frames[base-1];
        else if(base<=8)out.render=capture_sweep_frames[base-5];
        else{int pair=base-9;out.capture=capture_sweep_frames[pair/4];out.render=capture_sweep_frames[pair%4];}
        return true;
    }
    if(stage<plain_render_start){
        const int i=stage-arch_render_start;
        out.profile=i%2?WaveProfile::spin_affinity:WaveProfile::hybrid;
        out.render=arch_render_frames[(i/2)%6];out.render_bits=i/12?32u:16u;
        return true;
    }
    if(stage<arch_duplex_start){
        out.render=480;out.render_bits=stage==plain_render_start?16u:32u;out.render_notify=false;
        out.profile=WaveProfile::event_watchdog;return true;
    }
    if(stage>=final_precision_idle){
        if(stage==acoustic_stage){out.acoustic=true;return true;}
        out.stress=stage==final_precision_load||stage==final_watchdog_load||stage==final_wasapi_load;
        out.wasapi_only=stage==final_wasapi_idle||stage==final_wasapi_load;
        out.wasapi_capture=true;out.capture=144;out.render=480;
        out.render_notify=false;out.lead_analysis=!out.wasapi_only;
        out.plain_render_profile=(stage==final_precision_idle||stage==final_precision_load)?WaveProfile::precision:WaveProfile::event_watchdog;
        return true;
    }
    if(stage>=precision_lead_stage){
        if(stage==large_capture_stage){out.capture=480;return true;}
        out.render=480;out.render_notify=false;out.lead_analysis=true;
        out.plain_render_profile=(stage==spin_lead_stage||stage==wasapi_spin_stage)?WaveProfile::spin_affinity:
            stage==wasapi_watchdog_stage?WaveProfile::event_watchdog:WaveProfile::precision;
        if(stage==large_duplex_stage)out.capture=480;
        if(stage>=wasapi_precision_stage&&stage<=wasapi_spin_stage){out.capture=144;out.wasapi_capture=true;}
        return true;
    }
    if(stage>=plain_lead_stage){
        out.render=480;out.render_notify=false;out.lead_analysis=true;
        out.profile=WaveProfile::event_watchdog;
        if(stage>=mixed_duplex_start){
            const int i=stage-mixed_duplex_start;
            out.capture=capture_sweep_frames[i/2];
            out.profile=i%2?WaveProfile::spin_affinity:WaveProfile::hybrid;
        }
        return true;
    }
    const int i=stage-arch_duplex_start;
    out.profile=i%2?WaveProfile::spin_affinity:WaveProfile::hybrid;
    out.render=arch_render_frames[(i/2)%6];out.render_bits=(i/12)%2?32u:16u;
    out.capture=capture_sweep_frames[i/24];
    return true;
}
inline int wave_stage_id(int base,WaveProfile profile){return base+24*static_cast<int>(profile);}
inline double count_poll_interval(unsigned packet_bytes,unsigned byte_rate){
    return packet_bytes&&byte_rate?std::min(.0005,double(packet_bytes)/byte_rate/4.0):0;
}

// From current packet (zero-based) to the next safely serviceable slot.
// A missed packet is not recoverable by silently skipping indices.
inline bool next_render_packet(uint32_t current,uint32_t committed,uint32_t& next){
    next=current+1;
    return next==committed||next==committed+1;
}
}
