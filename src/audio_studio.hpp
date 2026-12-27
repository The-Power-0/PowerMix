#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace pm {
// Three causal peaking bands, fixed centers/Q, independently adjustable gain.
// A packed setting lets the GUI publish the entire curve in one atomic store.
constexpr unsigned studio_flat = 2+2*5+2*25;
constexpr unsigned studio_code(int low,int mid,int high) noexcept {
    return unsigned(std::clamp(low,-2,2)+2+5*(std::clamp(mid,-2,2)+2)+25*(std::clamp(high,-2,2)+2));
}
constexpr int studio_band(unsigned code,unsigned band) noexcept {
    return code<125 && band<3 ? int((code/(band==0?1:band==1?5:25))%5)-2 : 0;
}
inline float studio_safe(float x) noexcept {return std::isfinite(x)?x:0.f;}
struct StudioBiquad {
    float b0=1,b1=0,b2=0,a1=0,a2=0,z1=0,z2=0;
    void configure(float hz,int gain) noexcept {
        *this={};
        if(!gain)return;
        const float a=std::pow(10.f,3.f*gain/40.f), w=6.28318530718f*hz/48000.f;
        const float alpha=std::sin(w)/(2.f*.70710678f), c=-2.f*std::cos(w), d=1.f+alpha/a;
        b0=(1.f+alpha*a)/d;b1=c/d;b2=(1.f-alpha*a)/d;a1=c/d;a2=(1.f-alpha/a)/d;
    }
    float process(float x) noexcept {
        float y=b0*x+z1;z1=b1*x-a1*y+z2;z2=b2*x-a2*y;
        // Avoid subnormal tails and recover rather than propagate nonfinite state.
        if(!std::isfinite(y)||!std::isfinite(z1)||!std::isfinite(z2)){z1=z2=0;return 0;}
        if(std::abs(z1)<1e-20f)z1=0;
        if(std::abs(z2)<1e-20f)z2=0;
        return y;
    }
};
template<unsigned Channels> class StudioEq {
    struct Curve {
        unsigned code=studio_flat;
        std::array<std::array<StudioBiquad,3>,Channels> filters{};
        std::array<bool,3> active{};
        void configure(unsigned c) noexcept {
            code=c;constexpr float hz[]={120,1000,4000};
            for(unsigned i=0;i<3;++i){const int gain=studio_band(c,i);active[i]=gain!=0;for(auto& channel:filters)channel[i].configure(hz[i],gain); }
        }
        std::array<float,Channels> process(std::array<float,Channels> x) noexcept {
            if(code==studio_flat)return x;
            for(unsigned ch=0;ch<Channels;++ch){
                x[ch]=studio_safe(x[ch]);
                for(unsigned i=0;i<3;++i)if(active[i])x[ch]=filters[ch][i].process(x[ch]);
            }
            return x;
        }
    };
    Curve current{},next{};
    unsigned remaining=0;
public:
    void configure(unsigned code) noexcept {
        if(code>=125)code=studio_flat;
        if(remaining||code==current.code)return;
        next.configure(code);remaining=480; // 10 ms causal crossfade, not a delay.
    }
    void reset() noexcept {if(!remaining&&current.code==studio_flat)return;current.configure(studio_flat);next.configure(studio_flat);remaining=0;}
    std::array<float,Channels> process(std::array<float,Channels> x) noexcept {
        if(!remaining)return current.process(x);
        auto a=current.process(x),b=next.process(x);
        const float t=float(481-remaining)/480.f;
        for(unsigned ch=0;ch<Channels;++ch)a[ch]=a[ch]+(b[ch]-a[ch])*t;
        if(!--remaining)current=next;
        return a;
    }
};
// Unity below -4 dBFS; continuous knee toward full scale, no lookahead.
inline float studio_protect(float x) noexcept {
    x=studio_safe(x);const float a=std::abs(x);
    if(a<=.63f)return x;
    const float over=a-.63f;
    return std::copysign(.63f+.37f*over/(.37f+over),x);
}
}
