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

    // Game aperture in output pixels: the 4:3 aperture takes the full height, so the cabinet art
    // reaches the top and bottom edges and the panels cover everything the aperture leaves over.
    SDL_FRect compute_game_rect(int out_w, int out_h, const BezelConfig& cfg) const;

    // Draws the chassis, side art, overlays and optional scanlines. Call after the game texture.
    void render(SDL_Renderer* ren, int out_w, int out_h,
                const SDL_FRect& game_rect,
                const GameTelemetry& tel,
                const BezelConfig& cfg,
                float time_s);

    void release();

private:
    static constexpr int kPanelW = 189;   /* 16:9 chassis side panel (compute_game_rect at 1280x720) */
    static constexpr int kPanelH = 720;

    SDL_Texture* left_art_ = nullptr;    // cabinet art + chassis + CRT bevel, baked to panel size
    SDL_Texture* right_art_ = nullptr;
    std::vector<uint32_t> left_src_, right_src_;   // the source bitmaps, kept for a resize
    int src_w_ = 0, src_h_ = 0;
    int fit_w_ = 0, fit_h_ = 0;          // panel size the fitted textures were built for
    bool fit_left_hud_ = false;
    bool fit_right_hud_ = false;
    bool art_tried_ = false;

    static float hud_plate_height(float panel_w, float panel_h);
    void ensure_textures(SDL_Renderer* ren, int panel_w, int panel_h,
                         bool left_hud, bool right_hud);
    void bake_side_art(std::vector<uint32_t>& px, int w, int h, bool left) const;
    void draw_crt_frame(SDL_Renderer* ren, const SDL_FRect& game) const;
    void draw_controls(SDL_Renderer* ren, const SDL_FRect& panel,
                       const GameTelemetry& tel, float time_s) const;
    // Score / high score / lives / round and the host status, on the right panel.
    void draw_stats(SDL_Renderer* ren, const SDL_FRect& panel,
                    const GameTelemetry& tel, float time_s) const;
    void draw_scanlines(SDL_Renderer* ren, const SDL_FRect& game, int strength) const;
};
