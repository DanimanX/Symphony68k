#include "bezel.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>

static constexpr float kPi = 3.14159265358979323846f;
static constexpr int kArtW = 232, kArtH = 720;   // bezel-left/right.bmp

// The cabinet art (232x720 per side) is fitted to the panel size once (and again on resize), so the
// panels always line up with the aperture and the cover crop is not recomputed per frame.
BezelRenderer::~BezelRenderer() {
    release();
}

void BezelRenderer::release() {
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

static inline uint32_t pack_rgba(int r, int g, int b, int a) {
    return ((uint32_t)std::clamp(r, 0, 255) << 24)
         | ((uint32_t)std::clamp(g, 0, 255) << 16)
         | ((uint32_t)std::clamp(b, 0, 255) << 8)
         | (uint32_t)std::clamp(a, 0, 255);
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
            std::memcpy(out.data() + (size_t)y * src->w, (const uint8_t*)src->pixels + (size_t)y * src->pitch,
                        (size_t)src->w * 4);
        *w = src->w;
        *h = src->h;
        std::fprintf(stderr, "bezel art: %s (%dx%d)\n", path, src->w, src->h);
        SDL_DestroySurface(src);
        return true;
    }
    return false;
}

// Fits the source into a `dw` x `dh` panel. The art is scaled by width, so the dragons and the Bubble
// Bobble II logo stay whole; when the panel is taller than the scaled art, the short top and bottom
// remainder is filled by extending the art's edge rows (slightly darkened). A panel wider than the art's
// aspect (ultra-wide windows) crops vertically instead, centred.
static void build_cover(const std::vector<uint32_t>& src, int sw, int sh,
                        int dw, int dh, bool anchor_left, std::vector<uint32_t>& out) {
    out.assign((size_t)dw * (size_t)dh, 0);
    const double s = (double)dw / (double)sw;               // fit by width
    const double fit_h = (double)sh * s;
    const bool crop_v = fit_h > (double)dh;
    const double crop_h = crop_v ? (double)dh / s : (double)sh;
    const double sy0 = crop_v ? ((double)sh - crop_h) * 0.5 : 0.0;
    const int y_off = crop_v ? 0 : (int)std::lround(((double)dh - fit_h) * 0.5);
    (void)anchor_left;   // by width the art always fits horizontally, nothing to anchor
    for (int y = 0; y < dh; ++y) {
        double fy = sy0 + (double)(y - y_off) / s;
        double dim = 1.0;
        if (!crop_v && fy < 0.0) { fy = 0.0; dim = 0.82; }
        else if (!crop_v && fy > (double)(sh - 1)) { fy = (double)(sh - 1); dim = 0.82; }
        const int ya = std::clamp((int)fy, 0, sh - 1);
        const int yb = std::min(sh - 1, ya + 1);
        const double ty = fy - ya;
        for (int x = 0; x < dw; ++x) {
            const double fx = (double)x / s;
            const int xa = std::clamp((int)fx, 0, sw - 1);
            const int xb = std::min(sw - 1, xa + 1);
            const double tx = fx - xa;
            const uint32_t p00 = src[(size_t)ya * sw + xa], p01 = src[(size_t)ya * sw + xb];
            const uint32_t p10 = src[(size_t)yb * sw + xa], p11 = src[(size_t)yb * sw + xb];
            uint32_t px = 0xFF000000u;
            for (int shift = 0; shift <= 24; shift += 8) {
                const double top = (double)((p00 >> shift) & 255) * (1 - tx) + (double)((p01 >> shift) & 255) * tx;
                const double bot = (double)((p10 >> shift) & 255) * (1 - tx) + (double)((p11 >> shift) & 255) * tx;
                const unsigned v = (unsigned)((top * (1 - ty) + bot * ty) * dim + 0.5) & 255u;
                px |= v << shift;
            }
            out[(size_t)y * dw + x] = px;
        }
    }
}

void BezelRenderer::ensure_textures(SDL_Renderer* ren, int panel_w, int panel_h) {
    if (!art_tried_) {
        art_tried_ = true;
        if (!load_panel_pixels("bezel-left.bmp", left_src_, &src_w_, &src_h_)) src_w_ = src_h_ = 0;
        int rw = 0, rh = 0;
        if (!load_panel_pixels("bezel-right.bmp", right_src_, &rw, &rh)) right_src_.clear();
        else if (src_w_ == 0) { src_w_ = rw; src_h_ = rh; }
    }
    if (panel_w <= 0 || panel_h <= 0) return;
    if (panel_w == fit_w_ && panel_h == fit_h_ && left_art_ && (right_art_ || right_src_.empty())) return;
    fit_w_ = panel_w;
    fit_h_ = panel_h;
    auto rebuild = [&](const std::vector<uint32_t>& src, bool left, SDL_Texture** tex) {
        if (*tex) { SDL_DestroyTexture(*tex); *tex = nullptr; }
        if (src.empty() || src_w_ <= 0 || src_h_ <= 0) return;
        std::vector<uint32_t> fit;
        build_cover(src, src_w_, src_h_, panel_w, panel_h, left, fit);
        SDL_Texture* t = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, panel_w, panel_h);
        if (t) {
            SDL_UpdateTexture(t, nullptr, fit.data(), panel_w * 4);
            SDL_SetTextureScaleMode(t, SDL_SCALEMODE_NEAREST);
            *tex = t;
        }
    };
    rebuild(left_src_, true, &left_art_);
    rebuild(right_src_, false, &right_art_);
}

// Live control overlay on the left panel: the joystick gate with the four directions labelled and lit
// while pressed, the four buttons, the START/COIN lamps, and a line naming everything held right now.
// Everything sits in one translucent plate so it stays readable over the cabinet art.
void BezelRenderer::draw_controls(SDL_Renderer* ren, const SDL_FRect& panel,
                                  const GameTelemetry& tel, float time_s) const {
    const float w = panel.w, h = panel.h;
    const float bw = w - 6.0f, bh = std::min(h * 0.30f, w * 1.60f);
    const float bx = panel.x + (w - bw) * 0.5f, by = panel.y + h * 0.012f;
    const float pad = std::max(3.0f, bw * 0.03f);
    const float ts = std::max(1.0f, std::floor((bw - 2.0f * pad) / (8.0f * 11.0f)));   // "P1 CONTROLS"

    fill_rect(ren, bx, by, bw, bh, 5, 10, 14, 214);
    fill_rect(ren, bx, by, bw, 2.0f, 70, 210, 130, 220);
    fill_rect(ren, bx, by + bh - 2.0f, bw, 2.0f, 70, 210, 130, 120);

    draw_text_scaled(ren, bx + pad, by + pad * 0.5f, ts, 160, 250, 190, "P1 CONTROLS");

    // 8-way gate; the stick rests at the centre and the four directions light up.
    const float jcx = bx + bw * 0.50f, jcy = by + bh * 0.34f;
    const float jr = std::min(bw * 0.18f, bh * 0.135f);
    draw_circle_outline(ren, jcx, jcy, jr, 18, 45, 150, 100, 180);
    SDL_SetRenderDrawColor(ren, 45, 110, 80, 140);
    SDL_RenderLine(ren, jcx - jr, jcy, jcx + jr, jcy);
    SDL_RenderLine(ren, jcx, jcy - jr, jcx, jcy + jr);
    float dx = (tel.right ? 1.0f : 0.0f) - (tel.left ? 1.0f : 0.0f);
    float dy = (tel.down ? 1.0f : 0.0f) - (tel.up ? 1.0f : 0.0f);
    const float len = std::hypot(dx, dy);
    if (len > 0.01f) { dx /= len; dy /= len; }
    const float sx = jcx + dx * jr * 0.58f, sy = jcy + dy * jr * 0.58f;
    SDL_SetRenderDrawColor(ren, 120, 240, 160, 255);
    SDL_RenderLine(ren, jcx, jcy, sx, sy);
    fill_disc(ren, sx, sy, std::max(3.0f, jr * 0.34f), len > 0.01f ? 120 : 40,
              len > 0.01f ? 255 : 190, len > 0.01f ? 190 : 120, 255);

    // Direction letters around the gate, lit while that direction is held.
    const struct { const char* lbl; bool on; float x, y; } dirs[4] = {
        {"U", tel.up,    0.0f, -1.0f},
        {"D", tel.down,  0.0f,  1.0f},
        {"L", tel.left, -1.0f,  0.0f},
        {"R", tel.right, 1.0f,  0.0f},
    };
    for (const auto& d : dirs) {
        const float tx = jcx + d.x * (jr + 8.0f * ts) - 4.0f * ts;
        const float ty = jcy + d.y * (jr + 8.0f * ts) - 4.0f * ts;
        draw_text_scaled(ren, tx, ty, ts, d.on ? 30 : 120, d.on ? 255 : 165, d.on ? 120 : 160, d.lbl);
    }

    // Four buttons with their labels, lit while held.
    const float row_y = by + bh * 0.64f;
    const float br = std::min(bw * 0.075f, bh * 0.085f);
    const bool on[4] = {tel.btn1, tel.btn2, tel.btn3, tel.btn4};
    const char* lbl[4] = {"Z", "X", "C", "V"};   // keyboard defaults for buttons 1-4
    for (int i = 0; i < 4; ++i) {
        const float cx = bx + bw * (0.17f + 0.22f * (float)i);
        if (on[i]) { fill_disc(ren, cx, row_y, br * 1.45f, 40, 255, 150, 100); fill_disc(ren, cx, row_y, br, 150, 255, 190, 255); }
        else { fill_disc(ren, cx, row_y, br, 16, 34, 42, 235); draw_circle_outline(ren, cx, row_y, br, 14, 50, 180, 125, 205); }
        draw_text_scaled(ren, cx - 4.0f * ts, row_y - 4.0f * ts, ts, on[i] ? 10 : 130, on[i] ? 40 : 220, on[i] ? 30 : 175, lbl[i]);
    }

    // START / COIN lamps, each in its own column so the labels never run into the other lamp.
    const float lamp_r = std::max(3.0f, br * 0.55f);
    const float ly = by + bh * 0.82f;
    const float lx = bx + pad + lamp_r;
    fill_disc(ren, lx, ly, lamp_r, tel.start ? 110 : 30, tel.start ? 255 : 55, tel.start ? 150 : 55, 245);
    draw_text_scaled(ren, lx + lamp_r * 2.0f, ly - 4.0f * ts, ts, tel.start ? 140 : 150, tel.start ? 255 : 175, tel.start ? 170 : 165, "START");
    const float lx2 = bx + bw * 0.56f + lamp_r;
    fill_disc(ren, lx2, ly, lamp_r, tel.coin ? 255 : 30, tel.coin ? 210 : 55, tel.coin ? 70 : 55, 245);
    draw_text_scaled(ren, lx2 + lamp_r * 2.0f, ly - 4.0f * ts, ts, tel.coin ? 255 : 150, tel.coin ? 230 : 175, tel.coin ? 120 : 165, "COIN");

    // Everything held right now, spelled out (what the game is actually receiving).
    char held[64]; held[0] = 0;
    auto add = [&](const char* t) { if (held[0]) std::strncat(held, " ", sizeof held - std::strlen(held) - 1);
                                    std::strncat(held, t, sizeof held - std::strlen(held) - 1); };

    if (tel.up) add("U");
    if (tel.down) add("D");
    if (tel.left) add("L");
    if (tel.right) add("R");
    if (tel.btn1) add("Z");
    if (tel.btn2) add("X");
    if (tel.btn3) add("C");
    if (tel.btn4) add("V");
    if (tel.start) add("ST");
    if (tel.coin) add("CN");
    draw_text_scaled(ren, bx + pad, by + bh - pad - 8.0f * ts - 2.0f, ts, held[0] ? 120 : 90, held[0] ? 255 : 110,
                     held[0] ? 180 : 110, held[0] ? held : "-");

    const float glow = 0.5f + 0.5f * std::sin(time_s * 3.0f);
    if (tel.coin || tel.start)
        fill_rect(ren, bx, by, bw, 2.0f, 120, 255, 180, (uint8_t)(110 + 110 * glow));
}

// Score / high score / lives / round, plus the host status, on the right panel. Values are formatted with
// the game's own convention (score in points, round as "A-1") so they read the same as the arcade HUD.
void BezelRenderer::draw_stats(SDL_Renderer* ren, const SDL_FRect& panel,
                               const GameTelemetry& tel, float time_s) const {
    (void)time_s;
    const float w = panel.w, h = panel.h;
    const float bw = w - 6.0f;
    const float bx = panel.x + (w - bw) * 0.5f;
    const float pad = std::max(3.0f, bw * 0.03f);
    // Eight characters per row is the widest line, so the readout keeps 2x text down to ~16:9 at 1194 px.
    const float ts = std::max(1.0f, std::floor((bw - 2.0f * pad) / (8.0f * 8.0f)));
    const float line = 10.0f * ts;
    const float bh = pad * 2.0f + 6.0f * line + 2.0f * 9.0f + 6.0f;
    const float by = panel.y + h * 0.012f;

    fill_rect(ren, bx, by, bw, bh, 5, 10, 14, 214);
    fill_rect(ren, bx, by, bw, 2.0f, 70, 170, 235, 220);
    fill_rect(ren, bx, by + bh - 2.0f, bw, 2.0f, 70, 170, 235, 120);

    char text[64];
    // A label on the left and its value right-aligned against the plate's inner edge.
    auto row = [&](float y, const char* label, const char* value, uint8_t lr, uint8_t lg, uint8_t lb,
                   uint8_t vr, uint8_t vg, uint8_t vb) {
        draw_text_scaled(ren, bx + pad, y, ts, lr, lg, lb, label);
        const float vw = 8.0f * ts * (float)std::strlen(value);
        draw_text_scaled(ren, bx + bw - pad - vw, y, ts, vr, vg, vb, value);
    };
    auto value = [&](float y, const char* v, uint8_t r, uint8_t g, uint8_t b) {
        const float vw = 8.0f * ts * (float)std::strlen(v);
        draw_text_scaled(ren, bx + bw - pad - vw, y, ts, r, g, b, v);
    };
    float y = by + pad;
    draw_text_scaled(ren, bx + pad, y, ts, 140, 255, 170, "1UP");      // green, like "1UP"
    std::snprintf(text, sizeof text, "%llu", tel.score % 10000000ull);
    value(y + line, text, 200, 255, 215);
    y += 2.0f * line;
    draw_text_scaled(ren, bx + pad, y, ts, 255, 120, 200, "HIGH");     // pink, like "HIGH SCORE"
    std::snprintf(text, sizeof text, "%llu", tel.hiscore % 10000000ull);
    value(y + line, text, 255, 200, 230);
    y += 2.0f * line;
    std::snprintf(text, sizeof text, "%d", tel.lives);
    row(y, "LIVES", text, 225, 230, 220, 225, 230, 220);
    y += line;
    if (tel.playing)
        std::snprintf(text, sizeof text, "%c-%d", (char)('A' + std::min(tel.world, 25)), tel.round_in_world);
    else
        std::snprintf(text, sizeof text, "--");
    row(y, "ROUND", text, 225, 230, 220, 225, 230, 220);
    y += line + 2.0f;

#ifdef BS_NATIVE
    const char* engine = tel.native_active ? "native" : "interp";
#else
    const char* engine = "interp";
#endif
    std::snprintf(text, sizeof text, "%.0f fps  x%d %s", tel.fps, tel.render_scale, tel.hd_textures ? "HD" : "");
    draw_text_scaled(ren, bx + pad, y, 1.0f, 120, 150, 132, text);
    std::snprintf(text, sizeof text, "%s  f%llu", engine, tel.frame % 1000000ull);
    draw_text_scaled(ren, bx + pad, y + 9.0f, 1.0f, 120, 150, 132, text);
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
    const SDL_FRect left{0, 0, game_rect.x, (float)out_h};
    const SDL_FRect right{game_rect.x + game_rect.w, 0, (float)out_w - (game_rect.x + game_rect.w), (float)out_h};
    ensure_textures(ren, (int)std::lround(left.w), (int)std::lround(left.h));

    // Backdrop behind the panels (the fitted art covers it; this only fills rounding edges). A fill rect
    // is used instead of a scaled texture: with the software renderer a full-surface scaled blit costs more
    // than everything else in the frame.
    SDL_SetRenderDrawColor(ren, 10, 13, 18, 255);
    SDL_FRect lp_fill{0, 0, std::ceil(left.w), (float)out_h};
    SDL_FRect rp_fill{std::floor(right.x), 0, std::ceil(right.w), (float)out_h};
    SDL_RenderFillRect(ren, &lp_fill);
    SDL_RenderFillRect(ren, &rp_fill);
    // The fitted art already has the panel's exact size and the cover crop baked in.
    if (left_art_) SDL_RenderTexture(ren, left_art_, nullptr, &left);
    else {
        std::vector<uint32_t> px;
        bake_side_art(px, (int)left.w, (int)left.h, true);
        SDL_Texture* t = SDL_CreateTexture(ren, SDL_PIXELFORMAT_RGBA8888, SDL_TEXTUREACCESS_STREAMING,
                                           (int)left.w, (int)left.h);
        if (t) { SDL_UpdateTexture(t, nullptr, px.data(), (int)left.w * 4); SDL_RenderTexture(ren, t, nullptr, &left); SDL_DestroyTexture(t); }
    }
    if (right_art_) SDL_RenderTexture(ren, right_art_, nullptr, &right);
    else {
        std::vector<uint32_t> px;
        bake_side_art(px, (int)right.w, (int)right.h, false);
        SDL_Texture* t = SDL_CreateTexture(ren, SDL_PIXELFORMAT_RGBA8888, SDL_TEXTUREACCESS_STREAMING,
                                           (int)right.w, (int)right.h);
        if (t) { SDL_UpdateTexture(t, nullptr, px.data(), (int)right.w * 4); SDL_RenderTexture(ren, t, nullptr, &right); SDL_DestroyTexture(t); }
    }

    // A thin accent line on each side of the aperture (green left, blue right, the dragons' colours).
    SDL_SetRenderDrawColor(ren, 60, 200, 120, 190);
    SDL_FRect rim_l{game_rect.x - 2.0f, 0, 2.0f, (float)out_h};
    SDL_RenderFillRect(ren, &rim_l);
    SDL_SetRenderDrawColor(ren, 70, 170, 235, 190);
    SDL_FRect rim_r{game_rect.x + game_rect.w, 0, 2.0f, (float)out_h};
    SDL_RenderFillRect(ren, &rim_r);

    if (cfg.anim_controls) draw_controls(ren, left, tel, time_s);
    if (cfg.status_strip) draw_stats(ren, right, tel, time_s);

    draw_scanlines(ren, game_rect, cfg.scanlines);
}
