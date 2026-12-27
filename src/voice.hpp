#pragma once
#include "audio.hpp"
#include "voice_math.hpp"
#include "voice_prefs.hpp"
#include <string>
#include <vector>
#include <mutex>
namespace pm {
struct VoiceState {
    VoiceSpsc<VoiceBlock,32> outgoing,incoming;
    std::atomic<bool> stop{false},connected{false},capture_ready{false},render_ready{false},muted{false},ever_connected{false};
    std::atomic<unsigned> network_failures{0},retry_delay_ms{0},hello_rtt_us{0};
    std::atomic<uint64_t> epoch{0},connections{0},disconnects{0};
    std::atomic<uint64_t> sent{0},received{0},send_drop{0},receive_drop{0},bad{0},capture_drop{0},capture_discontinuities{0},capture_frames{0},render_frames{0},render_waits{0},concealed{0},late{0},duplicates{0},trimmed{0},resync{0},queue_frames{0},target_packets{0},held_frames{0},hold_events{0},stale_send{0},stale_receive{0},unique_packets{0},network_duplicates{0},network_reordered{0},confirmed_missing{0},network_too_old{0};
    std::atomic<double> capture_ms{0},render_ms{0},jitter_ms{0},rate_ppm{0},jitter_peak_ms{0};
    std::mutex mutex;std::string error,capture_format,render_format;
    void fail(const std::string& e){std::lock_guard<std::mutex> l(mutex);if(error.empty())error=e;stop=true;}
};
void voice_capture_worker(const Endpoint&,VoiceState&,void* wake);
void voice_render_worker(const Endpoint&,VoiceState&,bool stable,unsigned gain);
std::vector<std::string> discover_voice_peers(const std::string& local);
bool voice_udp_selftest();
std::string voice_session(const Endpoint& mic,const Endpoint& headphones,const VoiceConfig&);
}
