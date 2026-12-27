#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <bcrypt.h>
#include <iphlpapi.h>
#include "room.hpp"
#include "connection_health.hpp"
#include <limits>
#include <conio.h>
#include "voice.hpp"
#include "virtual_audio.hpp"
#include "core.hpp"
#include <chrono>
#include <iostream>
#include <thread>
#include <set>
namespace pm {
namespace {
using VClock=std::chrono::steady_clock;
constexpr unsigned short voice_port=47471;
struct NetRuntime {NetRuntime(){WSADATA d{};if(WSAStartup(MAKEWORD(2,2),&d))throw std::runtime_error("WSAStartup failed");}~NetRuntime(){WSACleanup();}};
struct NetSocket {SOCKET s=socket(AF_INET,SOCK_DGRAM,IPPROTO_UDP);NetSocket(){if(s==INVALID_SOCKET)throw std::runtime_error("Voice socket failed");}~NetSocket(){closesocket(s);}};
struct NetEvent {HANDLE h=CreateEventW(nullptr,FALSE,FALSE,nullptr);NetEvent(){if(!h)throw std::runtime_error("Voice event failed");}~NetEvent(){CloseHandle(h);}};
struct SocketEvent {WSAEVENT h=WSACreateEvent();SocketEvent(){if(h==WSA_INVALID_EVENT)throw std::runtime_error("Socket event failed");}~SocketEvent(){WSACloseEvent(h);}};
void checked(int x,const char* label){if(x==SOCKET_ERROR)throw std::runtime_error(std::string(label)+": WSA "+std::to_string(WSAGetLastError()));}
bool lan_ip(IN_ADDR a){uint32_t v=ntohl(a.S_un.S_addr);return v>>24==10||v>>20==0xac1||v>>16==0xc0a8||v>>16==0xa9fe||v>>24==127;}
sockaddr_in voice_address(const std::string& ip){sockaddr_in a{};a.sin_family=AF_INET;a.sin_port=htons(voice_port);
    if(InetPtonA(AF_INET,ip.c_str(),&a.sin_addr)!=1||!lan_ip(a.sin_addr))throw std::runtime_error("Enter a numeric private Ethernet IPv4 address");
    return a;}
std::string ip_string(const sockaddr_in& a){char b[INET_ADDRSTRLEN]{};return InetNtopA(AF_INET,const_cast<IN_ADDR*>(&a.sin_addr),b,sizeof(b))?b:"";}
uint64_t nonce(){uint64_t v=0;if(BCryptGenRandom(nullptr,reinterpret_cast<PUCHAR>(&v),sizeof(v),BCRYPT_USE_SYSTEM_PREFERRED_RNG)!=0||!v)throw std::runtime_error("Session nonce generation failed");return v;}
void bind_voice(SOCKET s,const sockaddr_in& a){
    BOOL yes=TRUE;checked(setsockopt(s,SOL_SOCKET,SO_EXCLUSIVEADDRUSE,reinterpret_cast<const char*>(&yes),sizeof(yes)),"Exclusive bind");
    checked(bind(s,reinterpret_cast<const sockaddr*>(&a),sizeof(a)),"Voice bind (another PowerMix session may be open)");
    // Bounded kernel buffers; application queues are independently bounded.
    int bytes=24*1024;checked(setsockopt(s,SOL_SOCKET,SO_RCVBUF,reinterpret_cast<const char*>(&bytes),sizeof(bytes)),"Receive buffer");
    checked(setsockopt(s,SOL_SOCKET,SO_SNDBUF,reinterpret_cast<const char*>(&bytes),sizeof(bytes)),"Send buffer");
}
std::atomic<bool> interrupted{false};
BOOL WINAPI voice_ctrl(DWORD event){if(event==CTRL_C_EVENT||event==CTRL_BREAK_EVENT){interrupted=true;return TRUE;}return FALSE;}
struct ControlHandler{ControlHandler(){interrupted=false;SetConsoleCtrlHandler(voice_ctrl,TRUE);}~ControlHandler(){SetConsoleCtrlHandler(voice_ctrl,FALSE);}};
bool network_worker(VoiceState& state,SOCKET socket,HANDLE wake,bool persistent,std::atomic<bool>* transport_stop=nullptr){
    try{
        SocketEvent event;checked(WSAEventSelect(socket,event.h,FD_READ),"Voice socket event selection");
        VoiceLink link;link.reset(nonce());
        auto start=VClock::now(),last_peer=start,next_hello=start,last_arrival=start;
        bool arrival_seen=false;unsigned hello_failures=0;uint32_t previous_seq=0,probe_id=0,pending_probe=0;auto probe_sent=start;double jitter=0;VoiceReceiveTracker tracker;
        auto tx=[&](VoiceKind kind,const VoiceBlock& block=VoiceBlock{},uint64_t echo=0){
            auto wire=voice_encode(kind,link.local,echo?echo:link.remote,block);int n=send(socket,reinterpret_cast<const char*>(wire.bytes.data()),int(wire.size),0);
            if(n!=int(wire.size)){if(kind==VoiceKind::audio)++state.send_drop;return false;}
            if(kind==VoiceKind::audio)++state.sent;return true;
        };
        auto disconnect=[&](){
            if(state.connected.exchange(false))++state.disconnects;
            link.reset(nonce());tracker=VoiceReceiveTracker{};arrival_seen=false;jitter=0;state.jitter_ms=0;state.hello_rtt_us=0;pending_probe=0;
            VoiceBlock discard;while(state.outgoing.pop(discard)){}
            next_hello=VClock::now();last_peer=next_hello;
        };
        HANDLE waits[]={event.h,wake};
        while(!state.stop.load()&&!(transport_stop&&transport_stop->load())){
            auto now=VClock::now();
            bool ready=state.capture_ready&&state.render_ready;
            if(ready&&now>=next_hello){
                // The existing control header already carries a sequence field.
                // Older builds ACK with zero, so RTT remains unavailable with them.
                VoiceBlock probe;probe.seq=++probe_id;if(!probe.seq)probe.seq=++probe_id;
                if(tx(VoiceKind::hello,probe)){hello_failures=0;pending_probe=probe.seq;probe_sent=now;}
                else if(transport_stop&&++hello_failures>=3)throw std::runtime_error("Voice hello send failed repeatedly");
                next_hello=now+std::chrono::milliseconds(400);
            }
            if(!state.ever_connected&&!persistent&&now-start>std::chrono::seconds(40)){state.fail("Peer connection timed out; check both IPv4 addresses and Windows Private firewall access");break;}
            if(state.connected&&now-last_peer>std::chrono::seconds(3))disconnect();
            auto wait=WaitForMultipleObjects(2,waits,FALSE,20);
            if(wait==WAIT_FAILED)throw std::runtime_error("Voice network wait failed");
            if(wait==WAIT_OBJECT_0){WSANETWORKEVENTS e{};checked(WSAEnumNetworkEvents(socket,event.h,&e),"Voice network events");}
            for(unsigned i=0;i<128;i++){
                std::array<uint8_t,VoiceWire::maximum+1> bytes{};
                int n=recv(socket,reinterpret_cast<char*>(bytes.data()),int(bytes.size()),0);
                if(n==SOCKET_ERROR){auto e=WSAGetLastError();if(e==WSAEWOULDBLOCK||e==WSAECONNRESET)break;if(e==WSAEMSGSIZE){++state.bad;continue;}checked(n,"Voice receive");}
                VoiceMessage msg;if(!voice_decode(bytes.data(),size_t(n),msg)||msg.session==link.local){++state.bad;continue;}
                if(msg.kind==VoiceKind::hello){
                    if(!ready||!link.hello(msg.session))continue;
                    if(link.connected&&msg.echo==link.local)last_peer=VClock::now();
                    VoiceBlock reply;reply.seq=msg.block.seq;tx(VoiceKind::ack,reply,msg.session);continue;
                }
                if(msg.kind==VoiceKind::ack&&ready&&link.ack(msg.session,msg.echo)){
                    last_peer=VClock::now();
                    if(pending_probe&&msg.block.seq==pending_probe){
                        auto us=std::chrono::duration_cast<std::chrono::microseconds>(last_peer-probe_sent).count();
                        if(us>=0&&us<=400000)state.hello_rtt_us=std::max(1u,static_cast<unsigned>(us));
                        pending_probe=0;
                    }
                    if(!state.connected){++state.epoch;++state.connections;state.ever_connected=true;state.connected=true;}
                    continue;
                }
                if(!link.allows(msg.session,msg.echo))continue;
                if(msg.kind==VoiceKind::bye){disconnect();continue;}
                if(msg.kind!=VoiceKind::audio)continue;
                now=VClock::now();last_peer=now;++state.received;
                auto u=tracker.unique,d=tracker.duplicates,r=tracker.reordered,m=tracker.confirmed_missing,t=tracker.too_old;
                bool unique=tracker.add(msg.block.seq);
                state.unique_packets+=tracker.unique-u;state.network_duplicates+=tracker.duplicates-d;state.network_reordered+=tracker.reordered-r;state.confirmed_missing+=tracker.confirmed_missing-m;state.network_too_old+=tracker.too_old-t;
                if(!unique)continue;
                if(arrival_seen&&voice_seq_delta(msg.block.seq,previous_seq)==1){
                    const double dt=std::chrono::duration<double,std::milli>(now-last_arrival).count();
                    double delta=std::abs(dt-3.0);jitter+=(delta-jitter)/16.;state.jitter_ms=jitter;state.jitter_peak_ms=std::max(state.jitter_peak_ms.load(),delta);
                }
                previous_seq=msg.block.seq;last_arrival=now;arrival_seen=true;
                msg.block.local_time_us=voice_now_us();msg.block.epoch=state.epoch.load();
                if(!state.incoming.push(msg.block))++state.receive_drop;
            }
            VoiceBlock block;
            if(state.connected){
                // Never transmit a long backlog; retain newest 4 blocks.
                std::array<VoiceBlock,32> batch{};size_t count=0;
                while(count<batch.size()&&state.outgoing.pop(block))batch[count++]=block;
                size_t first=count>4?count-4:0;state.send_drop+=first;
                for(size_t i=first;i<count;i++){
                    if(batch[i].epoch!=state.epoch.load())continue;
                    if(voice_stale(batch[i],voice_now_us(),18000)){++state.stale_send;continue;}
                    if(state.muted)batch[i].pcm.fill(0);
                    tx(VoiceKind::audio,batch[i]);
                }
            }
        }
        if(link.connected)tx(VoiceKind::bye);
        WSAEventSelect(socket,nullptr,0);
    }catch(const std::exception& e){
        if(!transport_stop){state.fail(std::string("Network: ")+e.what());return false;}
        if(state.connected.exchange(false))++state.disconnects;
        state.jitter_ms=0;state.hello_rtt_us=0;state.queue_frames=0;
        return false;
    }
    if(transport_stop&&state.connected.exchange(false)&&!state.stop)++state.disconnects;
    return true;
}
struct RoomInterface {sockaddr_in local{};uint32_t address=0,mask=0;};
RoomInterface room_interface(){
    ULONG bytes=16*1024;
    std::vector<unsigned char> storage(bytes);
    const ULONG flags=GAA_FLAG_SKIP_ANYCAST|GAA_FLAG_SKIP_MULTICAST|GAA_FLAG_SKIP_DNS_SERVER|GAA_FLAG_INCLUDE_GATEWAYS;
    auto read=[&]{return GetAdaptersAddresses(AF_INET,flags,nullptr,reinterpret_cast<IP_ADAPTER_ADDRESSES*>(storage.data()),&bytes);};
    auto rc=read();
    if(rc==ERROR_BUFFER_OVERFLOW&&bytes<1024*1024){storage.resize(bytes);rc=read();}
    if(rc!=NO_ERROR)throw std::runtime_error("Could not enumerate LAN adapters");
    RoomInterface best;uint64_t best_score=UINT64_MAX;
    for(auto a=reinterpret_cast<IP_ADAPTER_ADDRESSES*>(storage.data());a;a=a->Next){
        if(a->OperStatus!=IfOperStatusUp||(a->IfType!=IF_TYPE_ETHERNET_CSMACD&&a->IfType!=IF_TYPE_IEEE80211))continue;
        for(auto u=a->FirstUnicastAddress;u;u=u->Next){
            if(!u->Address.lpSockaddr||u->Address.lpSockaddr->sa_family!=AF_INET||!u->OnLinkPrefixLength||u->OnLinkPrefixLength>30||u->DadState!=IpDadStatePreferred)continue;
            auto local=*reinterpret_cast<sockaddr_in*>(u->Address.lpSockaddr);
            const uint32_t ip=ntohl(local.sin_addr.S_un.S_addr);
            if(!lan_ip(local.sin_addr)||ip>>24==127||ip>>16==0xa9fe)continue;
            // Prefer a LAN with a gateway, then wired Ethernet, then the route metric.
            uint64_t score=(a->FirstGatewayAddress?0ULL:1ULL<<34)+(a->IfType==IF_TYPE_ETHERNET_CSMACD?0ULL:1ULL<<33)+a->Ipv4Metric;
            if(score<best_score){
                local.sin_port=htons(voice_port);
                best={local,ip,UINT32_MAX<<(32-u->OnLinkPrefixLength)};best_score=score;
            }
        }
    }
    if(!best.address)throw std::runtime_error("No active private Ethernet or Wi-Fi IPv4 adapter found");
    return best;
}
void room_cycle(VoiceState& state,HANDLE wake,const std::string& room,LocalRouteControls& controls){
    // The discovery sockets and coordinator are entirely separate from the voice socket.
    // Local audio keeps running while this worker waits for a room member.
    std::jthread voice_thread;std::atomic<bool> transport_stop{false},voice_done{false};
    {
        NetRuntime runtime;NetSocket listener,sender,voice;
        struct JoinBeforeSockets {
            std::atomic<bool>& stop;HANDLE wake;std::jthread& thread;
            ~JoinBeforeSockets(){if(thread.joinable()){stop=true;SetEvent(wake);thread.join();}}
        } join_before_sockets{transport_stop,wake,voice_thread};
        const auto adapter=room_interface();
        constexpr unsigned short discovery_port=47472;
        sockaddr_in listen{};listen.sin_family=AF_INET;listen.sin_port=htons(discovery_port);
        BOOL yes=TRUE;
        checked(setsockopt(listener.s,SOL_SOCKET,SO_EXCLUSIVEADDRUSE,reinterpret_cast<const char*>(&yes),sizeof(yes)),"Room exclusive bind");
        checked(bind(listener.s,reinterpret_cast<const sockaddr*>(&listen),sizeof(listen)),"Room listener");
        checked(setsockopt(sender.s,SOL_SOCKET,SO_BROADCAST,reinterpret_cast<const char*>(&yes),sizeof(yes)),"Room broadcast");
        auto source=adapter.local;source.sin_port=0;
        checked(bind(sender.s,reinterpret_cast<const sockaddr*>(&source),sizeof(source)),"Room sender");
        u_long nonblocking=1;
        checked(ioctlsocket(listener.s,FIONBIO,&nonblocking),"Room nonblocking");
        checked(ioctlsocket(sender.s,FIONBIO,&nonblocking),"Room sender nonblocking");
        auto broadcast=listen;broadcast.sin_addr.S_un.S_addr=htonl(adapter.address|~adapter.mask);
        const auto id=nonce();RoomMatcher match(id);
        uint32_t locked_ip=controls.locked_room_ip.load();uint64_t locked_id=0;bool was_online=false;
        if(locked_ip&&(locked_ip==adapter.address||(locked_ip&adapter.mask)!=(adapter.address&adapter.mask)))throw std::runtime_error("Previously selected peer is not on this adapter");
        auto next=VClock::now();unsigned send_failures=0;
        auto millis=[](){return uint64_t(std::chrono::duration_cast<std::chrono::milliseconds>(VClock::now().time_since_epoch()).count());};
        auto start_voice=[&]{
            sockaddr_in peer=adapter.local;peer.sin_addr.S_un.S_addr=htonl(locked_ip);
            bind_voice(voice.s,adapter.local);
            checked(connect(voice.s,reinterpret_cast<const sockaddr*>(&peer),sizeof(peer)),"Room voice connect");
            controls.room_status=3;
            voice_thread=std::jthread([&]{network_worker(state,voice.s,wake,true,&transport_stop);voice_done=true;});
        };
        if(locked_ip)start_voice();
        try{while(!state.stop&&!controls.stop){
            if(voice_done)throw std::runtime_error("Room voice transport stopped");
            const auto now=millis();
            const bool online=state.connected.load();
            if(was_online&&!online)locked_id=0;
            was_online=online;
            for(unsigned i=0;i<64;i++){
                char data[65]{};sockaddr_in from{};int len=sizeof(from);
                int n=recvfrom(listener.s,data,sizeof(data),0,reinterpret_cast<sockaddr*>(&from),&len);
                if(n==SOCKET_ERROR){auto err=WSAGetLastError();if(err==WSAEMSGSIZE)continue;if(err==WSAEWOULDBLOCK||err==WSAECONNRESET)break;checked(n,"Room receive");}
                uint32_t ip=ntohl(from.sin_addr.S_un.S_addr);
                RoomOffer o;
                if(!lan_ip(from.sin_addr)||ip==adapter.address||(ip&adapter.mask)!=(adapter.address&adapter.mask)||
                   !decode_room(std::string_view(data,size_t(n)),o)||o.room!=room||o.id==id)continue;
                if(!same_room_peer(locked_ip,ip))continue;
                if(!locked_ip)match.observe(ip,o,now);
                else if(ip==locked_ip&&!state.connected&&(!o.target||o.target==id))locked_id=o.id;
            }
            if(!locked_ip){
                match.tick(now);controls.room_status=match.peers.size()>1?2:1;
                if(match.mutual(now)){
                    locked_ip=match.choice_ip;locked_id=match.chosen;
                    controls.locked_room_ip=locked_ip;
                    start_voice();
                }
            }
            if(VClock::now()>=next){
                // Keep announcing the selected room even while connected, so the same
                // peer can rediscover us after restarting. Other peers are never substituted.
                uint64_t target=locked_ip?locked_id:match.target(now);
                auto out=encode_room({room,id,target});
                int sent=sendto(sender.s,out.data(),int(out.size()),0,reinterpret_cast<const sockaddr*>(&broadcast),sizeof(broadcast));
                if(sent==int(out.size()))send_failures=0;
                else if(++send_failures>=6)throw std::runtime_error("Room broadcast unavailable");
                next=VClock::now()+std::chrono::milliseconds(500);
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }}catch(const std::exception&){
            controls.room_status=4;
            // A failed control socket must not tear down a working voice/audio route.
            // Keep an already connected voice session alive until it disconnects.
            while(voice_thread.joinable()&&!voice_done&&state.connected&&!state.stop&&!controls.stop)
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
            if(!state.stop&&!controls.stop)throw;
        }
    }
}
// Recreate failed discovery/voice sockets with bounded backoff. Audio workers
// are independent; the locked peer IP is retained for the entire user session.
template<class Attempt> void retry_transport(VoiceState& state,LocalRouteControls& controls,HANDLE wake,Attempt attempt){
    ConnectionBackoff backoff;
    while(!state.stop&&!controls.stop){
        const auto before=state.connections.load();state.retry_delay_ms=0;
        try{attempt();}catch(const std::exception&){}
        if(state.stop||controls.stop)break;
        if(state.connected.exchange(false))++state.disconnects;
        state.queue_frames=0;state.jitter_ms=0;state.hello_rtt_us=0;++state.network_failures;
        if(state.connections.load()!=before)backoff.reset();
        const unsigned delay=backoff.next_ms();state.retry_delay_ms=delay;
        auto until=VClock::now()+std::chrono::milliseconds(delay);
        while(!state.stop&&!controls.stop&&VClock::now()<until)std::this_thread::sleep_for(std::chrono::milliseconds(25));
    }
    state.retry_delay_ms=0;SetEvent(wake);
}

}
std::string generate_room_code(){return "PM-"+room_hex(nonce()).substr(0,12);}
std::vector<std::string> discover_voice_peers(const std::string& local){
    NetRuntime runtime;NetSocket socket;auto a=voice_address(local);bind_voice(socket.s,a);
    BOOL yes=TRUE;checked(setsockopt(socket.s,SOL_SOCKET,SO_BROADCAST,reinterpret_cast<char*>(&yes),sizeof(yes)),"Discovery broadcast");
    u_long mode=1;checked(ioctlsocket(socket.s,FIONBIO,&mode),"Discovery nonblocking");
    sockaddr_in broadcast=a;broadcast.sin_addr.S_un.S_addr=INADDR_BROADCAST;
    auto session=nonce();auto packet=voice_encode(VoiceKind::discover,session,0);
    auto until=VClock::now()+std::chrono::seconds(15),next=VClock::now();std::set<std::string> peers;
    std::cout<<"Discovering for 15 seconds. Start discovery on the other PC now. No audio sent.\n"<<std::flush;
    while(VClock::now()<until){
        if(VClock::now()>=next){sendto(socket.s,reinterpret_cast<const char*>(packet.bytes.data()),int(packet.size),0,reinterpret_cast<const sockaddr*>(&broadcast),sizeof(broadcast));next=VClock::now()+std::chrono::milliseconds(300);}
        for(unsigned i=0;i<32;i++){
            std::array<uint8_t,VoiceWire::maximum+1> b{};sockaddr_in from{};int len=sizeof(from);
            int n=recvfrom(socket.s,reinterpret_cast<char*>(b.data()),int(b.size()),0,reinterpret_cast<sockaddr*>(&from),&len);
            if(n==SOCKET_ERROR)break;
            VoiceMessage m;if(!lan_ip(from.sin_addr)||from.sin_addr.S_un.S_addr==a.sin_addr.S_un.S_addr||from.sin_port!=a.sin_port||!voice_decode(b.data(),size_t(n),m)||m.session==session)continue;
            if(m.kind==VoiceKind::discover){peers.insert(ip_string(from));auto reply=voice_encode(VoiceKind::discover_reply,session,m.session);sendto(socket.s,reinterpret_cast<const char*>(reply.bytes.data()),int(reply.size),0,reinterpret_cast<const sockaddr*>(&from),sizeof(from));}
            else if(m.kind==VoiceKind::discover_reply&&m.echo==session)peers.insert(ip_string(from));
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    return {peers.begin(),peers.end()};
}
bool voice_udp_selftest(){
    try{
        NetRuntime runtime;NetSocket receiver,sender;sockaddr_in dest{};
        dest.sin_family=AF_INET;dest.sin_addr.S_un.S_addr=htonl(INADDR_LOOPBACK);
        checked(bind(receiver.s,reinterpret_cast<const sockaddr*>(&dest),sizeof(dest)),"Loopback bind");
        int len=sizeof(dest);checked(getsockname(receiver.s,reinterpret_cast<sockaddr*>(&dest),&len),"Loopback address");
        DWORD timeout=2000;checked(setsockopt(receiver.s,SOL_SOCKET,SO_RCVTIMEO,reinterpret_cast<const char*>(&timeout),sizeof(timeout)),"Loopback timeout");
        VoiceBlock block;block.seq=17;block.pcm[0]=-1234;block.pcm[143]=4321;
        auto w=voice_encode(VoiceKind::audio,123,456,block);
        int n=sendto(sender.s,reinterpret_cast<const char*>(w.bytes.data()),int(w.size),0,reinterpret_cast<const sockaddr*>(&dest),sizeof(dest));
        if(n!=int(w.size))return false;
        std::array<uint8_t,VoiceWire::maximum> data{};n=recv(receiver.s,reinterpret_cast<char*>(data.data()),int(data.size()),0);VoiceMessage msg;
        return n>0&&voice_decode(data.data(),size_t(n),msg)&&msg.kind==VoiceKind::audio&&msg.session==123&&msg.echo==456&&msg.block.seq==17&&msg.block.pcm==block.pcm;
    }catch(...){return false;}
}
std::string voice_session(const Endpoint& mic,const Endpoint& hp,const VoiceConfig& cfg){
    if(!mic.capture||hp.capture||(cfg.seconds!=0&&(cfg.seconds<10||cfg.seconds>3600))||cfg.gain>100)throw std::runtime_error("Invalid voice configuration");
    NetRuntime runtime;NetSocket socket;auto local=voice_address(cfg.local),peer=voice_address(cfg.peer);
    if(local.sin_addr.S_un.S_addr==peer.sin_addr.S_un.S_addr)throw std::runtime_error("Select the other PC's IPv4 address");
    bind_voice(socket.s,local);checked(connect(socket.s,reinterpret_cast<const sockaddr*>(&peer),sizeof(peer)),"Voice UDP connect");
    VoiceState s;NetEvent wake;ControlHandler ctrl;
    // Construct before launching, and signal stop even if thread creation fails.
    std::jthread network,capture,render;
    try{
        network=std::jthread([&]{network_worker(s,socket.s,wake.h,cfg.seconds==0);});
        capture=std::jthread([&]{voice_capture_worker(mic,s,wake.h);});
        render=std::jthread([&]{voice_render_worker(hp,s,cfg.stable,cfg.gain);});
        std::cout<<"Waiting for the explicitly selected peer on UDP "<<voice_port<<". M: mute/unmute, Q: stop, Ctrl+C: stop.\n"<<std::flush;
        auto next=VClock::now();auto connected_at=VClock::time_point{};bool ever=false,last_connected=false;
        while(!s.stop&&!interrupted){
            bool online=s.connected.load();
            if(online&&!last_connected){
                if(!ever){ever=true;connected_at=VClock::now();}
                std::cout<<(s.muted?"Voice connected. Microphone muted.":"Voice connected. Microphone is live.")<<"\n"<<std::flush;
            }else if(!online&&last_connected)std::cout<<"Peer disconnected; voice is suspended. Reconnecting to the selected IP...\n"<<std::flush;
            last_connected=online;
            if(ever&&cfg.seconds>0&&VClock::now()-connected_at>=std::chrono::seconds(cfg.seconds))break;
            if(_kbhit()){auto key=_getch();if(key=='q'||key=='Q')break;if(key=='m'||key=='M'){s.muted=!s.muted.load();std::cout<<(s.muted?"Microphone muted":"Microphone live")<<"\n"<<std::flush;}}
            if(online&&VClock::now()>=next){
                std::cout<<"TX "<<s.sent.load()<<" RX "<<s.received.load()<<" | queue "<<number(s.queue_frames.load()/48.0)<<" ms | arrival jitter "<<number(s.jitter_ms.load())<<" ms | conceal "<<s.concealed.load()<<" | trim "<<s.trimmed.load()<<"\n"<<std::flush;
                next=VClock::now()+std::chrono::seconds(2);
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(25));
        }
    }catch(const std::exception& e){s.fail(e.what());}
    s.stop=true;SetEvent(wake.h);
    if(capture.joinable())capture.join();if(render.joinable())render.join();if(network.joinable())network.join();
    std::ostringstream o;o<<"{\"connected\":"<<(s.ever_connected?"true":"false")<<",\"connected_at_end\":"<<(s.connected?"true":"false")<<",\"connection_count\":"<<s.connections.load()<<",\"disconnect_count\":"<<s.disconnects.load()<<",\"persistent\":"<<(cfg.seconds==0?"true":"false")<<",\"local_ip\":"<<q(cfg.local)<<",\"peer_ip\":"<<q(cfg.peer)
      <<",\"profile\":"<<q(cfg.stable?"stable":"low_latency")<<",\"wire_rate_hz\":48000,\"wire_channels\":1,\"wire_pcm_bits\":16,\"packet_ms\":3"
      <<",\"capture_stream\":"<<(s.capture_format.empty()?"null":s.capture_format)<<",\"render_stream\":"<<(s.render_format.empty()?"null":s.render_format)
      <<",\"sent_packets\":"<<s.sent.load()<<",\"received_packets\":"<<s.received.load()<<",\"send_drops\":"<<s.send_drop.load()<<",\"receive_queue_drops\":"<<s.receive_drop.load()
      <<",\"capture_queue_drops\":"<<s.capture_drop.load()<<",\"capture_discontinuities\":"<<s.capture_discontinuities.load()<<",\"capture_frames\":"<<s.capture_frames.load()<<",\"render_frames\":"<<s.render_frames.load()
      <<",\"render_wait_timeouts\":"<<s.render_waits.load()<<",\"concealed_blocks\":"<<s.concealed.load()<<",\"late_packets\":"<<s.late.load()<<",\"duplicate_packets\":"<<s.duplicates.load()
      <<",\"trimmed_blocks\":"<<s.trimmed.load()<<",\"resyncs\":"<<s.resync.load()<<",\"invalid_packets\":"<<s.bad.load()<<",\"arrival_jitter_ema_ms\":"<<number(s.jitter_ms.load())
      <<",\"tail_hold_frames\":"<<s.held_frames.load()<<",\"tail_hold_events\":"<<s.hold_events.load()<<",\"stale_send_drops\":"<<s.stale_send.load()<<",\"stale_receive_drops\":"<<s.stale_receive.load()
      <<",\"unique_received_packets\":"<<s.unique_packets.load()<<",\"network_duplicate_packets\":"<<s.network_duplicates.load()<<",\"network_reordered_packets\":"<<s.network_reordered.load()<<",\"confirmed_sequence_missing\":"<<s.confirmed_missing.load()<<",\"network_too_old_packets\":"<<s.network_too_old.load()
      <<",\"arrival_jitter_peak_ms\":"<<number(s.jitter_peak_ms.load())<<",\"final_rate_correction_ppm\":"<<number(s.rate_ppm.load())
      <<",\"last_playout_queue_ms\":"<<number(s.queue_frames.load()/48.0)<<",\"final_target_packets\":"<<s.target_packets.load()
      <<",\"error\":"<<(s.error.empty()?"null":q(s.error))<<",\"note\":\"Experimental LAN plaintext PCM; explicitly selected peer, nonce-based session matching, no authentication/encryption, no audio recorded. Jitter and queue telemetry are not mouth-to-ear latency.\"}";
    return o.str();
}
std::string mix_session(const Endpoint& mic,const Endpoint& hp,const Endpoint& game,const Endpoint& feed,const Endpoint& vmic,const VoiceConfig* cfg,LocalRouteControls& controls){
    controls.ready=false;controls.connected=false;
    struct Reset {LocalRouteControls& c;~Reset(){c.ready=false;c.connected=false;}} reset{controls};
    if(!cfg)return virtual_audio_test(mic,hp,game,feed,vmic,600,100,&controls);
    const auto room=normalize_room(cfg->room);
    if(!cfg->room.empty()&&room.empty())throw std::runtime_error("Invalid LAN room code");
    if(room.empty()&&(!voice_private_ip(cfg->local)||!voice_private_ip(cfg->peer)||cfg->local==cfg->peer))
        throw std::runtime_error("Invalid manual LAN addresses");
    VoiceState state;state.muted=controls.muted.load();NetEvent wake;
    controls.room_status=room.empty()?0:1;
    std::jthread network([&]{
        retry_transport(state,controls,wake.h,[&]{
            if(!room.empty()){room_cycle(state,wake.h,room,controls);return;}
            NetRuntime runtime;NetSocket socket;
            auto local=voice_address(cfg->local),peer=voice_address(cfg->peer);
            bind_voice(socket.s,local);checked(connect(socket.s,reinterpret_cast<const sockaddr*>(&peer),sizeof(peer)),"Voice UDP connect");
            std::atomic<bool> transport_stop{false};network_worker(state,socket.s,wake.h,true,&transport_stop);
        });
    });
    std::string result;
    try{result=virtual_audio_test(mic,hp,game,feed,vmic,600,100,&controls,&state,wake.h);}
    catch(...){state.stop=true;SetEvent(wake.h);network.join();throw;}
    state.stop=true;SetEvent(wake.h);network.join();
    if(!state.error.empty())throw std::runtime_error(state.error);
    std::ostringstream report;
    report<<"{\"route\":"<<result<<",\"lan\":{\"auto_room\":"<<(room.empty()?"false":"true")<<",\"room_status\":"<<controls.room_status.load()<<",\"connections\":"<<state.connections.load()
      <<",\"disconnects\":"<<state.disconnects.load()<<",\"hello_ack_rtt_us\":"<<state.hello_rtt_us.load()<<",\"transport_failures\":"<<state.network_failures.load()<<",\"confirmed_sequence_missing\":"<<state.confirmed_missing.load()<<",\"unique_received_packets\":"<<state.unique_packets.load()<<",\"send_drops\":"<<state.send_drop.load()<<",\"sent_packets\":"<<state.sent.load()
      <<",\"received_packets\":"<<state.received.load()<<",\"concealed\":"<<state.concealed.load()
      <<",\"capture_queue_drops\":"<<state.capture_drop.load()<<",\"receive_queue_drops\":"<<state.receive_drop.load()<<",\"stale_receive_drops\":"<<state.stale_receive.load()<<",\"late_packets\":"<<state.late.load()<<",\"trimmed_blocks\":"<<state.trimmed.load()<<",\"resyncs\":"<<state.resync.load()<<",\"tail_hold_frames\":"<<state.held_frames.load()<<",\"tail_hold_events\":"<<state.hold_events.load()<<",\"queue_frames\":"<<state.queue_frames.load()<<",\"rate_correction_ppm\":"<<number(state.rate_ppm.load())<<",\"jitter_ms\":"<<number(state.jitter_ms.load())<<"}}";
    return report.str();
}

}
