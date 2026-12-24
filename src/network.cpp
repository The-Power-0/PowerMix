#include "network.hpp"
#include "core.hpp"
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <bcrypt.h>
#include <array>
#include <chrono>
#include <iostream>
#include <thread>
#include <cstring>

namespace pm {
namespace {
using Clock=std::chrono::steady_clock;
constexpr unsigned short port=47470;
using Packet=std::array<unsigned char,24>;
constexpr unsigned char magic[4]={'P','M','L','1'};
struct Winsock {
    Winsock(){WSADATA d{};if(WSAStartup(MAKEWORD(2,2),&d)!=0)throw std::runtime_error("WSAStartup failed");}
    ~Winsock(){WSACleanup();}
};
struct Socket {
    SOCKET s=socket(AF_INET,SOCK_DGRAM,IPPROTO_UDP);
    Socket(){if(s==INVALID_SOCKET)throw std::runtime_error("UDP socket failed");}
    ~Socket(){closesocket(s);}
};
bool private_ip(IN_ADDR a) {
    uint32_t ip=ntohl(a.S_un.S_addr);
    return (ip>>24)==10 || (ip>>24)==127 || (ip>>20)==0xac1 ||
           (ip>>16)==0xc0a8 || (ip>>16)==0xa9fe;
}
sockaddr_in address(const std::string& ip) {
    sockaddr_in a{};a.sin_family=AF_INET;a.sin_port=htons(port);
    if(InetPtonA(AF_INET,ip.c_str(),&a.sin_addr)!=1 || !private_ip(a.sin_addr))
        throw std::runtime_error("Use a numeric private LAN IPv4 address (or 127.0.0.1 for local testing)");
    return a;
}
void netcheck(int code,const char* msg){if(code==SOCKET_ERROR)throw std::runtime_error(std::string(msg)+": "+std::to_string(WSAGetLastError()));}
bool readable(SOCKET s,int milliseconds) {
    fd_set f;FD_ZERO(&f);FD_SET(s,&f);timeval t{milliseconds/1000,(milliseconds%1000)*1000};
    int r=select(0,&f,nullptr,nullptr,&t);netcheck(r,"select");return r>0;
}
}
void listen_lan(const std::string& local,int seconds) {
    Winsock w;Socket s;auto a=address(local);
    // Exclusive bind avoids silently sharing a port with another listener.
    BOOL yes=TRUE;netcheck(setsockopt(s.s,SOL_SOCKET,SO_EXCLUSIVEADDRUSE,reinterpret_cast<char*>(&yes),sizeof(yes)),"SO_EXCLUSIVEADDRUSE");
    netcheck(bind(s.s,reinterpret_cast<sockaddr*>(&a),sizeof(a)),"bind");
    std::cout<<"LAN diagnostic listener on "<<local<<":"<<port<<" for "<<seconds<<" seconds.\n"
             <<"Only fixed-size test packets are echoed. No audio or identifiers are transmitted.\n";
    auto end=Clock::now()+std::chrono::seconds(seconds);unsigned echoed=0;
    while(Clock::now()<end) {
        if(!readable(s.s,100))continue;
        std::array<unsigned char,256> b{};sockaddr_in peer{};int len=sizeof(peer);
        int n=recvfrom(s.s,reinterpret_cast<char*>(b.data()),int(b.size()),0,reinterpret_cast<sockaddr*>(&peer),&len);
        if(n==SOCKET_ERROR){int err=WSAGetLastError();if(err==WSAEMSGSIZE||err==WSAECONNRESET)continue;netcheck(n,"recvfrom");}
        if(n!=int(Packet{}.size())||!private_ip(peer.sin_addr)||std::memcmp(b.data(),magic,4)!=0)continue;
        int sent=sendto(s.s,reinterpret_cast<const char*>(b.data()),n,0,reinterpret_cast<const sockaddr*>(&peer),len);
        if(sent==n)++echoed;
    }
    std::cout<<"Listener closed. Echoed "<<echoed<<" diagnostic packets.\n";
}
std::string ping_lan(const std::string& peer) {
    Winsock w;Socket s;auto a=address(peer);
    netcheck(connect(s.s,reinterpret_cast<const sockaddr*>(&a),sizeof(a)),"UDP connect");
    Packet request{};std::memcpy(request.data(),magic,4);
    if(BCryptGenRandom(nullptr,request.data()+4,16,BCRYPT_USE_SYSTEM_PREFERRED_RNG)!=0)
        throw std::runtime_error("System random generator failed");
    std::vector<double> rtts,jitter;
    constexpr unsigned attempts=100;
    unsigned lost=0;double prior=0;bool prior_valid=false;
    for(unsigned i=0;i<attempts;i++){
        // Nonce plus sequence allows stale datagrams to be ignored.
        uint32_t seq=htonl(i);std::memcpy(request.data()+20,&seq,4);
        auto sent=Clock::now();auto deadline=sent+std::chrono::milliseconds(250);
        int n=send(s.s,reinterpret_cast<char*>(request.data()),int(request.size()),0);
        if(n==SOCKET_ERROR){if(WSAGetLastError()==WSAECONNRESET){++lost;prior_valid=false;continue;}netcheck(n,"send");}
        bool ok=false;
        while(Clock::now()<deadline){
            auto remaining=std::chrono::duration_cast<std::chrono::milliseconds>(deadline-Clock::now()).count();
            if(!readable(s.s,int(std::max<int64_t>(1,remaining))))break;
            std::array<unsigned char,256> response{};
            int got=recv(s.s,reinterpret_cast<char*>(response.data()),int(response.size()),0);
            if(got==SOCKET_ERROR){auto err=WSAGetLastError();if(err==WSAECONNRESET)break;if(err==WSAEMSGSIZE)continue;netcheck(got,"recv");}
            if(got!=int(request.size())||std::memcmp(response.data(),request.data(),request.size())!=0)continue;
            double rtt=std::chrono::duration<double,std::milli>(Clock::now()-sent).count();
            rtts.push_back(rtt);if(prior_valid)jitter.push_back(std::abs(rtt-prior));prior=rtt;prior_valid=true;ok=true;break;
        }
        if(!ok){++lost;prior_valid=false;}
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    std::ostringstream o;
    o<<"{\"attempted\":"<<attempts<<",\"received\":"<<rtts.size()<<",\"lost\":"<<lost
     <<",\"loss_percent\":"<<number(100.0*lost/attempts)<<",\"rtt_min_ms\":"<<number(percentile(rtts,0))
     <<",\"rtt_p50_ms\":"<<number(percentile(rtts,.5))<<",\"rtt_p95_ms\":"<<number(percentile(rtts,.95))
     <<",\"rtt_p99_ms\":"<<number(percentile(rtts,.99))<<",\"rtt_max_ms\":"<<number(percentile(rtts,1))
     <<",\"successive_rtt_delta_p95_ms\":"<<number(percentile(jitter,.95))
     <<",\"one_way_latency_measured\":false}";
    return o.str();
}
}
