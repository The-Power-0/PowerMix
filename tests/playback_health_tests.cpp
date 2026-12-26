#include "playback_health.hpp"
#include <iostream>
#include <limits>
int main(){
    bool ok=true;auto check=[&](bool v,const char* name){if(!v){std::cerr<<name<<'\n';ok=false;}};
    check(pm::playback_profiles[0].period_100ns==50000&&!pm::playback_profiles[0].timer,"5ms reference first");
    check(pm::playback_profiles[1].period_100ns==60000&&pm::playback_profiles[1].timer,"6ms timer recovery");
    check(pm::playback_profiles.back().period_100ns==100000,"bounded fallback");
    check(pm::playback_fill(576,144,288)==144&&pm::playback_fill(576,300,288)==0,"timer partial writes to target");
    check(pm::playback_fill(200,100,288)==100,"timer target cannot exceed capacity");
    pm::PlaybackCadence healthy;healthy.observe(0,0);
    for(unsigned i=1;i<=2000;++i)check(!healthy.observe(i*.005,uint64_t(i)*240),"healthy 5ms");
    check(healthy.windows>=9&&healthy.bad_windows==0,"healthy windows");
    pm::PlaybackCadence lenovo;lenovo.observe(0,0);
    bool recovered=false;
    for(unsigned i=1;i<=200;++i)if(lenovo.observe(i*240.0/38885,uint64_t(i)*240)){recovered=true;break;}
    check(recovered&&lenovo.last_ratio<.82&&lenovo.last_ratio>.80,"reported Lenovo throughput triggers recovery");
    pm::PlaybackCadence transient;transient.observe(0,0);
    check(!transient.observe(1,46080),"one marginal window tolerated");
    check(!transient.observe(2,94080),"healthy next clears streak");
    check(!transient.observe(3,140160),"first new marginal window");
    check(transient.observe(4,186240),"sustained mild deficit triggers recovery");
    pm::PlaybackCadence stalled;stalled.observe(0,0);check(stalled.observe(1.1,0),"dead callback recovery");
    check(pm::playback_pcm16(1)==32767&&pm::playback_pcm16(-1)==-32768&&pm::playback_pcm16(.5f)==16384,"PCM16 scale");
    check(pm::playback_pcm16(-.5f/32768.f)==-1&&pm::playback_pcm16(.5f/32768.f)==1,"PCM16 rounding");
    check(pm::playback_pcm16(std::numeric_limits<float>::quiet_NaN())==0,"PCM16 finite");
    return ok?0:1;
}
