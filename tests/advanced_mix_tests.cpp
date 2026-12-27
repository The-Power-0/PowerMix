#include "advanced_mix.hpp"
#include "mix_processor.hpp"
#include <iostream>
#include <limits>

int main(){
    using namespace pm;
    bool ok=true;
    auto check=[&](bool v,const char* n){if(!v){ok=false;std::cerr<<n<<'\n';}};
    auto near=[](float a,float b){return std::abs(a-b)<.001f;};
    MixProcessor base,advanced;
    advanced.set_advanced_levels(1,1,1,0,1);
    for(int i=0;i<4800;++i){
        float x=float(i%17)*.02f;auto a=base.mix({x,-x},.1f),b=advanced.mix({x,-x},.1f);
        check(a.left==b.left&&a.right==b.right,"default exact bypass");
    }
    advanced.set_advanced_levels(.5f,.8f,1,-1,1);
    MixStereo f;
    for(int i=0;i<4800;++i)f=advanced.mix({.4f,-.4f},.5f);
    check(near(f.left,.2f)&&near(f.right,-.2f),"game only respects independent level");
    advanced.set_advanced_levels(.5f,.8f,1,1,.5f);
    for(int i=0;i<4800;++i)f=advanced.mix({.4f,-.4f},.5f);
    check(near(f.left,.2f)&&near(f.right,.2f),"voice only includes peer trim");
    advanced.set_advanced_levels(1,1,1,0,0);
    for(int i=0;i<4800;++i)f=advanced.mix({.4f,-.4f},.5f);
    check(near(f.left,.4f)&&near(f.right,-.4f),"zero peer gain");
    VoiceDuck duck;
    check(duck.process(.5f,0)==1.f,"disabled duck exactly unity");
    for(int i=0;i<9600;++i)duck.process(.001f,.4f);
    check(duck.process(.001f,.4f)==1.f,"quiet noise does not duck");
    for(int i=0;i<9600;++i)duck.process(.1f,.4f);
    check(near(duck.process(.1f,.4f),.6f),"duck attack");
    check(near(duck.process(0,.4f),.6f),"hold avoids chatter");
    for(int i=0;i<96000;++i)duck.process(0,.4f);
    check(near(duck.process(0,.4f),1),"release restores");
    for(int i=0;i<9600;++i)duck.process(.1f,.6f);
    for(int i=0;i<96000;++i)duck.process(.1f,0);
    check(duck.process(.1f,0)==1.f,"disable while speaking restores unity");
    check(std::isfinite(duck.process(std::numeric_limits<float>::quiet_NaN(),.4f)),"finite guard");
    MixProcessor duck_mix;duck_mix.set_duck(.4f);
    for(int i=0;i<9600;++i)f=duck_mix.mix({.4f,-.4f},.1f);
    check(near(f.left,.34f)&&near(f.right,-.14f),"only game bus ducked");
    duck_mix.set_advanced_levels(1,0,1,0,1);
    for(int i=0;i<96000;++i)f=duck_mix.mix({.4f,-.4f},.1f);
    check(near(f.left,.4f)&&near(f.right,-.4f),"muted chat cannot duck game");
    AdvancedMixPreferences p;
    p.automatic=true;p.hotkeys=true;p.base={75,50,65,25,-20};
    p.games["cs2.exe"]={80,60,70,40,-10};
    p.games["other.exe"]={110,80,65,60,10};
    p.games["some game.exe"]={100,100,75,0,0};
    p.peers["room:HOME"]=75;p.peers["ip:192.168.1.10"]=125;
    AdvancedMixPreferences q;
    check(decode_advanced_mix(encode_advanced_mix(p),q)&&q.base==p.base&&q.games==p.games&&q.peers==p.peers&&q.automatic&&q.hotkeys,"profile roundtrip");
    check(!decode_advanced_mix("PMMIX1 0 0 100 100 101 0 0",q)&&q.base==p.base,"invalid file atomic rejection");
    check(!decode_advanced_mix("PMMIX1 0 0 100 100 75 0 0\npeer room:x 50",q),"reject noncanonical room");
    check(!decode_advanced_mix("PMMIX1 0 0 100 100 75 0 0\ngame cs2.exe 100 100 75 61 0",q),"reject invalid duck");
    check(mix_executable("CS2.EXE")=="cs2.exe"&&mix_executable("../evil.exe").empty(),"exe canonicalization");
    check(mix_peer_key(true,"home")=="room:HOME"&&mix_peer_key(false,"8.8.8.8").empty(),"peer identity");
    check(select_mix_game(p.games,{"cs2.exe","other.exe"},"")=="cs2.exe","CS2 priority");
    check(select_mix_game(p.games,{"cs2.exe","other.exe"},"other.exe")=="other.exe","keep active game");
    check(select_mix_game(p.games,{"other.exe"},"cs2.exe")=="other.exe","game exit switch");
    check(select_mix_game(p.games,{},"cs2.exe").empty(),"restore base");
    return ok?0:1;
}
