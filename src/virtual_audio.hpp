#pragma once
#include "audio.hpp"
namespace pm {
// Only the first-party virtual endpoint path; the LAN engine is unchanged.
std::string virtual_audio_test(const Endpoint& mic,const Endpoint& headphones,const Endpoint& game,const Endpoint& feed,const Endpoint& virtual_mic,int seconds,unsigned gain);
}
