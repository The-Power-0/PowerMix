#pragma once
#include <cstdint>
#include <cmath>
#include <limits>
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
}
