#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
namespace pm {
// Fill only up to a target queue depth, never the entire capacity unless requested.
inline unsigned queue_write_frames(unsigned capacity,unsigned padding,unsigned target){
    if(padding>capacity)return 0;
    target=std::min(capacity,target);
    return padding<target?target-padding:0;
}
inline unsigned duration_frames(double ms,unsigned rate){
    if(!std::isfinite(ms)||ms<=0||!rate)return 0;
    return static_cast<unsigned>(std::min(double(rate),std::ceil(ms*rate/1000.0)));
}
inline bool realtime_progress(double ratio){return std::isfinite(ratio)&&ratio>=0.99&&ratio<=1.01;}
}
