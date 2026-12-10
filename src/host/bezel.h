#pragma once
#include "sdl_compat.h"
#include "telemetry.h"
#include <cstdint>
#include <vector>

struct BezelConfig {
    bool enabled = true;
    bool anim_controls = true;
    bool status_strip = true;
    int scanlines = 0; // 0 = off, 1 = subtle, 2 = strong
};

// 16:9 cabinet bezel for Bubble Bobble II: the supplied cabinet side art (a green
// dragon panel on the left, a blue dragon panel on the right) either side of a 4:3
// game aperture, with an optional live control overlay and a host status strip.
// The art is loaded from assets/bezel-left.bmp and assets/bezel-right.bmp; when
// those files are missing a procedural bubble panel is drawn instead, so the
// bezel never blocks playing.
class BezelRenderer {
public:
    BezelRenderer() = default;
    ~BezelRenderer();

    BezelRenderer(const BezelRenderer&) = delete;
    BezelRenderer& operator=(const BezelRenderer&) = delete;

    // True when the bezel is enabled and the output is wide enough for side panels.
    bool is_active(int out_w, int out_h, const BezelConfig& cfg) const;

    // Game aperture in output pixels: maximised vertically, ~76 % of the width at 16:9.
    SDL_FRect compute_game_rect(int out_w, int out_h, const BezelConfig& cfg) const;

    // Draws the chassis, side art, overlays and optional scanlines. Call after the game texture.
    void render(SDL_Renderer* ren, int out_w, int out_h,
                const SDL_FRect& game_rect,
                const GameTelemetry& tel,
                const BezelConfig& cfg,
                float time_s);

    void release();

private:
    static constexpr int kChassisW = 1280;
    static constexpr int kChassisH = 720;
    static constexpr int kPanelW = 189;   /* 16:9 chassis side panel (compute_game_rect at 1280x720) */
    static constexpr int kPanelH = 720;

    SDL_Texture* chassis_tex_ = nullptr;
    SDL_Texture* left_art_ = nullptr;
    SDL_Texture* right_art_ = nullptr;
    bool art_tried_ = false;

    void ensure_textures(SDL_Renderer* ren);
    void bake_chassis(std::vector<uint32_t>& px, int w, int h) const;
    void bake_side_art(std::vector<uint32_t>& px, int w, int h, bool left) const;
    void draw_controls(SDL_Renderer* ren, const SDL_FRect& panel,
                       const GameTelemetry& tel, float time_s) const;
    void draw_status(SDL_Renderer* ren, const SDL_FRect& gap,
                     const GameTelemetry& tel, float time_s) const;
    void draw_scanlines(SDL_Renderer* ren, const SDL_FRect& game, int strength) const;
};
