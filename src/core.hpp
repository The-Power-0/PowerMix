#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <iomanip>
#include <limits>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace pm {
inline std::string q(const std::string& s) {
    std::ostringstream o; o << '"';
    for (unsigned char c : s) {
        switch(c) {
            case '"': o << "\\\""; break;
            case '\\': o << "\\\\"; break;
            case '\n': o << "\\n"; break;
            case '\r': o << "\\r"; break;
            case '\t': o << "\\t"; break;
            default:
                if(c < 32) o << "\\u00" << std::hex << std::setw(2) << std::setfill('0') << unsigned(c) << std::dec;
                else o << static_cast<char>(c);
        }
    }
    o << '"'; return o.str();
}
inline std::string number(double n) {
    if(!std::isfinite(n)) return "null";
    std::ostringstream o; o << std::fixed << std::setprecision(4) << n; return o.str();
}
inline double percentile(std::vector<double> v, double p) {
    if(v.empty()) return std::numeric_limits<double>::quiet_NaN();
    std::sort(v.begin(),v.end());
    const double i = std::clamp(p,0.0,1.0)*(v.size()-1);
    const size_t a=static_cast<size_t>(i), b=std::min(a+1,v.size()-1);
    return v[a]+(v[b]-v[a])*(i-a);
}
inline double ms(unsigned frames, unsigned rate) {
    return rate ? 1000.0*frames/rate : std::numeric_limits<double>::quiet_NaN();
}
struct Stereo { unsigned rate{}; std::vector<double> left,right; };
inline uint16_t u16(const unsigned char* p) {
    return uint16_t(p[0]) | uint16_t(uint16_t(p[1])<<8);
}
inline uint32_t u32(const unsigned char* p) {
    return uint32_t(p[0]) | (uint32_t(p[1])<<8) | (uint32_t(p[2])<<16) | (uint32_t(p[3])<<24);
}
inline Stereo read_wav(std::istream& in) {
    unsigned char h[12]{};
    if(!in.read(reinterpret_cast<char*>(h),12) || std::string(reinterpret_cast<char*>(h),4)!="RIFF" ||
       std::string(reinterpret_cast<char*>(h+8),4)!="WAVE") throw std::runtime_error("Expected RIFF/WAVE");
    uint16_t fmt=0, channels=0, bits=0, align=0; unsigned rate=0;
    std::vector<unsigned char> data;
    while(in.read(reinterpret_cast<char*>(h),8)) {
        auto n=u32(h+4); auto tag=std::string(reinterpret_cast<char*>(h),4);
        if(n>16*1024*1024) throw std::runtime_error("WAV chunk exceeds 16 MB");
        if(tag=="fmt " || tag=="data") {
            std::vector<unsigned char> b(n);
            if(!in.read(reinterpret_cast<char*>(b.data()),n)) throw std::runtime_error("Truncated WAV");
            if(tag=="fmt ") {
                if(n<16) throw std::runtime_error("Invalid WAV format");
                fmt=u16(b.data()); channels=u16(b.data()+2); rate=u32(b.data()+4); align=u16(b.data()+12); bits=u16(b.data()+14);
            } else data=std::move(b);
        } else if(!in.seekg(n,std::ios::cur)) throw std::runtime_error("Invalid WAV chunk");
        if(n&1u) in.ignore(1);
    }
    if(fmt!=1 || channels!=2 || bits!=16 || align!=4 || rate<8000 || rate>192000)
        throw std::runtime_error("Use stereo PCM16 WAV, 8-192 kHz");
    if(data.size()%4 || data.size()/4<rate/4 || data.size()/4>size_t(rate)*10)
        throw std::runtime_error("Recording must contain 0.25-10 seconds of stereo audio");
    Stereo s; s.rate=rate; s.left.reserve(data.size()/4); s.right.reserve(data.size()/4);
    auto signed16=[](uint16_t v){return v>=32768?double(v)-65536.0:double(v);};
    for(size_t i=0;i<data.size();i+=4) { s.left.push_back(signed16(u16(data.data()+i))); s.right.push_back(signed16(u16(data.data()+i+2))); }
    return s;
}
struct Correlation { double lag_ms{}, coefficient{}, runner_up{}; bool reliable{}; };
inline Correlation correlate(const Stereo& s) {
    if(s.rate<8000 || s.left.size()!=s.right.size() || s.left.size()<s.rate/4 ||
       s.left.size()>size_t(s.rate)*10) throw std::runtime_error("Invalid stereo input");
    // Box-average then decimate for a bounded search, roughly 8 kHz. No audio generated.
    const unsigned stride=std::max(1u,s.rate/8000);
    std::vector<double> a,b;
    for(size_t i=0;i+stride<=s.left.size();i+=stride) {
        double x=0,y=0;
        for(unsigned k=0;k<stride;k++){x+=s.left[i+k];y+=s.right[i+k];}
        a.push_back(x/stride); b.push_back(y/stride);
    }
    const int rate=int(s.rate/stride), maxlag=rate/10;
    auto score=[&](int lag) {
        int start=std::max(0,-lag), end=std::min(int(a.size()),int(b.size())-lag);
        double x=0,y=0,xx=0,yy=0,xy=0;
        for(int i=start;i<end;i++){double v=a[i],w=b[i+lag];x+=v;y+=w;xx+=v*v;yy+=w*w;xy+=v*w;}
        double n=end-start, aa=xx-x*x/n,bb=yy-y*y/n;
        if(aa<=1 || bb<=1) return 0.0;
        return (xy-x*y/n)/std::sqrt(aa*bb);
    };
    std::vector<double> scores; scores.reserve(size_t(2*maxlag+1));
    int best=0; double peak=0;
    for(int k=-maxlag;k<=maxlag;k++){double c=score(k);scores.push_back(c);if(std::abs(c)>std::abs(peak)){peak=c;best=k;}}
    double next=0;
    for(int k=-maxlag;k<=maxlag;k++) if(std::abs(k-best)>rate/500) next=std::max(next,std::abs(scores[size_t(k+maxlag)]));
    return {1000.0*best*stride/s.rate,peak,next,std::abs(peak)>=0.5 && std::abs(peak)-next>=0.08 && std::abs(best)<maxlag};
}
}
