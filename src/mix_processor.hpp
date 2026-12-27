#pragma once
#include <algorithm>
#include <cmath>
#include "audio_studio.hpp"
#include "advanced_mix.hpp"
namespace pm {
struct MixStereo { float left = 0.0f; float right = 0.0f; };
inline float mix_sample(float x) noexcept { return std::isfinite(x) ? std::clamp(x, -1.0f, 1.0f) : 0.0f; }
// Smoothed, finite-safe stereo output gain. Owned by the audio thread.
class StereoGain { float current_ = 1.0f, target_ = 1.0f; public: void set_gain(float g) noexcept { target_ = std::isfinite(g) ? std::clamp(g, 0.0f, 2.0f) : 0.0f; } MixStereo process(MixStereo in) noexcept { current_ += (target_ - current_) / 240.0f; return {mix_sample(mix_sample(in.left) * current_), mix_sample(mix_sample(in.right) * current_)}; } };

// Per-frame, allocation-free mixer. All methods must run on the audio thread.
class MixProcessor {
public:
  // balance: -1 = game only, 0 = both, +1 = chat only.
  void set_balance(float b) noexcept { b = std::isfinite(b) ? std::clamp(b, -1.0f, 1.0f) : 0.0f; game_target_ = 1.0f - std::max(0.0f, b); chat_target_ = 1.0f + std::min(0.0f, b); }
  void set_levels(float game,float chat,float master) noexcept {
    auto safe=[](float v){return std::isfinite(v)?std::clamp(v,0.0f,2.0f):0.0f;};
    game_target_=safe(game);chat_target_=safe(chat);master_target_=safe(master);
  }
  void set_advanced_levels(float game,float chat,float master,float balance,float peer) noexcept {
    balance=std::isfinite(balance)?std::clamp(balance,-1.f,1.f):0.f;
    peer=std::isfinite(peer)?std::clamp(peer,0.f,1.5f):1.f;
    set_levels(game*(1.f-std::max(0.f,balance)),chat*peer*(1.f+std::min(0.f,balance)),master);
  }
  void set_duck(float depth) noexcept {duck_depth_=depth;}
  void set_mic_gain(float g) noexcept { mic_target_ = std::isfinite(g) ? std::clamp(g, 0.0f, 2.0f) : 0.0f; }
  void set_muted(bool muted) noexcept { muted_ = muted; }
  MixStereo mix(MixStereo game, float chat, bool protect=false) noexcept {
        game_gain_ += (game_target_ - game_gain_) / 240.0f; chat_gain_ += (chat_target_ - chat_gain_) / 240.0f;
        master_gain_ += (master_target_ - master_gain_) / 240.0f;
        chat = mix_sample(chat);
        const float duck=duck_.process(chat*chat_gain_*master_gain_,duck_depth_);
        const float g=game_gain_*duck;
        const float l=(mix_sample(game.left)*g+chat*chat_gain_)*master_gain_;
        const float r=(mix_sample(game.right)*g+chat*chat_gain_)*master_gain_;
        if(!protect&&protection_==0.f)return {mix_sample(l),mix_sample(r)};
        protection_=std::clamp(protection_+(protect?1.f:-1.f)/480.f,0.f,1.f);
        return {mix_sample(mix_sample(l)+(studio_protect(l)-mix_sample(l))*protection_),
                mix_sample(mix_sample(r)+(studio_protect(r)-mix_sample(r))*protection_)};
  }
  float microphone(float sample) noexcept {
        mic_gain_ += (mic_target_ - mic_gain_) / 240.0f;
        return muted_ ? 0.0f : mix_sample(mix_sample(sample) * mic_gain_);
  }
private:
  float game_gain_ = 1.0f, chat_gain_ = 1.0f, mic_gain_ = 1.0f;
  float game_target_ = 1.0f, chat_target_ = 1.0f, mic_target_ = 1.0f;
  float master_gain_=1.0f,master_target_=1.0f,protection_=0.f;
  bool muted_ = false;
  VoiceDuck duck_;float duck_depth_=0;
};
}
