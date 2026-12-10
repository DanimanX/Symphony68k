# Taito F3 video

`f3v_render` draws the Bubble Bobble II visible area from the graphics ROMs and 68020 bus-order video RAM, following
MAME's `taito_f3_v.cpp`. The F3 configuration used here is MAME's `BUBSYMPH` entry (`f3_config_table`):

| Setting | Value | Where it matters |
|---|---|---|
| Visible area | 320 × 224, starting at scanline `V_START = 31` (MAME `f3_224a`: visarea rows 31..254) | `F3V_HEIGHT`, output crop |
| Playfields | **extend = 1**: four maps of 64 × 32 tiles of 16 × 16 px, 10-bit horizontal wrap | `PF_MAP_STRIDE 0x2000`, `PF_TILE_COLS 64`, `PF_WIDTH_MASK 1023` |
| Sprite lag | 1: sprites are drawn from the list captured at the previous screen update | host keeps one frame of sprite RAM |

Inputs are byte arrays in 68020 bus order: `pal` (0x8000), `spr` (0x10000), `pf` (0xC000), `text` (0x2000), `chr`
(0x2000), `line` (0x10000), `pivot` (0x10000), the ROM regions (`tilemap` 0x200000, `tilemap_hi` 0x100000, `sprites`
0x200000, `sprites_hi` 0x100000) and eight host-order control longwords from 0x660000 (two 16-bit controls per word,
even indices in the high half).

Output is `0xRRGGBBAA`, row-major, 320 × scale by 224 × scale.

## What the renderer does

- 16 × 16 ROM tiles and sprites (4 bpp packed plus the 2-bit hi-plane ROMs), 8 × 8 RAM characters and the 512 × 256
  pivot layer.
- Four playfields, the text/pivot layer and four sprite priority groups, composited per line with MAME's line RAM
  latches: row and column scroll, zoom, palette addition, clipping spans, mosaic, alpha blending and priority
  collisions.
- Extend playfields change the tile lookup (64 columns, 0x2000 bytes per map, no alternate-map bit) and the wrap width;
  the `alternate` table selection is disabled in that mode, as in MAME.
- At scale 2–4, playfield coordinates are evaluated at subpixel positions and sprite zoom is rasterised at the output
  resolution, so geometry is re-drawn rather than upscaled.
- Rendering fans out over bands of scanlines across cores and is bit-identical to the serial order.

## Tests

`tests/test_video.c` builds a synthetic scene (no game data) and checks the configuration end to end:

```sh
ctest --test-dir build -R video_extend --output-on-failure
```

It asserts that every pixel of the 320 × 224 frame is written, that a playfield tile reaches the aperture through the
palette, that a fifth (non-extend) map is unreachable, that column 63 of a 64-column map is sampled through the 10-bit
wrap at screen x 16 with the most negative scroll, and that 2× is a four-pixel-per-pixel supersample.

Pixel comparison against MAME uses `tools/mame/dump_video.lua` (dumps video RAM and a screenshot at chosen frames) and
`tools/video_cmp.py`. Run with a `bublbob2.zip` and MAME for 0.0.2: the same frame came out **97.9 % pixel-identical**
(71 680 pixels, 1 522 differ, every one of them a 1-pixel edge on the bubble circles, i.e. fixed-point playfield
sampling). Rendering MAME's own video RAM through `f3v_render` reproduces MAME's screenshot exactly, so the renderer is
the same and the residual comes from the scroll accumulator. See the README's verification section.

## Upstream licence

`src/video/f3_video.c` is based on MAME's Taito F3 video code and is distributed under BSD-3-Clause. Copyright holders
include Bryan McPhail, ywy, 12Me21 and MAME contributors. The graphics layouts follow MAME's packed graphics definitions
and bitplane decoder.

> Redistribution and use in source and binary forms, with or without
> modification, are permitted provided that the following conditions are met:
>
> 1. Redistributions of source code must retain the above copyright notice, this
>    list of conditions and the following disclaimer.
> 2. Redistributions in binary form must reproduce the above copyright notice,
>    this list of conditions and the following disclaimer in the documentation
>    and/or other materials provided with the distribution.
> 3. Neither the name of the copyright holder nor the names of its contributors
>    may be used to endorse or promote products derived from this software
>    without specific prior written permission.
>
> THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
> AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
> IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
> ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE
> LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR
> CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF
> SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
> INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN
> CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE)
> ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE
> POSSIBILITY OF SUCH DAMAGE.
