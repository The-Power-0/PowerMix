#include "core.hpp"
#include "bridge.hpp"
#include "tuning.hpp"
#include "latency_math.hpp"
#include "ks_graph.hpp"
#include "wavert_math.hpp"
#include "calibration_math.hpp"
#include "voice_math.hpp"
#include "voice_prefs.hpp"
#include "../driver/route_fifo.hpp"
#include <iostream>
#include <random>
int main() {
    auto require=[](bool v,const char* name){if(!v) throw std::runtime_error(name);};
    try {
        require(pm::q("a\"\\\n")=="\"a\\\"\\\\\\n\"","JSON escaping");
        require(pm::percentile({4,1,2,3},.5)==2.5,"median");
        require(std::isnan(pm::percentile({},.95)),"empty percentile");
        require(pm::ms(48,48000)==1.0,"period units");
        pm::Stereo s; s.rate=8000; s.left.resize(4000); s.right.resize(4000);
        std::mt19937 rng(123); std::uniform_real_distribution<double> dist(-1000,1000);
        for(size_t i=0;i<s.left.size();i++) s.left[i]=dist(rng);
        for(size_t i=40;i<s.right.size();i++) s.right[i]=s.left[i-40];
        auto c=pm::correlate(s);
        require(c.reliable && std::abs(c.lag_ms-5)<.13,"positive 5 ms");
        std::swap(s.left,s.right); c=pm::correlate(s);
        require(c.reliable && std::abs(c.lag_ms+5)<.13,"negative 5 ms");
        std::fill(s.left.begin(),s.left.end(),0);
        require(!pm::correlate(s).reliable,"silent recording rejected");
        std::istringstream bad("broken");
        try {pm::read_wav(bad);return 2;}catch(const std::runtime_error&){}
        pm::BridgeQueue queue(2);
        queue.push({1,2});queue.push({3,4});queue.push({5,6});
        require(queue.count==2&&queue.dropped==1&&queue.peak==2,"bounded queue overflow");
        require(queue.pop()==pm::StereoFrame{3,4}&&queue.pop()==pm::StereoFrame{5,6},"stereo FIFO order");
        require(queue.pop()==pm::StereoFrame{}&&queue.missing==1,"underflow renders silence");
        auto periods=pm::tuning_periods(30000,100000);
        require(periods.front()==30000&&std::binary_search(periods.begin(),periods.end(),32500)&&
                std::binary_search(periods.begin(),periods.end(),47500),"fine period sweep");
        require(std::is_sorted(periods.begin(),periods.end())&&std::adjacent_find(periods.begin(),periods.end())==periods.end(),"period ordering");
        require(pm::tuning_periods(60000,100000).front()==60000,"honor driver minimum");
        require(pm::tuning_periods(210000,220000).empty(),"bounded sweep");
        require(pm::progression_ok(pm::frame_progress_ratio(240000,48000,5)),"real-time progression");
        require(!pm::progression_ok(pm::frame_progress_ratio(432,48000,5)),"stalled render rejection");
        require(!pm::progression_ok(pm::frame_progress_ratio(159712,44100,5)),"slow render rejection");
        require(pm::rank_less({3.333,4,1},{3.333,5,0}),"prefer lower aggregate period");
        require(pm::rank_less({3.333,4,0},{3.333,4,1}),"prefer simpler format when tied");
        require(pm::queue_write_frames(720,48,144)==96,"partial queue fill");
        require(pm::queue_write_frames(720,144,144)==0,"already at target");
        require(pm::queue_write_frames(720,300,144)==0,"never overfill target");
        require(pm::queue_write_frames(240,100,720)==140,"clamp to physical buffer");
        require(pm::queue_write_frames(240,241,144)==0,"invalid padding");
        require(pm::duration_frames(2.5,48000)==120,"target frame conversion");
        require(pm::realtime_progress(.9996)&&!pm::realtime_progress(.9632),"one-percent clock progression");
        pm::KsGraph graph;
        pm::KsVertex mic{0,0,true},node{0,0,false},bridge{0,1,true},wave{1,0,true},host{1,1,true},unrelated{2,1,true};
        pm::ks_edge(graph,mic,node);pm::ks_edge(graph,node,bridge);pm::ks_edge(graph,bridge,wave);pm::ks_edge(graph,wave,host);
        auto capture=pm::ks_reachable(graph,{mic},false);
        require(capture.contains(host)&&!capture.contains(unrelated),"directed KS capture path");
        require(pm::ks_reachable(graph,{host},true).contains(mic),"reverse KS render path");
        require(!pm::ks_reachable(graph,{host},false).contains(mic),"no reverse direction guessing");
        pm::ks_edge(graph,wave,unrelated);
        require(pm::ks_reachable(graph,{mic},false).contains(unrelated),"branch retained for ambiguity detection");
        require(pm::ks_probe_frames()==std::vector<unsigned>{24,48,72,96,120,144,192,240,480},"half-ms to ten-ms probe sweep");
        require(pm::valid_cyclic_ring(4096,4,1920,192000),"plain cyclic allocation");
        require(pm::valid_cyclic_ring(12,4,8,192000)&&!pm::valid_notification_ring(12,4,8,192000),"plain ring need not have two packets");
        require(!pm::valid_cyclic_ring(4095,4,1920,192000),"misaligned plain ring");
        require(!pm::valid_cyclic_ring(0,4,0,192000),"zero plain ring");
        require(pm::valid_notification_ring(256,8,192,384000),"aligned notification ring");
        require(!pm::valid_notification_ring(250,8,192,384000),"misaligned ring rejected");
        require(!pm::valid_notification_ring(128,8,192,384000),"undersized ring rejected");
        require(!pm::valid_notification_ring(0,8,0,384000),"empty ring rejected");
        require(pm::packet_delta(0,UINT32_MAX)==1,"packet counter wraps");
        require(!pm::sane_packet_delta(pm::packet_delta(5,6),16,.001,48000),"backward packet rejected");
        require(pm::sane_packet_delta(3,16,.001,48000),"plausible packet advance");
        require(pm::realtime_packet_progress(pm::packet_progress(15000,16,48000,5)),"sub-ms packet realtime progress");
        require(!pm::realtime_packet_progress(pm::packet_progress(5000,16,48000,5)),"stalled/slow packets rejected");
        require(pm::position_register_range(0x1000,32,0x2000,256),"aligned separate 32-bit register");
        require(pm::position_register_range(0x1000,64,0x2000,256),"aligned separate 64-bit register");
        require(!pm::position_register_range(0x1001,32,0x2000,256),"unaligned register");
        require(!pm::position_register_range(0x1000,16,0x2000,256),"unsupported register width");
        require(!pm::position_register_range(0x2010,32,0x2000,256),"register overlaps PCM ring");
        require(!pm::position_register_range(UINTPTR_MAX-3,32,0x2000,256),"register range overflow");
        require(!pm::position_register_range(0x1000,32,UINTPTR_MAX-3,256),"PCM ring range overflow");
        require(!pm::position_register_range(0x1000,32,0,256),"missing PCM mapping");
        require(pm::position_register_accuracy(4,128)&&!pm::position_register_accuracy(64,128),"position update bound");
        require(std::abs(pm::mapped_poll_interval(128,192000)-1.0/12000.0)<1e-9,"sub-ms mapped polling interval");
        require(pm::mapped_poll_interval(2048,384000)==.00025,"large ring mapped polling cap");
        pm::CursorProgress cursor{1024,192000};
        for(unsigned i=0;i<=10000;i++){
            uint64_t offset=(uint64_t(i)*96)%1024;
            cursor.add(offset,double(i)*.0005,double(i)*.0005+.00001);
        }
        require(cursor.verified(5)&&cursor.wraps>900,"legacy cursor wraps and realtime progress");
        require(std::abs(cursor.ratio()-1)<.0001,"legacy cursor byte accounting");
        pm::CursorProgress late{1024,192000};late.add(0,0,.00001);late.add(64,.006,.00601);
        require(!late.observable()&&late.ambiguous==1,"unobserved wrap rejected");
        pm::CursorProgress reverse{1024,192000};reverse.add(128,0,.00001);reverse.add(124,.0001,.00011);
        require(!reverse.observable()&&reverse.invalid==1,"backwards cursor jump rejected");
        pm::CursorProgress stuck{1024,192000};
        for(unsigned i=0;i<=10000;i++)stuck.add(0,i*.0005,i*.0005+.00001);
        require(!stuck.verified(5),"stationary cursor rejected");
        pm::CursorProgress outside{1024,192000};outside.add(1025,0,.00001);
        require(!outside.observable()&&outside.invalid==1,"out of range cursor rejected");
        pm::CursorProgress small{128,192000};
        for(unsigned i=0;i<=60000;i++)small.add((uint64_t(i)*16)%128,i/12000.0,i/12000.0+.000005);
        require(small.verified(5),"sub-ms ring with clean observations");
        // Simulate one unknown interval in a 5 s capture. A discovery
        // grade excludes the interval; full verification must remain false.
        pm::CursorProgress segmented{1024,192000};
        for(unsigned i=0;i<=10000;i++){
            if(i>=4000&&i<4010)continue;
            segmented.add((uint64_t(i)*96)%1024,i*.0005,i*.0005+.00001);
        }
        require(segmented.ambiguous==1&&!segmented.verified(5),"missing wrap never fully verified");
        require(segmented.discovery_candidate(5)&&segmented.covered_ratio(5)>=.99,"bounded discovery-only gap");
        require(!stuck.discovery_candidate(5),"stalled register never discovery candidate");
        pm::CursorProgress sparse{1024,192000};
        for(unsigned i=0;i<=10000;i++){
            if(i%20>=10)continue;
            sparse.add((uint64_t(i)*96)%1024,i*.0005,i*.0005+.00001);
        }
        require(!sparse.discovery_candidate(5),"sparse trace rejected");
        require(pm::count_poll_interval(512,192000)==.0005,"baseline independent count cadence");
        require(std::abs(pm::count_poll_interval(64,192000)-1.0/12000.0)<1e-9,"sub-ms count cadence");
        pm::WaveStage stage{};
        require(pm::decode_wave_stage(0,stage)&&stage.capture==0&&stage.render==0,"inventory stage");
        require(pm::decode_wave_stage(pm::wave_stage_id(5,pm::WaveProfile::event_watchdog),stage)&&
            stage.render==240&&stage.capture==0&&stage.profile==pm::WaveProfile::event_watchdog,"event profile render stage");
        require(pm::decode_wave_stage(72,stage)&&stage.capture==24&&stage.render==24&&
            stage.profile==pm::WaveProfile::spin_affinity,"smallest duplex spin profile");
        for(int format=0;format<2;format++){
            for(int size=0;size<6;size++)for(bool spin:{false,true}){
                require(pm::decode_wave_stage(pm::aligned_render_stage(format,size,spin),stage)&&
                    stage.capture==0&&stage.render==pm::arch_render_frames[size]&&stage.render_notify&&
                    stage.render_bits==(format?32u:16u)&&stage.profile==(spin?pm::WaveProfile::spin_affinity:pm::WaveProfile::hybrid),
                    "exact render architecture stage");
                for(int cap=0;cap<4;cap++){
                    require(pm::decode_wave_stage(pm::aligned_duplex_stage(cap,format,size,spin),stage)&&
                        stage.capture==pm::capture_sweep_frames[cap]&&stage.render==pm::arch_render_frames[size]&&
                        stage.render_bits==(format?32u:16u)&&stage.render_notify&&
                        stage.profile==(spin?pm::WaveProfile::spin_affinity:pm::WaveProfile::hybrid),"aligned duplex stage");
                }
            }
            require(pm::decode_wave_stage(pm::plain_render_stage(format),stage)&&stage.capture==0&&stage.render==480&&
                !stage.render_notify&&stage.render_bits==(format?32u:16u),"non-notification cyclic control");
        }
        require(pm::decode_wave_stage(pm::plain_lead_stage,stage)&&stage.lead_analysis&&!stage.render_notify&&stage.capture==0&&stage.render==480,"plain lead stage");
        for(int i=0;i<4;i++)for(bool spin:{false,true}){
            require(pm::decode_wave_stage(pm::mixed_duplex_stage(i,spin),stage)&&stage.lead_analysis&&!stage.render_notify&&stage.render==480&&stage.capture==pm::capture_sweep_frames[i]&&stage.profile==(spin?pm::WaveProfile::spin_affinity:pm::WaveProfile::hybrid),"mixed duplex stage");
        }
        pm::CyclicLeadPlanner lead(4096,192000,4);
        uint64_t reserved=0,guard=0;
        for(unsigned i=0;i<=10000;i++){
            auto pos=(uint64_t(i)*96)%4096;
            require(lead.add(pos,(pos+192)%4096,i*.0005,i*.0005+.00001,reserved,guard),"valid paired ring");
            require(reserved==192&&guard>=96,"wrap across reserved arc");
        }
        require(lead.verified(5),"paired continuous real-time proof");
        require(lead.targets[0].blocked==lead.valid&&lead.targets[2].eligible==lead.valid&&lead.targets[2].rebases==0,"lead target safety and continuity");
        require(!lead.add(0,0,5.0005,5.00051,reserved,guard)&&!lead.verified(5),"equal cursors are ambiguous");
        pm::CyclicLeadPlanner gap(4096,192000,4);
        require(gap.add(0,192,0,.00001,reserved,guard),"initial lead");
        require(gap.add(960,1152,.005,.00501,reserved,guard),"bounded gap observation");
        require(gap.targets[3].rebases>0&&gap.targets[3].deadline_misses>0,"late observations count missed queue coverage, not stale current query");
        require(!gap.add(1,192,.006,.00601,reserved,guard),"unaligned cursor rejected");
        pm::CyclicLeadPlanner missed(4096,192000,4);
        require(missed.add(0,192,0,.00001,reserved,guard),"seed shadow queue");
        require(missed.add(480,672,.0025,.00251,reserved,guard),"guarded shadow advance");
        require(missed.add(576,768,.003,.00301,reserved,guard),"shadow resumes after blocked target");
        require(missed.targets[2].rebases>0&&missed.targets[2].gap_bytes>0,"shadow underrun not hidden");
        require(pm::decode_wave_stage(pm::precision_lead_stage,stage)&&stage.plain_render_profile==pm::WaveProfile::precision&&stage.lead_analysis,"precision stage");
        require(pm::decode_wave_stage(pm::spin_lead_stage,stage)&&stage.plain_render_profile==pm::WaveProfile::spin_affinity,"spin stage");
        for(int id:{pm::wasapi_precision_stage,pm::wasapi_watchdog_stage,pm::wasapi_spin_stage})
            require(pm::decode_wave_stage(id,stage)&&stage.wasapi_capture&&stage.capture==144&&stage.render==480&&!stage.render_notify,"mixed WASAPI/native stage");
        require(pm::decode_wave_stage(pm::large_duplex_stage,stage)&&stage.capture==480&&!stage.wasapi_capture,"large native duplex");
        require(pm::decode_wave_stage(pm::final_precision_load,stage)&&stage.stress&&stage.wasapi_capture&&!stage.wasapi_only&&stage.plain_render_profile==pm::WaveProfile::precision,"final precision load stage");
        require(pm::decode_wave_stage(pm::final_wasapi_load,stage)&&stage.stress&&stage.wasapi_only&&!stage.lead_analysis,"supported API load stage");
        require(pm::decode_wave_stage(pm::acoustic_stage,stage)&&stage.acoustic&&!stage.stress,"opt-in chirp stage");
        auto chirp=pm::calibration_chirp();
        require(chirp.size()==384&&std::all_of(chirp.begin(),chirp.end(),[](float x){return std::abs(x)<=.0151f;}),"quiet chirp bound");
        std::vector<float> calibration(5000);
        std::copy(chirp.begin(),chirp.end(),calibration.begin()+960);
        auto match=pm::find_calibration_marker(calibration,chirp,0,3000,48000);
        require(match.reliable&&match.offset==960,"exact synthetic calibration marker");
        std::fill(calibration.begin(),calibration.end(),0);
        require(!pm::find_calibration_marker(calibration,chirp,0,3000,48000).reliable,"silence never accepted");
        std::copy(chirp.begin(),chirp.end(),calibration.begin()+960);
        std::copy(chirp.begin(),chirp.end(),calibration.begin()+1920);
        require(!pm::find_calibration_marker(calibration,chirp,0,3000,48000).reliable,"ambiguous marker rejected");
        require(!pm::decode_wave_stage(pm::max_wave_stage+1,stage),"invalid stage rejected");
        uint32_t next=0;
        require(pm::next_render_packet(0,0,next)&&next==1,"prime only packet zero then run");
        require(pm::next_render_packet(0,1,next)&&next==1,"do not submit duplicate");
        require(pm::next_render_packet(1,1,next)&&next==2,"advance only one packet");
        require(!pm::next_render_packet(2,1,next),"reject missed playback deadline");
        require(pm::next_render_packet(UINT32_MAX,UINT32_MAX,next)&&next==0,"render sequence wrap");
        pm::VoiceBlock voice;voice.seq=UINT32_MAX;voice.pcm[0]=-32768;voice.pcm[1]=32767;
        auto wire=pm::voice_encode(pm::VoiceKind::audio,123,456,voice);pm::VoiceMessage message;
        require(wire.size==316&&pm::voice_decode(wire.bytes.data(),wire.size,message)&&message.session==123&&message.echo==456&&message.block.seq==voice.seq&&message.block.pcm==voice.pcm,"voice PCM wire roundtrip");
        require(!pm::voice_decode(wire.bytes.data(),wire.size-1,message),"voice rejects truncated packet");
        wire.bytes[4]=99;require(!pm::voice_decode(wire.bytes.data(),wire.size,message),"voice rejects unknown protocol");
        require(pm::voice_seq_delta(0,UINT32_MAX)==1&&pm::voice_seq_delta(UINT32_MAX,0)==-1,"sequence wrap");
        pm::VoiceSpsc<pm::VoiceBlock,3> fifo;
        require(fifo.push(voice)&&fifo.push(voice)&&!fifo.push(voice),"SPSC capacity");
        pm::VoiceBlock popped;require(fifo.pop(popped)&&popped.pcm==voice.pcm&&fifo.pop(popped)&&!fifo.pop(popped),"SPSC order");
        pm::VoicePlayout playout;
        pm::VoiceBlock b0,b1;b0.seq=10;b0.pcm.fill(1000);b1.seq=11;b1.pcm.fill(2000);
        playout.insert(b1);require(playout.pop()==0,"voice prime before audible output");
        playout.insert(b0);playout.insert(b0);require(playout.duplicate==1,"duplicate counted");
        for(unsigned i=0;i<144;i++)require(playout.pop()==1000,"out-of-order restored");
        for(unsigned i=0;i<144;i++)require(playout.pop()==2000,"next packet rendered");
        for(unsigned i=0;i<144;i++)playout.pop();
        require(playout.concealed==0&&playout.hold_events==1,"empty tail held without skipping sequence");
        pm::VoiceBlock b2;b2.seq=12;b2.pcm.fill(3000);playout.insert(b2);playout.begin_render();
        require(playout.pop()==3000&&playout.late==0,"late-tail packet played next callback");
        pm::VoicePlayout hole;hole.insert(b0);hole.insert(b1);for(unsigned i=0;i<288;i++)hole.pop();
        pm::VoiceBlock b3;b3.seq=13;hole.insert(b3);hole.begin_render();hole.pop();require(hole.concealed==1,"known sequence hole concealed");
        pm::VoiceReceiveTracker tracker;require(tracker.add(UINT32_MAX)&&tracker.add(1)&&tracker.add(0)&&!tracker.add(0),"wrap/reorder/duplicate tracked");
        require(tracker.reordered==1&&tracker.duplicates==1&&tracker.confirmed_missing==0,"reorder not network loss");
        tracker.add(65);require(tracker.confirmed_missing==0,"all aged sequence slots present");
        tracker.add(67);require(tracker.confirmed_missing==2,"aged-out missing packets counted");
        pm::VoiceRateAdapter adapter;for(int i=0;i<500;i++)adapter.update(1000,2);require(adapter.step>1&&adapter.step<=1.0025,"drift rate bounded");
        for(int i=0;i<500;i++)adapter.update(0,2);
        require(adapter.step<1&&adapter.step>=.9975,"negative drift correction bounded");
        pm::VoicePlayout pressure;
        for(unsigned i=0;i<10;i++){pm::VoiceBlock b;b.seq=i;pressure.insert(b);}
        pressure.pop();require(pressure.trimmed>=6&&pressure.queued_frames()<=5*144,"bounded queue trims backlog");
        pm::VoiceLink link;link.reset(10);require(link.hello(20)&&!link.allows(20,10),"hello alone cannot authorize audio");
        require(!link.ack(20,9)&&link.ack(20,10)&&link.allows(20,10),"nonce-matched connection");
        require(!link.ack(21,10)&&!link.allows(21,10),"unexpected session rejected");
        link.reset(30);require(!link.allows(20,10)&&!link.ack(20,10)&&link.ack(40,30)&&link.allows(40,30),"reconnect fresh nonce");
        pm::VoicePreferences prefs{L"mic-\u03a9",L"headphones",{"192.168.1.10","192.168.1.11",0,false,40}},parsed;
        require(pm::decode_voice_preferences(pm::encode_voice_preferences(prefs),parsed)&&parsed.mic==prefs.mic&&parsed.headphones==prefs.headphones&&parsed.config.seconds==0,"profile round trip");
        require(!pm::decode_voice_preferences("PMVOICE1 invalid",parsed),"malformed profile rejected");
        prefs.config.peer=prefs.config.local;require(!pm::voice_valid_preferences(prefs),"same IP rejected");
        prefs.config.peer="8.8.8.8";require(!pm::voice_valid_preferences(prefs),"public IP rejected");
        prefs.config.peer="192.168.1.11";prefs.config.seconds=1;require(!pm::voice_valid_preferences(prefs),"duration bounds");
        powermix_driver::Fifo<3> gameRoute,micRoute;
        gameRoute.push({1,-1});gameRoute.push({2,-2});gameRoute.push({3,-3});gameRoute.push({4,-4});
        require(gameRoute.count==3&&gameRoute.pop().left==2,"driver queue drops oldest");
        require(micRoute.pop().left==0&&micRoute.count==0,"isolated mic route underflow silence");
        micRoute.push({32767,32767});require(powermix_driver::mono(micRoute.pop())==32767,"safe mono fold");
        gameRoute.clear();require(gameRoute.pop().right==0,"route reset removes stale audio");
        std::cout<<"Core tests passed\n"; return 0;
    } catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}

