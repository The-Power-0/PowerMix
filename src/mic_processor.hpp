#pragma once
#include <algorithm>
#include <cmath>
#include <array>
namespace pm {
// 48 kHz sample-by-sample DSP. No lookahead, frame queue, allocation or lock.
struct MicOptions { bool bypass=false, gate=true, tone=false; int threshold_db=-38; float gain=1.f; };
inline float mic_db_gain(float db) noexcept {return std::pow(10.f,db/20.f);}
inline float mic_safe(float x) noexcept {return std::isfinite(x)?std::clamp(x,-1.f,1.f):0.f;}
class MicProcessor {
    MicOptions options{};
    float threshold=mic_db_gain(-38),floor=0.001f,env=0,gate_gain=0.01585f,level_gain=1,comp=1;
    float hp_in=0,hp_out=0,low=0,blend=1;
    unsigned hold=0,above=0;
    bool open=false,configured=false;
public:
    void configure(MicOptions o) noexcept {
        o.threshold_db=std::clamp(o.threshold_db,-65,-10);
        o.gain=std::isfinite(o.gain)?std::clamp(o.gain,0.f,2.f):1.f;
        if(o.threshold_db!=options.threshold_db) threshold=mic_db_gain(float(o.threshold_db));
        if(!configured){gate_gain=o.gate?0.01585f:1.f;blend=o.bypass?0.f:1.f;configured=true;}
        options=o;
    }
    float detector() const noexcept {return env;}
    bool gate_open() const noexcept {return options.bypass||!options.gate||open;}
    float attenuation() const noexcept {return gate_gain;}
    float process(float raw,bool muted=false) noexcept {
        raw=mic_safe(raw);
        if(muted){env=0;hold=above=0;open=false;gate_gain=0.01585f;comp=1;hp_in=hp_out=low=0;return 0;}
        // 75 Hz causal DC/rumble removal; optionally blend with original.
        const float high=0.99023f*(hp_out+raw-hp_in);hp_in=raw;hp_out=high;
        low+=0.28f*(high-low);
        const float toned=high+0.12f*(high-low);
        const float a=std::abs(high);
        env+=(a-env)*(a>env?0.02062f:0.00208f);
        // Estimate the quiet floor only below the close threshold, with a
        // bounded adjustment so typing cannot permanently raise the gate.
        if(!open&&env<threshold*0.65f)floor+=(env-floor)*0.00004f;
        const float effective=std::max(threshold,std::min(threshold*1.4f,floor*3.f));
        if(env>=effective){if(above<72)++above;}else above=0;
        if(above>=72){open=true;hold=3840;}
        else if(open&&env>=effective*0.65f)hold=3840;
        else if(hold)--hold;
        else open=false;
        const float desired=(!options.gate||open)?1.f:0.01585f;
        gate_gain+=(desired-gate_gain)*(desired>gate_gain?0.04081f:0.000174f);
        level_gain+=(options.gain-level_gain)*0.00416f;
        float v=options.tone?toned:raw;
        v*=level_gain;
        // Gentle zero-lookahead 2:1 compression above -12 dB with a soft knee.
        const float amp=std::abs(v),lo=0.20f,hi=0.32f;
        float compressed=amp;
        if(amp>hi)compressed=hi-0.03f+(amp-hi)*0.5f;
        else if(amp>lo)compressed=amp-(amp-lo)*(amp-lo)/(4.f*(hi-lo));
        const float cg=amp>0.0001f?compressed/amp:1.f;
        const float target=options.tone?cg:1.f;
        comp+=(target-comp)*(target<comp?0.01036f:0.000208f);
        v*=gate_gain*comp;
        // A/B switches smoothly, without buffering or changing the sample count.
        blend+=((options.bypass?0.f:1.f)-blend)*0.00416f;
        return mic_safe(raw+(v-raw)*blend);
    }
};
struct MicCalibration {bool valid=false;int threshold_db=-38;unsigned gain=100;};
inline MicCalibration calibrate_mic(std::array<unsigned,30> noise,std::array<unsigned,30> speech) noexcept {
    std::sort(noise.begin(),noise.end());std::sort(speech.begin(),speech.end());
    // Inputs are raw detector peaks (0..1000), not gated/output levels.
    const float n=noise[27]/1000.f,s=speech[11]/1000.f,peak=speech[28]/1000.f;
    if(s<0.008f||s<std::max(n*1.8f,n+0.006f)||peak<=0)return {};
    const float threshold=std::sqrt(std::max(n,0.001f)*s);
    return {true,std::clamp(int(std::lround(20.f*std::log10(threshold))),-65,-10),
        unsigned(std::clamp(std::lround(15.f/peak),25L,200L))};
}
}
