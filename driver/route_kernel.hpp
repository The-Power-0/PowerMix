// Included exactly once in the pinned SysVAD WaveRT stream translation unit.
// Static nonpaged storage. No user pointers, allocations, files, or network.
#include "route_fifo.hpp"
namespace {
using powermix_driver::Frame;
struct PmRoute {
    KSPIN_LOCK lock;
    powermix_driver::Fifo<960> fifo;
    void reset(){KIRQL irql;KeAcquireSpinLock(&lock,&irql);fifo.clear();KeReleaseSpinLock(&lock,irql);}
    void push(const BYTE* p,ULONG bytes){
        KIRQL irql;KeAcquireSpinLock(&lock,&irql);
        for(ULONG i=0;i+4<=bytes;i+=4){
            Frame f;RtlCopyMemory(&f,p+i,sizeof(f));fifo.push(f);
        }
        KeReleaseSpinLock(&lock,irql);
    }
    void silence(ULONG bytes){
        KIRQL irql;KeAcquireSpinLock(&lock,&irql);
        for(ULONG i=0;i+4<=bytes;i+=4)fifo.push({});
        KeReleaseSpinLock(&lock,irql);
    }
    void pull(BYTE* p,ULONG bytes,bool mono){
        KIRQL irql;KeAcquireSpinLock(&lock,&irql);
        const ULONG align=mono?2:4;
        for(ULONG i=0;i+align<=bytes;i+=align){
            Frame f=fifo.pop();
            if(mono){const short sample=powermix_driver::mono(f);RtlCopyMemory(p+i,&sample,2);}
            else RtlCopyMemory(p+i,&f,4);
        }
        KeReleaseSpinLock(&lock,irql);
    }
};
PmRoute pmGame{},pmMic{};
}
extern "C" void PowerMixInitializeRoutes(){KeInitializeSpinLock(&pmGame.lock);KeInitializeSpinLock(&pmMic.lock);}
