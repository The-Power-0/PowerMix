#include "route_buffer.hpp"
#include <iostream>
#include <cmath>
#include <vector>
using namespace pm;
int main(){
    bool ok=true;
    auto require=[&](bool pass,const char* msg){if(!pass){std::cerr<<msg<<"\n";ok=false;}};
    std::vector<StereoFrame> packet(1440,{.25f,-.5f}),block(240);
    // Reproduce the 0.5.1 bug: 20 ms packets, 5 ms render callbacks.
    RouteBuffer burst(4800,960,2400);
    for(int i=0;i<1000;++i){
        if(i%4==0)burst.write(packet.data(),960);
        burst.read(block.data(),block.size());
        if(i>0)for(auto f:block)require(std::abs(f[0]-.25f)<.0001f&&std::abs(f[1]+.5f)<.0001f,"Stereo packet lost or altered");
    }
    require(burst.dropped==0&&burst.missing==0&&burst.underruns==0,"20 ms packet / 5 ms render must be gap-free");
    require(burst.peak<=1920,"Equivalent clocks should not build backlog");
    // Irregular packet distribution with an intentional initial reserve.
    RouteBuffer jitter(4800,1200,2400);
    jitter.write(packet.data(),1200);
    for(int i=0;i<600;++i){
        if(i%6==0)jitter.write(packet.data(),1440);
        jitter.read(block.data(),block.size());
    }
    require(jitter.dropped==0&&jitter.missing==0,"30 ms packet burst should survive consumer quanta");
    // Drift at +1000 ppm and -1000 ppm, deterministic 5 minute simulation.
    for(int direction:{-1,1}){
        RouteBuffer drift(4800,960,2400);drift.write(packet.data(),960);
        double accumulated=0;
        for(int i=0;i<60000;++i){
            accumulated+=240.0*(1+direction*.001);
            auto n=static_cast<size_t>(accumulated);accumulated-=n;
            drift.write(packet.data(),n);drift.read(block.data(),block.size());
        }
        require(drift.dropped==0&&drift.underruns==0,"1000 ppm drift must not cause hard drops or underflows");
        require(std::abs(drift.ppm())<=5000.01,"Drift correction must remain bounded");
    }
    for(int direction:{-1,1}){
        RouteBuffer drift(4800,1200,2400);
        double accumulated=0;
        for(int i=0;i<60000;++i){
            if(i%4==0){accumulated+=960.0*(1+direction*.001);auto n=static_cast<size_t>(accumulated);accumulated-=n;drift.write(packet.data(),n);}
            drift.read(block.data(),block.size());
        }
        require(drift.dropped==0&&drift.underruns==0,"20 ms burst with clock drift must remain continuous");
    }
    // Unprimed silence is distinct from a true continuity failure.
    RouteBuffer recovery(4800,960,2400);
    recovery.read(block.data(),240);
    require(recovery.waiting==240&&recovery.missing==0,"Startup silence must not count as lost audio");
    recovery.write(packet.data(),960);
    for(int i=0;i<6;++i)recovery.read(block.data(),240);
    require(recovery.underruns==1&&recovery.missing>0&&recovery.target()>960,"Underflow must raise buffer target and re-prime");
    recovery.write(packet.data(),1440);recovery.read(block.data(),240);
    require(recovery.restarts==2,"Recovery must restart when sufficient frames return");
    recovery.clear();recovery.read(block.data(),240);
    for(auto f:block)require(f[0]==0&&f[1]==0,"Intentional mute/reset cannot replay queued audio");
    RouteBuffer bounded(1440,480,960);
    for(int i=0;i<10;++i)bounded.write(packet.data(),1440);
    require(bounded.count()==1440&&bounded.dropped==12960,"Only capacity overflow should drop old frames");
    if(ok)std::cout<<"Route continuity tests passed\n";
    return ok?0:1;
}
