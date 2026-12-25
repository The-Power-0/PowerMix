#pragma once
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>
namespace pm {
// Single audio-event thread owns this bounded FIFO. No allocations after construction.
// Overflow drops oldest game frames, never blocks the physical render callback.
using StereoFrame=std::array<float,2>;
struct BridgeQueue {
    std::vector<StereoFrame> ring;
    size_t read=0,count=0,peak=0;
    uint64_t dropped=0,missing=0;
    explicit BridgeQueue(size_t capacity):ring(std::max<size_t>(1,capacity)) {}
    void push(StereoFrame v) {
        if(count==ring.size()){read=(read+1)%ring.size();--count;++dropped;}
        ring[(read+count)%ring.size()]=v;
        ++count;peak=std::max(peak,count);
    }
    StereoFrame pop() {
        if(!count){++missing;return {};}
        auto v=ring[read];read=(read+1)%ring.size();--count;return v;
    }
};
}
