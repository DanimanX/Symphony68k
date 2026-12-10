#include "bezel.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>

static constexpr float kPi = 3.14159265358979323846f;

// The cabinet art (232x720 per side) is baked to the chassis panel size once, so the
// panels always line up with the aperture at any window size.
BezelRenderer::~BezelRenderer() {
    release();
}

void BezelRenderer::release() {
    if (chassis_tex_) { SDL_DestroyTexture(chassis_tex_); chassis_tex_ = nullptr; }
    if (left_art_)    { SDL_DestroyTexture(left_art_);    left_art_ = nullptr; }
    if (right_art_)   { SDL_DestroyTexture(right_art_);   right_art_ = nullptr; }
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
    // Fill the height, then make sure the side panels keep at least 12 % each.
    const float top_margin = (float)out_h * 0.030f;
    const float bot_margin = (float)out_h * 0.030f;
    float gh = (float)out_h - top_margin - bot_margin;
    float gw = gh * (4.0f / 3.0f);
    const float max_gw = (float)out_w * 0.76f;
    if (gw > max_gw) {
        gw = max_gw;
        gh = gw * (3.0f / 4.0f);
    }
    return SDL_FRect{ ((float)out_w - gw) * 0.5f, ((float)out_h - gh) * 0.5f, gw, gh };
}

static inline uint32_t pack_rgba(int r, int g, int b, int a) {
    return ((uint32_t)std::clamp(r, 0, 255) << 24)
         | ((uint32_t)std::clamp(g, 0, 255) << 16)
         | ((uint32_t)std::clamp(b, 0, 255) << 8)
         | (uint32_t)std::clamp(a, 0, 255);
}

// Dark plate with a transparent aperture, a thin metallic rim and a single accent
// line per side (green left, blue right, the two dragons' colours).
void BezelRenderer::bake_chassis(std::vector<uint32_t>& px, int w, int h) const {
    px.assign((size_t)w * h, 0);
    const int top_m = (int)(h * 0.030f);
    const int bot_m = h - top_m;
    const int gh = bot_m - top_m;
    const int gw = (int)(gh * (4.0f / 3.0f));
    const int gx0 = (w - gw) / 2;
    const int gx1 = gx0 + gw;
    const int rim = 6;

    for (int y = 0; y < h; ++y) {
        const bool in_y = (y >= top_m && y < bot_m);
        for (int x = 0; x < w; ++x) {
            if (in_y && x >= gx0 && x < gx1) { px[(size_t)y * w + x] = 0; continue; }
            int r = 12, g = 15, b = 21;
            if ((y % 4) == 0) { r -= 2; g -= 2; b -= 2; }

            // Soft glow from each panel, strongest at the outer edges.
            const float xn = (float)x / (float)w;
            if (xn < 0.16f) { const float t = 1.0f - xn / 0.16f; g += (int)(18.0f * t); b += (int)(10.0f * t); }
            else if (xn > 0.84f) { const float t = (xn - 0.84f) / 0.16f; g += (int)(10.0f * t); b += (int)(24.0f * t); }

            // Rim around the aperture.
            if (x >= gx0 - rim && x < gx1 + rim && y >= top_m - rim && y < bot_m + rim) {
                const int dxl = gx0 - x, dxr = x - (gx1 - 1);
                const int dyt = top_m - y, dyb = y - (bot_m - 1);
                const int d = std::max(std::max(dxl, dxr), std::max(dyt, dyb));
                const float bevel = 1.0f - (float)std::clamp(d, 0, rim) / (float)rim;
                r = 28 + (int)(44.0f * bevel);
                g = 33 + (int)(50.0f * bevel);
                b = 42 + (int)(56.0f * bevel);
                if ((dxl == 1 || dxr == 1) && y > top_m && y < bot_m)
                    { if (dxl == 1) { r = 60; g = 200; b = 120; } else { r = 70; g = 170; b = 235; } }
            }
            px[(size_t)y * w + x] = pack_rgba(r, g, b, 255);
        }
    }
}

// Fallback panel art (only used when assets/bezel-*.bmp are missing): bubbles rising
// in the dragon's colour on the panel plate.
void BezelRenderer::bake_side_art(std::vector<uint32_t>& px, int w, int h, bool left) const {
    px.assign((size_t)w * h, 0);
    const int br = left ? 46 : 60, bg = left ? 200 : 150, bb = left ? 150 : 235;
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            const float xn = (float)x / (float)w, yn = (float)y / (float)h;
            int r = 10 + (int)(10.0f * xn);
            int g = 20 + (int)(14.0f * (1.0f - xn));
            int b = 28 + (int)(18.0f * (1.0f - xn));
            const float glow = std::max(0.0f, 1.0f - std::fabs(yn - 0.35f) * 2.2f);
            g += (int)(18.0f * glow); b += (int)(22.0f * glow);
            px[(size_t)y * w + x] = pack_rgba(r, g, b, 255);
        }
    }
    for (int i = 0; i < 14; ++i) {
        const float fy = 0.08f + 0.064f * i + 0.02f * std::sin((float)i * 1.7f);
        const float fx = 0.5f + 0.22f * std::sin((float)i * 2.3f + (left ? 0.0f : 1.0f));
        const float rad = (float)w * (0.06f + 0.014f * (i % 5));
        const int cx = (int)(fx * w), cy = (int)(fy * h), ir = (int)rad;
        for (int dy = -ir; dy <= ir; ++dy) {
            for (int dx = -ir; dx <= ir; ++dx) {
                const float d2 = (float)(dx * dx + dy * dy) / (rad * rad);
                if (d2 > 1.0f) continue;
                const int xx = cx + dx, yy = cy + dy;
                if (xx < 0 || xx >= w || yy < 0 || yy >= h) continue;
                const float edge = 1.0f - d2;
                const float a = 0.10f + 0.55f * edge * edge;
                const uint32_t base = px[(size_t)yy * w + xx];
                const int r0 = (int)((base >> 24) & 255), g0 = (int)((base >> 16) & 255), b0 = (int)((base >> 8) & 255);
                px[(size_t)yy * w + xx] = pack_rgba((int)(r0 * (1 - a) + br * a),
                                                    (int)(g0 * (1 - a) + bg * a),
                                                    (int)(b0 * (1 - a) + bb * a), 255);
            }
        }
    }
}

namespace {

static void fill_rect(SDL_Renderer* ren, float x, float y, float w, float h,
                      uint8_t r, uint8_t g, uint8_t b, uint8_t a = 255) {
    SDL_SetRenderDrawColor(ren, r, g, b, a);
    SDL_FRect rc{ x, y, w, h };
    SDL_RenderFillRect(ren, &rc);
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
    SDL_SetRenderDrawColor(ren, cr, cg, cb, ca);
    const int ir = (int)std::ceil(r);
    for (int dy = -ir; dy <= ir; ++dy) {
        const float dx = std::sqrt(std::max(0.0f, r * r - (float)(dy * dy)));
        SDL_FRect row{ cx - dx, cy + (float)dy, dx * 2.0f, 1.0f };
        SDL_RenderFillRect(ren, &row);
    }
}

static void draw_text_scaled(SDL_Renderer* ren, float x, float y, float scale,
                             uint8_t r, uint8_t g, uint8_t b, const char* txt) {
    if (!txt || !*txt || scale <= 0.01f) return;
    SDL_SetRenderScale(ren, scale, scale);
    SDL_SetRenderDrawColor(ren, r, g, b, 255);
    SDL_RenderDebugText(ren, x / scale, y / scale, txt);
    SDL_SetRenderScale(ren, 1.0f, 1.0f);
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

// Loads a cabinet side panel (232x720) and fits it into the chassis panel (189x720).
// The panel is narrower than the art, so the art is scaled to the panel width and the
// short top/bottom remainder is filled by extending the art's edge rows: nothing is
// cropped and the panel has no letterbox bars.
static SDL_Texture* load_panel_texture(SDL_Renderer* ren, const char* file, int w, int h) {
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

        const int sw = src->w, sh = src->h;
        if (sw <= 0 || sh <= 0) { SDL_DestroySurface(src); continue; }
        const uint8_t* base = (const uint8_t*)src->pixels;
        const int pitch = src->pitch;

        // Fit by width; the height that results is <= h for our art.
        const double scale = (double)sw / (double)w;
        int fit_h = (int)std::lround((double)sh / scale);
        if (fit_h > h) fit_h = h;
        const int y_off = (h - fit_h) / 2;

        auto sample = [&](double sx, double sy) -> uint32_t {
            const int xa = std::min(sw - 1, std::max(0, (int)sx));
            const int xb = std::min(sw - 1, xa + 1);
            const int ya = std::min(sh - 1, std::max(0, (int)sy));
            const int yb = std::min(sh - 1, ya + 1);
            const double fx = sx - xa, fy = sy - ya;
            const uint32_t* r0 = (const uint32_t*)(base + (size_t)ya * pitch);
            const uint32_t* r1 = (const uint32_t*)(base + (size_t)yb * pitch);
            const uint32_t p00 = r0[xa], p01 = r0[xb], p10 = r1[xa], p11 = r1[xb];
            uint32_t px = 0xFF000000u;
            for (int shift = 0; shift <= 24; shift += 8) {
                const double top = (double)((p00 >> shift) & 255) * (1 - fx) + (double)((p01 >> shift) & 255) * fx;
                const double bot = (double)((p10 >> shift) & 255) * (1 - fx) + (double)((p11 >> shift) & 255) * fx;
                const unsigned v = (unsigned)(top * (1 - fy) + bot * fy + 0.5) & 255u;
                px |= v << shift;
            }
            return px;
        };

        std::vector<uint32_t> out((size_t)w * h);
        for (int y = 0; y < h; ++y) {
            // Rows above/below the art reuse its first/last row, slightly darkened.
            int sy_px = y - y_off;
            double dim = 1.0;
            if (sy_px < 0) { sy_px = 0; dim = 0.82; }
            else if (sy_px >= fit_h) { sy_px = fit_h - 1; dim = 0.82; }
            const double sy = (double)sy_px * scale;
            for (int x = 0; x < w; ++x) {
                uint32_t px = sample((double)x * scale, sy);
                if (dim != 1.0) {
                    uint32_t q = 0xFF000000u;
                    for (int shift = 0; shift <= 24; shift += 8)
                        q |= (uint32_t)((double)((px >> shift) & 255) * dim) << shift;
                    px = q;
                }
                out[(size_t)y * w + x] = px;
            }
        }
        SDL_DestroySurface(src);

        SDL_Texture* tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, w, h);
        if (tex) {
            SDL_UpdateTexture(tex, nullptr, out.data(), w * 4);
            SDL_SetTextureScaleMode(tex, SDL_SCALEMODE_LINEAR);
            std::fprintf(stderr, "bezel art: %s (%dx%d -> %dx%d, fitted by width)\n", path, sw, sh, w, h);
            return tex;
        }
    }
    return nullptr;
}

void BezelRenderer::ensure_textures(SDL_Renderer* ren) {
    if (!chassis_tex_) {
        chassis_tex_ = SDL_CreateTexture(ren, SDL_PIXELFORMAT_RGBA8888, SDL_TEXTUREACCESS_STATIC, kChassisW, kChassisH);
        if (chassis_tex_) {
            std::vector<uint32_t> px;
            bake_chassis(px, kChassisW, kChassisH);
            SDL_UpdateTexture(chassis_tex_, nullptr, px.data(), kChassisW * 4);
            SDL_SetTextureBlendMode(chassis_tex_, SDL_BLENDMODE_BLEND);
            SDL_SetTextureScaleMode(chassis_tex_, SDL_SCALEMODE_LINEAR);
        }
    }
    if (!art_tried_) {
        art_tried_ = true;
        left_art_ = load_panel_texture(ren, "bezel-left.bmp", kPanelW, kPanelH);
        right_art_ = load_panel_texture(ren, "bezel-right.bmp", kPanelW, kPanelH);
    }
}

// Live control overlay: a narrow column, so the joystick sits above a single row of
// buttons with the coin/start lamps at the bottom (the side panels are only ~15 % of
// the width). Off by default; the cabinet art is the default look.
void BezelRenderer::draw_controls(SDL_Renderer* ren, const SDL_FRect& panel,
                                  const GameTelemetry& tel, float time_s) const {
    const float w = panel.w, h = panel.h;
    const float bw = w * 0.90f, bh = h * 0.26f;
    const float bx = panel.x + (w - bw) * 0.5f, by = panel.y + h - bh - h * 0.02f;
    const float pad = std::max(4.0f, bw * 0.05f);

    fill_rect(ren, bx, by, bw, bh, 4, 12, 16, 200);
    fill_rect(ren, bx, by, bw, 2.0f, 70, 210, 130, 210);
    fill_rect(ren, bx, by + bh - 2.0f, bw, 2.0f, 70, 210, 130, 120);

    const float ts = std::max(1.0f, std::floor(bw / 110.0f));
    draw_text_scaled(ren, bx + pad, by + pad * 0.6f, ts, 160, 250, 190, "P1");

    // 8-way gate with the stick position.
    const float jcx = bx + bw * 0.30f, jcy = by + bh * 0.34f;
    const float jr = std::min(bw * 0.20f, bh * 0.16f);
    draw_circle_outline(ren, jcx, jcy, jr, 18, 45, 150, 100, 180);
    SDL_SetRenderDrawColor(ren, 45, 110, 80, 140);
    SDL_RenderLine(ren, jcx - jr, jcy, jcx + jr, jcy);
    SDL_RenderLine(ren, jcx, jcy - jr, jcx, jcy + jr);
    float dx = (tel.right ? 1.0f : 0.0f) - (tel.left ? 1.0f : 0.0f);
    float dy = (tel.down ? 1.0f : 0.0f) - (tel.up ? 1.0f : 0.0f);
    const float len = std::hypot(dx, dy);
    if (len > 0.01f) { dx /= len; dy /= len; }
    const float sx = jcx + dx * jr * 0.55f, sy = jcy + dy * jr * 0.55f;
    SDL_SetRenderDrawColor(ren, 120, 240, 160, 255);
    SDL_RenderLine(ren, jcx, jcy, sx, sy);
    fill_disc(ren, sx, sy, std::max(3.0f, jr * 0.34f), len > 0.01f ? 120 : 40,
              len > 0.01f ? 255 : 190, len > 0.01f ? 190 : 120, 255);

    // Start / coin lamps beside the gate.
    const float lamp_r = std::max(3.0f, jr * 0.30f);
    const float lx = bx + bw * 0.62f;
    const float ly0 = by + bh * 0.26f, ly1 = by + bh * 0.44f;
    fill_disc(ren, lx, ly0, lamp_r, tel.start ? 110 : 30, tel.start ? 255 : 55, tel.start ? 150 : 55, 245);
    fill_disc(ren, lx, ly1, lamp_r, tel.coin ? 255 : 30, tel.coin ? 210 : 55, tel.coin ? 70 : 55, 245);
    draw_text_scaled(ren, lx + lamp_r * 1.9f, ly0 - 4 * ts, ts, 170, 195, 185, "START");
    draw_text_scaled(ren, lx + lamp_r * 1.9f, ly1 - 4 * ts, ts, 170, 195, 185, "COIN");

    // Four buttons in one row.
    const float row_y = by + bh * 0.74f;
    const float br = std::min(bw * 0.075f, bh * 0.11f);
    const bool on[4] = {tel.btn1, tel.btn2, tel.btn3, tel.btn4};
    const char* lbl[4] = {"1", "2", "3", "4"};
    for (int i = 0; i < 4; ++i) {
        const float cx = bx + bw * (0.20f + 0.20f * (float)i);
        if (on[i]) { fill_disc(ren, cx, row_y, br * 1.40f, 40, 255, 150, 90); fill_disc(ren, cx, row_y, br, 150, 255, 190, 255); }
        else { fill_disc(ren, cx, row_y, br, 16, 34, 42, 235); draw_circle_outline(ren, cx, row_y, br, 14, 50, 180, 125, 205); }
        draw_text_scaled(ren, cx - 4 * ts, row_y - 4 * ts, ts, on[i] ? 10 : 130, on[i] ? 40 : 220, on[i] ? 30 : 175, lbl[i]);
    }

    const float glow = 0.5f + 0.5f * std::sin(time_s * 3.0f);
    if (tel.coin || tel.start)
        fill_rect(ren, bx, by, bw, 2.0f, 120, 255, 180, (uint8_t)(110 + 110 * glow));
}

// One line of host status in the chassis band under the aperture, so nothing is drawn
// over the cabinet art.
void BezelRenderer::draw_status(SDL_Renderer* ren, const SDL_FRect& gap,
                                const GameTelemetry& tel, float time_s) const {
    (void)time_s;
    if (gap.h < 8.0f) return;
    const float ts = std::max(1.0f, std::floor(gap.h / 10.0f));
    char text[160];
#ifdef BS_NATIVE
    const char* engine = tel.native_active ? "native" : "interp";
#else
    const char* engine = "interp";
#endif
    std::snprintf(text, sizeof text, "%.1f fps   x%d%s   %s   frame %llu",
                  tel.fps, tel.render_scale, tel.hd_textures ? " HD" : "", engine, tel.frame);
    const float tw = 8.0f * (float)std::strlen(text) * ts;
    const float x = gap.x + (gap.w - tw) * 0.5f;
    if (tw > gap.w) return;                                  // too narrow: stay clean
    draw_text_scaled(ren, x, gap.y + (gap.h - 8.0f * ts) * 0.5f, ts, 120, 150, 132, text);
}

void BezelRenderer::draw_scanlines(SDL_Renderer* ren, const SDL_FRect& game, int strength) const {
    if (strength <= 0) return;
    const float step = strength == 2 ? 2.0f : 3.0f;
    const uint8_t alpha = strength == 2 ? 70 : 35;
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
    if (!is_active(out_w, out_h, cfg)) {
        draw_scanlines(ren, game_rect, cfg.scanlines);
        return;
    }
    ensure_textures(ren);

    if (chassis_tex_) {
        SDL_FRect full{0, 0, (float)out_w, (float)out_h};
        SDL_RenderTexture(ren, chassis_tex_, nullptr, &full);
    }

    const SDL_FRect left{0, 0, game_rect.x, (float)out_h};
    const SDL_FRect right{game_rect.x + game_rect.w, 0, (float)out_w - (game_rect.x + game_rect.w), (float)out_h};
    // Keep the art's own aspect inside each panel (it matches at 16:9; on ultra-wide screens the
    // extra panel width stays as dark chassis rather than stretching the dragons).
    auto art_rect = [](const SDL_FRect& panel) {
        const float ar = (float)kPanelW / (float)kPanelH;
        float w = panel.w, h = w / ar;
        if (h > panel.h) { h = panel.h; w = h * ar; }
        return SDL_FRect{panel.x + (panel.w - w) * 0.5f, panel.y + (panel.h - h) * 0.5f, w, h};
    };
    const SDL_FRect left_art_dst = art_rect(left), right_art_dst = art_rect(right);
    if (left_art_)  SDL_RenderTexture(ren, left_art_, nullptr, &left_art_dst);
    if (right_art_) SDL_RenderTexture(ren, right_art_, nullptr, &right_art_dst);
    if (!left_art_) {
        std::vector<uint32_t> px;
        bake_side_art(px, 232, 720, true);
        SDL_Texture* t = SDL_CreateTexture(ren, SDL_PIXELFORMAT_RGBA8888, SDL_TEXTUREACCESS_STREAMING, 232, 720);
        if (t) { SDL_UpdateTexture(t, nullptr, px.data(), 232 * 4); SDL_SetTextureScaleMode(t, SDL_SCALEMODE_LINEAR);
                 SDL_RenderTexture(ren, t, nullptr, &left_art_dst); SDL_DestroyTexture(t); }
    }
    if (!right_art_) {
        std::vector<uint32_t> px;
        bake_side_art(px, 232, 720, false);
        SDL_Texture* t = SDL_CreateTexture(ren, SDL_PIXELFORMAT_RGBA8888, SDL_TEXTUREACCESS_STREAMING, 232, 720);
        if (t) { SDL_UpdateTexture(t, nullptr, px.data(), 232 * 4); SDL_SetTextureScaleMode(t, SDL_SCALEMODE_LINEAR);
                 SDL_RenderTexture(ren, t, nullptr, &right_art_dst); SDL_DestroyTexture(t); }
    }

    if (cfg.anim_controls) draw_controls(ren, left, tel, time_s);
    if (cfg.status_strip) {
        const SDL_FRect gap{game_rect.x, game_rect.y + game_rect.h, game_rect.w, out_h - (game_rect.y + game_rect.h)};
        draw_status(ren, gap, tel, time_s);
    }

    draw_scanlines(ren, game_rect, cfg.scanlines);
}
