#include "competitive.hpp"
#include "mix_processor.hpp"
#include "audio_studio.hpp"
#include <iostream>
int main(){
 using namespace pm;bool ok=true;auto check=[&](bool v,const char* n){if(!v){ok=false;std::cerr<<n<<'\n';}};
 auto auto_mode=CompetitiveMode::auto_cs2;
 auto p=competitive_plan(auto_mode,true,false,false,true,false,false,false);
 check(p.active&&p.quiet&&!p.meters&&p.timer_ms==500,"CS2 background quiet");
 p=competitive_plan(auto_mode,true,true,false,true,false,false,false);
 check(p.active&&!p.quiet&&p.meters&&p.timer_ms==100,"foreground resume");
 p=competitive_plan(auto_mode,false,false,false,true,false,false,false);
 check(!p.active&&!p.quiet&&p.meters&&p.timer_ms==100,"non-CS2 baseline");
 p=competitive_plan(CompetitiveMode::always,false,false,false,true,false,false,false);
 check(p.active&&p.quiet&&!p.meters,"manual mode");
 p=competitive_plan(CompetitiveMode::off,true,false,false,true,false,false,false);
 check(!p.active&&p.meters,"off mode");
 p=competitive_plan(CompetitiveMode::off,false,true,true,true,false,false,false);
 check(p.quiet&&!p.meters&&p.timer_ms==500,"minimized");
 p=competitive_plan(auto_mode,true,false,true,true,true,false,false);
 check(!p.quiet&&p.meters&&p.timer_ms==100,"calibration overrides quiet");
 p=competitive_plan(auto_mode,true,false,true,false,false,true,false);
 check(!p.meters&&p.timer_ms==100,"device preparation keeps fast timer");
 p=competitive_plan(auto_mode,true,false,true,true,false,false,true);
 check(!p.meters&&p.timer_ms==100,"startup keeps fast timer");
 p=competitive_plan(auto_mode,false,true,false,false,false,false,false);
 check(!p.meters&&p.timer_ms==500,"idle slow timer");
 check(audio_health(false,false,false,1000,0,0,0)==AudioHealth::idle,"idle");
 check(audio_health(true,false,false,1000,0,0,0)==AudioHealth::starting,"starting");
 check(audio_health(true,false,true,1000,0,0,0)==AudioHealth::recovering,"recovery priority");
 check(audio_health(true,true,false,1000,900,950,0)==AudioHealth::warming,"cadence not measured");
 check(audio_health(true,true,false,1000,900,950,1000)==AudioHealth::progressing,"progressing");
 check(audio_health(true,true,false,1000,100,950,1000)==AudioHealth::delayed,"stale mic");
 check(audio_health(true,true,false,1000,900,950,900)==AudioHealth::cadence_warning,"cadence warning");
 StudioEq<1> eq;eq.configure(studio_code(2,2,2));
 for(int i=0;i<240;++i)eq.process({.5f});eq.reset();eq.reset();
 check(eq.process({.123f})[0]==.123f,"EQ reset mid transition exact");
 return ok?0:1;
}
