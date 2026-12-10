#include "bezel.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>

static constexpr float kPi = 3.14159265358979323846f;

// The cabinet side panels (artwork + carbon-fiber chassis + 3D CRT bevel molding) are baked once per
// window size and HUD visibility state, so rendering stays fast even on software/handheld renderers.
BezelRenderer::~BezelRenderer() {
    release();
}

void BezelRenderer::release() {
    if (left_art_)  { SDL_DestroyTexture(left_art_);  left_art_  = nullptr; }
    if (right_art_) { SDL_DestroyTexture(right_art_); right_art_ = nullptr; }
    fit_w_ = fit_h_ = 0;
    art_tried_ = false;
}

bool BezelRenderer::is_active(int out_w, int out_h, const BezelConfig& cfg) const {
    if (!cfg.enabled || out_w <= 0 || out_h <= 0) return false;
    return ((float)out_w / (float)out_h) >= 1.48f;
}

SDL_FRect BezelRenderer::compute_game_rect(int out_w, int out_h, const BezelConfig& cfg) const {
    if (!is_active(out_w, out_h, cfg)) {
        return SDL_FRect{0, 0, (float)out_w, (float)out_h};
    }
    // The cabinet fills the screen: the 4:3 aperture takes the whole height, so the art reaches the
    // top and bottom corners, and the two side panels take every pixel the aperture leaves over. Only
    // on very wide screens (beyond ~18:9) is the aperture width-capped so the panels stay usable.
    float gh = (float)out_h;
    float gw = gh * (4.0f / 3.0f);
    const float min_panel = (float)out_h * 0.10f;
    const float max_gw = (float)out_w - 2.0f * min_panel;
    if (gw > max_gw) {
        gw = max_gw;
        gh = gw * (3.0f / 4.0f);
    }
    return SDL_FRect{ ((float)out_w - gw) * 0.5f, ((float)out_h - gh) * 0.5f, gw, gh };
}

float BezelRenderer::hud_plate_height(float panel_w, float panel_h) {
    // Shared plate height for both left (controls) and right (arcade HUD) modules so the two side
    // panels stay visually balanced and the artwork below never collides with the HUD plates.
    return std::clamp(std::min(panel_h * 0.305f, panel_w * 1.45f), 110.0f, panel_h * 0.34f);
}

static inline int bezel_rim_width(int panel_w) {
    return std::clamp((int)std::lround((double)panel_w * 0.055), 6, 12);
}

static inline uint32_t pack_argb(int a, int r, int g, int b) {
    return ((uint32_t)std::clamp(a, 0, 255) << 24)
         | ((uint32_t)std::clamp(r, 0, 255) << 16)
         | ((uint32_t)std::clamp(g, 0, 255) << 8)
         |  (uint32_t)std::clamp(b, 0, 255);
}

static inline uint32_t blend_argb(uint32_t dst, int r, int g, int b, float a) {
    a = std::clamp(a, 0.0f, 1.0f);
    const int dr = (int)((dst >> 16) & 255);
    const int dg = (int)((dst >> 8) & 255);
    const int db = (int)(dst & 255);
    return pack_argb(255,
                     (int)(dr * (1.0f - a) + r * a + 0.5f),
                     (int)(dg * (1.0f - a) + g * a + 0.5f),
                     (int)(db * (1.0f - a) + b * a + 0.5f));
}

// Industrial dark carbon-fiber / brushed gunmetal cabinet chassis background.
static void fill_cabinet_chassis(std::vector<uint32_t>& px, int w, int h, bool left) {
    px.assign((size_t)w * (size_t)h, 0xFF0B0E14u);
    const int acc_r = left ? 38 : 42;
    const int acc_g = left ? 165 : 130;
    const int acc_b = left ? 105 : 205;

    for (int y = 0; y < h; ++y) {
        const float yn = (float)y / (float)std::max(1, h - 1);
        const float v_sheen = 1.0f - std::fabs(yn - 0.45f) * 0.45f;
        for (int x = 0; x < w; ++x) {
            // Distance from inner CRT edge (0 at CRT side, 1 at outer cabinet edge).
            const float from_crt = left ? (float)(w - 1 - x) / (float)std::max(1, w - 1)
                                        : (float)x / (float)std::max(1, w - 1);
            // Subtle diagonal 4x4 carbon-fiber weave pattern.
            const int pat = ((x + y) & 3);
            const int weave = (pat == 0) ? 5 : (pat == 2 ? -3 : 0);
            const int brushed = ((y & 1) == 0) ? 1 : -1;

            int r = (int)(13.0f + 7.0f * (1.0f - from_crt) * v_sheen) + weave + brushed;
            int g = (int)(17.0f + 9.0f * (1.0f - from_crt) * v_sheen) + weave + brushed;
            int b = (int)(23.0f + 12.0f * (1.0f - from_crt) * v_sheen) + weave + brushed;

            // Very faint dragon-colored ambient sheen near the inner CRT bezel edge.
            const float glow = std::max(0.0f, 1.0f - from_crt * 3.0f) * 0.09f;
            r += (int)(acc_r * glow);
            g += (int)(acc_g * glow);
            b += (int)(acc_b * glow);

            px[(size_t)y * (size_t)w + (size_t)x] = pack_argb(255, r, g, b);
        }
    }
}

// Bakes the 3D metallic CRT bezel molding and outer cabinet edge trim into the side panel texture.
static void bake_cabinet_bevels(std::vector<uint32_t>& px, int w, int h, bool left) {
    const int rim = bezel_rim_width(w);
    const int ar = left ? 68 : 72;
    const int ag = left ? 232 : 188;
    const int ab = left ? 140 : 255;

    for (int y = 0; y < h; ++y) {
        const float yn = (float)y / (float)std::max(1, h - 1);
        // Subtle vertical specular highlight along the metallic CRT molding.
        const float spec = 0.72f + 0.28f * std::sin(yn * kPi);

        // Outer screen-edge dark metallic cabinet bevel (2 px).
        for (int ox = 0; ox < std::min(3, w); ++ox) {
            const int x = left ? ox : (w - 1 - ox);
            const float dark = (ox == 0) ? 0.55f : (ox == 1 ? 0.28f : 0.12f);
            px[(size_t)y * (size_t)w + (size_t)x] = blend_argb(px[(size_t)y * (size_t)w + (size_t)x], 4, 6, 9, dark);
        }

        // Soft neon ambient bleed onto the art edge adjacent to the CRT rim.
        const int bleed = std::min(10, w - rim);
        for (int b = 0; b < bleed; ++b) {
            const int x = left ? (w - 1 - rim - b) : (rim + b);
            if (x < 0 || x >= w) continue;
            const float t = 1.0f - (float)b / (float)bleed;
            const float a = t * t * 0.22f * spec;
            px[(size_t)y * (size_t)w + (size_t)x] = blend_argb(px[(size_t)y * (size_t)w + (size_t)x], ar, ag, ab, a);
        }

        // Inner CRT bezel molding (rim pixels closest to the 4:3 game aperture).
        for (int i = 0; i < rim; ++i) {
            // d = 0 is right against the 4:3 game screen; d = rim-1 touches the artwork.
            const int x = left ? (w - 1 - i) : i;
            if (x < 0 || x >= w) continue;

            uint32_t c;
            if (i <= 1) {
                // Deep recessed CRT housing wall right beside the glass.
                c = pack_argb(255, 5, 7, 11);
            } else if (i == 2) {
                // Crisp inner dark metallic lip.
                c = pack_argb(255, 16, 22, 30);
            } else if (i == 3 || i == 4) {
                // Glowing neon dragon pinstripe (emerald left, sky-blue right).
                const float lum = (i == 3 ? 1.0f : 0.72f) * (0.85f + 0.15f * spec);
                c = pack_argb(255, (int)(ar * lum), (int)(ag * lum), (int)(ab * lum));
            } else if (i == rim - 1) {
                // Outer recessed seam groove separating molding from artwork.
                c = pack_argb(255, 8, 11, 16);
            } else {
                // Brushed gunmetal angled bevel.
                const float bt = (float)(i - 4) / (float)std::max(1, rim - 5);
                const float shade = (38.0f - 14.0f * bt) * spec;
                c = pack_argb(255, (int)(shade * 0.85f), (int)(shade * 0.96f), (int)(shade * 1.15f));
            }
            px[(size_t)y * (size_t)w + (size_t)x] = c;
        }
    }
}

// Fallback panel art (used when assets/bezel-*.bmp are missing): carbon chassis + rising iridescent bubbles.
void BezelRenderer::bake_side_art(std::vector<uint32_t>& px, int w, int h, bool left) const {
    fill_cabinet_chassis(px, w, h, left);
    const int br = left ? 56 : 64, bg = left ? 225 : 170, bb = left ? 155 : 250;

    // Soft ambient glow in the middle of the panel.
    for (int y = 0; y < h; ++y) {
        const float yn = (float)y / (float)std::max(1, h - 1);
        const float vglow = std::max(0.0f, 1.0f - std::fabs(yn - 0.58f) * 1.8f);
        for (int x = 0; x < w; ++x) {
            const float xn = (float)x / (float)std::max(1, w - 1);
            const float hglow = std::max(0.0f, 1.0f - std::fabs(xn - 0.5f) * 1.9f);
            const float a = vglow * hglow * 0.16f;
            if (a > 0.005f) {
                px[(size_t)y * (size_t)w + (size_t)x] = blend_argb(px[(size_t)y * (size_t)w + (size_t)x], br, bg, bb, a);
            }
        }
    }

    // Rising translucent iridescent bubbles with rim light and specular dot.
    for (int i = 0; i < 16; ++i) {
        const float fy = 0.34f + 0.041f * (float)i + 0.018f * std::sin((float)i * 1.9f);
        const float fx = 0.48f + 0.25f * std::sin((float)i * 2.4f + (left ? 0.3f : 1.7f));
        const float rad = (float)w * (0.065f + 0.018f * (float)(i % 5));
        const int cx = (int)(fx * (float)w), cy = (int)(fy * (float)h), ir = (int)std::ceil(rad);
        for (int dy = -ir; dy <= ir; ++dy) {
            for (int dx = -ir; dx <= ir; ++dx) {
                const float d2 = (float)(dx * dx + dy * dy) / (rad * rad);
                if (d2 > 1.0f) continue;
                const int xx = cx + dx, yy = cy + dy;
                if (xx < 0 || xx >= w || yy < 0 || yy >= h) continue;
                const float d = std::sqrt(d2);
                // Hollow translucent interior + bright iridescent rim.
                const float rim_a = std::pow(d, 2.8f) * 0.62f + 0.08f;
                const float sdx = ((float)dx / rad) + 0.36f;
                const float sdy = ((float)dy / rad) + 0.36f;
                const float spec = std::max(0.0f, 1.0f - std::sqrt(sdx * sdx + sdy * sdy) * 3.4f);
                uint32_t& dst = px[(size_t)yy * (size_t)w + (size_t)xx];
                dst = blend_argb(dst, br, bg, bb, rim_a * 0.65f);
                if (spec > 0.0f) dst = blend_argb(dst, 245, 255, 255, spec * spec * 0.85f);
            }
        }
    }
    bake_cabinet_bevels(px, w, h, left);
}

namespace {

static void fill_rect(SDL_Renderer* ren, float x, float y, float w, float h,
                      uint8_t r, uint8_t g, uint8_t b, uint8_t a = 255) {
    if (w <= 0.0f || h <= 0.0f) return;
    SDL_SetRenderDrawColor(ren, r, g, b, a);
    SDL_FRect rc{ x, y, w, h };
    SDL_RenderFillRect(ren, &rc);
}

static void draw_rect_outline(SDL_Renderer* ren, float x, float y, float w, float h,
                              uint8_t r, uint8_t g, uint8_t b, uint8_t a = 255) {
    fill_rect(ren, x, y, w, 1.0f, r, g, b, a);
    fill_rect(ren, x, y + h - 1.0f, w, 1.0f, r, g, b, a);
    fill_rect(ren, x, y + 1.0f, 1.0f, h - 2.0f, r, g, b, a);
    fill_rect(ren, x + w - 1.0f, y + 1.0f, 1.0f, h - 2.0f, r, g, b, a);
}

static void draw_circle_outline(SDL_Renderer* ren, float cx, float cy, float r, int segs,
                                uint8_t cr, uint8_t cg, uint8_t cb, uint8_t ca = 255) {
    SDL_SetRenderDrawColor(ren, cr, cg, cb, ca);
    float px = cx + r, py = cy;
    for (int i = 1; i <= segs; ++i) {
        const float a = (float)i * 2.0f * kPi / (float)segs;
        const float nx = cx + std::cos(a) * r, ny = cy + std::sin(a) * r;
        SDL_RenderLine(ren, px, py, nx, ny);
        px = nx; py = ny;
    }
}

static void fill_disc(SDL_Renderer* ren, float cx, float cy, float r,
                      uint8_t cr, uint8_t cg, uint8_t cb, uint8_t ca = 255) {
    if (r <= 0.25f) return;
    SDL_SetRenderDrawColor(ren, cr, cg, cb, ca);
    const int ir = (int)std::ceil(r);
    for (int dy = -ir; dy <= ir; ++dy) {
        const float dx = std::sqrt(std::max(0.0f, r * r - (float)(dy * dy)));
        if (dx <= 0.1f) continue;
        SDL_FRect row{ cx - dx, cy + (float)dy, dx * 2.0f, 1.0f };
        SDL_RenderFillRect(ren, &row);
    }
}

// Draws a crisp small directional triangle (dir: 0=up, 1=down, 2=left, 3=right).
static void fill_arrow(SDL_Renderer* ren, float cx, float cy, float sz, int dir,
                       uint8_t r, uint8_t g, uint8_t b, uint8_t a = 255) {
    const int n = std::max(2, (int)std::lround(sz));
    SDL_SetRenderDrawColor(ren, r, g, b, a);
    for (int i = 0; i <= n; ++i) {
        const float half = (float)i * 0.85f;
        SDL_FRect rc{};
        if (dir == 0)      rc = { cx - half, cy - (float)n * 0.5f + (float)i, half * 2.0f + 1.0f, 1.0f };
        else if (dir == 1) rc = { cx - half, cy + (float)n * 0.5f - (float)i, half * 2.0f + 1.0f, 1.0f };
        else if (dir == 2) rc = { cx - (float)n * 0.5f + (float)i, cy - half, 1.0f, half * 2.0f + 1.0f };
        else               rc = { cx + (float)n * 0.5f - (float)i, cy - half, 1.0f, half * 2.0f + 1.0f };
        SDL_RenderFillRect(ren, &rc);
    }
}

static void draw_text_scaled(SDL_Renderer* ren, float x, float y, float scale,
                             uint8_t r, uint8_t g, uint8_t b, const char* txt, uint8_t a = 255) {
    if (!txt || !*txt || scale <= 0.01f) return;
    SDL_SetRenderScale(ren, scale, scale);
    SDL_SetRenderDrawColor(ren, r, g, b, a);
    SDL_RenderDebugText(ren, x / scale, y / scale, txt);
    SDL_SetRenderScale(ren, 1.0f, 1.0f);
}

static void draw_text_shadow(SDL_Renderer* ren, float x, float y, float scale,
                             uint8_t r, uint8_t g, uint8_t b, const char* txt) {
    if (!txt || !*txt || scale <= 0.01f) return;
    const float off = std::max(1.0f, scale * 0.65f);
    draw_text_scaled(ren, x + off, y + off, scale, 2, 5, 9, txt, 210);
    draw_text_scaled(ren, x, y, scale, r, g, b, txt, 255);
}

// Draws a styled arcade HUD module container with soft shadow, subtle vertical gradient, metallic
// frame, corner rivets, and top dragon-colored accent bar.
static void draw_hud_plate(SDL_Renderer* ren, float x, float y, float w, float h,
                           uint8_t ar, uint8_t ag, uint8_t ab) {
    // Outer drop shadow
    fill_rect(ren, x - 1.0f, y + 2.0f, w + 2.0f, h + 2.0f, 0, 0, 0, 115);

    // Subtle vertical dark glass gradient (8 bands for smoothness with minimal draw calls)
    constexpr int kBands = 8;
    const float bh = h / (float)kBands;
    for (int i = 0; i < kBands; ++i) {
        const float t = (float)i / (float)(kBands - 1);
        const uint8_t cr = (uint8_t)(13 - 6 * t);
        const uint8_t cg = (uint8_t)(20 - 9 * t);
        const uint8_t cb = (uint8_t)(29 - 12 * t);
        fill_rect(ren, x, y + (float)i * bh, w, std::ceil(bh), cr, cg, cb, 234);
    }

    // Header band tint
    const float hdr_h = std::max(14.0f, std::min(22.0f, h * 0.115f));
    fill_rect(ren, x + 1.0f, y + 2.0f, w - 2.0f, hdr_h, ar, ag, ab, 24);
    fill_rect(ren, x + 1.0f, y + 2.0f + hdr_h, w - 2.0f, 1.0f, ar, ag, ab, 75);

    // Metallic border + top neon accent bar + soft bottom trim
    draw_rect_outline(ren, x, y, w, h, 80, 105, 125, 115);
    fill_rect(ren, x, y, w, 2.0f, ar, ag, ab, 235);
    fill_rect(ren, x, y + 2.0f, w, 2.0f, ar, ag, ab, 55);
    fill_rect(ren, x + 1.0f, y + h - 2.0f, w - 2.0f, 2.0f, ar, ag, ab, 95);

    // Four tiny metallic corner rivets
    const float r_off = 4.0f;
    const float rx[2] = { x + r_off, x + w - r_off - 2.0f };
    const float ry[2] = { y + h - r_off - 2.0f, y + h - r_off - 2.0f };
    for (int i = 0; i < 2; ++i) {
        fill_rect(ren, rx[i], ry[i], 2.0f, 2.0f, 130, 155, 175, 130);
    }
}

} // namespace

// The executable's directory. SDL3 caches SDL_GetBasePath and keeps ownership (do not free it); SDL2 allocates a
// string per call (free it).
static std::vector<std::string> base_dirs() {
    std::vector<std::string> dirs;
#ifndef BS_SDL2
    if (const char* base = SDL_GetBasePath()) dirs.emplace_back(base);
#else
    if (char* base = SDL_GetBasePath()) { dirs.emplace_back(base); SDL_free(base); }
#endif
    return dirs;
}

// Loads a cabinet side panel into memory (ARGB8888). Kept as pixels: the fitted texture is built once
// per window size, so the art is not resampled every frame.
static bool load_panel_pixels(const char* file, std::vector<uint32_t>& out, int* w, int* h) {
    /* The working directory first (so a run from the project root finds it), then the executable's own
       directory: a shortcut, a desktop launcher or a file manager starts the game from somewhere else, and
       the art used to be silently replaced by the procedural fallback in that case. */
    std::vector<std::string> prefixes = {"", "assets/", "../assets/", "../../assets/"};
    for (const std::string& dir : base_dirs()) {
        prefixes.push_back(dir);
        prefixes.push_back(dir + "assets/");
    }
    for (const std::string& p : prefixes) {
        char path[1200];
        std::snprintf(path, sizeof path, "%s%s", p.c_str(), file);
        FILE* f = std::fopen(path, "rb");
        if (!f) continue;
        std::fclose(f);

        SDL_Surface* raw = SDL_LoadBMP(path);
        if (!raw) continue;
        SDL_Surface* src = SDL_ConvertSurface(raw, SDL_PIXELFORMAT_ARGB8888);
        SDL_DestroySurface(raw);
        if (!src) continue;
        out.assign((size_t)src->w * (size_t)src->h, 0);
        for (int y = 0; y < src->h; ++y)
            std::memcpy(out.data() + (size_t)y * (size_t)src->w,
                        (const uint8_t*)src->pixels + (size_t)y * (size_t)src->pitch,
                        (size_t)src->w * 4);
        *w = src->w;
        *h = src->h;
        std::fprintf(stderr, "bezel art: %s (%dx%d)\n", path, src->w, src->h);
        SDL_DestroySurface(src);
        return true;
    }
    return false;
}

// Composes a full side panel (dw x dh): dark carbon-fiber cabinet chassis, width-fitted cabinet art
// cleanly positioned below the HUD module (or centered when HUD is off) with feathered edges and zero
// vertical pixel smearing, plus the 3D CRT bezel molding on the inner edge.
static void build_panel_texture(const std::vector<uint32_t>& src, int sw, int sh,
                                int dw, int dh, bool left, bool has_hud,
                                float hud_h, std::vector<uint32_t>& out) {
    fill_cabinet_chassis(out, dw, dh, left);

    const int rim = bezel_rim_width(dw);
    const int art_x0 = left ? 0 : rim;
    const int art_w = std::max(1, dw - rim);

    // Available vertical slot for the artwork.
    const int margin_top = has_hud ? (int)std::ceil((float)dh * 0.012f + hud_h + 6.0f) : 8;
    const int margin_bot = 6;
    const int avail_y0 = std::clamp(margin_top, 0, dh - 1);
    const int avail_y1 = std::clamp(dh - margin_bot, avail_y0 + 1, dh);
    const int avail_h = avail_y1 - avail_y0;

    // Fit artwork by width so the dragons and Bubble Bobble II logo remain completely intact.
    const double s = (double)art_w / (double)sw;
    const double fit_h = (double)sh * s;
    const bool crop_v = fit_h > (double)avail_h;

    int dst_y0 = avail_y0;
    int dst_y1 = avail_y1;
    double sy0 = 0.0;
    if (crop_v) {
        const double crop_h = (double)avail_h / s;
        sy0 = ((double)sh - crop_h) * 0.5;
    } else {
        const int draw_h = std::max(1, (int)std::lround(fit_h));
        dst_y0 = avail_y0 + (avail_h - draw_h) / 2;
        dst_y1 = std::min(avail_y1, dst_y0 + draw_h);
    }

    const int draw_h = std::max(1, dst_y1 - dst_y0);
    const int feather = std::min(12, draw_h / 8);

    for (int y = dst_y0; y < dst_y1; ++y) {
        const double fy = std::clamp(sy0 + (double)(y - dst_y0) / s, 0.0, (double)(sh - 1));
        const int ya = std::clamp((int)fy, 0, sh - 1);
        const int yb = std::min(sh - 1, ya + 1);
        const double ty = fy - ya;

        // Smooth edge feathering into the carbon chassis at top and bottom of the art window.
        float alpha = 1.0f;
        if (feather > 0) {
            const int d_top = y - dst_y0;
            const int d_bot = (dst_y1 - 1) - y;
            const int d_edge = std::min(d_top, d_bot);
            if (d_edge < feather) {
                const float t = (float)(d_edge + 1) / (float)(feather + 1);
                alpha = t * t * (3.0f - 2.0f * t); // smoothstep
            }
        }

        for (int lx = 0; lx < art_w; ++lx) {
            const double fx = std::clamp((double)lx / s, 0.0, (double)(sw - 1));
            const int xa = std::clamp((int)fx, 0, sw - 1);
            const int xb = std::min(sw - 1, xa + 1);
            const double tx = fx - xa;

            const uint32_t p00 = src[(size_t)ya * (size_t)sw + (size_t)xa];
            const uint32_t p01 = src[(size_t)ya * (size_t)sw + (size_t)xb];
            const uint32_t p10 = src[(size_t)yb * (size_t)sw + (size_t)xa];
            const uint32_t p11 = src[(size_t)yb * (size_t)sw + (size_t)xb];

            int ch[3];
            for (int c = 0; c < 3; ++c) {
                const int shift = (2 - c) * 8; // R=16, G=8, B=0
                const double top = (double)((p00 >> shift) & 255) * (1.0 - tx)
                                 + (double)((p01 >> shift) & 255) * tx;
                const double bot = (double)((p10 >> shift) & 255) * (1.0 - tx)
                                 + (double)((p11 >> shift) & 255) * tx;
                ch[c] = (int)(top * (1.0 - ty) + bot * ty + 0.5);
            }

            const int dx = art_x0 + lx;
            uint32_t& dst = out[(size_t)y * (size_t)dw + (size_t)dx];
            dst = (alpha >= 0.999f) ? pack_argb(255, ch[0], ch[1], ch[2])
                                    : blend_argb(dst, ch[0], ch[1], ch[2], alpha);
        }
    }

    // Subtle metallic trim lines framing the top and bottom of the art window when margins exist.
    const int ar = left ? 68 : 72;
    const int ag = left ? 232 : 188;
    const int ab = left ? 140 : 255;
    auto draw_trim = [&](int y) {
        if (y < 2 || y >= dh - 2) return;
        for (int lx = 4; lx < art_w - 4; ++lx) {
            const float mid = 1.0f - std::fabs(((float)lx / (float)art_w) - 0.5f) * 2.0f;
            const float a = 0.25f * (0.35f + 0.65f * mid);
            uint32_t& p = out[(size_t)y * (size_t)dw + (size_t)(art_x0 + lx)];
            p = blend_argb(p, ar, ag, ab, a);
        }
    };
    if (dst_y0 > 6) draw_trim(dst_y0 - 2);
    if (dst_y1 < dh - 6) draw_trim(dst_y1 + 1);

    bake_cabinet_bevels(out, dw, dh, left);
}

void BezelRenderer::ensure_textures(SDL_Renderer* ren, int panel_w, int panel_h,
                                    bool left_hud, bool right_hud) {
    if (!art_tried_) {
        art_tried_ = true;
        if (!load_panel_pixels("bezel-left.bmp", left_src_, &src_w_, &src_h_)) src_w_ = src_h_ = 0;
        int rw = 0, rh = 0;
        if (!load_panel_pixels("bezel-right.bmp", right_src_, &rw, &rh)) right_src_.clear();
        else if (src_w_ == 0) { src_w_ = rw; src_h_ = rh; }
    }
    if (panel_w <= 0 || panel_h <= 0) return;
    if (panel_w == fit_w_ && panel_h == fit_h_ &&
        left_hud == fit_left_hud_ && right_hud == fit_right_hud_ &&
        left_art_ && right_art_) {
        return;
    }

    fit_w_ = panel_w;
    fit_h_ = panel_h;
    fit_left_hud_ = left_hud;
    fit_right_hud_ = right_hud;

    const float hud_h = hud_plate_height((float)panel_w, (float)panel_h);
    auto rebuild = [&](const std::vector<uint32_t>& src, bool left, bool has_hud, SDL_Texture** tex) {
        if (*tex) { SDL_DestroyTexture(*tex); *tex = nullptr; }
        std::vector<uint32_t> fit;
        if (!src.empty() && src_w_ > 0 && src_h_ > 0) {
            build_panel_texture(src, src_w_, src_h_, panel_w, panel_h, left, has_hud, hud_h, fit);
        } else {
            bake_side_art(fit, panel_w, panel_h, left);
        }
        SDL_Texture* t = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, panel_w, panel_h);
        if (t) {
            SDL_UpdateTexture(t, nullptr, fit.data(), panel_w * 4);
            SDL_SetTextureScaleMode(t, SDL_SCALEMODE_NEAREST);
            *tex = t;
        }
    };
    rebuild(left_src_, true, left_hud, &left_art_);
    rebuild(right_src_, false, right_hud, &right_art_);
}

// Recessed CRT inner edge shadow and subtle rounded CRT corners on the 4:3 aperture.
void BezelRenderer::draw_crt_frame(SDL_Renderer* ren, const SDL_FRect& game) const {
    const int sh = std::clamp((int)std::lround(game.h * 0.008f), 4, 8);
    for (int i = 0; i < sh; ++i) {
        const float t = 1.0f - (float)i / (float)sh;
        const uint8_t a = (uint8_t)(82.0f * t * t);
        const float fi = (float)i;
        // Left & right inner recess shadow
        fill_rect(ren, game.x + fi, game.y, 1.0f, game.h, 0, 2, 6, a);
        fill_rect(ren, game.x + game.w - 1.0f - fi, game.y, 1.0f, game.h, 0, 2, 6, a);
        // Subtle top & bottom inner recess shadow
        const uint8_t ta = (uint8_t)(a * 0.65f);
        fill_rect(ren, game.x + fi, game.y + fi, game.w - 2.0f * fi, 1.0f, 0, 2, 6, ta);
        fill_rect(ren, game.x + fi, game.y + game.h - 1.0f - fi, game.w - 2.0f * fi, 1.0f, 0, 2, 6, ta);
    }

    // Subtle rounded CRT glass corners (small radius so no arcade HUD pixels are ever clipped).
    const int cr = std::clamp((int)std::lround(game.h * 0.011f), 4, 9);
    for (int dy = 0; dy < cr; ++dy) {
        const float fy = (float)cr - (float)dy - 0.5f;
        const float span = (float)cr - std::sqrt(std::max(0.0f, (float)(cr * cr) - fy * fy));
        if (span <= 0.2f) continue;
        // Top-left, top-right, bottom-left, bottom-right
        fill_rect(ren, game.x, game.y + (float)dy, span, 1.0f, 5, 7, 11, 255);
        fill_rect(ren, game.x + game.w - span, game.y + (float)dy, span, 1.0f, 5, 7, 11, 255);
        fill_rect(ren, game.x, game.y + game.h - 1.0f - (float)dy, span, 1.0f, 5, 7, 11, 255);
        fill_rect(ren, game.x + game.w - span, game.y + game.h - 1.0f - (float)dy, span, 1.0f, 5, 7, 11, 255);
    }
}

// Live control deck on the left panel: tactile 3D joystick with directional chevrons, 4 classic
// colored Japanese arcade pushbuttons (Z/X/C/V), and illuminated START/COIN service buttons.
void BezelRenderer::draw_controls(SDL_Renderer* ren, const SDL_FRect& panel,
                                  const GameTelemetry& tel, float time_s) const {
    const float rim = (float)bezel_rim_width((int)std::lround(panel.w));
    const float usable_w = std::max(40.0f, panel.w - rim);
    const float bw = usable_w - 8.0f;
    const float bh = hud_plate_height(panel.w, panel.h);
    const float bx = panel.x + (usable_w - bw) * 0.5f;
    const float by = panel.y + panel.h * 0.012f;
    const float pad = std::max(4.0f, bw * 0.045f);
    const float ts = std::max(1.0f, std::floor((bw - 2.0f * pad) / (8.0f * 11.5f)));

    draw_hud_plate(ren, bx, by, bw, bh, 68, 232, 140);

    // Header title + live activity LED
    const float hdr_h = std::max(14.0f, std::min(22.0f, bh * 0.115f));
    draw_text_shadow(ren, bx + pad, by + 2.0f + (hdr_h - 8.0f * ts) * 0.5f, ts, 185, 255, 210, "P1 CONTROLS");
    const bool any_in = tel.up || tel.down || tel.left || tel.right ||
                        tel.btn1 || tel.btn2 || tel.btn3 || tel.btn4 || tel.start || tel.coin;
    const float led_x = bx + bw - pad - 3.5f;
    const float led_y = by + 2.0f + hdr_h * 0.5f;
    if (any_in) fill_disc(ren, led_x, led_y, 5.0f, 70, 255, 150, 70);
    fill_disc(ren, led_x, led_y, 2.5f, any_in ? 110 : 35, any_in ? 255 : 95, any_in ? 170 : 65, 255);

    // 8-way arcade joystick gate
    const float jcx = bx + bw * 0.50f;
    const float jcy = by + bh * 0.37f;
    const float jr = std::min(bw * 0.19f, bh * 0.145f);

    // Recessed dust-washer well + double metallic gate ring
    fill_disc(ren, jcx, jcy, jr + 2.5f, 4, 8, 12, 215);
    draw_circle_outline(ren, jcx, jcy, jr + 2.0f, 24, 38, 82, 62, 175);
    draw_circle_outline(ren, jcx, jcy, jr, 24, 62, 175, 118, 215);
    SDL_SetRenderDrawColor(ren, 40, 105, 76, 110);
    SDL_RenderLine(ren, jcx - jr + 2.0f, jcy, jcx + jr - 2.0f, jcy);
    SDL_RenderLine(ren, jcx, jcy - jr + 2.0f, jcx, jcy + jr - 2.0f);

    // Directional chevrons around the gate
    const float chev_d = jr + std::max(7.5f, jr * 0.34f);
    const float chev_s = std::max(3.5f, jr * 0.21f);
    const struct { bool on; float dx, dy; int dir; } dirs[4] = {
        {tel.up,    0.0f, -1.0f, 0},
        {tel.down,  0.0f,  1.0f, 1},
        {tel.left, -1.0f,  0.0f, 2},
        {tel.right, 1.0f,  0.0f, 3},
    };
    for (const auto& d : dirs) {
        const float ax = jcx + d.dx * chev_d;
        const float ay = jcy + d.dy * chev_d;
        if (d.on) {
            fill_disc(ren, ax, ay, chev_s * 1.55f, 60, 255, 150, 72);
            fill_arrow(ren, ax, ay, chev_s, d.dir, 145, 255, 195, 255);
        } else {
            fill_arrow(ren, ax, ay, chev_s, d.dir, 65, 105, 92, 170);
        }
    }

    // Joystick shaft & 3D shaded arcade ball-top
    float dx = (tel.right ? 1.0f : 0.0f) - (tel.left ? 1.0f : 0.0f);
    float dy = (tel.down ? 1.0f : 0.0f) - (tel.up ? 1.0f : 0.0f);
    const float len = std::hypot(dx, dy);
    if (len > 0.01f) { dx /= len; dy /= len; }
    const float sx = jcx + dx * jr * 0.56f;
    const float sy = jcy + dy * jr * 0.56f;
    const float ball_r = std::max(5.5f, jr * 0.37f);

    // Metallic shaft (3 parallel lines for thickness)
    SDL_SetRenderDrawColor(ren, 55, 78, 72, 230);
    SDL_RenderLine(ren, jcx - 1.0f, jcy, sx - 1.0f, sy);
    SDL_RenderLine(ren, jcx + 1.0f, jcy, sx + 1.0f, sy);
    SDL_SetRenderDrawColor(ren, 170, 220, 195, 255);
    SDL_RenderLine(ren, jcx, jcy, sx, sy);

    // Ball-top glow, shadow, body, inner sheen, and crisp specular dot
    if (len > 0.01f) fill_disc(ren, sx, sy, ball_r * 1.55f, 65, 255, 155, 65);
    fill_disc(ren, sx + 1.5f, sy + 2.0f, ball_r, 0, 0, 0, 120);
    fill_disc(ren, sx, sy, ball_r, len > 0.01f ? 42 : 26, len > 0.01f ? 195 : 130, len > 0.01f ? 115 : 85, 255);
    fill_disc(ren, sx - ball_r * 0.12f, sy - ball_r * 0.14f, ball_r * 0.72f,
              len > 0.01f ? 105 : 58, len > 0.01f ? 250 : 185, len > 0.01f ? 165 : 122, 255);
    fill_disc(ren, sx - ball_r * 0.30f, sy - ball_r * 0.32f, std::max(1.5f, ball_r * 0.28f), 235, 255, 245, 235);

    // Four concave Japanese-arcade-colored pushbuttons (Z, X, C, V)
    const float row_y = by + bh * 0.675f;
    const float br = std::min(bw * 0.095f, bh * 0.075f);
    const bool on[4] = {tel.btn1, tel.btn2, tel.btn3, tel.btn4};
    const char* lbl[4] = {"Z", "X", "C", "V"};
    const uint8_t col[4][3] = {
        { 58, 228, 138}, // Z: Bub emerald
        { 68, 188, 255}, // X: Bob sky blue
        {255, 196,  62}, // C: arcade gold
        {245, 102, 180}, // V: arcade pink
    };
    for (int i = 0; i < 4; ++i) {
        const float cx = bx + bw * (0.175f + 0.2167f * (float)i);
        const uint8_t cr = col[i][0], cg = col[i][1], cb = col[i][2];
        if (on[i]) {
            fill_disc(ren, cx, row_y, br * 1.55f, cr, cg, cb, 75);
            fill_disc(ren, cx, row_y, br + 1.5f, 8, 14, 18, 245);
            fill_disc(ren, cx, row_y, br, cr, cg, cb, 255);
            fill_disc(ren, cx, row_y - br * 0.18f, br * 0.62f, 240, 255, 250, 95);
            draw_text_scaled(ren, cx - 4.0f * ts, row_y - 4.0f * ts, ts, 8, 18, 16, lbl[i]);
        } else {
            fill_disc(ren, cx + 1.0f, row_y + 1.5f, br + 1.5f, 0, 0, 0, 120);
            fill_disc(ren, cx, row_y, br + 1.5f, 10, 16, 22, 245);
            fill_disc(ren, cx, row_y, br, (uint8_t)(cr / 5 + 10), (uint8_t)(cg / 5 + 12), (uint8_t)(cb / 5 + 16), 245);
            draw_circle_outline(ren, cx, row_y, br, 16, cr, cg, cb, 185);
            fill_disc(ren, cx, row_y - br * 0.28f, br * 0.45f, 255, 255, 255, 22);
            draw_text_shadow(ren, cx - 4.0f * ts, row_y - 4.0f * ts, ts,
                             (uint8_t)std::min(255, (int)cr / 2 + 120),
                             (uint8_t)std::min(255, (int)cg / 2 + 120),
                             (uint8_t)std::min(255, (int)cb / 2 + 120), lbl[i]);
        }
    }

    // Illuminated START / COIN arcade service buttons at bottom of the plate
    const float glow = 0.55f + 0.45f * std::sin(time_s * 5.0f);
    const float btn_h = std::max(15.0f, bh * 0.115f);
    const float btn_y = by + bh - pad - btn_h - 1.0f;
    const float gap = 5.0f;
    const float btn_w = (bw - 2.0f * pad - gap) * 0.5f;

    auto draw_service_btn = [&](float x, const char* text, bool active,
                                uint8_t ar, uint8_t ag, uint8_t ab) {
        if (active) {
            fill_rect(ren, x - 1.0f, btn_y - 1.0f, btn_w + 2.0f, btn_h + 2.0f,
                      ar, ag, ab, (uint8_t)(85.0f * glow));
            fill_rect(ren, x, btn_y, btn_w, btn_h, (uint8_t)(ar / 3), (uint8_t)(ag / 3), (uint8_t)(ab / 3), 235);
            draw_rect_outline(ren, x, btn_y, btn_w, btn_h, ar, ag, ab, 240);
        } else {
            fill_rect(ren, x, btn_y, btn_w, btn_h, 12, 19, 26, 225);
            draw_rect_outline(ren, x, btn_y, btn_w, btn_h, 58, 78, 92, 165);
        }
        const float dot_r = std::max(2.2f, btn_h * 0.17f);
        const float dot_x = x + dot_r + 4.5f;
        const float dot_y = btn_y + btn_h * 0.5f;
        if (active) fill_disc(ren, dot_x, dot_y, dot_r * 1.8f, ar, ag, ab, 100);
        fill_disc(ren, dot_x, dot_y, dot_r, active ? ar : 45, active ? ag : 62, active ? ab : 70, 255);

        const float tx = dot_x + dot_r + 4.0f;
        const float ty = btn_y + (btn_h - 8.0f * ts) * 0.5f;
        draw_text_shadow(ren, tx, ty, ts,
                         active ? 245 : 155, active ? 255 : 175, active ? 245 : 185, text);
    };
    draw_service_btn(bx + pad, "START", tel.start, 80, 245, 145);
    draw_service_btn(bx + pad + btn_w + gap, "COIN", tel.coin, 255, 205, 70);
}

// Arcade scoreboard and host telemetry on the right panel: 1UP, HIGH, visual LIVES orbs, ROUND badge,
// and a compact engine/FPS footer.
void BezelRenderer::draw_stats(SDL_Renderer* ren, const SDL_FRect& panel,
                               const GameTelemetry& tel, float time_s) const {
    const float rim = (float)bezel_rim_width((int)std::lround(panel.w));
    const float usable_w = std::max(40.0f, panel.w - rim);
    const float bw = usable_w - 8.0f;
    const float bh = hud_plate_height(panel.w, panel.h);
    const float bx = panel.x + rim + (usable_w - bw) * 0.5f;
    const float by = panel.y + panel.h * 0.012f;
    const float pad = std::max(4.0f, bw * 0.045f);

    draw_hud_plate(ren, bx, by, bw, bh, 72, 188, 255);

    const float ts_sm = std::max(1.0f, std::floor((bw - 2.0f * pad) / (8.0f * 11.5f)));
    const float ts_val = std::max(1.0f, std::floor((bw - 2.0f * pad - 8.0f) / (8.0f * 7.5f)));
    const float hdr_h = std::max(14.0f, std::min(22.0f, bh * 0.115f));

    // Header title + live playing LED
    draw_text_shadow(ren, bx + pad, by + 2.0f + (hdr_h - 8.0f * ts_sm) * 0.5f, ts_sm, 185, 232, 255, "ARCADE HUD");
    const float pulse = 0.65f + 0.35f * std::sin(time_s * 3.5f);
    const float led_x = bx + bw - pad - 3.5f;
    const float led_y = by + 2.0f + hdr_h * 0.5f;
    if (tel.playing) fill_disc(ren, led_x, led_y, 5.0f, 72, 188, 255, (uint8_t)(85.0f * pulse));
    fill_disc(ren, led_x, led_y, 2.5f, tel.playing ? 120 : 40, tel.playing ? 225 : 85, tel.playing ? 255 : 115, 255);

    // Body layout distributed cleanly between header and footer
    const float body_y0 = by + 2.0f + hdr_h + 4.0f;
    const float foot_h = std::max(22.0f, bh * 0.145f);
    const float foot_y = by + bh - foot_h - 3.0f;
    const float body_h = std::max(40.0f, foot_y - body_y0 - 3.0f);

    char text[64];

    // Helper for a recessed LED score trough (label + right-aligned big digits)
    auto draw_score_block = [&](float y, float h, const char* label, unsigned long long val,
                                uint8_t lr, uint8_t lg, uint8_t lb,
                                uint8_t vr, uint8_t vg, uint8_t vb) {
        draw_text_shadow(ren, bx + pad, y, ts_sm, lr, lg, lb, label);
        const float box_y = y + 8.0f * ts_sm + 3.0f;
        const float max_bh = std::max(8.0f * ts_val + 4.0f, h - (8.0f * ts_sm + 6.0f));
        const float box_h = std::min(max_bh, 8.0f * ts_val + 9.0f);
        fill_rect(ren, bx + pad, box_y, bw - 2.0f * pad, box_h, 4, 8, 13, 220);
        draw_rect_outline(ren, bx + pad, box_y, bw - 2.0f * pad, box_h, lr, lg, lb, 65);
        std::snprintf(text, sizeof text, "%llu", val % 10000000ull);
        const float vw = 8.0f * ts_val * (float)std::strlen(text);
        const float vy = box_y + (box_h - 8.0f * ts_val) * 0.5f;
        draw_text_shadow(ren, bx + bw - pad - 4.0f - vw, vy, ts_val, vr, vg, vb, text);
    };

    const float score_h = body_h * 0.31f;
    draw_score_block(body_y0 + 1.0f, score_h, "1UP", tel.score, 95, 245, 155, 215, 255, 228);
    draw_score_block(body_y0 + score_h + 5.0f, score_h, "HIGH", tel.hiscore, 255, 120, 200, 255, 215, 238);

    // LIVES row with visual emerald bubble/dragon pips
    const float row1_y = body_y0 + (score_h + 5.0f) * 2.0f + 1.0f;
    const float row_h = std::max(14.0f, (foot_y - row1_y - 4.0f) * 0.5f);
    draw_text_shadow(ren, bx + pad, row1_y + (row_h - 8.0f * ts_sm) * 0.5f, ts_sm, 185, 205, 215, "LIVES");
    if (tel.lives > 0) {
        const int pips = std::min(tel.lives, 5);
        const float pr = std::clamp(row_h * 0.27f, 3.0f, 5.0f);
        const float step = pr * 2.5f;
        const float start_x = bx + bw - pad - pr - (float)(pips - 1) * step;
        const float py = row1_y + row_h * 0.5f;
        for (int i = 0; i < pips; ++i) {
            const float px = start_x + (float)i * step;
            fill_disc(ren, px, py, pr * 1.4f, 68, 232, 140, 65);
            fill_disc(ren, px, py, pr, 58, 225, 132, 255);
            fill_disc(ren, px - pr * 0.3f, py - pr * 0.3f, std::max(1.0f, pr * 0.32f), 235, 255, 245, 235);
        }
        if (tel.lives > 5) {
            std::snprintf(text, sizeof text, "+%d", tel.lives - 5);
            const float ew = 8.0f * ts_sm * (float)std::strlen(text);
            draw_text_shadow(ren, start_x - pr - ew - 3.0f, row1_y + (row_h - 8.0f * ts_sm) * 0.5f,
                             ts_sm, 130, 255, 180, text);
        }
    } else {
        const float vw = 8.0f * ts_sm;
        draw_text_shadow(ren, bx + bw - pad - vw, row1_y + (row_h - 8.0f * ts_sm) * 0.5f, ts_sm, 110, 125, 135, "0");
    }

    // ROUND row with highlighted arcade gold badge
    const float row2_y = row1_y + row_h + 1.0f;
    draw_text_shadow(ren, bx + pad, row2_y + (row_h - 8.0f * ts_sm) * 0.5f, ts_sm, 185, 205, 215, "ROUND");
    if (tel.playing)
        std::snprintf(text, sizeof text, "%c-%d", (char)('A' + std::min(tel.world, 25)), tel.round_in_world);
    else
        std::snprintf(text, sizeof text, "--");
    const float rw = 8.0f * ts_sm * (float)std::strlen(text) + 8.0f;
    const float rh = std::max(8.0f * ts_sm + 4.0f, row_h - 2.0f);
    const float rx = bx + bw - pad - rw;
    const float ry = row2_y + (row_h - rh) * 0.5f;
    fill_rect(ren, rx, ry, rw, rh, tel.playing ? 38 : 14, tel.playing ? 30 : 20, tel.playing ? 12 : 28, 225);
    draw_rect_outline(ren, rx, ry, rw, rh,
                      tel.playing ? 255 : 70, tel.playing ? 200 : 90, tel.playing ? 72 : 110,
                      tel.playing ? 185 : 110);
    draw_text_shadow(ren, rx + 4.0f, ry + (rh - 8.0f * ts_sm) * 0.5f, ts_sm,
                     tel.playing ? 255 : 115, tel.playing ? 225 : 130, tel.playing ? 115 : 145, text);

    // Compact host telemetry footer
    fill_rect(ren, bx + pad, foot_y, bw - 2.0f * pad, 1.0f, 72, 188, 255, 70);
#ifdef BS_NATIVE
    const bool is_native = tel.native_active;
    const char* engine = is_native ? "NATIVE" : "INTERP";
#else
    const bool is_native = false;
    const char* engine = "INTERP";
#endif
    const float fy1 = foot_y + 4.0f;
    std::snprintf(text, sizeof text, "%.0f FPS", tel.fps);
    draw_text_scaled(ren, bx + pad, fy1, 1.0f, 155, 195, 215, text);
    std::snprintf(text, sizeof text, "x%d%s", tel.render_scale, tel.hd_textures ? " HD" : "");
    draw_text_scaled(ren, bx + bw - pad - 8.0f * (float)std::strlen(text), fy1, 1.0f,
                     tel.hd_textures ? 130 : 135, tel.hd_textures ? 245 : 165, tel.hd_textures ? 255 : 185, text);

    const float fy2 = fy1 + 10.0f;
    draw_text_scaled(ren, bx + pad, fy2, 1.0f,
                     is_native ? 105 : 240, is_native ? 235 : 185, is_native ? 155 : 85, engine);
    std::snprintf(text, sizeof text, "F%llu", tel.frame % 1000000ull);
    draw_text_scaled(ren, bx + bw - pad - 8.0f * (float)std::strlen(text), fy2, 1.0f, 115, 140, 155, text);
}

void BezelRenderer::draw_scanlines(SDL_Renderer* ren, const SDL_FRect& game, int strength) const {
    if (strength <= 0) return;
    const float step = (strength == 2 || game.h <= 480.0f) ? 2.0f : 3.0f;
    const uint8_t alpha = strength == 2 ? 84 : 38;
    SDL_SetRenderDrawBlendMode(ren, SDL_BLENDMODE_BLEND);
    SDL_SetRenderDrawColor(ren, 0, 0, 0, alpha);
    for (float y = game.y; y < game.y + game.h; y += step) {
        SDL_FRect row{ game.x, y, game.w, 1.0f };
        SDL_RenderFillRect(ren, &row);
    }
}

void BezelRenderer::render(SDL_Renderer* ren, int out_w, int out_h,
                           const SDL_FRect& game_rect,
                           const GameTelemetry& tel,
                           const BezelConfig& cfg,
                           float time_s) {
    SDL_SetRenderDrawBlendMode(ren, SDL_BLENDMODE_BLEND);
    if (!is_active(out_w, out_h, cfg)) {
        draw_scanlines(ren, game_rect, cfg.scanlines);
        return;
    }

    const SDL_FRect left{0, 0, game_rect.x, (float)out_h};
    const SDL_FRect right{game_rect.x + game_rect.w, 0, (float)out_w - (game_rect.x + game_rect.w), (float)out_h};
    ensure_textures(ren, (int)std::lround(left.w), (int)std::lround(left.h),
                    cfg.anim_controls, cfg.status_strip);

    // Backdrop fill only covers sub-pixel rounding seams behind the baked textures.
    fill_rect(ren, 0, 0, std::ceil(left.w), (float)out_h, 10, 13, 18, 255);
    fill_rect(ren, std::floor(right.x), 0, std::ceil(right.w), (float)out_h, 10, 13, 18, 255);

    if (left_art_)  SDL_RenderTexture(ren, left_art_, nullptr, &left);
    if (right_art_) SDL_RenderTexture(ren, right_art_, nullptr, &right);

    if (cfg.anim_controls) draw_controls(ren, left, tel, time_s);
    if (cfg.status_strip)  draw_stats(ren, right, tel, time_s);

    draw_scanlines(ren, game_rect, cfg.scanlines);
    draw_crt_frame(ren, game_rect);
}
