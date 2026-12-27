#pragma once
#include <cstdint>
#include <chrono>
namespace pm {
enum class CompetitiveMode:unsigned {off=0,auto_cs2=1,always=2};
struct UiPlan {bool active=false,meters=false,quiet=false;unsigned timer_ms=500;};
// Audio priorities, playback periods, DSP and network schedules are not inputs
// to this policy. Only UI work is reduced, and setup/calibration stay responsive.
constexpr UiPlan competitive_plan(CompetitiveMode mode,bool cs2,bool foreground,bool minimized,
                                  bool running,bool calibrating,bool preparing,bool starting) noexcept {
    const bool active=running&&(mode==CompetitiveMode::always||(mode==CompetitiveMode::auto_cs2&&cs2));
    const bool quiet=!calibrating&&(minimized||(active&&!foreground));
    return {active,running&&!quiet,quiet,(calibrating||preparing||starting||(running&&!quiet))?100u:500u};
}
enum class AudioHealth {idle,starting,recovering,warming,progressing,delayed,cadence_warning};
constexpr AudioHealth audio_health(bool running,bool ready,bool recovering,uint64_t now,uint64_t mic,uint64_t render,unsigned cadence) noexcept {
    if(!running)return AudioHealth::idle;
    if(recovering)return AudioHealth::recovering;
    if(!ready)return AudioHealth::starting;
    if(!mic||!render||mic>now||render>now)return AudioHealth::warming;
    if(now-mic>750||now-render>750)return AudioHealth::delayed;
    if(!cadence)return AudioHealth::warming;
    if(cadence<975||cadence>1025)return AudioHealth::cadence_warning;
    return AudioHealth::progressing;
}
inline uint64_t steady_millis() noexcept {
    return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
}
}
