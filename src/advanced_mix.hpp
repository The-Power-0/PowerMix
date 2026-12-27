#pragma once
#include <algorithm>
#include <cmath>
#include <map>
#include <string>
#include <sstream>
#include <set>
#include <utility>
#include <iomanip>
#include "room.hpp"
#include "voice_prefs.hpp"

namespace pm {
struct AdvancedMixProfile {
    unsigned game=100,chat=100,master=75,duck=0;
    int balance=0;
    bool operator==(const AdvancedMixProfile&) const = default;
};
inline bool valid_mix_profile(const AdvancedMixProfile& p) noexcept {
    return p.game<=200&&p.chat<=200&&p.master<=100&&p.duck<=60&&p.balance>=-100&&p.balance<=100;
}
// Profile detection uses executable basenames only; never reads game memory.
inline std::string mix_executable(std::string s){
    if(s.size()<5||s.size()>100||s.front()==' '||s.back()==' ')return {};
    for(char& c:s){
        if(c>='A'&&c<='Z')c=char(c+32);
        if(!((c>='a'&&c<='z')||(c>='0'&&c<='9')||c=='_'||c=='-'||c=='.'||c==' '))return {};
    }
    return s.ends_with(".exe")?s:std::string{};
}
inline std::string mix_peer_key(bool room,const std::string& value){
    if(room){auto name=normalize_room(value);return name.empty()?std::string{}:"room:"+name;}
    return voice_private_ip(value)?"ip:"+value:std::string{};
}
struct AdvancedMixPreferences {
    AdvancedMixProfile base{};
    bool automatic=false,hotkeys=false;
    std::map<std::string,AdvancedMixProfile> games;
    std::map<std::string,unsigned> peers;
};
inline std::ostream& write_mix_profile(std::ostream& out,const AdvancedMixProfile& p){
    return out<<p.game<<' '<<p.chat<<' '<<p.master<<' '<<p.duck<<' '<<p.balance;
}
inline bool read_mix_profile(std::istream& in,AdvancedMixProfile& p){
    return bool(in>>p.game>>p.chat>>p.master>>p.duck>>p.balance)&&valid_mix_profile(p);
}
inline std::string encode_advanced_mix(const AdvancedMixPreferences& p){
    std::ostringstream out;out<<"PMMIX1 "<<p.automatic<<' '<<p.hotkeys<<' ';write_mix_profile(out,p.base)<<'\n';
    for(const auto& [exe,v]:p.games){out<<"game "<<std::quoted(exe)<<' ';write_mix_profile(out,v)<<'\n';}
    for(const auto& [key,v]:p.peers)out<<"peer "<<key<<' '<<v<<'\n';
    return out.str();
}
inline bool decode_advanced_mix(const std::string& data,AdvancedMixPreferences& out){
    if(data.size()>16000)return false;
    AdvancedMixPreferences p;std::istringstream in(data);std::string magic,kind,key;int a=0,h=0;
    if(!(in>>magic>>a>>h)||magic!="PMMIX1"||a<0||a>1||h<0||h>1||!read_mix_profile(in,p.base))return false;
    p.automatic=a!=0;p.hotkeys=h!=0;
    while(in>>kind){
        if(!(in>>std::quoted(key)))return false;
        if(kind=="game"){
            AdvancedMixProfile v;
            if(p.games.size()>=16||mix_executable(key)!=key||key.empty()||!read_mix_profile(in,v)||!p.games.emplace(key,v).second)return false;
        }else if(kind=="peer"){
            unsigned v=0;bool room=key.starts_with("room:");
            if((!room&&!key.starts_with("ip:"))||mix_peer_key(room,key.substr(room?5:3))!=key||p.peers.size()>=64||!(in>>v)||v>150||!p.peers.emplace(key,v).second)return false;
        }else return false;
    }
    out=std::move(p);return true;
}
// Keep the selected game until it exits; when several are open prefer CS2,
// then deterministic map order. Empty means restore the non-game mixer.
inline std::string select_mix_game(const std::map<std::string,AdvancedMixProfile>& profiles,
                                   const std::set<std::string>& running,const std::string& active){
    if(profiles.contains(active)&&running.contains(active))return active;
    if(profiles.contains("cs2.exe")&&running.contains("cs2.exe"))return "cs2.exe";
    for(auto& [exe,_]:profiles)if(running.contains(exe))return exe;
    return {};
}
// Causal voice-driven attenuation, no lookahead or audio queue. It works
// on the audible remote voice, not the microphone or game signal.
class VoiceDuck {
    float envelope=0,gain=1;
    unsigned hold=0;
public:
    float process(float chat,float depth) noexcept {
        if(depth==0&&gain==1.f){envelope=0;hold=0;return 1.f;}
        if(!std::isfinite(depth))depth=0;
        depth=std::clamp(depth,0.f,.6f);
        if(depth==0&&gain==1.f){envelope=0;hold=0;return 1.f;}
        const float a=std::min(1.f,std::abs(std::isfinite(chat)?chat:0.f));
        envelope+=(a-envelope)*(.002f);
        if(depth>0&&envelope>.018f)hold=5760; // 120 ms between syllables
        else if(hold)--hold;
        const float target=depth>0&&hold?1.f-depth:1.f;
        gain+=(target-gain)*(target<gain?.0021f:.000105f);
        if(std::abs(target-gain)<.0005f)gain=target;
        return gain;
    }
};
}
