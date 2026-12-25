#pragma once
#include "audio.hpp"
#include <chrono>
#include <cstdint>
namespace pm {
struct MixedCaptureResult {
    bool functional=false,strict=false,safe=true;
    std::chrono::steady_clock::time_point start{},end{};
    std::string json;
};
MixedCaptureResult wasapi_capture_diagnostic(const Endpoint& mic,int seconds,uintptr_t mask);

MixedCaptureResult final_wasapi_diagnostic(const Endpoint& mic,const Endpoint& hp,int seconds,int workers);
std::string acoustic_calibration(const Endpoint& mic,const Endpoint& hp);
std::string lowlevel_audio(const Endpoint& mic,const Endpoint& headphones,int sweep_seconds,int verify_seconds);
std::string scheduling_stage(const Endpoint& mic,const Endpoint& headphones,int seconds,int stage);
std::string wavert_stage(const Endpoint& mic,const Endpoint& headphones,int seconds,int stage);
std::string ks_inventory(const Endpoint& mic,const Endpoint& headphones,bool allocate);
}
