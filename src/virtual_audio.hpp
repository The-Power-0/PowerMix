#pragma once
#include "audio.hpp"
#include <atomic>
namespace pm {
struct LocalRouteControls { std::atomic<unsigned> mic_gain{100}; std::atomic<unsigned> game_gain{100}; std::atomic<bool> muted{false}; std::atomic<bool> stop{false}; };
// Only the first-party virtual endpoint path; the LAN engine is unchanged.
std::string virtual_audio_test(const Endpoint& mic,const Endpoint& headphones,const Endpoint& game,const Endpoint& feed,const Endpoint& virtual_mic,int seconds,unsigned gain, LocalRouteControls* controls=nullptr);
}
