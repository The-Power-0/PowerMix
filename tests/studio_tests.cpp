#include "audio_studio.hpp"
#include "mix_processor.hpp"
#include <chrono>
#include <iostream>
#include <limits>
int main(){
    bool ok=true;
    auto check=[&](bool c,const char* n){if(!c){ok=false;std::cerr<<n<<'\n';}};
    using namespace pm;
    for(int a=-2;a<=2;++a)for(int b=-2;b<=2;++b)for(int c=-2;c<=2;++c){
        auto code=studio_code(a,b,c);check(studio_band(code,0)==a&&studio_band(code,1)==b&&studio_band(code,2)==c,"curve packing");
    }
    StudioEq<2> stereo;
    for(int i=0;i<960;++i){float x=float(i%31)/32;auto f=stereo.process({x,-x});check(f[0]==x&&f[1]==-x,"flat exact");}
    stereo.configure(studio_code(2,0,0));double in=0,out=0;
    for(int i=0;i<12000;++i){
        float x=.1f*std::sin(float(i)*6.28318530718f*120/48000);
        auto f=stereo.process({x,0});
        if(i>=4000){in+=x*x;out+=f[0]*f[0];}
        check(f[1]==0&&std::isfinite(f[0]),"isolated stereo finite");
    }
    check(std::abs(10*std::log10(out/in)-6)<.15,"120 Hz response +6 dB");
    stereo.configure(studio_code(-2,0,0));in=out=0;
    for(int i=0;i<12000;++i){float x=.1f*std::sin(float(i)*6.28318530718f*120/48000);auto f=stereo.process({x,0});if(i>=4000){in+=x*x;out+=f[0]*f[0];}}
    check(std::abs(10*std::log10(out/in)+6)<.15,"120 Hz response -6 dB");
    stereo.configure(studio_flat);for(int i=0;i<480;++i)stereo.process({.25f,-.25f});
    auto f=stereo.process({.25f,-.25f});check(f[0]==.25f&&f[1]==-.25f,"live return to exact bypass");
    StudioEq<1> mic;mic.configure(studio_code(2,2,2));
    for(int i=0;i<480;++i)mic.process({.4f});
    check(std::isfinite(mic.process({std::numeric_limits<float>::quiet_NaN()})[0]),"NaN finite guard");
    mic.reset();check(mic.process({0})[0]==0,"mute clears EQ tails");
    check(studio_protect(.4f)==.4f&&studio_protect(-.4f)==-.4f,"peak protector unity");
    check(studio_protect(2)<1&&studio_protect(2)>.63f&&studio_protect(-2)==-studio_protect(2),"peak protector bound");
    MixProcessor mix;
    for(int i=0;i<600;++i)f={mix.mix({.8f,.8f},.8f,true).left,0};
    check(f[0]<1&&f[0]>.7f,"peak protection active");
    for(int i=0;i<600;++i)f={mix.mix({.8f,.8f},.8f,false).left,0};
    check(f[0]==1,"peak protection bypass restores baseline");
    // Measure algorithm CPU only, not acoustic latency; don't assert machine-dependent time.
    StudioEq<2> game;StudioEq<1> voice;
    game.configure(studio_code(2,2,2));voice.configure(studio_code(2,2,2));mic.configure(studio_code(2,2,2));
    auto start=std::chrono::steady_clock::now();float sum=0;
    for(int i=0;i<480000;++i){float x=float(i%127-63)/128;auto g=game.process({x,-x});sum+=g[0]+voice.process({x})[0]+mic.process({x})[0];}
    auto elapsed=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();
    std::cout<<"10 seconds of four-channel fully enabled EQ: "<<elapsed<<" ms CPU wall time; checksum "<<sum<<'\n';
    check(std::isfinite(sum),"long-run finite");
    return ok?0:1;
}
