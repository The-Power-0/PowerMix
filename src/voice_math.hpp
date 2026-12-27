#pragma once
#include <array>
#include <atomic>
#include <cstdint>
#include <cstddef>
#include <algorithm>
#include <cmath>
#include <chrono>
namespace pm {
inline constexpr unsigned voice_rate=48000,voice_frames=144;
inline uint64_t voice_now_us(){return uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());}
struct VoiceBlock {uint32_t seq=0;std::array<int16_t,voice_frames> pcm{};uint64_t local_time_us=0,epoch=0;};
inline bool voice_stale(const VoiceBlock& b,uint64_t now,uint64_t limit){return b.local_time_us&&now>=b.local_time_us&&now-b.local_time_us>limit;}
enum class VoiceKind:uint8_t {hello=1,ack=2,audio=3,discover=4,discover_reply=5,bye=6};
struct VoiceWire {
    static constexpr size_t header=28,maximum=header+voice_frames*2;
    std::array<uint8_t,maximum> bytes{};size_t size=0;
};
inline void voice_put(uint8_t* b,uint64_t n,unsigned size){for(unsigned i=0;i<size;i++)b[i]=uint8_t(n>>(8*i));}
inline uint64_t voice_get(const uint8_t* b,unsigned size){uint64_t n=0;for(unsigned i=0;i<size;i++)n|=uint64_t(b[i])<<(8*i);return n;}
inline VoiceWire voice_encode(VoiceKind kind,uint64_t session,uint64_t echo,const VoiceBlock& block={}){
    VoiceWire w;auto* b=w.bytes.data();b[0]='P';b[1]='M';b[2]='V';b[3]='2';b[4]=1;b[5]=uint8_t(kind);
    unsigned n=kind==VoiceKind::audio?voice_frames*2:0;
    voice_put(b+6,n,2);voice_put(b+8,session,8);voice_put(b+16,block.seq,4);voice_put(b+20,echo,8);
    for(unsigned i=0;i<n/2;i++)voice_put(b+VoiceWire::header+2*i,uint16_t(block.pcm[i]),2);
    w.size=VoiceWire::header+n;return w;
}
struct VoiceMessage { VoiceKind kind{};uint64_t session=0,echo=0;VoiceBlock block;};
inline bool voice_decode(const uint8_t* b,size_t size,VoiceMessage& m){
    if(size<VoiceWire::header||b[0]!='P'||b[1]!='M'||b[2]!='V'||b[3]!='2'||b[4]!=1||b[5]<1||b[5]>6)return false;
    auto kind=VoiceKind(b[5]);auto n=voice_get(b+6,2);
    if(n!=(kind==VoiceKind::audio?voice_frames*2:0)||size!=VoiceWire::header+n)return false;
    m={};m.kind=kind;m.session=voice_get(b+8,8);m.echo=voice_get(b+20,8);m.block.seq=uint32_t(voice_get(b+16,4));
    if(!m.session)return false;
    for(unsigned i=0;i<n/2;i++){auto v=voice_get(b+VoiceWire::header+2*i,2);m.block.pcm[i]=int16_t(v>=32768?int(v)-65536:int(v));}
    return true;
}
// Local session identity is regenerated on disconnect. A hello is only a
// request to send an ACK; never authorize PCM until our nonce is echoed.
struct VoiceLink {
    uint64_t local=0,remote=0;bool connected=false;
    void reset(uint64_t session){local=session;remote=0;connected=false;}
    bool hello(uint64_t session)const{return session&&session!=local&&(!connected||remote==session);}
    bool ack(uint64_t session,uint64_t echo){
        if(!hello(session)||echo!=local)return false;
        remote=session;connected=true;return true;
    }
    bool allows(uint64_t session,uint64_t echo)const{return connected&&session==remote&&echo==local;}
};
// One producer and one consumer; neither endpoint waits for the other.
template<class T,size_t N> struct VoiceSpsc {
    std::array<T,N> slots{};std::atomic<size_t> read{0},write{0};
    bool push(const T& v){auto w=write.load(std::memory_order_relaxed);auto next=(w+1)%N;if(next==read.load(std::memory_order_acquire))return false;slots[w]=v;write.store(next,std::memory_order_release);return true;}
    bool pop(T& v){auto r=read.load(std::memory_order_relaxed);if(r==write.load(std::memory_order_acquire))return false;v=slots[r];read.store((r+1)%N,std::memory_order_release);return true;}
};
inline int64_t voice_seq_delta(uint32_t a,uint32_t b){uint32_t d=a-b;return d<=0x7fffffffU?int64_t(d):int64_t(d)-4294967296LL;}
// Sequence telemetry is independent of playback concealment; gaps are only
// counted as missing once they age out of the bounded reorder window.
struct VoiceReceiveTracker {
    std::array<bool,64> slots{};bool anchored=false,aged=false;uint32_t base=0,highest=0;
    uint64_t unique=0,duplicates=0,reordered=0,confirmed_missing=0,too_old=0;
    bool add(uint32_t seq){
        if(!anchored){base=highest=seq;anchored=true;}
        auto d=voice_seq_delta(seq,base);
        if(d<0&&!aged&&d>=-3&&voice_seq_delta(highest,seq)<64){base=seq;d=0;}
        if(d<0){++too_old;return false;}
        if(d>=64){
            aged=true;
            uint64_t shift=uint64_t(d)-63;
            unsigned steps=unsigned(std::min<uint64_t>(shift,64));
            for(unsigned i=0;i<steps;i++){auto& v=slots[(base+i)%64];if(!v)++confirmed_missing;v=false;}
            if(shift>64)confirmed_missing+=shift-64;
            base+=uint32_t(shift);
        }
        auto& slot=slots[seq%64];
        if(slot){++duplicates;return false;}
        slot=true;++unique;
        if(voice_seq_delta(seq,highest)<0)++reordered;else highest=seq;
        return true;
    }
};
// Render-thread-only reorder/latency controller. At most 16 queued packets,
// with controlled re-prime, concealment and whole-block latency trimming.
struct VoicePlayout {
    struct Slot {bool valid=false;VoiceBlock block;};
    std::array<Slot,16> slots{};VoiceBlock current{};
    unsigned target=2,initial_target=2,jitter_floor=2,index=voice_frames,count=0,missing_run=0;
    uint32_t expected=0;bool anchored=false,playing=false,hold_callback=false,fade_next=false;
    unsigned starvation_callbacks=0,clean_callbacks=0;
    uint64_t late=0,duplicate=0,concealed=0,trimmed=0,resync=0,startups=0,held_frames=0,hold_events=0;
    int16_t last=0;
    explicit VoicePlayout(unsigned t=2):target(std::clamp(t,2u,4u)),initial_target(target),jitter_floor(target){}
    void set_jitter_extra(unsigned extra){jitter_floor=std::min(4u,initial_target+std::min(extra,1u));target=std::max(target,jitter_floor);}
    void clear(){for(auto& s:slots)s.valid=false;count=0;anchored=playing=false;index=voice_frames;missing_run=0;last=0;hold_callback=false;fade_next=false;starvation_callbacks=0;clean_callbacks=0;}
    void insert(const VoiceBlock& b){
        if(!anchored){expected=b.seq;anchored=true;}
        auto d=voice_seq_delta(b.seq,expected);
        // Initial reordering: permit a nearby earlier packet before playout.
        if(d<0&&!playing&&d>=-3&&count&&voice_seq_delta(b.seq,expected)>=-3){expected=b.seq;d=0;}
        if(d<0){++late;return;}
        if(d>=int64_t(slots.size())){clear();expected=b.seq;anchored=true;++resync;}
        auto& s=slots[b.seq%slots.size()];
        if(s.valid){if(s.block.seq==b.seq){++duplicate;return;}++trimmed;--count;}
        s={true,b};++count;
    }
    bool has(uint32_t seq)const{const auto& s=slots[seq%slots.size()];return s.valid&&s.block.seq==seq;}
    bool take(uint32_t seq,VoiceBlock& b){auto& s=slots[seq%slots.size()];if(!has(seq))return false;b=s.block;s.valid=false;--count;return true;}
    void begin_render(){
        // A tail underrun is different from a known sequence hole. Hold the
        // expected sequence until the next hardware callback instead of
        // turning a merely delayed packet into both concealment and lateness.
        if(hold_callback){++starvation_callbacks;clean_callbacks=0;}
        else{if(starvation_callbacks) --starvation_callbacks;++clean_callbacks;}
        if(starvation_callbacks>=2){target=std::min(4u,target+1);starvation_callbacks=0;clean_callbacks=0;}
        if(clean_callbacks>=2000&&target>jitter_floor){--target;clean_callbacks=0;}
        hold_callback=false;
    }
    void prepare(){
        if(!anchored||hold_callback)return;
        // High-water trim also bounds drift between independent sound clocks.
        while(count>target+2){VoiceBlock discarded;if(take(expected,discarded))++trimmed;else ++concealed;fade_next=true;++expected;}
        if(!playing){
            if(count<target)return;
            playing=true;++startups;missing_run=0;
        }
        if(take(expected,current)){
            missing_run=0;
            if(fade_next){for(unsigned i=0;i<32;++i)current.pcm[i]=int16_t((int(last)*int(31-i)+int(current.pcm[i])*int(i+1))/32);fade_next=false;}
        }
        else if(!count){
            hold_callback=true;++hold_events;
            // On a prolonged empty tail re-prime; don't advance sequence
            // or claim network loss without evidence.
            if(missing_run++>=3){playing=false;missing_run=0;++resync;}
            return;
        }else{
            current={};++concealed;++missing_run;fade_next=true;
            for(unsigned i=0;i<16;i++)current.pcm[i]=int16_t(int(last)*(15-int(i))/16);
            if(missing_run>=3){target=std::min(4u,target+1);clear();++resync;return;}
        }
        ++expected;index=0;
    }
    int16_t pop(){if(index>=voice_frames)prepare();if(index>=voice_frames){if(hold_callback){++held_frames;last=int16_t(int(last)*7/8);return last;}last=0;return 0;}last=current.pcm[index++];return last;}
    unsigned queued_frames()const{return count*voice_frames+(index<voice_frames?voice_frames-index:0);}
};
struct VoiceRateAdapter {
    double phase=0,step=1,filtered=0;int16_t a=0,b=0;bool primed=false;
    void reset(){phase=0;step=1;filtered=0;primed=false;a=b=0;}
    void update(unsigned queued,unsigned target){
        double error=double(queued)-double(target*voice_frames);
        filtered=filtered*.97+error*.03;
        // A one-quarter-percent correction is enough for normal clock drift;
        // queue trimming is still the hard latency limit.
        // Ignore small callback-to-callback queue fluctuations and slew the
        // correction instead of rapidly modulating the voice pitch.
        const double dead=voice_frames*.25;
        const double excess=std::abs(filtered)>dead?std::copysign(std::abs(filtered)-dead,filtered):0;
        const double desired=1+std::clamp(excess*.000012,-.0025,.0025);
        step+=(desired-step)*.10;
    }
    float sample(VoicePlayout& playout){
        if(!primed){a=playout.pop();b=playout.pop();primed=true;}
        float v=float(double(a)+(double(b)-a)*phase);
        phase+=step;
        while(phase>=1){a=b;b=playout.pop();phase-=1;}
        return v;
    }
};

}
