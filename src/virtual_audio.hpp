#pragma once
#include "audio.hpp"
#include <atomic>
#include "voice_prefs.hpp"
#include "audio_studio.hpp"
namespace pm {
struct LocalRouteControls { std::atomic<bool> meters_enabled{true},competitive_active{false}; std::atomic<unsigned> ui_timer_ms{100},render_cadence_permille{0}; std::atomic<uint64_t> ui_ticks{0},ui_quiet_ticks{0},meter_suspends{0},mic_progress_ms{0},render_progress_ms{0},mic_live_frames{0},render_live_frames{0},mic_live_discontinuities{0},render_live_lock_misses{0}; std::atomic<unsigned> lan_retry_ms{0},lan_failures{0},lan_jitter_us{0},lan_rtt_us{0},lan_queue_frames{0},lan_target_packets{0},audio_retries{0}; std::atomic<uint64_t> lan_connections{0},lan_disconnects{0},lan_received{0},lan_missing{0},lan_concealed{0},lan_send_drops{0},lan_receive_drops{0}; std::atomic<uint32_t> locked_room_ip{0}; std::atomic<bool> audio_recovering{false}; std::atomic<int> balance{0}; std::atomic<unsigned> duck_depth{0}, peer_gain{100}; std::atomic<unsigned> game_eq{studio_flat}, chat_eq{studio_flat}, mic_eq{studio_flat}; std::atomic<bool> peak_protection{false}; std::atomic<unsigned> room_status{0}, playback_recoveries{0}, playback_period_us{0}; std::atomic<bool> playback_recovering{false}, playback_timer{false}; std::atomic<unsigned> game_peak{0}, chat_peak{0}, output_peak{0}, mic_peak{0}; std::atomic<unsigned> mic_gain{100}; std::atomic<bool> mic_bypass{false}, mic_gate{true}, mic_tone{false}, mic_monitor{false}, gate_open{false}; std::atomic<int> gate_db{-38}; std::atomic<unsigned> raw_mic_peak{0}; std::atomic<unsigned> game_gain{100}, chat_gain{100}, master_gain{75}; std::atomic<bool> muted{false}; std::atomic<bool> stop{false}, ready{false}, connected{false}; };
std::string generate_room_code();
struct VoiceState;
// Local-only diagnostic, or combined route with an optional peer state.
std::string virtual_audio_test(const Endpoint& mic,const Endpoint& headphones,const Endpoint& game,const Endpoint& feed,const Endpoint& virtual_mic,int seconds,unsigned gain, LocalRouteControls* controls=nullptr, VoiceState* voice=nullptr, void* wake=nullptr);
std::string mix_session(const Endpoint& mic,const Endpoint& headphones,const Endpoint& game,const Endpoint& feed,const Endpoint& virtual_mic,const VoiceConfig* peer,LocalRouteControls& controls);
}
