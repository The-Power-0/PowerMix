#pragma once
#include <array>
#include <atomic>
#include <cstdint>
#include <cstddef>
#include <algorithm>
#include <cmath>
namespace pm {
inline constexpr unsigned voice_rate=48000,voice_frames=144;
struct VoiceBlock {uint32_t seq=0;std::array<int16_t,voice_frames> pcm{};};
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
// One producer and one consumer; neither endpoint waits for the other.
template<class T,size_t N> struct VoiceSpsc {
    std::array<T,N> slots{};std::atomic<size_t> read{0},write{0};
    bool push(const T& v){auto w=write.load(std::memory_order_relaxed);auto next=(w+1)%N;if(next==read.load(std::memory_order_acquire))return false;slots[w]=v;write.store(next,std::memory_order_release);return true;}
    bool pop(T& v){auto r=read.load(std::memory_order_relaxed);if(r==write.load(std::memory_order_acquire))return false;v=slots[r];read.store((r+1)%N,std::memory_order_release);return true;}
};
inline int64_t voice_seq_delta(uint32_t a,uint32_t b){uint32_t d=a-b;return d<=0x7fffffffU?int64_t(d):int64_t(d)-4294967296LL;}
// Render-thread-only reorder/latency controller. At most 16 queued packets,
// with controlled re-prime, concealment and whole-block latency trimming.
struct VoicePlayout {
    struct Slot {bool valid=false;VoiceBlock block;};
    std::array<Slot,16> slots{};VoiceBlock current{};
    unsigned target=2,initial_target=2,index=voice_frames,count=0,missing_run=0;
    uint32_t expected=0;bool anchored=false,playing=false;
    uint64_t late=0,duplicate=0,concealed=0,trimmed=0,resync=0,startups=0;
    int16_t last=0;
    explicit VoicePlayout(unsigned t=2):target(std::clamp(t,2u,4u)),initial_target(target){}
    void clear(){for(auto& s:slots)s.valid=false;count=0;anchored=playing=false;index=voice_frames;missing_run=0;last=0;}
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
    void prepare(){
        if(!anchored)return;
        // High-water trim also bounds drift between independent sound clocks.
        while(count>target+2){VoiceBlock discarded;if(take(expected,discarded))++trimmed;else ++concealed;++expected;}
        if(!playing){
            if(count<target)return;
            playing=true;++startups;missing_run=0;
        }
        if(take(expected,current)){missing_run=0;}
        else{
            current={};++concealed;++missing_run;
            for(unsigned i=0;i<16;i++)current.pcm[i]=int16_t(int(last)*(15-int(i))/16);
            if(missing_run>=3){target=std::min(4u,target+1);clear();++resync;return;}
        }
        ++expected;index=0;
    }
    int16_t pop(){if(index>=voice_frames)prepare();if(index>=voice_frames){last=0;return 0;}last=current.pcm[index++];return last;}
    unsigned queued_frames()const{return count*voice_frames+(index<voice_frames?voice_frames-index:0);}
};
}
