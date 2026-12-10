<p align="center">
  <img src="assets/bubblesymphony-banner.jpg" alt="BubbleSymphonyRecomp — Bubble Bobble II native recompilation" width="100%">
</p>

# BubbleSymphonyRecomp — Bubble Bobble II / Bubble Symphony Recomp (Taito F3)

**BubbleSymphonyRecomp** is a native PC / handheld recompilation of **Bubble Bobble II** (a.k.a. *Bubble Symphony*,
Taito F3, 1994), built on the C decompilation produced by
[Taitof3Decomp](https://github.com/DanimanX/Taitof3Decomp) and on the host / menu / porting layer of
[ReplicantGaiden](https://github.com/DanimanX/ReplicantGaiden).

> **You must own an original copy of the game.** BubbleSymphonyRecomp does not include *Bubble Bobble II*: supply your own
> `bublbob2.zip` (from your own board or a legally obtained dump). The recompiled routines are derived from that game's
> program; do not redistribute them or the ROM. The program prints this notice at start-up.

> **Status: 0.0.1 — first release.** The game's own code, decompiled to C, runs natively on the host, with a 68020
> interpreter (Musashi) underneath as a safety net for everything not recompiled or not verified. No ROM was available in
> the environment where 0.0.1 was built, so **end-to-end play has not been verified here** — see
> [Verification status](#verification-status), which states exactly what was and was not tested.

## What works in 0.0.1

- **Recompiled game code.** Taitof3Decomp translates 1935 Bubble Bobble II routines to C with a register-level ABI
  (`int Bb_XXXXXX(const f3mem_t *m, f3regs_t *r)`). The host replaces an interpreter call with the matching native routine
  for **633 of them**: only addresses the ROM provably reaches *by call* (a return address on the stack is what those
  translations expect), taken from the executed traces in the decompilation and from call sites inside other verified
  translations. Anything else runs in the interpreter. A native call that reaches a path its translation does not cover
  returns `-1`, its RAM writes are rolled back, and the interpreter runs the routine instead.
  `--interpreter` runs everything interpreted; `--native-verify` diffs every native call against the interpreter;
  `--native-profile` / `--native-profile-out` narrow the set to routines verified clean.
- **Main CPU (fallback).** Musashi 68EC020 interpreter with the F3 memory map, IRQ2/IRQ3 timing (IRQ2 at vblank, IRQ3
  10 000 cycles later), the 93C46 EEPROM (MAME-compatible `eeprom.nv`) and the watchdog reset the game relies on.
- **Video.** C port of MAME's Taito F3 renderer (four playfields, text, pivot, sprites, line RAM effects, alpha blending,
  MAME's sprite lag). Bubble Bobble II's configuration from MAME's `f3_config_table` is built in: **320 × 224 visible
  area from scanline 31**, **extend playfields** (four 64 × 32 tilemaps of 16 × 16 tiles, 10-bit horizontal wrap) and
  **sprite lag 1**.
- **Sound.** Taito EN board — 68000 sound CPU, ES5505, ES5510 reverb, MB87078 — ported from MAME, 48 kHz output. The
  board's own mix is quiet (peaks around −21 dBFS), so the host adds an adjustable **audio boost** (default +18 dB,
  0 to +24 dB in the menu, `boost_db` in `settings.ini`) with a soft limiter.
- **Internal resolution** 1×–4× the native 320 × 224 (geometry is re-rasterised, not just upscaled), 4:3 / integer /
  stretch aspect, nearest / bilinear filtering, and optional **real-time HD xBR** upscaling.
- **16:9 cabinet bezel** built from the supplied cabinet artwork: the two side panels flank a maximised 4:3 aperture at
  any window size, with an optional live control overlay (joystick, four buttons, coin/start lamps) and a status strip
  (fps, render scale, native/interpreter, frame counter). A procedural bubble panel stands in if the artwork is missing.
- **Host.** SDL3 window, keyboard and gamepad (2 players), tabbed in-game menu (Video / Audio / Bezel / System),
  `settings.ini`. An SDL2 build (`-DBS_SDL2=ON`, PortMaster zip) for handhelds whose firmware has no SDL3 video driver.
- **Headless mode** for testing: `--headless FRAMES out.ppm [SCALE] [--wav out.wav] [--press KEY:FROM-TO ...]`.

<p align="center">
  <img src="assets/bubblesymphony-cabinet.jpg" alt="Bubble Bobble II cabinet artwork used for the 16:9 bezel side panels (green dragon panel left, blue dragon panel right)" width="100%">
</p>
<p align="center"><sub>The supplied cabinet artwork, cut into the two bezel panels: <code>assets/bezel-left.bmp</code> and
<code>assets/bezel-right.bmp</code> (232 × 720 each), fitted to the chassis panels at run time.</sub></p>

## Running

You need your own legally dumped MAME `bublbob2.zip` (files are matched by CRC32, so renamed ROM files are fine).

```sh
./bubblesymphony path/to/bublbob2.zip   # or put bublbob2.zip next to the binary / in roms/, or set rom= in settings.ini
```

First boot with an empty `eeprom.nv` behaves like the board: the game initialises its EEPROM and the watchdog restarts
the machine.

| Input | Keyboard | Gamepad (1P / 2P) |
|---|---|---|
| Move | Arrow keys | D-pad / left stick |
| Buttons 1–4 | Z X C V | A B X Y |
| Coin | 5 | Back (inserted when released, so Select+Start never adds a coin) |
| Start | 1 (P1), 2 (P2) | Start |
| Service / test | F1 / F2 | — |
| Menu | Esc or Tab | **Select + Start** (Back + Start; Guide also works). In the menu: D-pad to move/change, A to select, B to close |
| Pause / fullscreen | P / F11 | — |

`settings.ini` keys: `rom`, `window_scale`, `render_scale` (1–4), `aspect` (0 = 4:3, 1 = integer, 2 = stretch),
`linear`, `show_fps`, `fullscreen`, `volume`, `boost_db`, `audio_remaster`, `hd_textures`, `bezel`, `bezel_controls`,
`bezel_status`, `scanlines` (0–2), `renderer`.

Command-line switches: `--interpreter`, `--native`, `--native-verify`, `--native-force`, `--native-only LIST`,
`--native-skip LIST`, `--native-profile FILE`, `--native-profile-out FILE`, `--native-report`, `--headless`,
`--bezel-preview OUT.bmp`, `--with-menu`, `--list-renderers`, `--renderer LIST`, `--handheld`.

## Building

The build needs a Taitof3Decomp checkout plus Python 3 for the table generator. The decompilation is a submodule, so
a plain clone gets it:

```sh
gh repo clone DanimanX/BubbleSymphonyRecomp -- --recursive   # or: git clone --recursive <url>
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build
```

If the clone skipped submodules, configure fetches it (`git submodule update --init`, and a shallow `git clone` into
`external/Taitof3Decomp` when there is no submodule link at all). To build against your own decompilation checkout,
pass `-DBS_DECOMP_DIR=/path/to/Taitof3Decomp`.

SDL3 is used from the system if present, otherwise downloaded and linked statically (`-DBS_FETCH_SDL=OFF` to forbid
that). Dependencies for static SDL3 on Linux: the usual X11/Wayland/ALSA/Pulse development packages.
`-DBS_NATIVE=OFF` builds an interpreter-only fallback without Taitof3Decomp.

The configure step runs `tools/gen_native_table.py`, which prints how many routines it dispatched:

```
native table: 1 address(es) both called and jumped to, left to the interpreter: 01BA8E
native table: 633 dispatchable routines (evidenced call entries) of 1935 translated
```

## Verification status

Everything below was run in this environment (x86-64, GCC 16.2, no game ROM present).

| Check | Command | Result |
|---|---|---|
| Renderer configuration: full 320 × 224 frame written, playfield → palette path, exactly four extend maps, 10-bit wrap, 2× supersample | `ctest -R video_extend` | **pass** |
| 93C46 EEPROM serial protocol | `ctest -R eeprom` | **pass** |
| Missing-ROM path prints the ownership notice and fails cleanly | `ctest -R no_rom_message` | **pass** |
| Native table generation against Taitof3Decomp | `python3 tools/gen_native_table.py …` | 633 entries, 1 ambiguous address excluded |
| Bezel composition with the supplied art | `--bezel-preview` | renders (see `assets/`) |
| Full build, all targets, `-Wall -Wextra` | `cmake --build build` | no warnings |

**Not verified in 0.0.1, because no `bublbob2.zip` was available:**

- Booting the game, playing it, and the behaviour of the 633 native routines against real code.
- Pixel comparison against MAME (the tooling is included: `tools/mame/dump_video.lua`, `tools/video_cmp.py`).
- Native-vs-interpreter differential over a real run (`--native-verify`), which is also what produces the profile that
  narrows the native set.

To run those on your machine, with your own ROM:

```sh
# interpreter reference
./bubblesymphony bublbob2.zip --headless 1500 interp.ppm
# recompiled code, diffing every call against the interpreter
./bubblesymphony bublbob2.zip --headless 1500 native.ppm --native-verify --native-report
# then record a profile of the routines that came out clean and use it for normal play
./bubblesymphony bublbob2.zip --headless 4000 out.ppm --native-profile-out build/native_profile.tsv
./bubblesymphony bublbob2.zip --native-profile build/native_profile.tsv
```

A profile keeps routine addresses, a clean/dirty verdict and an average cycle cost; it contains no ROM data, so it is
safe to commit. Until one exists, the port uses the conservative call-entry set described above.

## Differences from ReplicantGaiden, and what is still missing

The port reuses ReplicantGaiden's machine layer, video renderer, sound board, audio remaster DSP, HD xBR upscaler,
menu, settings, SDL2/SDL3 compatibility layer and PortMaster packaging. What did **not** carry over, because it is
Darius Gaiden content or needs work against a running ROM:

- The Darius-specific bezel HUD (zone minimap, boss portraits, shield/bomb gauges) is replaced by a host status strip;
  it read Darius Gaiden work RAM offsets that mean nothing in Bubble Bobble II.
- Game-state telemetry (score, lives, round) from work RAM: scheduled for 0.0.2, when offsets can be confirmed on a
  running ROM. The decompilation's object layout is documented, but the port will not show guessed numbers.
- The analog dials the F3 driver exposes for players 1 and 2 are left idle; only the 8-way stick and four buttons are
  mapped.

## Legal

The program contains no game data. ROM loading is CRC32-matched against MAME's `bublbob2` set, and the recompiled
routines are derived from the game's own program: use them only with a copy you own. Sound and video cores are ports of
MAME code under BSD-3-Clause (see `THIRD_PARTY_LICENSES.md` and `src/sound/LICENSE-MAME`); the rest is MIT.
