// Symphony68k host: window, input, pacing, settings, in-game menu.
#define BS_SDL_MAIN 1
#include "sdl_compat.h"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <condition_variable>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
extern "C" {
#include "f3.h"
#include "f3_video.h"
#include "hd_upscale.h"
#ifdef BS_NATIVE
#include "f3_native.h"
#endif
}
#include "settings.h"
#include "audio_remaster.h"
#include "telemetry.h"
#include "bezel.h"
#include "menu.h"
#ifndef BS_VERSION
#define BS_VERSION "dev"
#endif

#ifdef __linux__
#include <sys/resource.h>
#include <sys/syscall.h>
#include <unistd.h>
// Per-thread nice value (Linux threads are schedulable entities with their own nice). Emulation must never lose CPU to the
// renderer: a dropped video frame costs one picture, a late emulation frame slows the game and starves the audio.
static void bs_thread_nice(int n) {
    const char* e = std::getenv("BS_NICE");
    if (e && std::atoi(e) == 0) return;               // BS_NICE=0: leave priorities alone
    setpriority(PRIO_PROCESS, (id_t)syscall(SYS_gettid), n);   // raising priority needs root/CAP_SYS_NICE; failure is harmless
}
#else
static void bs_thread_nice(int) {}
#endif

// Soft limiter is now provided inside AudioRemaster::process() for both Original and Remaster modes.

static f3_machine_t M;

// MAME draws sprites from the list captured at the previous screen update. Bubble Bobble II runs with
// sprite_lag 1 (taito_f3_v.cpp f3_config_table: BUBSYMPH { extend 1, lag 1 }), so keep a short history of
// sprite RAM, one entry per emulated frame, and hand the renderer the previous frame's list.
struct SpriteHistory {
    static constexpr int N = 4;
    uint8_t buf[N][0x10000];
    int head = 0;
    bool primed = false;
    void push(const uint8_t* cur) {
        head = (head + 1) % N;
        std::memcpy(buf[head], cur, 0x10000);
        if (!primed) { for (int i = 0; i < N; i++) std::memcpy(buf[i], cur, 0x10000); primed = true; }
    }
    const uint8_t* lagged(int lag) const { return buf[(head - lag + N * 4) % N]; }
};
static SpriteHistory SH;
static int sprite_lag() { const char* e = getenv("BS_SPRLAG"); return e ? atoi(e) : 1; }  // bublbob2: lag 1


// Video runs on its own thread: the emulation thread hands over a copy of the video state (about 270 KB) after each
// frame and goes on; the render thread (which itself fans out over several cores) fills a pixel buffer that the main
// thread uploads when it is ready. A slow x3/x4 render therefore lowers the displayed fps, never the game speed or audio.
struct VideoSnap {
    uint8_t pal[0x8000], spr[0x10000], pf[0xC000], text[0x2000], chr[0x2000], line[0x10000], pivot[0x10000];
    uint32_t vc[8];
};
class AsyncRender {
public:
    AsyncRender(const f3_machine_t& m) : m_(m), th_([this] { run(); }) {}
    ~AsyncRender() { { std::lock_guard<std::mutex> l(mu_); quit_ = true; } cv_.notify_all(); th_.join(); }
    // Non-blocking: returns false (frame not rendered) while the previous one is still being drawn.
    bool submit(const uint8_t* lagged_sprites, int scale, bool hd) {
        std::lock_guard<std::mutex> l(mu_);
        if (busy_) return false;
        std::memcpy(snap_.pal, m_.pal, sizeof snap_.pal); std::memcpy(snap_.spr, lagged_sprites, sizeof snap_.spr);
        std::memcpy(snap_.pf, m_.pf, sizeof snap_.pf); std::memcpy(snap_.text, m_.text, sizeof snap_.text);
        std::memcpy(snap_.chr, m_.chr, sizeof snap_.chr); std::memcpy(snap_.line, m_.line, sizeof snap_.line);
        std::memcpy(snap_.pivot, m_.pivot, sizeof snap_.pivot); std::memcpy(snap_.vc, m_.vc, sizeof snap_.vc);
        scale_ = scale; hd_ = hd; busy_ = true; job_ = true;
        cv_.notify_all();
        return true;
    }
    // Takes the newest finished frame, if any.
    bool poll(std::vector<uint32_t>& dst, int& scale) {
        std::lock_guard<std::mutex> l(mu_);
        if (!done_) return false;
        dst.swap(out_); scale = out_scale_; done_ = false;
        return true;
    }
    double last_render_ms() { std::lock_guard<std::mutex> l(mu_); return last_ms_; }
private:
    void run() {
        bs_thread_nice(5);                            // the renderer yields to emulation; its band threads inherit this
        std::vector<uint32_t> back;
        std::vector<uint32_t> native1x((size_t)F3V_WIDTH * F3V_HEIGHT);
        for (;;) {
            int scale; bool hd;
            {
                std::unique_lock<std::mutex> l(mu_);
                cv_.wait(l, [this] { return job_ || quit_; });
                if (quit_) return;
                job_ = false; scale = scale_; hd = hd_;
            }
            const int eff_scale = hd ? std::max(scale, 2) : scale;
            back.resize((size_t)F3V_WIDTH * F3V_HEIGHT * eff_scale * eff_scale);
            f3v_inputs_t in = {};
            in.tilemap = m_.rs.tilemap; in.tilemap_hi = m_.rs.tilemap_hi;
            in.sprites = m_.rs.sprites; in.sprites_hi = m_.rs.sprites_hi;
            in.pal = snap_.pal; in.spr = snap_.spr; in.pf = snap_.pf; in.text = snap_.text; in.chr = snap_.chr;
            in.line = snap_.line; in.pivot = snap_.pivot; in.ctrl = snap_.vc;
            Uint64 t0 = SDL_GetTicksNS();
            if (hd) {
                f3v_render(&in, native1x.data(), 1);
                bs_hd_upscale(native1x.data(), F3V_WIDTH, F3V_HEIGHT, back.data(), eff_scale);
            } else {
                f3v_render(&in, back.data(), eff_scale);       // snap_ is not touched by submit() while busy_
            }
            double ms = (double)(SDL_GetTicksNS() - t0) / 1e6;
            std::lock_guard<std::mutex> l(mu_);
            out_.swap(back); out_scale_ = eff_scale; done_ = true; busy_ = false; last_ms_ = ms;
        }
    }
    const f3_machine_t& m_;
    VideoSnap snap_{};
    std::mutex mu_; std::condition_variable cv_;
    bool job_ = false, busy_ = false, done_ = false, quit_ = false, hd_ = false;
    int scale_ = 1, out_scale_ = 1; double last_ms_ = 0;
    std::vector<uint32_t> out_;
    std::thread th_;                                   // declared last: starts after everything above is initialised
};

static std::string find_rom(const Settings& s, int argc, char** argv) {
    for (int i = 1; i < argc; i++)
        if (argv[i][0] != '-' && std::strstr(argv[i], ".zip")) return argv[i];
    if (!s.rom.empty()) return s.rom;
    for (const char* p : {"bublbob2.zip", "roms/bublbob2.zip"}) {
        FILE* f = std::fopen(p, "rb");
        if (f) { std::fclose(f); return p; }
    }
    return "";
}

static const char* const kNotice =
    "Symphony68k recompiles the game code of Bubble Bobble II. It does NOT include the game: you must own an original\n"
    "copy (the bublbob2.zip ROM set from your own arcade board or a legally obtained dump) and supply it yourself.\n"
    "The recompiled routines are derived from that game's program; do not redistribute them or the ROM.\n";

static void render_home_console_gameover(SDL_Renderer* ren, int ow, int oh,
                                         int world, int round_in_world,
                                         unsigned long long score, unsigned long long hiscore,
                                         int sel) {
    const int k = SDL_max(1, SDL_min(ow / 420, oh / 240));
    const float lw = (float)ow / (float)k;
    const float lh = (float)oh / (float)k;

    SDL_SetRenderDrawBlendMode(ren, SDL_BLENDMODE_BLEND);
    SDL_SetRenderDrawColor(ren, 4, 6, 14, 215);
    SDL_FRect full{ 0, 0, (float)ow, (float)oh };
    SDL_RenderFillRect(ren, &full);

    SDL_SetRenderScale(ren, (float)k, (float)k);
    auto centered = [&](float y, const char* t) {
        SDL_RenderDebugText(ren, (lw - 8.0f * (float)std::strlen(t)) * 0.5f, y, t);
    };

    const float pw = std::min(lw * 0.82f, 340.0f);
    const float ph = 152.0f;
    const float px = (lw - pw) * 0.5f;
    const float py = (lh - ph) * 0.5f;

    SDL_SetRenderDrawColor(ren, 10, 14, 28, 248);
    SDL_FRect panel{ px, py, pw, ph };
    SDL_RenderFillRect(ren, &panel);

    // Top & bottom neon accent borders
    SDL_SetRenderDrawColor(ren, 255, 48, 96, 255);
    SDL_FRect top_l{ px, py, pw * 0.5f, 2.0f }; SDL_RenderFillRect(ren, &top_l);
    SDL_SetRenderDrawColor(ren, 0, 225, 255, 255);
    SDL_FRect top_r{ px + pw * 0.5f, py, pw * 0.5f, 2.0f }; SDL_RenderFillRect(ren, &top_r);
    SDL_SetRenderDrawColor(ren, 40, 110, 145, 220);
    SDL_FRect bot_b{ px, py + ph - 2.0f, pw, 2.0f }; SDL_RenderFillRect(ren, &bot_b);

    SDL_SetRenderDrawColor(ren, 255, 72, 110, 255);
    centered(py + 14.0f, "GAME OVER");
    SDL_SetRenderDrawColor(ren, 0, 225, 255, 255);
    centered(py + 28.0f, "HOME CONSOLE MODE");

    const char wch = (world >= 0 && world < 26) ? (char)('A' + world) : 'A';
    char stats[72];
    std::snprintf(stats, sizeof stats, "STAGE %c-%d   SCORE %llu   HI %llu",
                  wch, round_in_world > 0 ? round_in_world : 1, score, hiscore);
    SDL_SetRenderDrawColor(ren, 200, 225, 240, 255);
    centered(py + 48.0f, stats);

    char opt0[64];
    std::snprintf(opt0, sizeof opt0, "CONTINUE (RESTART STAGE %c-%d)", wch, round_in_world > 0 ? round_in_world : 1);
    const char* opts[2] = { opt0, "QUIT TO TITLE" };
    for (int i = 0; i < 2; ++i) {
        const float y = py + 74.0f + (float)i * 22.0f;
        if (i == sel) {
            SDL_SetRenderDrawColor(ren, 18, 66, 92, 245);
            SDL_FRect hl{ px + 18.0f, y - 4.0f, pw - 36.0f, 16.0f };
            SDL_RenderFillRect(ren, &hl);
            SDL_SetRenderDrawColor(ren, 0, 235, 255, 255);
            SDL_FRect ind{ px + 18.0f, y - 4.0f, 3.0f, 16.0f };
            SDL_RenderFillRect(ren, &ind);
        }
        SDL_SetRenderDrawColor(ren, i == sel ? 255 : 175, i == sel ? 235 : 190, i == sel ? 110 : 205, 255);
        centered(y, opts[i]);
    }

    SDL_SetRenderDrawColor(ren, 120, 175, 200, 255);
    centered(py + ph - 20.0f, "Up/Down: Select   Enter / A / Start: Confirm");
    SDL_SetRenderScale(ren, 1.0f, 1.0f);
}

int main(int argc, char** argv) {
    for (int i = 1; i < argc; i++) if (!std::strcmp(argv[i], "--list-renderers")) {
        if (!SDL_Init(SDL_INIT_VIDEO)) { std::fprintf(stderr, "SDL_Init failed: %s\n", SDL_GetError()); return 1; }
        std::printf("video driver: %s\nrender drivers:", SDL_GetCurrentVideoDriver());
        for (int k = 0; k < SDL_GetNumRenderDrivers(); k++) std::printf(" %s", SDL_GetRenderDriver(k));
        std::printf("\n");
        return 0;
    }
    for (int i = 1; i + 1 < argc; i++) if (!std::strcmp(argv[i], "--bezel-preview")) {
        const char* out_bmp = argv[i + 1];
        bool show_menu = false;
        for (int j = 1; j < argc; j++) if (!std::strcmp(argv[j], "--with-menu")) show_menu = true;
        if (!SDL_Init(SDL_INIT_VIDEO)) { std::fprintf(stderr, "SDL_Init failed: %s\n", SDL_GetError()); return 1; }
        SDL_Window* pw = SDL_CreateWindow("BezelPreview", 1280, 720, 0);
        SDL_Renderer* pr = pw ? SDL_CreateRenderer(pw, "software") : nullptr;
        if (!pr) { std::fprintf(stderr, "preview renderer failed: %s\n", SDL_GetError()); return 1; }
        BezelRenderer bz;
        BezelConfig bcfg; bcfg.enabled = true; bcfg.anim_controls = true; bcfg.status_strip = true; bcfg.scanlines = 1;
        GameTelemetry tel;
        tel.right = true; tel.up = true; tel.btn1 = true; tel.coin = true;
        tel.fps = 58.9f; tel.render_scale = 2; tel.hd_textures = true; tel.native_active = true; tel.native_calls = 184233;
        tel.frame = 3600;
        tel.score = 24850; tel.hiscore = 30000; tel.lives = 3; tel.playing = true; tel.world = 0; tel.round_in_world = 3;
        SDL_SetRenderDrawColor(pr, 4, 8, 18, 255); SDL_RenderClear(pr);
        SDL_FRect gr = bz.compute_game_rect(1280, 720, bcfg);
        SDL_SetRenderDrawColor(pr, 8, 16, 36, 255); SDL_RenderFillRect(pr, &gr);
        bz.render(pr, 1280, 720, gr, tel, bcfg, 1.4f);
        if (show_menu) { Settings mst; MenuUI mui; mui.tab = 1; mui.sel = 0; mui.render(pr, 1280, 720, mst, BS_VERSION); }
        SDL_RenderPresent(pr);
        if (SDL_Surface* sf = SDL_RenderReadPixels(pr, nullptr)) { SDL_SaveBMP(sf, out_bmp); SDL_DestroySurface(sf); }
        bz.release(); SDL_DestroyRenderer(pr); SDL_DestroyWindow(pw); SDL_Quit();
        return 0;
    }
    Settings st;
    st.load("settings.ini");
    std::fprintf(stderr, "%s", kNotice);
    std::string rom = find_rom(st, argc, argv);
    if (rom.empty()) {
        std::fprintf(stderr, "Symphony68k: ROM not found. Put your bublbob2.zip next to the executable, "
                             "in roms/, or pass it as an argument (or rom= in settings.ini).\n"
                             "You need your own original copy of the game; it is not provided.\n");
        return 1;
    }
    char err[256];
    if (f3_init(&M, rom.c_str(), err, sizeof err)) {
        std::fprintf(stderr, "Symphony68k: %s\n", err);
        return 1;
    }
    f3_eeprom_load(&M, "eeprom.nv");
#ifdef BS_NATIVE
    bool native_report = false;
    const char* profile_in = nullptr; const char* profile_out = nullptr;
    {
        // Recompiled code is the default. --interpreter runs the whole game in the 68k interpreter (reference).
        bool nat = true, ver = false, force = false;
        std::vector<uint32_t> only, skip;
        for (int i = 1; i < argc; i++) {
            if (!std::strcmp(argv[i], "--interpreter")) nat = false;
            else if (!std::strcmp(argv[i], "--native")) nat = true;
            else if (!std::strcmp(argv[i], "--native-verify")) { nat = true; ver = true; }
            else if (!std::strcmp(argv[i], "--native-report")) native_report = true;
            else if (!std::strcmp(argv[i], "--native-profile") && i + 1 < argc) profile_in = argv[++i];
            else if (!std::strcmp(argv[i], "--native-profile-out") && i + 1 < argc) profile_out = argv[++i];
            else if (!std::strcmp(argv[i], "--native-only") && i + 1 < argc) for (char* p = argv[++i]; *p;) { only.push_back((uint32_t)std::strtoul(p, &p, 16)); if (*p == ',') p++; }
            else if (!std::strcmp(argv[i], "--native-skip") && i + 1 < argc) for (char* p = argv[++i]; *p;) { skip.push_back((uint32_t)std::strtoul(p, &p, 16)); if (*p == ',') p++; }
            else if (!std::strcmp(argv[i], "--native-force")) force = true;
        }
        if (nat) {
            f3_native_set_filter(only.data(), (unsigned)only.size(), skip.data(), (unsigned)skip.size());
            f3_native_enable(&M, ver);
            if (ver) { /* verification measures every routine: no profile */ }
            else if (profile_in) { if (f3_native_profile_load(profile_in)) std::fprintf(stderr, "cannot read profile %s\n", profile_in); }
            else { f3_native_profile_load_string(bs_native_profile_text); if (force) bs_native_allow_unprofiled(); }
            std::fprintf(stderr, "recompiled game code enabled%s\n", ver ? " (verify)" : "");
        } else std::fprintf(stderr, "interpreter mode (reference)\n");
    }
#endif

    // --headless N out.ppm [scale]: run N frames without a window, write the last frame (CI smoke test)
    for (int i = 1; i + 2 < argc; i++) {
        if (std::strcmp(argv[i], "--headless") != 0) continue;
        int n = std::atoi(argv[i + 1]);
        int sc = (i + 3 < argc && argv[i + 3][0] != '-') ? std::atoi(argv[i + 3]) : 1;
        if (sc < 1 || sc > 4) sc = 1;
        // --press KEY:from-to (frames); KEY = 5 coin, 1/2 start, u/d/l/r stick, z/x/c/v buttons
        struct Press { char k; int a, b; };
        std::vector<Press> presses;
        for (int j = 1; j + 1 < argc; j++) {
            Press pr; if (std::strcmp(argv[j], "--press") == 0 && std::sscanf(argv[j + 1], "%c:%d-%d", &pr.k, &pr.a, &pr.b) == 3) presses.push_back(pr);
        }
        const char* wavpath = nullptr;
        for (int j = 1; j + 1 < argc; j++) if (std::strcmp(argv[j], "--wav") == 0) wavpath = argv[j + 1];
        std::vector<int16_t> wav; double aacc = 0;
        const bool bench = std::getenv("BS_BENCH") != nullptr;   // time f3v_render every frame at this scale
        std::vector<uint32_t> bimg; double bsum = 0, bmax = 0; int bn = 0;
        if (bench) bimg.resize((size_t)F3V_WIDTH * F3V_HEIGHT * sc * sc);
        bs_prof_on = std::getenv("BS_PROF") != nullptr;
        const unsigned long long prof_t0 = bs_prof_now();
        for (int f = 0; f < n; f++) {
            M.in0 = 0xFFFF; M.in1 = 0xFFFF; M.coin_pins = 0xFE;
            for (auto& pr : presses) {
                if (f < pr.a || f > pr.b) continue;
                switch (pr.k) {
                case '5': M.coin_pins &= (uint8_t)~0x10; break;
                case '1': M.in0 &= (uint16_t)~(1u << 12); break;
                case '2': M.in0 &= (uint16_t)~(1u << 13); break;
                case 'z': M.in0 &= (uint16_t)~(1u << 0); break;
                case 'x': M.in0 &= (uint16_t)~(1u << 1); break;
                case 'u': M.in1 &= (uint16_t)~(1u << 0); break;
                case 'd': M.in1 &= (uint16_t)~(1u << 1); break;
                case 'l': M.in1 &= (uint16_t)~(1u << 2); break;
                case 'r': M.in1 &= (uint16_t)~(1u << 3); break;
                }
            }
            f3_run_frame(&M);
            SH.push(M.spr);
            if (bench && f >= 300) {
                f3v_inputs_t bin = {};
                bin.tilemap = M.rs.tilemap; bin.tilemap_hi = M.rs.tilemap_hi; bin.sprites = M.rs.sprites; bin.sprites_hi = M.rs.sprites_hi;
                bin.pal = M.pal; bin.spr = SH.lagged(sprite_lag()); bin.pf = M.pf; bin.text = M.text; bin.chr = M.chr;
                bin.line = M.line; bin.pivot = M.pivot; bin.ctrl = M.vc;
                Uint64 t0 = SDL_GetTicksNS();
                f3v_render(&bin, bimg.data(), sc);
                double ms = (double)(SDL_GetTicksNS() - t0) / 1e6;
                bsum += ms; bmax = std::max(bmax, ms); bn++;
            }
            if (std::getenv("BS_AUDIO_PENDING") && f % 3600 == 3599) std::fprintf(stderr, "frame %d: sound ring pending %d, cycles/frame %.1f\n", f + 1, f3_audio_pending(&M), (double)M.cycles_total / (f + 1));
            if (wavpath) {
                aacc += (double)(int)EN_OUTPUT_HZ / 58.94;
                int want = (int)aacc; aacc -= want;
                size_t at = wav.size(); wav.resize(at + (size_t)want * 2);
                int got = f3_audio_render(&M, wav.data() + at, want);
                wav.resize(at + (size_t)got * 2);
                if (got < want) wav.resize(at + (size_t)want * 2, 0);
            }
        }
        if (wavpath) {
            FILE* w = std::fopen(wavpath, "wb");
            if (w) {
                uint32_t dlen = (uint32_t)(wav.size() * 2), rate = EN_OUTPUT_HZ, br = rate * 4, riff = 36 + dlen;
                uint16_t fmt = 1, ch = 2, ba = 4, bits = 16; uint32_t fl = 16;
                std::fwrite("RIFF", 1, 4, w); std::fwrite(&riff, 4, 1, w); std::fwrite("WAVEfmt ", 1, 8, w);
                std::fwrite(&fl, 4, 1, w); std::fwrite(&fmt, 2, 1, w); std::fwrite(&ch, 2, 1, w);
                std::fwrite(&rate, 4, 1, w); std::fwrite(&br, 4, 1, w); std::fwrite(&ba, 2, 1, w); std::fwrite(&bits, 2, 1, w);
                std::fwrite("data", 1, 4, w); std::fwrite(&dlen, 4, 1, w); std::fwrite(wav.data(), 2, wav.size(), w);
                std::fclose(w);
            }
        }
        if (bs_prof_on) {
            const double fr = (double)n;
            std::fprintf(stderr, "prof per frame (ms): main CPU %.2f | en_run %.2f (sound CPU %.2f, sync_audio %.2f = ES5505 %.2f + ES5510 %.2f) | total frame loop %.2f\n",
                         (double)bs_prof_ns[0] / 1e6 / fr, (double)bs_prof_ns[1] / 1e6 / fr, (double)bs_prof_ns[2] / 1e6 / fr,
                         (double)bs_prof_ns[3] / 1e6 / fr, (double)bs_prof_ns[4] / 1e6 / fr, (double)bs_prof_ns[5] / 1e6 / fr,
                         (double)(bs_prof_now() - prof_t0) / 1e6 / fr);
        }
        if (bench && bn) std::fprintf(stderr, "render x%d: %d frames, avg %.2f ms, max %.2f ms\n", sc, bn, bsum / bn, bmax);
        std::vector<uint32_t> img((size_t)F3V_WIDTH * F3V_HEIGHT * sc * sc);
        f3v_inputs_t in = {};
        in.tilemap = M.rs.tilemap; in.tilemap_hi = M.rs.tilemap_hi;
        in.sprites = M.rs.sprites; in.sprites_hi = M.rs.sprites_hi;
        in.pal = M.pal; in.spr = SH.lagged(sprite_lag()); in.pf = M.pf; in.text = M.text; in.chr = M.chr;
        in.line = M.line; in.pivot = M.pivot; in.ctrl = M.vc;
        f3v_render(&in, img.data(), sc);
        FILE* o = std::fopen(argv[i + 2], "wb");
        if (!o) { std::perror("open output"); return 1; }
        std::fprintf(o, "P6\n%d %d\n255\n", F3V_WIDTH * sc, F3V_HEIGHT * sc);
        for (uint32_t px : img) { unsigned char c[3] = {(unsigned char)(px >> 24), (unsigned char)(px >> 16), (unsigned char)(px >> 8)}; std::fwrite(c, 1, 3, o); }
        std::fclose(o);
#ifdef BS_NATIVE
        if (native_report) f3_native_report(stdout);
        if (profile_out) f3_native_profile_save(profile_out);
#endif
        f3_free(&M);
        return 0;
    }

    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_GAMEPAD)) {
        std::fprintf(stderr, "SDL_Init failed: %s\n", SDL_GetError());
        return 1;
    }
    // Renderer preference: --renderer a,b,c > BS_RENDERER > settings.ini; "auto" lets SDL pick. --handheld is the
    // profile for ARM handhelds (Mali/Panfrost/libmali on KMSDRM): fullscreen, GLES2 first, then Vulkan.
    bool handheld = false;
    std::string renderer_pref = st.renderer;
    if (const char* e = std::getenv("BS_RENDERER")) renderer_pref = e;
    for (int i = 1; i < argc; i++) {
        if (!std::strcmp(argv[i], "--handheld")) handheld = true;
        else if (!std::strcmp(argv[i], "--renderer") && i + 1 < argc) renderer_pref = argv[++i];
    }
    if (handheld) { st.fullscreen = true; if (renderer_pref == "auto") renderer_pref = "opengles2,vulkan,software"; }
    // Fullscreen from the start (not after the fact): on fbdev/Mali handhelds a window bigger than the panel makes every
    // swap pay for a scaled surface.
    const int init_h = 224 * st.window_scale;
    const int init_w = st.bezel ? (init_h * 16 / 9) : (320 * st.window_scale * 4 / 3);
    SDL_Window* win = SDL_CreateWindow("Symphony68k " BS_VERSION, init_w, init_h,
                                       SDL_WINDOW_RESIZABLE | (st.fullscreen ? BS_WINDOW_FULLSCREEN : 0));
    SDL_Renderer* ren = nullptr;
    if (win) {
        // Try each requested driver in order; a driver the build/GPU lacks just falls through to the next.
        std::string list = renderer_pref == "auto" ? "" : renderer_pref;
        size_t pos = 0;
        while (!ren && pos <= list.size() && !list.empty()) {
            size_t c = list.find(',', pos);
            std::string name = list.substr(pos, c == std::string::npos ? std::string::npos : c - pos);
            pos = c == std::string::npos ? list.size() + 1 : c + 1;
            if (!name.empty() && name != "auto") ren = SDL_CreateRenderer(win, name.c_str());
            if (!ren && !name.empty()) std::fprintf(stderr, "renderer '%s' unavailable: %s\n", name.c_str(), SDL_GetError());
        }
        if (!ren) ren = SDL_CreateRenderer(win, nullptr);
        if (!ren) ren = SDL_CreateRenderer(win, "software");
    }
    if (!ren) { std::fprintf(stderr, "window failed: %s\n", SDL_GetError()); return 1; }
    const char* renderer_name = SDL_GetRendererName(ren);
    {
        int cw = 0, ch = 0, ow0 = 0, oh0 = 0;
        SDL_GetWindowSize(win, &cw, &ch); SDL_GetCurrentRenderOutputSize(ren, &ow0, &oh0);
        std::fprintf(stderr, "video driver %s, renderer %s, window %dx%d, output %dx%d\n", SDL_GetCurrentVideoDriver(),
                     renderer_name ? renderer_name : "?", cw, ch, ow0, oh0);
    }
    SDL_SetRenderVSync(ren, handheld ? 1 : 0);
    if (st.fullscreen) SDL_SetWindowFullscreen(win, true);

    SDL_AudioStream* astream = bs_audio_open((int)EN_OUTPUT_HZ);
    if (!astream) std::fprintf(stderr, "audio unavailable: %s\n", SDL_GetError());
    double audio_acc = 0;
    std::vector<int16_t> abuf;

    std::vector<SDL_Gamepad*> pads;
    int tex_scale = 0;
    bool tex_hd = false;
    SDL_Texture* tex = nullptr;
    std::vector<uint32_t> pix;
    AsyncRender* avideo = nullptr;
    BezelRenderer bezel;
    MenuUI menu_ui;
    bool menu = false;
    bool running = true, paused = false;
    /* Dev aid for README/demo media: BS_CAPTURE_DIR=<dir> writes every presented frame as a BMP, so the full 16:9
       output (bezel, overlay, menu) can become a GIF without a compositor resizing the window under it.
       BS_CAPTURE_SKIP / BS_CAPTURE_EVERY thin the sequence out; BS_MENU_AT opens the menu at that frame. */
    const char* cap_dir = std::getenv("BS_CAPTURE_DIR");
    long cap_n = 0, cap_skip = 0, cap_every = 1, cap_menu_at = -1;
    if (cap_dir) {
        if (const char* v = std::getenv("BS_CAPTURE_SKIP")) cap_skip = std::atol(v);
        if (const char* v = std::getenv("BS_CAPTURE_EVERY")) cap_every = std::max(1L, std::atol(v));
        if (const char* v = std::getenv("BS_MENU_AT")) cap_menu_at = std::atol(v);
    }
    const double frame_ns = 1e9 / 58.94;
    double fps = 0; Uint64 fps_t = SDL_GetTicksNS();
    int notice_frames = 480;
    struct AudioStats {
        bool ctrl = true, started = false;
        double target_ms = 80, cap_ms = 300, ratio = 1.0, sum_ms = 0, min_ms = 1e9, max_ms = 0;
        unsigned long long n = 0, drops = 0, underruns = 0, drops_total = 0, underruns_total = 0;
    } as;
    if (const char* c = std::getenv("BS_AUDIO_CTRL")) as.ctrl = std::atoi(c) != 0;
    if (!as.ctrl) { as.cap_ms = 200; }                                     // previous behaviour: fixed ~200 ms cap, no rate control
    if (const char* c = std::getenv("BS_AUDIO_TARGET_MS")) as.target_ms = std::atof(c);
    struct PhaseStats { double sum = 0, max = 0; unsigned long long n = 0;
        void add(double ms) { sum += ms; max = std::max(max, ms); n++; }
        void reset() { sum = 0; max = 0; n = 0; } } ph_emu, ph_render, ph_upload, ph_present;
    unsigned long long presented = 0;
    auto lap = [](Uint64& t) { Uint64 n = SDL_GetTicksNS(); double ms = (double)(n - t) / 1e6; t = n; return ms; };
    Uint64 stat_t = SDL_GetTicksNS(), t_start = stat_t;
    std::fprintf(stderr, "audio: driver %s, rate control %s, target %.0f ms, cap %.0f ms\n",
                 SDL_GetCurrentAudioDriver() ? SDL_GetCurrentAudioDriver() : "?", as.ctrl ? "on" : "off", as.target_ms, as.cap_ms);
    auto menu_key = [&](SDL_Keycode k) {
        MenuAction act = menu_ui.handle_key(k, st);
        if (act.toggle_fullscreen) SDL_SetWindowFullscreen(win, st.fullscreen);
        if (act.close_menu) menu = false;
        if (act.quit_app) running = false;
    };
    // Gamepad menu: Select+Start toggles it (Guide is captured by Steam). Back alone = coin, but only on release and only if
    // it was not part of the combo, so opening the menu never inserts a coin; Start is masked while Back is held.
    bool back_used[2] = {false, false};
    Uint64 coin_until[2] = {0, 0};
    auto pad_index = [&](SDL_JoystickID id) -> int {
        for (size_t i = 0; i < pads.size() && i < 2; i++) if (SDL_GetGamepadID(pads[i]) == id) return (int)i;
        return -1;
    };

    if (std::getenv("BS_PRESENT_BENCH")) {   // dev aid: how long does present() take on this GPU/driver stack, per configuration?
        SDL_Texture* bt = SDL_CreateTexture(ren, SDL_PIXELFORMAT_RGBA8888, SDL_TEXTUREACCESS_STREAMING, F3V_WIDTH, F3V_HEIGHT);
        std::vector<uint32_t> bp((size_t)F3V_WIDTH * F3V_HEIGHT, 0xFF8040FFu);
        // present() timing for a few phase offsets: sleep `dly` ms after each present before drawing the next frame
        for (int cfg = 0; cfg < 10; cfg++) {
            const bool vs = cfg < 8 ? true : false;
            const double dly = cfg < 8 ? cfg * 2.0 : (cfg == 8 ? 0.0 : 8.0);
            SDL_SetRenderVSync(ren, vs ? 1 : 0);
            double sum = 0, mx = 0; int slow = 0; const int N = 240;
            Uint64 t0 = SDL_GetTicksNS();
            for (int i = 0; i < N; i++) {
                SDL_Event be; while (SDL_PollEvent(&be)) {}
                bp[(size_t)(i * 7) % bp.size()] ^= 0xFFFFFF00u; SDL_UpdateTexture(bt, nullptr, bp.data(), F3V_WIDTH * 4);
                SDL_SetRenderDrawColor(ren, 0, 0, 0, 255); SDL_RenderClear(ren);
                SDL_FRect d{0, 0, 720, 480};
                SDL_RenderTexture(ren, bt, nullptr, &d);
                Uint64 tp0 = SDL_GetTicksNS();
                SDL_RenderPresent(ren);
                double ms = (double)(SDL_GetTicksNS() - tp0) / 1e6;
                sum += ms; mx = std::max(mx, ms); if (ms > 25.0) slow++;
                if (dly > 0) SDL_DelayNS((Uint64)(dly * 1e6));
            }
            double tot = (double)(SDL_GetTicksNS() - t0) / 1e6;
            std::fprintf(stderr, "present bench: vsync %d delay-after-present %.0f ms -> %.1f fps, present avg %.1f ms max %.1f, >25ms: %d/%d\n",
                         vs, dly, N * 1000.0 / tot, sum / N, mx, slow, N);
        }
        SDL_DestroyTexture(bt);
        return 0;
    }
    // Emulation runs on its own thread, paced by the wall clock (58.94 Hz), so a vsync-blocked present() on the main thread
    // can never stall it. The main thread owns SDL events/input/presentation; they meet through the atomics below, the
    // audio device (thread-safe) and AsyncRender (mutex). `M` and the sprite history belong to the emulation thread.
    /* Dev aid for locating game state: BS_WRAM_DUMP=<prefix> writes <prefix>_<frame>.bin (the 0x20000-byte work
       RAM) every BS_WRAM_EVERY frames. Used to find score/lives/round offsets against known on-screen values. */
    const char* wram_dump = std::getenv("BS_WRAM_DUMP");
    long wram_every = 60;
    if (const char* v = std::getenv("BS_WRAM_EVERY")) wram_every = std::max(1L, std::atol(v));
    std::atomic<uint32_t> in_a{0xFFFFFFFFu};          // in0 | in1 << 16 (active low), already masked while the menu is open
    std::atomic<int> coin_a{0xFE}, vol_a{st.volume}, boost_a{st.boost_db}, scale_a{st.render_scale}, ring_a{0}, fps_frames_a{0};
    std::atomic<bool> emu_idle{false}, emu_quit{false}, resubmit_a{true}, remaster_a{st.audio_remaster}, hd_a{st.hd_textures};
    // Home Console Mode: no coin-feeding, Start on title auto-credits, Game Over shows Continue (restart stage) screen
    std::atomic<bool> hc_mode_a{st.home_console_mode}, hc_gameover_a{false};
    std::atomic<int> hc_cmd_a{0}, hc_stage_world_a{0}, hc_stage_round_a{1};
    std::atomic<unsigned long long> hc_score_a{0}, hc_hiscore_a{0};
    int hc_sel = 0;
    std::mutex smu;                                  // guards `as` and ph_emu, which the main thread reads for the log line
    std::mutex tel_mu;
    GameTelemetry tel_shared, tel_emu;
    avideo = new AsyncRender(M);
    // BS_PRESS="5:100-110,1:300-310,z:400-4000": scripted input by emulated frame number (device tests without a pad)
    struct AutoPress { char k; int a, b; };
    std::vector<AutoPress> autopress;
    if (const char* ap = std::getenv("BS_PRESS")) {
        std::string spec = ap; size_t pos = 0;
        while (pos < spec.size()) {
            size_t c = spec.find(',', pos);
            std::string item = spec.substr(pos, c == std::string::npos ? std::string::npos : c - pos);
            pos = c == std::string::npos ? spec.size() : c + 1;
            AutoPress pr;
            if (std::sscanf(item.c_str(), "%c:%d-%d", &pr.k, &pr.a, &pr.b) == 3) autopress.push_back(pr);
        }
    }
    std::thread emu_th([&] {
        bs_thread_nice(-8);
        AudioRemaster remaster((int)EN_OUTPUT_HZ);
        std::unique_ptr<f3_snapshot_t> hc_stage_snap(new f3_snapshot_t{});
        bool hc_was_playing = false, hc_seen_lives = false, hc_prev_start_req = false;
        int hc_last_round = 0, hc_capture_delay = -1, hc_gameover_delay = 0;
        int hc_auto_coin_frames = 0, hc_auto_start_delay = 0, hc_auto_start_frames = 0, hc_auto_start_bit = 12;
        Uint64 last = SDL_GetTicksNS();
        double acc = 0;
        bool pending = true;                          // a video snapshot still has to be handed to the render thread
        bool audio_paused = false;
        while (!emu_quit.load()) {
            const Uint64 now = SDL_GetTicksNS();
            acc += (double)(now - last); last = now;
            if (acc > frame_ns * 5) acc = frame_ns * 5;
            const int hc_cmd = hc_cmd_a.exchange(0);
            if (hc_cmd == 1) {                        // Home Console Mode: CONTINUE (restart current stage)
                if (hc_stage_snap->valid && f3_snapshot_restore(&M, hc_stage_snap.get()) == 0) {
                    if (M.wram[0x8272] < 3) M.wram[0x8272] = 3;
                    SH.primed = false; SH.push(M.spr);
                    tel_emu.update_game_state(M.wram);
                    { std::lock_guard<std::mutex> tl(tel_mu); tel_shared = tel_emu; }
                    hc_was_playing = true; hc_seen_lives = true;
                    hc_last_round = tel_emu.round; hc_capture_delay = -1; hc_gameover_delay = 0;
                } else {
                    f3_soft_reset(&M);
                    hc_stage_snap->valid = 0;
                    hc_was_playing = false; hc_seen_lives = false; hc_last_round = 0; hc_capture_delay = -1; hc_gameover_delay = 0;
                    SH.primed = false; SH.push(M.spr);
                }
                hc_gameover_a.store(false);
                resubmit_a.store(true);
                acc = 0;
            } else if (hc_cmd == 2) {                 // Home Console Mode: QUIT TO TITLE
                f3_soft_reset(&M);
                hc_stage_snap->valid = 0;
                hc_was_playing = false; hc_seen_lives = false; hc_last_round = 0; hc_capture_delay = -1; hc_gameover_delay = 0;
                hc_auto_coin_frames = 0; hc_auto_start_delay = 0; hc_auto_start_frames = 0;
                SH.primed = false; SH.push(M.spr);
                tel_emu.update_game_state(M.wram);
                { std::lock_guard<std::mutex> tl(tel_mu); tel_shared = tel_emu; }
                hc_gameover_a.store(false);
                resubmit_a.store(true);
                acc = 0;
            }
            const bool idle = emu_idle.load();
            if (idle) acc = 0;                        // menu / pause / game over overlay: nothing runs, nothing to catch up on
            if (astream && idle != audio_paused) {    // keep the queued audio while idle instead of letting it underrun
                bs_audio_pause(astream, idle);
                audio_paused = idle;
            }
            bool ran = false;
            while (acc >= frame_ns) {
                acc -= frame_ns;
                const uint32_t iv = in_a.load();
                M.in0 = (uint16_t)iv; M.in1 = (uint16_t)(iv >> 16); M.coin_pins = (uint8_t)coin_a.load();
                const bool hc_on = hc_mode_a.load();
                if (hc_on) {
                    if (tel_emu.playing) {
                        M.coin_pins |= 0xF0u;         // block coin-feeding mid-game in Home Console Mode
                        hc_auto_coin_frames = 0; hc_auto_start_delay = 0; hc_auto_start_frames = 0;
                        hc_prev_start_req = false;
                    } else {
                        const bool p1_start = (M.in0 & (1u << 12)) == 0;
                        const bool p2_start = (M.in0 & (1u << 13)) == 0;
                        const bool start_req = p1_start || p2_start;
                        if (start_req && !hc_prev_start_req && hc_auto_coin_frames == 0 && hc_auto_start_delay == 0 && hc_auto_start_frames == 0) {
                            hc_auto_coin_frames = 5;
                            hc_auto_start_delay = 8;
                            hc_auto_start_frames = 6;
                            hc_auto_start_bit = p2_start ? 13 : 12;
                        }
                        hc_prev_start_req = start_req;
                        if (hc_auto_coin_frames > 0) {
                            M.coin_pins &= (uint8_t)~0x10;
                            M.in0 |= (uint16_t)((1u << 12) | (1u << 13));
                            hc_auto_coin_frames--;
                        } else if (hc_auto_start_delay > 0) {
                            M.in0 |= (uint16_t)((1u << 12) | (1u << 13));
                            hc_auto_start_delay--;
                        } else if (hc_auto_start_frames > 0) {
                            M.in0 &= (uint16_t)~(1u << hc_auto_start_bit);
                            hc_auto_start_frames--;
                        }
                    }
                }
                for (const AutoPress& pr : autopress) {
                    if ((int)M.frame < pr.a || (int)M.frame > pr.b) continue;
                    switch (pr.k) {
                    case '5': M.coin_pins &= (uint8_t)~0x10; break;
                    case '1': M.in0 &= (uint16_t)~(1u << 12); break;
                    case '2': M.in0 &= (uint16_t)~(1u << 13); break;
                    case 'z': M.in0 &= (uint16_t)~(1u << 0); break;
                    case 'x': M.in0 &= (uint16_t)~(1u << 1); break;
                    case 'u': M.in1 &= (uint16_t)~(1u << 0); break;
                    case 'd': M.in1 &= (uint16_t)~(1u << 1); break;
                    case 'l': M.in1 &= (uint16_t)~(1u << 2); break;
                    case 'r': M.in1 &= (uint16_t)~(1u << 3); break;
                    }
                }
                f3_run_frame(&M); SH.push(M.spr); ran = true; fps_frames_a.fetch_add(1);
                tel_emu.frame = M.frame;
                tel_emu.update_game_state(M.wram);
                tel_emu.update_inputs(M.in0, M.in1, M.coin_pins);   // what the machine is actually receiving
                if (wram_dump && wram_every > 0 && M.frame % (unsigned long long)wram_every == 0) {
                    char wp[1024];
                    std::snprintf(wp, sizeof wp, "%s_%llu.bin", wram_dump, (unsigned long long)M.frame);
                    if (FILE* wf = std::fopen(wp, "wb")) { std::fwrite(M.wram, 1, sizeof M.wram, wf); std::fclose(wf); }
                }
#ifdef BS_NATIVE
                { f3_native_stats_t ns; f3_native_stats(&ns);
                  tel_emu.native_active = ns.hooked > 0 && ns.calls > 0;
                  tel_emu.native_calls = ns.calls; tel_emu.native_bailouts = ns.bailouts; }
#endif
                { std::lock_guard<std::mutex> tl(tel_mu); tel_shared = tel_emu; }
                bool hc_triggered = false;
                if (hc_on) {
                    const bool any_alive = (M.wram[0x8272] > 0 || M.wram[0x8273] > 0);
                    if (tel_emu.playing) {
                        if (any_alive) { hc_seen_lives = true; hc_gameover_delay = 0; }
                        if (!hc_was_playing || tel_emu.round != hc_last_round) {
                            hc_last_round = tel_emu.round;
                            hc_capture_delay = 18;    // let stage init settle before capturing the stage checkpoint
                            if (any_alive && !hc_stage_snap->valid) {
                                f3_snapshot_save(&M, hc_stage_snap.get());
                                hc_stage_world_a.store(tel_emu.world);
                                hc_stage_round_a.store(tel_emu.round_in_world);
                            }
                        }
                        if (hc_capture_delay > 0) hc_capture_delay--;
                        if (hc_capture_delay == 0 && any_alive) {
                            f3_snapshot_save(&M, hc_stage_snap.get());
                            hc_stage_world_a.store(tel_emu.world);
                            hc_stage_round_a.store(tel_emu.round_in_world);
                            hc_capture_delay = -1;
                        }
                        if (hc_seen_lives && !any_alive) {
                            if (++hc_gameover_delay >= 45 && hc_stage_snap->valid) {
                                hc_score_a.store(tel_emu.score);
                                hc_hiscore_a.store(tel_emu.hiscore);
                                hc_gameover_a.store(true);
                                hc_triggered = true;
                            }
                        }
                    } else {
                        if (hc_was_playing && hc_seen_lives && hc_stage_snap->valid) {
                            hc_score_a.store(tel_emu.score);
                            hc_hiscore_a.store(tel_emu.hiscore);
                            hc_gameover_a.store(true);
                            hc_triggered = true;
                        } else {
                            hc_seen_lives = false; hc_last_round = 0; hc_capture_delay = -1; hc_gameover_delay = 0;
                        }
                    }
                    hc_was_playing = tel_emu.playing;
                } else {
                    hc_was_playing = tel_emu.playing;
                    hc_seen_lives = false; hc_gameover_delay = 0; hc_capture_delay = -1;
                    if (hc_gameover_a.load()) hc_gameover_a.store(false);
                }
                audio_acc += (double)(int)EN_OUTPUT_HZ / 58.94;
                int want = (int)audio_acc; audio_acc -= want;
                abuf.assign((size_t)want * 2, 0);
                int got = f3_audio_render(&M, abuf.data(), want);
                if (astream && got > 0) {
                    // The Taito EN mix is quiet (peaks ~-21 dBFS, RMS ~-41 dBFS in play): apply boost, volume,
                    // optional Studio Remaster DSP chain (live-switchable), and soft limiter.
                    const float g = std::pow(10.0f, (float)boost_a.load() / 20.0f) * (float)vol_a.load() / 100.0f;
                    remaster.process(abuf.data(), (size_t)got, remaster_a.load(), g);
                    const int queued = SDL_GetAudioStreamQueued(astream);      // bytes, 4 per stereo frame
                    const double q_ms = queued / 4.0 * 1000.0 / (double)(int)EN_OUTPUT_HZ;
                    std::lock_guard<std::mutex> l(smu);
                    if (as.ctrl) {
                        // The emulation clock (system timer) and the audio device clock drift apart. Instead of dropping or
                        // starving, nudge the playback rate (+-1 %, inaudible) so the queue stays near the target.
                        double want_ratio = 1.0 + 0.02 * ((q_ms - as.target_ms) / as.target_ms);
                        want_ratio = SDL_clamp(want_ratio, 0.99, 1.01);
                        as.ratio += (want_ratio - as.ratio) * 0.05;
                        SDL_SetAudioStreamFrequencyRatio(astream, (float)as.ratio);
                    }
                    if (queued == 0 && as.started) as.underruns++;
                    if (q_ms > as.cap_ms) as.drops++;
                    else { SDL_PutAudioStreamData(astream, abuf.data(), got * 4); as.started = true; }
                    as.sum_ms += q_ms; as.n++; as.min_ms = std::min(as.min_ms, q_ms); as.max_ms = std::max(as.max_ms, q_ms);
                }
                // Hand the picture over after every frame, not once per loop pass: when a frame costs more than its period the
                // thread emulates 2-3 in a row, and showing only the last would cut the displayed rate to a third.
                pending = !avideo->submit(SH.lagged(sprite_lag()), scale_a.load(), hd_a.load());
                if (hc_triggered) break;
            }
            if (ran) {
                { std::lock_guard<std::mutex> l(smu); ph_emu.add((double)(SDL_GetTicksNS() - now) / 1e6); }
                ring_a.store(f3_audio_pending(&M));
            }
            if (pending || resubmit_a.exchange(false))
                pending = !avideo->submit(SH.lagged(sprite_lag()), scale_a.load(), hd_a.load());   // dropped (and retried) while the render thread is busy
            // Time left until the next frame is due: what is still in `acc` minus the time this iteration already spent.
            const double rem = frame_ns - acc - (double)(SDL_GetTicksNS() - now);
            SDL_DelayNS(rem > 2.0e6 ? (Uint64)(rem - 1.0e6) : (Uint64)2.0e5);
        }
    });

    bool first_draw = true;
    while (running) {
        SDL_Event e;
        bool had_event = false;
        while (SDL_PollEvent(&e)) {
            had_event = true;
            if (e.type == SDL_EVENT_QUIT) running = false;
            if (e.type == SDL_EVENT_GAMEPAD_ADDED) { if (SDL_Gamepad* g = SDL_OpenGamepad(BS_EV_PAD_WHICH(e))) { pads.push_back(g); std::fprintf(stderr, "gamepad %zu: %s\n", pads.size(), SDL_GetGamepadName(g) ? SDL_GetGamepadName(g) : "?"); } }
            if (e.type == SDL_EVENT_GAMEPAD_REMOVED) {
                for (size_t i = 0; i < pads.size(); i++)
                    if (SDL_GetGamepadID(pads[i]) == BS_EV_PAD_WHICH(e)) { SDL_CloseGamepad(pads[i]); pads.erase(pads.begin() + (long)i); break; }
            }
            if (e.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN || e.type == SDL_EVENT_GAMEPAD_BUTTON_UP) {
                const bool down = e.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN;
                const int bi = BS_EV_BTN(e);
                const int pi = pad_index(BS_EV_BTN_WHICH(e));
                SDL_Gamepad* g = pi >= 0 ? pads[(size_t)pi] : nullptr;
                if (down && bi == SDL_GAMEPAD_BUTTON_GUIDE) { menu = !menu; if (menu) menu_ui.open(); }
                if (g && down && (bi == SDL_GAMEPAD_BUTTON_START || bi == SDL_GAMEPAD_BUTTON_BACK) &&
                    SDL_GetGamepadButton(g, SDL_GAMEPAD_BUTTON_START) && SDL_GetGamepadButton(g, SDL_GAMEPAD_BUTTON_BACK)) {
                    menu = !menu;
                    if (menu) menu_ui.open();
                    back_used[pi] = true;
                }
                if (g && !down && bi == SDL_GAMEPAD_BUTTON_BACK) {
                    if (!back_used[pi]) coin_until[pi] = SDL_GetTicksNS() + 120000000ull;   // coin pulse on release
                    back_used[pi] = false;
                }
                if (down && menu && bi != SDL_GAMEPAD_BUTTON_START && bi != SDL_GAMEPAD_BUTTON_BACK) {
                    if (bi == SDL_GAMEPAD_BUTTON_DPAD_UP) menu_key(SDLK_UP);
                    else if (bi == SDL_GAMEPAD_BUTTON_DPAD_DOWN) menu_key(SDLK_DOWN);
                    else if (bi == SDL_GAMEPAD_BUTTON_DPAD_LEFT) menu_key(SDLK_LEFT);
                    else if (bi == SDL_GAMEPAD_BUTTON_DPAD_RIGHT) menu_key(SDLK_RIGHT);
                    else if (bi == SDL_GAMEPAD_BUTTON_LEFT_SHOULDER) menu_ui.prev_tab();
                    else if (bi == SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER) menu_ui.next_tab();
                    else if (bi == SDL_GAMEPAD_BUTTON_SOUTH) menu_key(SDLK_RETURN);
                    else if (bi == SDL_GAMEPAD_BUTTON_EAST) menu = false;
                } else if (down && !menu && hc_gameover_a.load()) {
                    if (bi == SDL_GAMEPAD_BUTTON_DPAD_UP || bi == SDL_GAMEPAD_BUTTON_DPAD_DOWN) hc_sel = 1 - hc_sel;
                    else if (bi == SDL_GAMEPAD_BUTTON_SOUTH || bi == SDL_GAMEPAD_BUTTON_START) {
                        hc_cmd_a.store(hc_sel == 0 ? 1 : 2);
                        hc_sel = 0;
                    }
                }
            }
            if (e.type == SDL_EVENT_KEY_DOWN && !e.key.repeat) {
                SDL_Keycode k = BS_EV_KEY(e);
                if (k == SDLK_ESCAPE || k == SDLK_TAB) { menu = !menu; if (menu) menu_ui.open(); }
                else if (k == SDLK_F11) { st.fullscreen = !st.fullscreen; SDL_SetWindowFullscreen(win, st.fullscreen); }
                else if (k == SDLK_P) paused = !paused;
                else if (menu) menu_key(k);
                else if (hc_gameover_a.load()) {
                    if (k == SDLK_UP || k == SDLK_DOWN) hc_sel = 1 - hc_sel;
                    else if (k == SDLK_RETURN || k == SDLK_SPACE || k == SDLK_Z || k == SDLK_1) {
                        hc_cmd_a.store(hc_sel == 0 ? 1 : 2);
                        hc_sel = 0;
                    }
                }
            }
        }
        // input (active low)
        const auto* ks = SDL_GetKeyboardState(nullptr);
        uint16_t in0 = 0xFFFF, in1 = 0xFFFF;
        auto hold = [&](uint16_t& r, int bit, bool on) { if (on && !menu) r &= (uint16_t)~(1u << bit); };
        hold(in0, 0, ks[SDL_SCANCODE_Z]);  hold(in0, 1, ks[SDL_SCANCODE_X]);
        hold(in0, 2, ks[SDL_SCANCODE_C]);  hold(in0, 3, ks[SDL_SCANCODE_V]);
        hold(in0, 12, ks[SDL_SCANCODE_1]); hold(in0, 13, ks[SDL_SCANCODE_2]);
        hold(in0, 9, ks[SDL_SCANCODE_F1]); hold(in0, 8, ks[SDL_SCANCODE_F2]);
        hold(in1, 0, ks[SDL_SCANCODE_UP]); hold(in1, 1, ks[SDL_SCANCODE_DOWN]);
        hold(in1, 2, ks[SDL_SCANCODE_LEFT]); hold(in1, 3, ks[SDL_SCANCODE_RIGHT]);
        uint8_t coin = 0xFE;
        for (size_t pi = 0; pi < pads.size() && pi < 2; pi++) {
            SDL_Gamepad* g = pads[pi];
            const int jb = (int)pi * 4, bb = (int)pi * 4;
            auto b = [&](SDL_GamepadButton x) { return SDL_GetGamepadButton(g, x); };
            auto ax = [&](SDL_GamepadAxis a) { return (int)SDL_GetGamepadAxis(g, a); };
            hold(in1, jb + 0, b(SDL_GAMEPAD_BUTTON_DPAD_UP) || ax(SDL_GAMEPAD_AXIS_LEFTY) < -12000);
            hold(in1, jb + 1, b(SDL_GAMEPAD_BUTTON_DPAD_DOWN) || ax(SDL_GAMEPAD_AXIS_LEFTY) > 12000);
            hold(in1, jb + 2, b(SDL_GAMEPAD_BUTTON_DPAD_LEFT) || ax(SDL_GAMEPAD_AXIS_LEFTX) < -12000);
            hold(in1, jb + 3, b(SDL_GAMEPAD_BUTTON_DPAD_RIGHT) || ax(SDL_GAMEPAD_AXIS_LEFTX) > 12000);
            hold(in0, bb + 0, b(SDL_GAMEPAD_BUTTON_SOUTH)); hold(in0, bb + 1, b(SDL_GAMEPAD_BUTTON_EAST));
            hold(in0, bb + 2, b(SDL_GAMEPAD_BUTTON_WEST));  hold(in0, bb + 3, b(SDL_GAMEPAD_BUTTON_NORTH));
            hold(in0, 12 + (int)pi, b(SDL_GAMEPAD_BUTTON_START) && !b(SDL_GAMEPAD_BUTTON_BACK) && !back_used[pi]);
            if (!menu && SDL_GetTicksNS() < coin_until[pi]) coin &= (uint8_t)~(0x10 << pi);
        }
        const bool hc_gameover = hc_gameover_a.load();
        const uint8_t coin_live = (uint8_t)(coin & ~((!menu && ks[SDL_SCANCODE_5]) ? 0x10 : 0));
        in_a.store((uint32_t)in0 | ((uint32_t)in1 << 16));
        coin_a.store(coin_live);
        emu_idle.store(paused || menu || hc_gameover);
        hc_mode_a.store(st.home_console_mode);
        vol_a.store(st.volume); boost_a.store(st.boost_db);
        remaster_a.store(st.audio_remaster);
        hd_a.store(st.hd_textures);

        const Uint64 now = SDL_GetTicksNS();
        if (now - fps_t > 1000000000ull) { fps = fps_frames_a.exchange(0) * 1e9 / (double)(now - fps_t); fps_t = now; }
        if (now - stat_t >= 10000000000ull) {        // one line every 10 s into the log
            std::lock_guard<std::mutex> sl(smu);
            as.drops_total += as.drops; as.underruns_total += as.underruns;
            std::fprintf(stderr, "[%6.0fs] fps %.1f | audio queue ms min/avg/max %.0f/%.0f/%.0f ratio %.4f drops %llu underruns %llu (total %llu/%llu)",
                         (double)(now - t_start) / 1e9, fps, as.n ? as.min_ms : 0.0, as.n ? as.sum_ms / (double)as.n : 0.0, as.max_ms,
                         as.ratio, as.drops, as.underruns, as.drops_total, as.underruns_total);
            std::fprintf(stderr, " | sound ring %d", ring_a.load());
            std::fprintf(stderr, " | x%d shown %.1f/s ms avg/max emu %.1f/%.1f render %.1f/%.1f upload %.1f/%.1f present %.1f/%.1f",
                         st.render_scale, (double)presented * 1e9 / (double)(now - stat_t + 1),
                         ph_emu.n ? ph_emu.sum / (double)ph_emu.n : 0.0, ph_emu.max, ph_render.n ? ph_render.sum / (double)ph_render.n : 0.0, ph_render.max,
                         ph_upload.n ? ph_upload.sum / (double)ph_upload.n : 0.0, ph_upload.max, ph_present.n ? ph_present.sum / (double)ph_present.n : 0.0, ph_present.max);
            ph_emu.reset(); ph_render.reset(); ph_upload.reset(); ph_present.reset(); presented = 0;
#ifdef BS_NATIVE
            { f3_native_stats_t ns; f3_native_stats(&ns); std::fprintf(stderr, " | native calls %llu bail %llu", ns.calls, ns.bailouts); }
#endif
            std::fprintf(stderr, "\n");
            as.sum_ms = 0; as.n = 0; as.min_ms = 1e9; as.max_ms = 0; as.drops = 0; as.underruns = 0; stat_t = now;
        }

        const int want_tex_scale = st.hd_textures ? std::max(st.render_scale, 2) : st.render_scale;
        if (tex_scale != want_tex_scale || tex_hd != st.hd_textures) {
            if (tex_scale != want_tex_scale) {
                if (tex) SDL_DestroyTexture(tex);
                tex_scale = want_tex_scale;
                tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_RGBA8888, SDL_TEXTUREACCESS_STREAMING,
                                        F3V_WIDTH * tex_scale, F3V_HEIGHT * tex_scale);
                { std::vector<uint32_t> blank((size_t)F3V_WIDTH * F3V_HEIGHT * tex_scale * tex_scale, 0); SDL_UpdateTexture(tex, nullptr, blank.data(), F3V_WIDTH * tex_scale * 4); }
            }
            tex_hd = st.hd_textures;
            scale_a.store(st.render_scale);
            hd_a.store(st.hd_textures);
            resubmit_a.store(true);               // redraw at the new scale/HD mode even if emulation is paused (menu)
        }
        bool got_new = false;
        {
            int got_scale = 0;
            if (avideo->poll(pix, got_scale)) {
                got_new = true;
                Uint64 tu = SDL_GetTicksNS();
                if (got_scale == tex_scale) SDL_UpdateTexture(tex, nullptr, pix.data(), F3V_WIDTH * tex_scale * 4);
                ph_upload.add(lap(tu));
                ph_render.add(avideo->last_render_ms());
            }
        }
        // Present only when something changed (a new frame, the menu, a pause or a window event): with vsync on, present()
        // blocks until the next refresh, and with it off this keeps the main thread from spinning.
        if (!(got_new || menu || paused || hc_gameover || had_event || first_draw)) { SDL_Delay(1); continue; }
        first_draw = false;
        SDL_SetTextureScaleMode(tex, st.linear ? SDL_SCALEMODE_LINEAR : SDL_SCALEMODE_NEAREST);
        SDL_SetRenderDrawColor(ren, 0, 0, 0, 255);
        SDL_RenderClear(ren);
        int ow = 0, oh = 0; SDL_GetCurrentRenderOutputSize(ren, &ow, &oh);
        if (ow <= 0 || oh <= 0) SDL_GetWindowSize(win, &ow, &oh);
        BezelConfig bcfg{ st.bezel, st.bezel_controls, st.bezel_status, st.scanlines };
        SDL_FRect dst{};
        if (bezel.is_active(ow, oh, bcfg)) {
            dst = bezel.compute_game_rect(ow, oh, bcfg);
        } else {
            float w = (float)ow, h = (float)oh;
            float ar = st.aspect == 0 ? 4.0f / 3.0f : (float)(int)F3V_WIDTH / (float)(int)F3V_HEIGHT;
            if (st.aspect == 2) ar = w / h;               // stretch
            float dw = w, dh = w / ar;
            if (dh > h) { dh = h; dw = h * ar; }
            if (st.aspect == 1) {                          // integer scale
                int k = (int)SDL_min(w / (float)(int)F3V_WIDTH, h / (float)(int)F3V_HEIGHT);
                if (k >= 1) { dw = (float)((int)F3V_WIDTH * k); dh = (float)((int)F3V_HEIGHT * k); }
            }
            dst = SDL_FRect{(w - dw) / 2, (h - dh) / 2, dw, dh};
        }
        SDL_RenderTexture(ren, tex, nullptr, &dst);

        // Cabinet bezel, live control overlay and the host status strip
        {
            GameTelemetry tel_ui;
            { std::lock_guard<std::mutex> tl(tel_mu); tel_ui = tel_shared; }
            tel_ui.fps = (float)fps;
            tel_ui.render_scale = st.render_scale;
            tel_ui.hd_textures = st.hd_textures;
            tel_ui.render_ms = (float)avideo->last_render_ms();
            {
                std::lock_guard<std::mutex> sl(smu);
                tel_ui.audio_ms = (float)(as.n ? as.sum_ms / (double)as.n : 0.0);
                tel_ui.emu_ms = (float)(ph_emu.n ? ph_emu.sum / (double)ph_emu.n : 0.0);
            }
            const float time_s = (float)((double)(now - t_start) / 1e9);
            bezel.render(ren, ow, oh, dst, tel_ui, bcfg, time_s);
        }

        // SDL's debug font is 8 px: scale every overlay with the real output size so text is readable at any resolution.
        const float ts = (float)SDL_max(1, oh / 360);
        if (notice_frames > 0) {   // first ~8 s: reminder that the user must own the original game
            notice_frames--;
            SDL_SetRenderScale(ren, ts, ts);
            SDL_SetRenderDrawColor(ren, 255, 255, 255, 255);
            SDL_RenderDebugText(ren, 4, (float)oh / ts - 12, "Requires your own original copy of Bubble Bobble II (ROM not included)");
            SDL_SetRenderScale(ren, 1, 1);
        }
        if (st.show_fps) {
            SDL_SetRenderScale(ren, ts, ts);
            SDL_SetRenderDrawColor(ren, 255, 255, 0, 255);
            SDL_RenderDebugTextFormat(ren, 4, 4, "%.1f fps %s%s%s%s", fps, renderer_name ? renderer_name : "",
                                      st.hd_textures ? " HD" : "", st.audio_remaster ? " RMST" : "",
                                      st.home_console_mode ? " CONSOLE" : "");
            SDL_SetRenderScale(ren, 1, 1);
        }
        if (hc_gameover && !menu) {
            render_home_console_gameover(ren, ow, oh, hc_stage_world_a.load(), hc_stage_round_a.load(),
                                         hc_score_a.load(), hc_hiscore_a.load(), hc_sel);
        }
        if (menu) {
            menu_ui.render(ren, ow, oh, st, BS_VERSION);
        }
        if (cap_dir) {
            if (cap_n == cap_menu_at) { menu = true; menu_ui.open(); }
            if (cap_n >= cap_skip && (cap_n - cap_skip) % cap_every == 0) {
                if (SDL_Surface* sf = SDL_RenderReadPixels(ren, nullptr)) {
                    char path[1024];
                    std::snprintf(path, sizeof path, "%s/f%05ld.bmp", cap_dir, cap_n);
                    SDL_SaveBMP(sf, path);
                    SDL_DestroySurface(sf);
                }
            }
            cap_n++;
        }
        if (const char* shot = std::getenv("BS_MENU_SHOT")) {   // dev aid: open the menu, save a BMP of the output, quit
            static int shot_frames = 0;
            if (++shot_frames == 90) menu = true;
            if (shot_frames == 100) {
                if (SDL_Surface* sf = SDL_RenderReadPixels(ren, nullptr)) { SDL_SaveBMP(sf, shot); SDL_DestroySurface(sf); }
                running = false;
            }
        }
        Uint64 tq = SDL_GetTicksNS();
        SDL_RenderPresent(ren);
        ph_present.add(lap(tq)); presented++;
        if ((menu || paused || hc_gameover) && !handheld) SDL_Delay(8);   // static screen and no vsync to block on
    }
    emu_quit.store(true);
    emu_th.join();
    f3_eeprom_save(&M, "eeprom.nv");
    delete avideo;
    if (astream) SDL_DestroyAudioStream(astream);
    st.fullscreen = (SDL_GetWindowFlags(win) & SDL_WINDOW_FULLSCREEN) != 0;
    st.save("settings.ini");
    f3_free(&M);
    bezel.release();
    if (tex) SDL_DestroyTexture(tex);
    SDL_DestroyRenderer(ren); SDL_DestroyWindow(win); SDL_Quit();
    return 0;
}
