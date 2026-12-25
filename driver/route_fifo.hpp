// PowerMix bounded PCM transport. No allocation, exceptions or OS dependency.
// Caller serializes each queue; all samples are 48 kHz signed PCM16.
#pragma once
namespace powermix_driver {
struct Frame { short left, right; };
template<unsigned Capacity> struct Fifo {
    Frame data[Capacity]{};
    unsigned read=0,count=0;
    void clear(){read=count=0;}
    void push(Frame v){
        if(count==Capacity){read=(read+1)%Capacity;--count;}
        data[(read+count)%Capacity]=v;++count;
    }
    Frame pop(){
        if(!count)return {};
        Frame v=data[read];read=(read+1)%Capacity;--count;return v;
    }
};
inline short mono(Frame f){return static_cast<short>((static_cast<int>(f.left)+static_cast<int>(f.right))/2);}
}
