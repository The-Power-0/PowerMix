#include "connection_health.hpp"
#include "voice_math.hpp"
#include <iostream>
#include <limits>
int main(){
 using namespace pm;bool ok=true;auto check=[&](bool v,const char* n){if(!v){ok=false;std::cerr<<n<<'\n';}};
 ConnectionBackoff b;for(unsigned ms:{250u,500u,1000u,2000u,4000u,4000u})check(b.next_ms()==ms,"bounded backoff");
 b.reset();check(b.next_ms()==250,"retry reset after connection");
 check(same_room_peer(0,7)&&same_room_peer(7,7)&&!same_room_peer(7,8)&&!same_room_peer(0,0),"locked peer isolation");
 check(retryable_audio_error("Physical microphone: 0x88890004")&&!retryable_audio_error("Unsupported format"),"device retry classification");
 JitterGuard j;check(j.observe(4)==0&&j.observe(.1)==0,"isolated spikes");
 check(j.observe(3)==0&&j.observe(3)==0&&j.observe(3)==1,"sustained jitter");
 for(int i=0;i<9;++i)check(j.observe(.2)==1,"slow release");
 check(j.observe(.2)==0,"release after quiet");
 check(j.observe(std::numeric_limits<double>::quiet_NaN())==0,"invalid observation");
 VoicePlayout p(3);p.set_jitter_extra(1);check(p.target==4&&p.jitter_floor==4,"target within existing cap");
 p.clean_callbacks=1999;p.begin_render();check(p.target==4,"jitter floor respected");
 p.set_jitter_extra(0);p.clean_callbacks=1999;p.begin_render();check(p.target==3,"floor releases");
 VoiceBlock probe;probe.seq=987;auto hello=voice_encode(VoiceKind::hello,123,456,probe);VoiceMessage m;
 check(voice_decode(hello.bytes.data(),hello.size,m)&&m.block.seq==987&&hello.size==VoiceWire::header,"RTT uses existing control header");
 auto ack=voice_encode(VoiceKind::ack,456,123,probe);check(voice_decode(ack.bytes.data(),ack.size,m)&&m.block.seq==987,"probe echo");
 VoiceLink link;link.reset(77);check(link.ack(88,77)&&link.allows(88,77),"session established");link.reset(99);
 check(!link.allows(88,77)&&!link.ack(88,77)&&link.ack(88,99),"old epoch cannot reconnect");
 return ok?0:1;
}
