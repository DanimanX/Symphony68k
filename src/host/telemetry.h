#pragma once
#include <cstddef>
#include <cstdint>

// Host-side state shown by the 16:9 bezel: live controls plus the numbers the host
// already knows (fps, frame time, audio queue, native-call counters) and the game state
// read from work RAM.
//
// The game-state offsets come from the decompilation and were confirmed against a
// running ROM by comparing them with the game's own on-screen HUD (see README):
//   A5+0x230/+0x234  player 1/2 score, a binary long in units of 10 points, so the
//                    displayed score is the RAM value * 10 (0x148 -> "3280").
//   A5+0x220         high score, same units (the ROM's defaults are 3000, 2500, ...,
//                    shown as "30000", "25000", ...).
//   A5+0x272/+0x273  player 1/2 lives (one small dragon per life on screen).
//   A5+0x104         round number 1..N: (round-1)/6 is the world (A, B, ...) and
//                    (round-1)%6+1 the round inside it, which is the "ROUND A-1" text.
//   A5-0x326B        game mode: 2 while a game is being played.
// A5 is 0x408000 in this game, so all of the above live at 0x408000-relative addresses.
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

    // Game state (work RAM).
    unsigned long long score = 0;       // player 1, already *10 (the on-screen value)
    unsigned long long hiscore = 0;     // *10 like the score
    int lives = 0;                      // player 1
    int round = 0;                      // 1-based round number, 0 = not in a game
    int world = 0;                      // 0 = A, 1 = B, ...
    int round_in_world = 0;             // 1..6
    bool playing = false;

    void update_game_state(const uint8_t* wram) {
        auto be32 = [&](size_t o) {
            return ((uint32_t)wram[o] << 24) | ((uint32_t)wram[o + 1] << 16)
                 | ((uint32_t)wram[o + 2] << 8) | wram[o + 3];
        };
        auto be16 = [&](size_t o) { return (unsigned)(wram[o] << 8 | wram[o + 1]); };
        score = (unsigned long long)be32(0x8230) * 10ull;   // A5+0x230
        hiscore = (unsigned long long)be32(0x8220) * 10ull; // A5+0x220
        lives = wram[0x8272];                                // A5+0x272
        const unsigned raw = be16(0x8104);                   // A5+0x104
        playing = wram[0x4D95] == 2;                         // A5-0x326B game mode
        /* A5+0x104 is 1-based, but it sits at 0 while the entrance room is being shown (the stage script
           has not chosen the round yet), and the game still displays "ROUND A-1" then. */
        const unsigned r = raw ? raw : 1u;
        round = (int)r;
        world = (int)((r - 1u) / 6u);
        round_in_world = (int)((r - 1u) % 6u) + 1;
        if (score > hiscore) hiscore = score;                 // the ROM updates it a frame later
    }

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
