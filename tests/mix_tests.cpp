#include "mix_processor.hpp"
#include <cmath>
#include <iostream>
#include <limits>
int main() {
    bool ok = true;
    auto check = [&](bool value, const char* name) { if (!value) { std::cerr << name << '\n'; ok = false; } };
    auto near = [](float a, float b) { return std::abs(a - b) < 0.001f; };
    pm::MixProcessor p;
    auto frame = p.mix({0.25f, -0.25f}, 0.5f);
    check(near(frame.left, 0.75f) && near(frame.right, 0.25f), "center stereo mix");
    frame = p.mix({1.0f, -1.0f}, 1.0f);
    check(near(frame.left, 1.0f) && near(frame.right, 0.0f), "output clamp");
    p.set_balance(-1.0f);
    frame = p.mix({0.2f, 0.2f}, 0.4f);
    check(frame.left > 0.2f && frame.left < 0.6f, "balance smoothing");
    for (int i = 0; i < 4800; ++i) frame = p.mix({0.2f, 0.2f}, 0.4f);
    check(near(frame.left, 0.2f), "game-only balance");
    p.set_balance(1.0f);
    for (int i = 0; i < 4800; ++i) frame = p.mix({0.2f, 0.2f}, 0.4f);
    check(near(frame.left, 0.4f), "chat-only balance");
    pm::MixProcessor mic;
    check(near(mic.microphone(0.5f), 0.5f), "default mic gain");
    mic.set_muted(true);
    check(mic.microphone(1.0f) == 0.0f, "immediate mute");
    mic.set_muted(false); mic.set_mic_gain(2.0f);
    float sample = 0.0f;
    for (int i = 0; i < 4800; ++i) sample = mic.microphone(0.75f);
    check(near(sample, 1.0f), "mic gain clamp");
    const float nan = std::numeric_limits<float>::quiet_NaN();
    check(mic.microphone(nan) == 0.0f, "nonfinite microphone");
    pm::MixProcessor safe;
    frame = safe.mix({nan, 0.25f}, nan);
    check(near(frame.left, 0.0f) && near(frame.right, 0.25f), "nonfinite mix input");
    safe.set_balance(nan); safe.set_mic_gain(nan);
    for (int i = 0; i < 4800; ++i) sample = safe.microphone(0.5f);
    check(near(sample, 0.0f), "nonfinite gain fails silent");
    pm::StereoGain game;
    frame = game.process({0.5f, -0.25f});
    check(near(frame.left, 0.5f) && near(frame.right, -0.25f), "default stereo gain");
    game.set_gain(2.0f);
    frame = game.process({0.5f, -0.25f});
    check(frame.left > 0.5f && frame.left < 1.0f, "stereo gain smoothing");
    for (int i = 0; i < 4800; ++i) frame = game.process({0.75f, -0.25f});
    check(near(frame.left, 1.0f) && near(frame.right, -0.5f), "stereo gain and clamp");
    frame = game.process({nan, 0.25f});
    check(near(frame.left, 0.0f) && std::isfinite(frame.right), "nonfinite stereo input");
    game.set_gain(nan);
    for (int i = 0; i < 4800; ++i) frame = game.process({0.5f, -0.5f});
    check(near(frame.left, 0.0f) && near(frame.right, 0.0f), "nonfinite stereo gain fails silent");
    
    pm::MixProcessor levels;
    levels.set_levels(1,0,0.5f);
    for(int i=0;i<4800;++i)frame=levels.mix({0.6f,-0.2f},0.9f);
    check(near(frame.left,0.3f)&&near(frame.right,-0.1f),"game only, master and stereo separation");
    levels.set_levels(0,1,1);
    for(int i=0;i<4800;++i)frame=levels.mix({0.9f,-0.9f},0.25f);
    check(near(frame.left,0.25f)&&near(frame.right,0.25f),"chat only");
    levels.set_muted(true);check(levels.microphone(0.9f)==0,"microphone mute");
    return ok ? 0 : 1;
}
