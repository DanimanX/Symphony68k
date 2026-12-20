<p align="center">
  <img src="assets/symphony68k-banner.jpg" alt="Symphony68k — Bubble Bobble II native recompilation" width="100%">
</p>

# Symphony68k — Bubble Bobble II / Bubble Symphony Recomp (Taito F3)

**Symphony68k** is a native PC / handheld recompilation of **Bubble Bobble II** (a.k.a. *Bubble Symphony*,
Taito F3, 1994), built on the C decompilation produced by
[Taitof3Decomp](https://github.com/DanimanX/Taitof3Decomp) and on the host / menu / porting layer of
[ReplicantGaiden](https://github.com/DanimanX/ReplicantGaiden).

> **You must own an original copy of the game.** Symphony68k does not include *Bubble Bobble II*: supply your own
> `bublbob2.zip` (from your own board or a legally obtained dump). The recompiled routines are derived from that game's
> program; do not redistribute them or the ROM. The program prints this notice at start-up.

> **Status: 0.0.5 — Home Console Mode (fixed stage tracking), verified build & redesigned arcade bezels.** The game's own code, decompiled to C, runs on the host with a 68020
> interpreter (Musashi) underneath as a safety net for everything not recompiled or not verified. 0.0.1 shipped
> without a ROM and could not be run end to end; this build has been booted, played and compared frame by frame
> against MAME, which exposed and fixed three integration bugs (see [Verification status](#verification-status)).

<p align="center">
  <img src="assets/symphony68k-demo.gif" alt="Symphony68k filling the whole screen with the supplied cabinet artwork: the green dragon and Bubble Bobble II logo on the left panel with the live P1 control overlay (joystick, Z/X/C/V buttons, START and COIN lamps), the blue dragon panel on the right with the score, high score, lives and round readout, and the game running between them at 4x internal resolution with live HD xBR, from player select and the intro card through Round A-1 Entrance Room to the tabbed in-game menu" width="768">
</p>
<p align="center"><sub>Player select → intro card → Round A-1 (Entrance Room) at 4× internal resolution with live HD xBR → the tabbed in-game menu. The supplied cabinet art fills the screen: the left panel carries the live control overlay (with everything currently held), the right panel the score, high score, lives and round, read from the game's work RAM.</sub></p>

## What works

- **Recompiled game code.** Taitof3Decomp translates 1935 Bubble Bobble II routines to C with a register-level ABI
  (`int Bb_XXXXXX(const f3mem_t *m, f3regs_t *r)`). The host can replace an interpreter call with the matching native
  routine for **633 of them**: only addresses the ROM provably reaches *by call* (a return address on the stack is what
  those translations expect), taken from the executed traces in the decompilation and from call sites inside other
  verified translations. Anything else runs in the interpreter. A native call that reaches a path its translation does
  not cover returns `-1`, its RAM writes are rolled back, and the interpreter runs the routine instead.
  A native call must also know what it costs: `native_profile.tsv` records, per routine, whether it came out bit-exact
  against the interpreter and how many cycles it took, and **only routines with a measured cost are dispatched** —
  one without it would consume no emulated time and the game's VBlank handshake would drift until it stalled.
  The profile that ships covers **173 routines** (169 clean) measured over power-on and the attract demo; the rest stay
  interpreted until a longer `--native-verify` run measures them. `--interpreter` runs everything interpreted;
  `--native-verify` diffs every native call against the interpreter; `--native-profile` /
  `--native-profile-out` record and reuse the clean set.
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
- **Full-screen cabinet bezel** built from the supplied artwork: the 4:3 aperture takes the whole window height, so the
  art reaches the screen corners and the two side panels take every pixel the aperture leaves over. The left panel
  carries the live control overlay (toggleable) (joystick with the four directions lit, the four buttons, START/COIN lamps,
  and a line naming everything held), the right panel the in-game readout: **score, high score, lives and round**
  (read from work RAM, formatted like the arcade HUD) plus fps, render scale and native/interpreter. The art is looked
  up next to the executable as well as in the working directory, so a shortcut or a launcher still finds it; a
  procedural bubble panel stands in only when the artwork really is missing.
- **Home Console Mode** (optional, toggle in **Menu → SYSTEM → Home Console Mode** or `home_console_mode=1` in `settings.ini`):
  plays like a classic home console port instead of an arcade credit-feeder. Pressing **Start** on the title screen
  automatically inserts a credit and starts the game (no coin key needed), coin insertion is disabled mid-game, and
  losing all lives opens a **Game Over / Continue** screen where **Continue** cleanly restarts the current stage from
  its beginning with fresh lives — or **Quit to Title** returns to the title screen.
- **Host.** SDL3 window, keyboard and gamepad (2 players), tabbed in-game menu (Video / Audio / Bezel / System),
  `settings.ini`. An SDL2 build (`-DBS_SDL2=ON`, PortMaster zip) for handhelds whose firmware has no SDL3 video driver.
- **Headless mode** for testing: `--headless FRAMES out.ppm [SCALE] [--wav out.wav] [--press KEY:FROM-TO ...]`.
  The demo GIF above was recorded with the matching dev aid, `BS_CAPTURE_DIR=<dir>` (every presented frame as a BMP,
  `BS_CAPTURE_SKIP` / `BS_CAPTURE_EVERY` to thin it, `BS_MENU_AT` to open the menu), which captures the full 16:9
  output without a window compositor resizing it.

<p align="center">
  <img src="assets/symphony68k-cabinet.jpg" alt="Bubble Bobble II cabinet artwork used for the 16:9 bezel side panels (green dragon panel left, blue dragon panel right)" width="100%">
</p>
<p align="center"><sub>The supplied cabinet artwork, cut into the two bezel panels: <code>assets/bezel-left.bmp</code> and
<code>assets/bezel-right.bmp</code> (232 × 720 each), composed onto a dark carbon-fiber cabinet chassis with 3D metallic CRT bezel molding and neon dragon trim.</sub></p>

## Running

You need your own legally dumped MAME `bublbob2.zip` (files are matched by CRC32, so renamed ROM files are fine).

```sh
./symphony68k path/to/bublbob2.zip   # or put bublbob2.zip next to the binary / in roms/, or set rom= in settings.ini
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
`bezel_status`, `scanlines` (0–2), `home_console_mode` (0/1), `renderer`.

Command-line switches: `--interpreter`, `--native`, `--native-verify`, `--native-force`, `--native-only LIST`,
`--native-skip LIST`, `--native-profile FILE`, `--native-profile-out FILE`, `--native-report`, `--headless`,
`--bezel-preview OUT.bmp`, `--with-menu`, `--list-renderers`, `--renderer LIST`, `--handheld`.

## Building

The build needs a Taitof3Decomp checkout plus Python 3 for the table generator. The decompilation is a submodule, so
a plain clone gets it:

```sh
gh repo clone DanimanX/Symphony68k -- --recursive   # or: git clone --recursive <url>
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

Everything below was run in this environment (x86-64, GCC 16.2). The 0.0.1 build had no game ROM; a `bublbob2.zip`
(Ver 2.6O, CRCs verified against MAME's `bublbob2`) was then supplied and the port was run end to end.

| Check | Command | Result |
|---|---|---|
| Renderer configuration: full 320 × 224 frame written, playfield → palette path, exactly four extend maps, 10-bit wrap, 2× supersample | `ctest -R video_extend` | **pass** |
| 93C46 EEPROM serial protocol | `ctest -R eeprom` | **pass** |
| Missing-ROM path prints the ownership notice and fails cleanly | `ctest -R no_rom_message` | **pass** |
| Native table generation against Taitof3Decomp | `python3 tools/gen_native_table.py …` | 633 entries, 1 ambiguous address excluded |
| Bezel composition with the supplied art | `--bezel-preview` | renders (see `assets/`) |
| Full build, all targets, `-Wall -Wextra` | `cmake --build build` | no warnings |
| Boot + play, 0.0.1 as shipped | `--headless 900 out.ppm` | **failed**: the game booted and then froze, reloading from a watchdog reset |
| Boot + play, interpreter | `--interpreter --headless 900 out.ppm` | plays: Taito screen, attract demo, correct video |
| Frame against MAME (`tools/mame/dump_video.lua`, `tools/video_cmp.py`) | interpreter frame 600 vs `mame bublbob2` frame 600 | **97.9 % of pixels identical**; every difference is a 1-pixel edge on the bubble circles (playfield fixed-point sampling), 1 522 of 71 680 pixels |
| Video RAM against MAME at frame 600 | `f3run` dump vs MAME dump | palette, playfield, text, character, pivot identical; sprite RAM 18 bytes and line RAM 448 bytes apart (frame-phase) |
| Native vs interpreter differential over a real run | `--native-verify --native-report --headless 3000` | 173 routines measured, 169 clean, 4 dirty (kept interpreted) |
| Native play with the shipped profile | `--headless 3000 out.ppm` vs `--interpreter` | 97.1 % of pixels identical (a one-frame animation phase), no stalls, no unmapped accesses |
| Bezel HUD against the game's own HUD | 60 s scripted run, screenshots at score 0 / 4690 and one life lost | score, high score (30000, the ROM's default), lives and "ROUND A-1" match the values the game draws, frame by frame |

**Fixed by that run** (0.0.1 shipped without them):

- `store_regs` discarded the interrupt mask a translated routine left in `SR`, so a routine that re-enables interrupts
  (`andi.w #$f0ff,sr`) never did; the mask bits are now written back (the condition codes stay with the CPU, because
  the translations do not always reproduce the final CCR).
- The dispatcher always resumed at the return address on the stack. Bubble Bobble II's cooperative scheduler
  (e.g. `0x0E95A8`) switches tasks: the translation restores another task's registers and sets `PC` itself. A routine
  that moves `PC` now decides where execution continues, which is what unblocked the boot.
- Native calls without a measured cycle cost no longer run natively. Charging zero cycles desynchronised the game from
  its VBlank handshake and the watchdog reset it about every three seconds.

**Not verified:**

- Sound by ear. The Taito EN board runs and produces samples (`--wav`), but nobody has compared the mix against MAME.
- Handhelds (PortMaster build on real firmware) and the bezel/menu on a real display.
- Routines the attract demo never reaches: they run in the interpreter until a longer verification run measures them.
- What the three routines the verifier marked dirty besides `0x0ECBA2` (`0x00E824`, `0x017AF8`, `0x01BA24`) disagree
  on. They stay in the interpreter. `0x0ECBA2` is a verifier artefact: the native and interpreted runs share EEPROM pin
  state, which the verifier does not roll back.

To repeat them on your machine, with your own ROM:

```sh
# interpreter reference
./symphony68k bublbob2.zip --headless 1500 interp.ppm
# recompiled code, diffing every call against the interpreter
./symphony68k bublbob2.zip --headless 1500 native.ppm --native-verify --native-report
# then record a profile of the routines that came out clean and use it for normal play
./symphony68k bublbob2.zip --headless 4000 out.ppm --native-verify --native-profile-out build/native_profile.tsv
./symphony68k bublbob2.zip --native-profile build/native_profile.tsv
# reference frame from MAME for the same scene
BS_REF_DIR=/tmp/ref BS_FRAMES="600" mame bublbob2 -rompath . -video none -sound none \
    -autoboot_script tools/mame/dump_video.lua -snapshot_directory /tmp/ref
python3 tools/video_cmp.py /tmp/ref/f0600.png ours.ppm
```

A profile keeps routine addresses, a clean/dirty verdict and an average cycle cost; it contains no ROM data, so it is
safe to commit.

## Differences from ReplicantGaiden, and what is still missing

The port reuses ReplicantGaiden's machine layer, video renderer, sound board, audio remaster DSP, HD xBR upscaler,
menu, settings, SDL2/SDL3 compatibility layer and PortMaster packaging. What did **not** carry over, because it is
Darius Gaiden content or needs work against a running ROM:

- The Darius-specific bezel HUD (zone minimap, boss portraits, shield/bomb gauges) is replaced by the Symphony68k
  readout (score, high score, lives, round, live controls); the Darius offsets mean nothing in Bubble Bobble II.
- The analog dials the F3 driver exposes for players 1 and 2 are left idle; only the 8-way stick and four buttons are
  mapped.

## Legal

The program contains no game data. ROM loading is CRC32-matched against MAME's `bublbob2` set, and the recompiled
routines are derived from the game's own program: use them only with a copy you own. Sound and video cores are ports of
MAME code under BSD-3-Clause (see `THIRD_PARTY_LICENSES.md` and `src/sound/LICENSE-MAME`); the rest is MIT.
