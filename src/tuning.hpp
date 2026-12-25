#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>
namespace pm {
// Time units are 100 ns, matching WASAPI REFERENCE_TIME.
inline std::vector<int64_t> tuning_periods(int64_t minimum,int64_t normal) {
    std::vector<int64_t> out;
    auto add=[&](int64_t v){if(v>=minimum&&v>0&&v<=200000)out.push_back(v);};
    add(minimum);
    // Dense 0.25 ms sweep through 5 ms, starting at the advertised minimum;
    // bounded fallback for drivers requiring longer periods.
    for(int64_t t=std::max<int64_t>(minimum,10000);t<=50000;t+=2500)add(t);
    for(int64_t t:{50000,60000,80000,100000,150000,200000})add(t);
    add(normal);
    std::sort(out.begin(),out.end());
    out.erase(std::unique(out.begin(),out.end()),out.end());
    return out;
}
inline double frame_progress_ratio(uint64_t frames,unsigned rate,double elapsed) {
    return rate&&elapsed>0?double(frames)/(double(rate)*elapsed):0.0;
}
inline bool progression_ok(double ratio) {return std::isfinite(ratio)&&ratio>=0.95&&ratio<=1.05;}
struct PairRank {
    double capture_ms{},render_ms{};
    unsigned format_penalty{};
};
inline bool rank_less(const PairRank& a,const PairRank& b) {
    const auto total_a=a.capture_ms+a.render_ms,total_b=b.capture_ms+b.render_ms;
    if(std::abs(total_a-total_b)>1e-6)return total_a<total_b;
    if(a.format_penalty!=b.format_penalty)return a.format_penalty<b.format_penalty;
    return a.render_ms<b.render_ms;
}
}
