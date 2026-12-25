#pragma once
#include <vector>
#include <cmath>
#include <algorithm>
#include <cstddef>
namespace pm {
inline std::vector<float> calibration_chirp(unsigned rate=48000){
    if(rate<8000||rate>192000)return {};
    const size_t n=rate*8/1000;
    constexpr double pi=3.14159265358979323846;
    std::vector<float> v(n);
    for(size_t i=0;i<n;i++){
        double t=double(i)/rate, window=.5-.5*std::cos(2*pi*i/(n-1));
        v[i]=float(.015*window*std::sin(2*pi*(800*t+150000*t*t)));
    }
    return v;
}
struct MarkerMatch {size_t offset=0;double score=0,runner_up=0;bool reliable=false;};
inline MarkerMatch find_calibration_marker(const std::vector<float>& samples,const std::vector<float>& marker,size_t begin,size_t end,unsigned rate){
    MarkerMatch result;
    if(marker.empty()||samples.size()<marker.size()||!rate||begin>=end)return result;
    end=std::min(end,samples.size()-marker.size()+1);if(begin>=end)return result;
    double ref_energy=0;for(float v:marker)ref_energy+=double(v)*v;if(ref_energy<=0)return result;
    std::vector<double> scores(end-begin);
    for(size_t i=begin;i<end;i++){
        double dot=0,energy=0;
        for(size_t k=0;k<marker.size();k++){double v=samples[i+k];dot+=v*marker[k];energy+=v*v;}
        double score=energy>1e-8?std::abs(dot/std::sqrt(ref_energy*energy)):0;
        scores[i-begin]=score;
        if(score>result.score){result.score=score;result.offset=i;}
    }
    size_t exclusion=std::max<size_t>(1,rate/500);
    for(size_t i=begin;i<end;i++){
        size_t distance=i>result.offset?i-result.offset:result.offset-i;
        if(distance>exclusion)result.runner_up=std::max(result.runner_up,scores[i-begin]);
    }
    result.reliable=result.score>=.55&&result.score-result.runner_up>=.10&&result.offset>begin&&result.offset+1<end;
    return result;
}
}
