#pragma once
#include <cstdint>

// Host-side state shown by the 16:9 bezel: live controls plus the numbers the host
// already knows (fps, frame time, audio queue, native-call counters).
//
// 0.0.1 deliberately does NOT read game work RAM here. The bublbob2 RAM map used by
// the decompilation (players at A5-0x36B8, bubbles at A5-0x66B8, ...) has not yet been
// validated on a running ROM in this build environment, and a bezel that shows guessed
// numbers is worse than one that shows none. Score/lives/round are scheduled for 0.0.2
// once captures exist; see docs/PLAN.md.
struct GameTelemetry {
    // Live controls, true = pressed (derived from the active-low input words).
    bool up = false, down = false, left = false, right = false;
    bool btn1 = false, btn2 = false, btn3 = false, btn4 = false;
    bool start = false, coin = false;

    // Host performance / status.
    float fps = 0.0f;
    float emu_ms = 0.0f;
    float render_ms = 0.0f;
    float audio_ms = 0.0f;
    int render_scale = 1;
    bool hd_textures = false;
    bool native_active = false;        // at least one translated routine is hooked
    unsigned long long native_calls = 0;
    unsigned long long native_bailouts = 0;
    unsigned long long frame = 0;

    void update_inputs(uint16_t in0, uint16_t in1, uint8_t coin_pins) {
        up    = (in1 & (1u << 0)) == 0;
        down  = (in1 & (1u << 1)) == 0;
        left  = (in1 & (1u << 2)) == 0;
        right = (in1 & (1u << 3)) == 0;
        btn1  = (in0 & (1u << 0)) == 0;
        btn2  = (in0 & (1u << 1)) == 0;
        btn3  = (in0 & (1u << 2)) == 0;
        btn4  = (in0 & (1u << 3)) == 0;
        start = (in0 & (1u << 12)) == 0;
        coin  = (coin_pins & 0x10u) == 0;
    }
};
