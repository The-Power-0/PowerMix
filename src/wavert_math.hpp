#pragma once
#include <cstdint>
#include <cmath>
#include <limits>
#include <algorithm>
#include <cstddef>
namespace pm {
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
enum class WaveProfile { hybrid=0,event_watchdog=1,spin_affinity=2 };
inline const char* wave_profile_name(WaveProfile profile){
    switch(profile){
        case WaveProfile::hybrid:return "hybrid";
        case WaveProfile::event_watchdog:return "event_watchdog";
        case WaveProfile::spin_affinity:return "spin_affinity";
    }
    return "invalid";
}
struct WaveStage {unsigned capture=0,render=0;WaveProfile profile=WaveProfile::hybrid;};
inline bool decode_wave_stage(int stage,WaveStage& out){
    out={};if(stage<0||stage>72)return false;
    if(!stage)return true;
    const int base=(stage-1)%24+1;
    out.profile=static_cast<WaveProfile>((stage-1)/24);
    const unsigned frames[]={240,96,48,24};
    if(base<=4)out.capture=frames[base-1];
    else if(base<=8)out.render=frames[base-5];
    else{int pair=base-9;out.capture=frames[pair/4];out.render=frames[pair%4];}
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
