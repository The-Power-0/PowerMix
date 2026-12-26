#include "room.hpp"
#include <iostream>
#include <stdexcept>
using namespace pm;
void require(bool b,const char* msg){if(!b)throw std::runtime_error(msg);}
int main(){
    try {
        require(normalize_room("home")=="HOME"&&normalize_room("bad code").empty(),"room normalization");
        RoomOffer o;auto wire=encode_room({"HOME",123,456});
        require(decode_room(wire,o)&&o.room=="HOME"&&o.id==123&&o.target==456,"wire round trip");
        require(!decode_room(wire+"x",o)&&!decode_room("PMROOM2 HOME 0000000000000001 0000000000000000",o),"invalid packet");
        require(!decode_room(encode_room({"HOME",0,0}),o)&&!decode_room(encode_room({"HOME",123,123}),o),"invalid identity");
        RoomMatcher a(123),b(456);
        a.observe(2,{"HOME",456,0},100);b.observe(1,{"HOME",123,0},100);
        a.tick(100);b.tick(100);
        require(!a.target(1099)&&a.target(1100)==456&&!a.mutual(1100),"wait for mutual selection");
        a.observe(2,{"HOME",456,123},1100);b.observe(1,{"HOME",123,456},1100);
        a.tick(1100);b.tick(1100);
        require(a.mutual(1100)&&b.mutual(1100),"mutual pair");
        a.observe(3,{"HOME",789,0},1200);a.tick(1200);
        require(!a.target(2200)&&!a.mutual(2200),"ambiguous room rejected");
        a.tick(3701);require(a.peers.empty(),"stale offers expire");
        a.observe(2,{"HOME",456,789},3800);a.tick(3800);require(!a.target(5000),"occupied peer excluded");
        a.observe(1,{"HOME",123,0},3900);require(a.peers.empty(),"self excluded");
        std::cout<<"Room tests passed\n";
    }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}
