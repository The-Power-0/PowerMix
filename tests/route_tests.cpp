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
    // Sparse loopback: a short impulse and low-level decay that never
    // fills the ordinary target must play, in order, without attenuation.
    RouteBuffer sparse(4800,1200,2400,true);
    std::vector<StereoFrame> transient(480);
    for(size_t i=0;i<transient.size();++i){
        const float v=.01f+.5f*float(transient.size()-i)/float(transient.size());
        transient[i]={v,-v*.5f};
    }
    std::vector<StereoFrame> heard;
    for(int shot=0;shot<50;++shot){
        sparse.write(transient.data(),transient.size());
        auto initial=heard.size();
        // 100 ms without more capture packets (the quiet after a gunshot).
        for(int i=0;i<20;++i){
            sparse.read(block.data(),block.size());
            for(auto f:block)if(f[0]!=0||f[1]!=0)heard.push_back(f);
        }
        require(heard.size()-initial==transient.size(),"Isolated burst must play all frames, with no repeated tail");
        if(heard.size()-initial==transient.size())for(size_t i=0;i<transient.size();++i)
            require(heard[initial+i]==transient[i],"Isolated burst must preserve stereo transient and decay exactly");
        require(sparse.count()==0&&sparse.target()==1200,"Natural silence must drain and reset target before next burst");
    }
    require(sparse.dropped==0&&sparse.missing==0&&sparse.underruns==0&&sparse.short_starts==50,"Natural silence must not inflate real underrun telemetry");
    // Tail less than target arrives during recovery: still delivered on the
    // bounded deadline even if no future packets arrive.
    RouteBuffer sparse_tail(4800,1200,2400,true);
    sparse_tail.write(packet.data(),1200);
    for(int i=0;i<5;++i)sparse_tail.read(block.data(),240);
    sparse_tail.write(transient.data(),120);
    for(int i=0;i<15;++i)sparse_tail.read(block.data(),240);
    require(sparse_tail.count()==0&&sparse_tail.consumed==1320,"Small final packet may not wait forever");
    // Keep the previous continuous-burst/drift guarantee in sparse mode.
    for(int direction:{-1,1}){
        RouteBuffer drift(4800,1200,2400,true);
        double accumulated=0;
        for(int i=0;i<60000;++i){
            if(i%4==0){accumulated+=960.0*(1+direction*.001);auto n=static_cast<size_t>(accumulated);accumulated-=n;drift.write(packet.data(),n);}
            drift.read(block.data(),block.size());
        }
        require(drift.dropped==0&&drift.underruns==0,"Sparse policy must preserve active continuous clock-drift correction");
    }
    // A brief gap followed by more input is not an idle interval.
    RouteBuffer active_gap(4800,1200,2400,true);
    for(int i=0;i<3;++i)active_gap.write(packet.data(),480);
    for(int i=0;i<4;++i)active_gap.read(block.data(),240);
    active_gap.write(packet.data(),240);
    for(int i=0;i<4;++i)active_gap.read(block.data(),240);
    // The previous callback exhausted data briefly, still shorter than
    // the idle threshold; a new packet classifies the gap.
    active_gap.write(packet.data(),480);
    require(active_gap.underruns>0&&active_gap.missing>0&&active_gap.target()>1200,"Brief active gap must still adapt on genuine starvation");
    if(ok)std::cout<<"Route continuity tests passed\n";
    return ok?0:1;
}
