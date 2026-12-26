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
    bool playing_=false, sparse_=false, source_idle_=true, short_drain_=false, pending_gap_=false;
    size_t since_write_=0, pending_wait_=0, gap_frames_=0, last_quantum_=0;
    size_t idle_limit() const {return std::clamp<size_t>(size_t(packet_estimate_*2.5),1200,2400);}
    void enter_idle(){
        if(source_idle_)return;
        source_idle_=true;++idle_transitions;idle_waiting+=gap_frames_;
        pending_gap_=false;gap_frames_=0;target_=base_;step_=1;phase_=0;short_drain_=playing_;
    }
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
    uint64_t idle_waiting=0,idle_transitions=0,short_starts=0,rebuffer_waiting=0;
    size_t peak=0;
    RouteBuffer(size_t capacity,size_t base,size_t ceiling,bool sparse=false):
      ring_(std::max<size_t>(4,capacity)),base_(std::clamp<size_t>(base,2,ring_.size()-1)),
      ceiling_(std::clamp<size_t>(ceiling,base_,ring_.size()-1)),target_(base_),sparse_(sparse) {}
    size_t count()const{return count_;}
    size_t target()const{return target_;}
    size_t max_packet()const{return max_packet_;}
    bool sparse()const{return sparse_;}
    double ppm()const{return (step_-1)*1000000;}
    void clear(){
        reset_frames+=count_;head_=count_=0;phase_=0;playing_=false;filtered_=0;step_=1;fade_=tail_=0;last_={};
        since_write_=pending_wait_=gap_frames_=0;source_idle_=true;short_drain_=pending_gap_=false;
        if(sparse_)target_=base_;
    }
    void write(const StereoFrame* src,size_t n) {
        // Preserve every received frame until the bounded capacity is actually
        // exhausted. A packet may be larger than one render period.
        if(!n)return;
        if(sparse_){
            // Don't treat an endpoint that stopped producing packets as a
            // clock underrun. Classify short gaps only when data returns.
            if(pending_gap_&&gap_frames_){
                if(since_write_>=idle_limit())enter_idle();
                else{
                    ++underruns;missing+=gap_frames_;
                    target_=std::min(ceiling_,target_+std::min<size_t>(last_quantum_,240));
                    pending_gap_=false;gap_frames_=0;
                }
            }
            source_idle_=false;since_write_=0;
        }
        max_packet_=std::max(max_packet_,n);
        packet_estimate_=packet_estimate_>0?packet_estimate_+.05*(double(n)-packet_estimate_):double(n);
        target_=std::max(target_,std::min(ceiling_,sparse_?n:max_packet_));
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
        last_quantum_=n;
        // The output quantum may change on a shared-mode endpoint.
        const size_t threshold=std::min(ring_.size(),std::max(target_,n));
        // A short, isolated burst must never wait indefinitely for an
        // entire target-sized queue. Drain whatever arrived, at original
        // sample rate, after the bounded startup deadline.
        const bool short_ready=sparse_&&count_&&(source_idle_||pending_wait_>=base_);
        if(!playing_&&(count_>=threshold||short_ready)){
            short_drain_=sparse_&&count_<threshold;playing_=true;phase_=0;step_=1;
            fade_=sparse_?0:48;tail_=0;pending_wait_=0;++restarts;
            if(short_drain_)++short_starts;
            filtered_=std::max(double(n),double(count_)-std::max(packet_estimate_,double(n))*.5+double(n)*.5);
        }
        if(sparse_&&short_drain_&&!source_idle_&&count_>=threshold)short_drain_=false;
        if(playing_&&!(sparse_&&(short_drain_||source_idle_))){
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
        }else if(sparse_){step_=1;if(short_drain_)phase_=0;}
        for(size_t i=0;i<n;++i){
            if(sparse_&&!source_idle_&&++since_write_>=idle_limit())enter_idle();
            if(playing_&&!count_){
                playing_=false;short_drain_=false;phase_=0;
                if(sparse_){
                    // Do not fabricate a repeated tail or immediately
                    // increase latency at the natural end of a burst.
                    tail_=0;
                    if(!source_idle_){pending_gap_=true;gap_frames_=0;}
                }else{
                    ++underruns;target_=std::min(ceiling_,target_+std::min(n,ceiling_));tail_=48;
                }
            }
            if(!playing_){
                if(tail_){const float k=float(tail_--)/48;dst[i]={last_[0]*k,last_[1]*k};}
                else dst[i]={};
                ++waiting;
                if(sparse_){
                    if(count_){++pending_wait_;++rebuffer_waiting;}
                    else if(pending_gap_)++gap_frames_;
                    else if(source_idle_)++idle_waiting;
                }else if(restarts)++missing;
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
