#pragma once
#include "audio.hpp"
#include <array>
#include <string_view>
namespace pm {
enum class CableRole { none, game, feed, microphone, game_capture };
inline constexpr std::array<CableRole,4> cable_roles{CableRole::game,CableRole::feed,CableRole::microphone,CableRole::game_capture};
inline const char* cable_label(CableRole role) {
    switch(role){case CableRole::game:return "PowerMix Headphones";case CableRole::feed:return "PowerMix Internal Mic Feed";
    case CableRole::microphone:return "PowerMix Microphone";case CableRole::game_capture:return "PowerMix Internal Game Capture";default:return "";}
}
inline CableRole cable_role(const Endpoint& ep) {
    // Adapter identity is independent of the editable endpoint friendly name.
    if((ep.adapter=="Virtual Cable 01" || ep.adapter=="PowerMix Headphones"))return ep.capture?CableRole::game_capture:CableRole::game;
    if((ep.adapter=="Virtual Cable 02" || ep.adapter=="PowerMix Microphone"))return ep.capture?CableRole::microphone:CableRole::feed;
    // Compatibility for older Windows property stores only with the original exact name.
    if(ep.adapter.empty()){
        if(ep.name==(ep.capture?"Microphone (Virtual Cable 01)":"Speakers (Virtual Cable 01)"))return ep.capture?CableRole::game_capture:CableRole::game;
        if(ep.name==(ep.capture?"Microphone (Virtual Cable 02)":"Speakers (Virtual Cable 02)"))return ep.capture?CableRole::microphone:CableRole::feed;
    }
    return CableRole::none;
}
inline bool branded_endpoint(const Endpoint& ep){auto r=cable_role(ep);return r!=CableRole::none&&(ep.name==cable_label(r)||ep.description==cable_label(r));}
inline const Endpoint* unique_cable(const std::vector<Endpoint>& eps,CableRole role){
    const Endpoint* result=nullptr;for(const auto& ep:eps)if(cable_role(ep)==role){if(result)return nullptr;result=&ep;}return result;
}
}
