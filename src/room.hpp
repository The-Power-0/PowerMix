#pragma once
#include <string>
#include <string_view>
#include <cstdint>
#include <charconv>
#include <map>
#include <algorithm>

namespace pm {
inline std::string normalize_room(std::string s) {
    if(s.empty()||s.size()>16)return {};
    for(char& c:s){
        if(c>='a'&&c<='z')c=char(c-'a'+'A');
        if(!((c>='A'&&c<='Z')||(c>='0'&&c<='9')||c=='-'))return {};
    }
    return s;
}
inline std::string room_hex(uint64_t n) {
    const char* digits="0123456789ABCDEF";std::string s(16,'0');
    for(int i=15;i>=0;--i){s[i]=digits[n&15];n>>=4;}return s;
}
struct RoomOffer {
    std::string room;
    uint64_t id=0,target=0;
};
inline std::string encode_room(const RoomOffer& o){
    return "PMROOM1 "+o.room+" "+room_hex(o.id)+" "+room_hex(o.target);
}
inline bool decode_room(std::string_view s,RoomOffer& out){
    if(s.size()>64||!s.starts_with("PMROOM1 "))return false;
    s.remove_prefix(8);const auto p=s.find(' ');
    if(p==s.npos||s.size()!=p+34||s[p+17]!=' ')return false;
    auto room=normalize_room(std::string(s.substr(0,p)));
    if(room.empty()||room!=s.substr(0,p))return false;
    uint64_t id=0,target=0;
    auto parse=[](std::string_view v,uint64_t& n){
        auto r=std::from_chars(v.data(),v.data()+v.size(),n,16);
        return r.ec==std::errc{}&&r.ptr==v.data()+v.size();
    };
    if(!parse(s.substr(p+1,16),id)||!parse(s.substr(p+18,16),target)||!id||id==target)return false;
    out={room,id,target};return true;
}
// Bounded, expiring candidates; no arbitrary choice when several PCs share a room.
struct RoomMatcher {
    struct Candidate {uint64_t id,target,seen;};
    std::map<uint32_t,Candidate> peers;
    uint64_t self,chosen=0,since=0;
    uint32_t choice_ip=0;
    explicit RoomMatcher(uint64_t id):self(id){}
    void observe(uint32_t ip,const RoomOffer& o,uint64_t now){
        if(!ip||!o.id||o.id==self)return;
        if(o.target&&o.target!=self){peers.erase(ip);return;}
        if(peers.size()<32||peers.contains(ip))peers[ip]={o.id,o.target,now};
    }
    void tick(uint64_t now){
        for(auto it=peers.begin();it!=peers.end();)
            if(now-it->second.seen>2500)it=peers.erase(it);else ++it;
        if(peers.size()!=1){choice_ip=0;chosen=0;since=now;return;}
        auto& [ip,p]=*peers.begin();
        if(ip!=choice_ip||p.id!=chosen){choice_ip=ip;chosen=p.id;since=now;}
    }
    uint64_t target(uint64_t now) const {return chosen&&now-since>=1000?chosen:0;}
    bool mutual(uint64_t now) const {
        auto it=peers.find(choice_ip);
        return target(now)&&it!=peers.end()&&it->second.target==self;
    }
};
}
