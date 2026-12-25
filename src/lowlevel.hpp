#pragma once
#include "audio.hpp"
namespace pm {
std::string lowlevel_audio(const Endpoint& mic,const Endpoint& headphones,int sweep_seconds,int verify_seconds);
std::string scheduling_stage(const Endpoint& mic,const Endpoint& headphones,int seconds,int stage);
std::string wavert_stage(const Endpoint& mic,const Endpoint& headphones,int seconds,int stage);
std::string ks_inventory(const Endpoint& mic,const Endpoint& headphones,bool allocate);
}
