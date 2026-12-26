#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
namespace pm {
struct PlaybackProfile{int64_t period_100ns;bool timer;};
inline constexpr std::array<PlaybackProfile,5> playback_profiles{{{50000,false},{60000,true},{60000,false},{80000,false},{100000,false}}};
inline unsigned playback_fill(unsigned capacity,unsigned padding,unsigned target) noexcept {
    target=std::min(capacity,target);return padding<target?target-padding:0;
}
// Windows-independent monitor of submitted frames versus monotonic elapsed time.
// Start at the first completed callback (no startup-buffer bias). A severe
// sustained deficit must not be disguised by dropping LAN packets or speeding
// up the voice. Two marginal windows avoid switching for one scheduling spike.
struct PlaybackCadence {
    static constexpr double window_seconds=1.0;
    double last_ratio=1.0,min_ratio=1.0,max_ratio=1.0;
    unsigned windows=0,bad_windows=0,consecutive_bad=0;
    bool anchored=false;
    double start_time=0;
    uint64_t start_frames=0;
    bool observe(double seconds,uint64_t frames,unsigned rate=48000) noexcept {
        if(!anchored||seconds<start_time||frames<start_frames){anchored=true;start_time=seconds;start_frames=frames;return false;}
        const double elapsed=seconds-start_time;
        if(elapsed<window_seconds||!rate)return false;
        const double ratio=double(frames-start_frames)/(elapsed*rate);
        start_time=seconds;start_frames=frames;
        last_ratio=ratio;min_ratio=std::min(min_ratio,ratio);max_ratio=std::max(max_ratio,ratio);++windows;
        const bool bad=ratio<.975||ratio>1.025;
        if(bad){++bad_windows;++consecutive_bad;}else consecutive_bad=0;
        return ratio<.90||ratio>1.10||consecutive_bad>=2;
    }
};
// Same PCM16 rounding and clipping as the general WASAPI encoder.
inline int16_t playback_pcm16(float sample) noexcept {
    if(!std::isfinite(sample))return 0;
    const float scaled=std::clamp(sample,-1.f,1.f)*32768.f;
    const auto n=static_cast<int>(scaled+(scaled>=0?0.5f:-0.5f));
    return static_cast<int16_t>(std::clamp(n,-32768,32767));
}
}
