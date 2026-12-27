#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string_view>
namespace pm {
// Retry only transport infrastructure; normal silent peers keep the current socket.
class ConnectionBackoff {
    unsigned failures_=0;
public:
    unsigned next_ms() noexcept {unsigned ms=250u<<std::min(failures_,4u);if(failures_<5)++failures_;return ms;}
    void reset() noexcept {failures_=0;}
};
// Only raise the existing 2..4 packet target under sustained measured jitter.
// Isolated arrival spikes do not change the stable path.
struct JitterGuard {
    unsigned high=0,quiet=0,extra=0;
    unsigned observe(double jitter) noexcept {
        if(!std::isfinite(jitter)||jitter<0)return extra;
        if(jitter>=2.5){quiet=0;if(++high>=3){extra=1;high=0;}}
        else if(jitter<1.0){high=0;if(++quiet>=10){extra=0;quiet=0;}}
        else {high=quiet=0;}
        return extra;
    }
    void reset() noexcept {*this={};}
};
inline bool retryable_audio_error(std::string_view reason) noexcept {
    // Exact HRESULTs for device/resource invalidation, audio service stopped,
    // endpoint missing, or no frame progress. Never retry invalid configuration.
    for(auto code:{"0x88890004","0x88890026","0x88890010","0x80070490","Audio endpoint stalled for two seconds","Audio endpoint made no frame progress for two seconds"})
        if(reason.find(code)!=reason.npos)return true;
    return false;
}
inline bool same_room_peer(uint32_t locked,uint32_t candidate) noexcept {return candidate!=0&&(!locked||candidate==locked);}
}
