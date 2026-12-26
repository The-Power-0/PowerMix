#pragma once
#include "bridge.hpp"
#include <cmath>
#include <cstdint>
namespace pm {
// Owned by one route's short packet-sized lock. No WASAPI calls, heap
// allocations or waiting on endpoint readiness while the lock is held.
class RouteBuffer {
    std::vector<StereoFrame> ring_;
    size_t head_=0, count_=0, base_, ceiling_, target_, max_packet_=0;
    bool playing_=false;
    double phase_=0, step_=1, filtered_=0, packet_estimate_=0;
    size_t fade_=0;
    StereoFrame last_{};
    size_t tail_=0;
    void advance(size_t n) {
        n=std::min(n,count_);head_=(head_+n)%ring_.size();count_-=n;consumed+=n;
    }
    StereoFrame at(size_t i) const {return ring_[(head_+i)%ring_.size()];}
public:
    uint64_t dropped=0,missing=0,waiting=0,underruns=0,restarts=0,consumed=0,reset_frames=0;
    size_t peak=0;
    RouteBuffer(size_t capacity,size_t base,size_t ceiling):
      ring_(std::max<size_t>(4,capacity)),base_(std::clamp<size_t>(base,2,ring_.size()-1)),
      ceiling_(std::clamp<size_t>(ceiling,base_,ring_.size()-1)),target_(base_) {}
    size_t count()const{return count_;}
    size_t target()const{return target_;}
    size_t max_packet()const{return max_packet_;}
    double ppm()const{return (step_-1)*1000000;}
    void clear(){
        reset_frames+=count_;head_=count_=0;phase_=0;playing_=false;filtered_=0;step_=1;fade_=tail_=0;last_={};
    }
    void write(const StereoFrame* src,size_t n) {
        // Preserve every received frame until the bounded capacity is actually
        // exhausted. A packet may be larger than one render period.
        max_packet_=std::max(max_packet_,n);
        packet_estimate_=packet_estimate_>0?packet_estimate_+.05*(double(n)-packet_estimate_):double(n);
        target_=std::max(target_,std::min(ceiling_,max_packet_));
        if(n>=ring_.size()){
            dropped+=count_+n-ring_.size();src+=n-ring_.size();n=ring_.size();
            head_=count_=0;phase_=0;
        }else if(count_+n>ring_.size()){
            auto excess=count_+n-ring_.size();head_=(head_+excess)%ring_.size();count_-=excess;
            dropped+=excess;phase_=0;
        }
        for(size_t i=0;i<n;++i)ring_[(head_+count_+i)%ring_.size()]=src[i];
        count_+=n;peak=std::max(peak,count_);
    }
    void read(StereoFrame* dst,size_t n) {
        if(!n)return;
        // The output quantum may change on a shared-mode endpoint.
        const size_t threshold=std::min(ring_.size(),std::max(target_,n));
        if(!playing_&&count_>=threshold){
            playing_=true;phase_=0;step_=1;fade_=48;tail_=0;++restarts;
            filtered_=std::max(double(n),double(count_)-std::max(packet_estimate_,double(n))*.5+double(n)*.5);
        }
        if(playing_){
            // Deadband covers the producer's packet sawtooth. Small
            // interpolation adjustments compensate independent clocks,
            // rather than dropping whole render blocks.
            filtered_+=0.025*(double(count_)-filtered_);
            const double quantum=std::max(packet_estimate_,double(n));
            const double dead=quantum*.25;
            // Keep enough mean reserve for the full producer burst sawtooth,
            // plus headroom for rate correction on a slower producer.
            const double center=std::max(double(std::max(target_,n))-quantum*.5+double(n)*.5,
                quantum*.5+double(n)*.5+dead+double(target_)*.2);
            double err=filtered_-center;
            double request=std::abs(err)>dead?std::copysign((std::abs(err)-dead)/double(std::max<size_t>(target_,1))*.008,err):0;
            step_+=.1*(1+std::clamp(request,-.005,.005)-step_);
        }
        for(size_t i=0;i<n;++i){
            if(playing_&&!count_){
                playing_=false;++underruns;
                target_=std::min(ceiling_,target_+std::min(n,ceiling_));
                tail_=48;phase_=0;
            }
            if(!playing_){
                if(tail_){const float k=float(tail_--)/48;dst[i]={last_[0]*k,last_[1]*k};}
                else dst[i]={};
                ++waiting;if(restarts)++missing;
                continue;
            }
            const auto a=at(0),b=count_>1?at(1):a;
            StereoFrame v={float(a[0]+(b[0]-a[0])*phase_),float(a[1]+(b[1]-a[1])*phase_)};
            if(fade_){const float k=float(48-fade_--)/48;v[0]*=k;v[1]*=k;}
            dst[i]=last_=v;
            phase_+=step_;auto next=static_cast<size_t>(phase_);phase_-=double(next);advance(next);
        }
    }
};
}
