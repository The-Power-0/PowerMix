#pragma once
#include <string>
#include <sstream>
#include <iomanip>
#include <cstdint>
namespace pm {
struct VoiceConfig {std::string local,peer;int seconds=120;bool stable=false;unsigned gain=40;std::string room;};
struct VoicePreferences {std::wstring mic,headphones;VoiceConfig config;};
inline bool voice_private_ip(const std::string& s){
    unsigned oct[4]{};size_t pos=0;
    for(int i=0;i<4;i++){
        size_t start=pos;
        while(pos<s.size()&&s[pos]>='0'&&s[pos]<='9'){
            if(pos-start>=3)return false;
            oct[i]=oct[i]*10+unsigned(s[pos++]-'0');
        }
        if(pos==start||oct[i]>255||(pos-start>1&&s[start]=='0'))return false;
        if(i<3&&(pos==s.size()||s[pos++]!='.'))return false;
    }
    return pos==s.size()&&(oct[0]==10||oct[0]==127||(oct[0]==172&&oct[1]>=16&&oct[1]<=31)||(oct[0]==192&&oct[1]==168)||(oct[0]==169&&oct[1]==254));
}
inline bool voice_valid_preferences(const VoicePreferences& p){
    const auto& c=p.config;
    return !p.mic.empty()&&!p.headphones.empty()&&p.mic.size()<=1024&&p.headphones.size()<=1024&&p.mic!=p.headphones&&
        voice_private_ip(c.local)&&voice_private_ip(c.peer)&&c.local!=c.peer&&
        (c.seconds==0||(c.seconds>=10&&c.seconds<=3600))&&c.gain<=100;
}
inline std::string voice_encode_id(const std::wstring& id){
    std::ostringstream out;out<<std::hex<<std::setfill('0');
    for(wchar_t ch:id)out<<std::setw(8)<<uint32_t(ch);
    return out.str();
}
inline bool voice_decode_id(const std::string& s,std::wstring& id){
    if(s.empty()||s.size()%8||s.size()>8192)return false;
    id.clear();
    for(size_t i=0;i<s.size();i+=8){
        uint32_t value=0;
        for(size_t j=i;j<i+8;j++){
            char c=s[j];unsigned digit=c>='0'&&c<='9'?unsigned(c-'0'):c>='a'&&c<='f'?unsigned(c-'a'+10):16;
            if(digit==16)return false;
            value=value*16+digit;
        }
        if(!value||value>0xffff)return false;
        id.push_back(wchar_t(value));
    }
    return true;
}
inline std::string encode_voice_preferences(const VoicePreferences& p){
    std::ostringstream out;out<<"PMVOICE1\n"<<voice_encode_id(p.mic)<<'\n'<<voice_encode_id(p.headphones)<<'\n'
        <<p.config.local<<' '<<p.config.peer<<' '<<p.config.seconds<<' '<<int(p.config.stable)<<' '<<p.config.gain<<'\n';return out.str();
}
inline bool decode_voice_preferences(const std::string& data,VoicePreferences& p){
    if(data.size()>20000)return false;
    std::istringstream in(data);VoicePreferences q;std::string magic,m,h,extra;int stable=0;
    if(!(in>>magic>>m>>h>>q.config.local>>q.config.peer>>q.config.seconds>>stable>>q.config.gain)||magic!="PMVOICE1"||
        (stable!=0&&stable!=1)||(in>>extra)||!voice_decode_id(m,q.mic)||!voice_decode_id(h,q.headphones))return false;
    q.config.stable=stable!=0;
    if(!voice_valid_preferences(q))return false;
    p=q;return true;
}
}
