/* Renderer tests for Bubble Bobble II's video configuration:
 *   - 320x224 output, every pixel written (visible area starts at RAM line 31)
 *   - a playfield tile reaches the aperture through the palette (hue path works)
 *   - extend playfields: exactly four 64x32 maps, 10-bit horizontal wrap
 *   - 2x rendering is a supersample of the same picture
 * Synthetic RAM/ROM images only: no game data is involved. */
#include "f3_video.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { W = F3V_WIDTH, H = F3V_HEIGHT };
enum { PAL_SIZE = 0x8000, PF_SIZE = 0xc000, LINE_SIZE = 0x10000, TEXT_SIZE = 0x2000 };

static uint8_t pal[PAL_SIZE], pf[PF_SIZE], line[LINE_SIZE], text[TEXT_SIZE], chr_[TEXT_SIZE];
static uint8_t spr[0x10000], pivot[0x10000];
static uint8_t tilemap[0x200000], tilemap_hi[0x100000];
static uint8_t sprites[0x200000], sprites_hi[0x100000];
static uint32_t ctrl[8];

/* f3v_inputs_t::ctrl holds eight 32-bit words from 0x660000, two 16-bit controls each:
   even control indices in the high half, odd ones in the low half (big-endian bus order). */
static void set_ctrl(unsigned index, unsigned value16) {
    const uint32_t v = value16 & 0xFFFFu;
    if (index & 1) ctrl[index / 2] = (ctrl[index / 2] & 0xFFFF0000u) | v;
    else           ctrl[index / 2] = (ctrl[index / 2] & 0x0000FFFFu) | (v << 16);
}

/* line RAM: section*0x200 + y*2 holds the enable word (low byte = enable bit per
   subsection, high byte = bank select); data lives at
   0x4000 + section*0x1000 + subsection*0x200 + y*2 (bank 1 adds 0x800). */
static void line_write(unsigned section, unsigned sub, unsigned y, unsigned value) {
    const size_t enable = (size_t)section * 0x200 + y * 2;
    line[enable + 1] |= (uint8_t)(1u << sub);
    size_t at = 0x4000 + (size_t)section * 0x1000 + (size_t)sub * 0x200 + y * 2;
    if (line[enable] & (uint8_t)(1u << (sub + 4))) at += 0x800;
    line[at] = (uint8_t)(value >> 8);
    line[at + 1] = (uint8_t)value;
}

static void scene_setup(void) {
    memset(pal, 0, sizeof pal); memset(pf, 0, sizeof pf); memset(line, 0, sizeof line);
    memset(text, 0, sizeof text); memset(chr_, 0, sizeof chr_);
    memset(spr, 0, sizeof spr); memset(pivot, 0, sizeof pivot);
    memset(tilemap, 0, sizeof tilemap); memset(tilemap_hi, 0, sizeof tilemap_hi);
    memset(sprites, 0, sizeof sprites); memset(sprites_hi, 0, sizeof sprites_hi);
    memset(ctrl, 0, sizeof ctrl);

    for (unsigned y = 0; y < 256; ++y) {
        for (unsigned i = 0; i < 4; ++i) {
            line_write(4, i, y, 0x0080);          /* no zoom: x_scale 256, y_scale 256 */
            line_write(7, i, y, 0x2001);          /* playfield i enabled (bit 13), priority 1 */
        }
        /* Blend contributions: the renderer derives alpha[i] = min(8, 15 - nibble i) and mixes
           (src*alpha[2+sel] + dst*alpha[sel]) >> 3. nibble0 = 0xF (no destination contribution),
           nibble2 = 0x7 (full source contribution), so the layer is opaque. */
        line_write(2, 1, y, 0x777F);
        line_write(2, 3, y, 0);                   /* background palette 0 */
    }
    set_ctrl(0, 0xF63F);                          /* horizontal scroll 0 */
    set_ctrl(4, 0xFF80);                          /* vertical scroll 0 */

    /* Palette entry (colour 1, pen 1) = 17. */
    pal[17 * 4 + 1] = 0x12; pal[17 * 4 + 2] = 0x34; pal[17 * 4 + 3] = 0x56;
    /* Tile 1 is a solid block of pen 1: 4bpp packed, 8 bytes per row of 16 pixels. */
    for (unsigned y = 0; y < 16; ++y)
        for (unsigned b = 0; b < 8; ++b) tilemap[(size_t)128 + y * 8 + b] = 0x11;
}

/* Fills one whole 16-pixel column of one extend playfield map with a coloured tile.
   Every one of the 32 tile rows is filled so the assertion does not depend on how the
   game scrolls the 512-line playfield into the visible area. */
static void fill_column(unsigned map, unsigned col, unsigned color) {
    for (unsigned row = 0; row < 32; ++row) {
        const size_t at = (size_t)map * 0x2000 + ((size_t)row * 64 + col) * 4;
        pf[at] = (uint8_t)((color >> 8) & 0x01);   /* word 0, big-endian: palette code + flags */
        pf[at + 1] = (uint8_t)(color & 0xff);
        pf[at + 2] = 0x00;                          /* word 1: tile code 1 */
        pf[at + 3] = 0x01;
    }
}

static int count_rgb(const uint32_t* img, size_t pixels, uint32_t rgb) {
    int n = 0;
    for (size_t i = 0; i < pixels; ++i)
        if (((img[i] >> 8) & 0xFFFFFFu) == (rgb & 0xFFFFFFu)) ++n;   /* compare RGB, ignore alpha */
    return n;
}

static int failures;

static void expect(const char* what, int got, int want) {
    if (got != want) { printf("FAIL: %s = %d, expected %d\n", what, got, want); ++failures; }
}

int main(void) {
    scene_setup();
    f3v_inputs_t in = {
        .tilemap = tilemap, .tilemap_hi = tilemap_hi, .sprites = sprites, .sprites_hi = sprites_hi,
        .pal = pal, .spr = spr, .pf = pf, .text = text, .chr = chr_, .line = line, .pivot = pivot, .ctrl = ctrl,
    };
    uint32_t* img = (uint32_t*)malloc(sizeof(uint32_t) * W * H);
    if (!img) return 2;

    /* 1. Every pixel of the 320x224 frame is written (no stale rows at the top/bottom). */
    memset(img, 0xAA, sizeof(uint32_t) * W * H);
    f3v_render(&in, img, 1);
    int unwritten = 0;
    for (size_t i = 0; i < (size_t)W * H; ++i) if (img[i] == 0xAAAAAAAAu) ++unwritten;
    expect("pixels left unwritten", unwritten, 0);

    /* 2. Column 0 of extend map 0 is sampled through the palette for the whole height. */
    fill_column(0, 0, 1);
    f3v_render(&in, img, 1);
    expect("playfield column pixels", count_rgb(img, (size_t)W * H, 0x123456), 16 * H);

    /* 3. A fifth playfield map must be unreachable: extend playfields have four. */
    memset(pf, 0, sizeof pf);
    fill_column(4, 0, 1);
    f3v_render(&in, img, 1);
    expect("pixels from playfield map 4", count_rgb(img, (size_t)W * H, 0x123456), 0);

    /* 4. 10-bit horizontal wrap. The control word is a 12-bit signed pixel scroll, so the
          window reaches map x 1008 (tile column 63) only through the negative side: with the
          most negative scroll, screen x 16 samples map x 1008. */
    memset(pf, 0, sizeof pf);
    fill_column(0, 63, 1);
    set_ctrl(0, 0xEE00);                          /* -2048 pixels */
    f3v_render(&in, img, 1);
    expect("wrapped column pixels", count_rgb(img, (size_t)W * H, 0x123456), 16 * H);
    int first = -1;
    for (int x = 0; x < W && first < 0; ++x)
        if (((img[(size_t)(H / 2) * W + x] >> 8) & 0xFFFFFFu) == 0x123456u) first = x;
    expect("first wrapped pixel column", first, 16);

    /* 5. 2x is a supersample of the same picture: four output pixels per source pixel. */
    uint32_t* img2 = (uint32_t*)malloc(sizeof(uint32_t) * (size_t)W * 2 * H * 2);
    if (!img2) return 2;
    f3v_render(&in, img2, 2);
    expect("playfield pixels at 2x", count_rgb(img2, (size_t)W * 2 * H * 2, 0x123456), 32 * 2 * H);
    free(img2);

    free(img);
    if (failures) return 1;
    printf("video ok: %dx%d full frame, playfield/palette path, four extend maps, "
           "10-bit wrap at x16, 2x supersample\n", W, H);
    return 0;
}
