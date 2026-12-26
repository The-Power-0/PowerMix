#include "virtual_identity.hpp"
#include <iostream>
int main(){
    using namespace pm;
    Endpoint game;game.id=L"game";game.name="Speakers (Virtual Cable 01)";game.adapter="Virtual Cable 01";
    Endpoint feed;feed.id=L"feed";feed.name="PowerMix Internal Mic Feed";feed.adapter="Virtual Cable 02";
    Endpoint mic;mic.id=L"mic";mic.name="PowerMix Microphone";mic.adapter="Virtual Cable 02";mic.capture=true;
    Endpoint capture=game;capture.id=L"capture";capture.capture=true;capture.name="Renamed by user";
    Endpoint physical;physical.name="PowerMix Microphone";physical.adapter="Realtek Audio";physical.capture=true;
    std::vector<Endpoint> eps{game,feed,mic,capture,physical};
    if(cable_role(physical)!=CableRole::none || cable_role(capture)!=CableRole::game_capture || !branded_endpoint(mic))return 1;
    if(!unique_cable(eps,CableRole::game)||!unique_cable(eps,CableRole::feed)||!unique_cable(eps,CableRole::microphone))return 2;
    eps.push_back(game);if(unique_cable(eps,CableRole::game))return 3;
    game.adapter.clear();if(cable_role(game)!=CableRole::game)return 4;
    game.name="PowerMix Headphones";if(cable_role(game)!=CableRole::none)return 5;
    game.adapter="PowerMix Headphones";game.name="Speakers (PowerMix Headphones)";game.description="PowerMix Headphones";
    if(cable_role(game)!=CableRole::game || !branded_endpoint(game))return 6;
    mic.adapter="PowerMix Microphone";mic.name="Microphone (PowerMix Microphone)";
    if(cable_role(mic)!=CableRole::microphone)return 7;
    if(cable_role(physical)!=CableRole::none)return 8;
    std::cout<<"Virtual endpoint identity and ambiguity tests passed.\n";
}
