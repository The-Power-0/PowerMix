#include "mic_processor.hpp"
#include <iostream>
#include <limits>
int main(){
    bool ok=true;auto check=[&](bool x,const char* name){if(!x){std::cerr<<name<<'\n';ok=false;}};
    pm::MicProcessor p;
    for(int i=0;i<48000;++i)p.process(0);
    check(!p.gate_open()&&p.attenuation()<0.02f,"quiet gate");
    float click=p.process(0.25f);
    check(std::abs(click)<0.008f&&!p.gate_open(),"single sample click");
    float peak=0;
    for(int i=0;i<2400;++i){float x=.2f*std::sin(float(i)*.13f);peak=std::max(peak,std::abs(p.process(x)));}
    check(p.gate_open()&&peak>.16f,"voice opens gate");
    for(int i=0;i<2000;++i)p.process(0);
    check(p.gate_open(),"speech gap hold");
    for(int i=0;i<48000;++i)p.process(0);
    check(!p.gate_open(),"release");
    check(p.process(.5f,true)==0,"immediate mute");
    pm::MicOptions options;options.bypass=true;p.configure(options);
    for(int i=0;i<4800;++i)p.process(.1f);
    check(std::abs(p.process(.1f)-.1f)<.001f,"raw bypass");
    check(std::isfinite(p.process(std::numeric_limits<float>::quiet_NaN())),"finite");
    pm::MicProcessor dry;pm::MicOptions gain;gain.gate=false;gain.gain=.5f;dry.configure(gain);
    for(int i=0;i<4800;++i)dry.process(.4f);
    check(std::abs(dry.process(.4f)-.2f)<.001f,"gain without gate");
    pm::MicProcessor tone;gain.gain=1;gain.tone=true;tone.configure(gain);
    for(int i=0;i<4800;++i)tone.process(.4f);
    check(std::abs(tone.process(.4f))<.001f,"tone removes DC");
    std::array<unsigned,30> noise{},speech{};noise.fill(10);speech.fill(100);
    auto cal=pm::calibrate_mic(noise,speech);
    check(cal.valid&&cal.threshold_db<=-25&&cal.threshold_db>=-35,"calibration threshold");
    speech.fill(10);check(!pm::calibrate_mic(noise,speech).valid,"reject overlapping noise and voice");
    return ok?0:1;
}
