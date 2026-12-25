#pragma once
#include "audio.hpp"
namespace pm {
std::string advanced_audio(const Endpoint& capture,const Endpoint& render,int seconds);
std::string bridge_audio(const Endpoint& cable,const Endpoint& render,const Endpoint& mic,int seconds,int gain_percent);
}
