## Symphony68k 0.0.3 — redesigned arcade bezels, live controls & HUD

- **Redesigned 16:9 cabinet bezel composition**:
  - The 4:3 aperture takes the full window height and the two side panels fill every remaining pixel.
  - Eliminated top/bottom edge-row stretching: when the top HUD modules are enabled, `assets/bezel-left.bmp` and `assets/bezel-right.bmp` are positioned cleanly underneath them with smooth feathered edges over a dark carbon-fiber cabinet chassis, keeping 100% of both artworks (TAITO badge, Bub & Bob, Bubble Bobble II logo, INSERT COIN plate) unobstructed.
  - Added a baked 3D metallic CRT bezel molding along the inner aperture edge with emerald-green (Bub) and sky-blue (Bob) neon accent trim, soft ambient glow, subtle inner CRT recess shadow, and gently rounded CRT corners.
  - Fixed missing `SDL_BLENDMODE_BLEND` in the bezel renderer so translucent HUD plates, halos, and scanlines blend properly; cached the procedural bubble fallback texture instead of recreating it every frame.
- **Redesigned `P1 CONTROLS` & `ARCADE HUD` modules**:
  - Left panel: tactile 3D glossy arcade ball-top joystick with directional chevrons, four classic Japanese arcade colored pushbuttons (`Z`/`X`/`C`/`V`), and illuminated `START` / `COIN` service buttons.
  - Right panel: work-RAM `1UP` and `HIGH` scores in recessed LED troughs, visual glowing `LIVES` orbs, arcade-gold `ROUND` badge (`A-1`, etc.), and a compact `FPS` / scale / `HD` / `NATIVE` telemetry footer.
- **Performance & media**:
  - Side panels (chassis, fitted artwork, and 3D CRT bevels) are baked once per window size and HUD state (~5–7 ms present on the software renderer, holding ~59 fps).
  - Updated `assets/symphony68k-demo.gif` showing the new bezels, live controls, and real-time HUD in Round A-1.

## Symphony68k 0.0.2 — first verified build

Renamed from **BubbleSymphonyRecomp** to **Symphony68k**: the repository, the executable (`symphony68k`), the
PortMaster package and the docs now use one name.

The port was booted and played with a real `bublbob2.zip` (Ver 2.6O) and compared frame by frame against MAME.
Three integration bugs in the native-code path showed up and are fixed:

- **Interrupt mask lost on native return.** `store_regs` only wrote `SR` back for exception-kind entries, which the
  generated table never has, so a translated routine that lowers the mask (`andi.w #$f0ff,sr`) never did. The mask,
  `S` and trace bits are now committed (the condition codes stay with the CPU: some translations do not reproduce a
  routine's final CCR).
- **Scheduler context switches resumed at the caller.** The dispatcher always continued at the return address on the
  stack. Bubble Bobble II's cooperative scheduler (`0x0E95A8`) restores another task's registers and sets `PC` itself,
  so the game resumed in the wrong task; a routine that moves `PC` now decides where execution continues. This is what
  unblocked the boot.
- **Native calls without a cycle cost.** A routine with no measured cost charged zero emulated time, which
  desynchronised the VBlank handshake from the CPU and made the watchdog reset the game every ~3 s. Only routines with a
  cost measured by `--native-verify` now dispatch natively.

`src/native/native_profile.tsv` now ships the profile measured that way — **173 routines, 169 clean**, over power-on and
the attract demo — and everything else stays in the interpreter. A profile with no entries behaves exactly like
`--interpreter`.

Verified here: interpreter frame 600 is 97.9 % pixel-identical to MAME (the differences are 1-pixel edges on the bubble
circles), and with the shipped profile the native run tracks the interpreter over 3000 frames (97.1 % of pixels; the rest
is a one-frame animation phase). Not verified: sound by ear, handhelds, and routines the attract demo never reaches.

## 0.0.1 — first release (published as BubbleSymphonyRecomp)

A native recompilation of **Bubble Bobble II / Bubble Symphony** (Taito F3, 1994) for PC and handhelds, built on the
C decompilation in [Taitof3Decomp](https://github.com/DanimanX/Taitof3Decomp) and the porting layer of
[ReplicantGaiden](https://github.com/DanimanX/ReplicantGaiden).

**Bring your own ROM:** `bublbob2.zip`, from your own board or a legally obtained dump. Nothing game-derived ships here.

### Recompiled game code

- **633 of 1935 translated routines are dispatched natively** (register-level ABI `int Bb_XXXXXX(const f3mem_t *,
  f3regs_t *)`). Only addresses the ROM provably reaches *by call* are hooked: call targets from the executed MAME traces
  in the decompilation (`bublbob2/work/trace_r*.calls`, minus anything also reached by a jump) and call sites inside
  other verified translations. `tools/gen_native_table.py --all` emits the full set for verified builds.
- Musashi 68EC020 interpreter underneath. A native routine that reaches a path its translation does not cover returns
  `-1`; its RAM writes are journalled and rolled back, and the interpreter runs the routine instead, so a partial
  translation can never leave half-written state behind.
- `--interpreter` (reference), `--native-verify` (diff every native call against the interpreter, registers + RAM + MMIO),
  `--native-report`, `--native-profile` / `--native-profile-out`, `--native-only` / `--native-skip`, `--native-force`.

### Machine

- Taito F3 main board: 68EC020 bus map, IRQ2 at vblank and IRQ3 10 000 cycles later, 93C46 serial EEPROM with
  MAME-compatible `eeprom.nv`, and the watchdog reset the game uses on first boot.
- `bublbob2` ROM set loaded by CRC32 from MAME's `ROM_START( bublbob2 )` (program, sprites, sprite hi, tilemap,
  tilemap hi, sound program, Ensoniq samples), so renamed files are fine.

### Video

- C port of MAME's Taito F3 renderer (four playfields, text, pivot, sprites, line RAM effects, alpha blending) with
  Bubble Bobble II's configuration: **320 × 224 from scanline 31**, **extend playfields** (four 64 × 32 maps of 16 × 16
  tiles, 10-bit horizontal wrap), **sprite lag 1**.
- Internal resolution 1×–4× with re-rasterised geometry, 4:3 / integer / stretch aspect, nearest / bilinear filtering,
  real-time HD xBR upscaling, optional CRT scanlines.
- Renderer runs on its own thread and fans out over the available cores, so a slow HD frame lowers the shown fps and
  never the game speed.

### Sound

- Taito EN board ported from MAME: 68000 sound CPU, ES5505 (32 voices), ES5510 reverb DSP on its own worker thread,
  MB87078 volume, 48 kHz output.
- Audio boost (default +18 dB, 0 to +24 dB) with a soft limiter, because the board mix peaks near −21 dBFS.
- Studio Remaster DSP chain, switchable live in the menu; audio queue rate control keeps the queue near its target.

### Host

- SDL3 (or SDL2 with `-DBS_SDL2=ON` for older handheld firmwares), keyboard and gamepad for two players, tabbed in-game
  menu (Video / Audio / Bezel / System), `settings.ini`.
- **16:9 cabinet bezel** from the supplied artwork: green-dragon panel left, blue-dragon panel right (232 × 720 each,
  fitted by width with the edge rows extended, so the art is never cropped), maximised 4:3 aperture, optional live
  control overlay and a status strip (fps, scale, native/interpreter, frame counter).
- Headless mode (`--headless N out.ppm [scale] [--wav out.wav] [--press k:from-to]`) for scripted tests.

### Verified in this release

`ctest` passes: renderer configuration (full 224-line frame, playfield → palette path, exactly four extend maps,
10-bit wrap, 2× supersample), the 93C46 EEPROM protocol, and the missing-ROM path. The whole tree builds with
`-Wall -Wextra` without warnings.

**Not verified:** booting and playing the game, MAME frame comparison, and a native-vs-interpreter differential over a
real run — no `bublbob2.zip` was available where 0.0.1 was built. The README documents the three commands that produce
that evidence (and the profile that narrows the native set) with your own ROM.

### Known limitations

- The bezel shows host status only. Score, lives and round from work RAM are scheduled for 0.0.2, once offsets can be
  confirmed on a running ROM; the port does not display guessed values.
- Analog dials for players 1 and 2 (F3 driver inputs) are idle; stick and four buttons are mapped.
- The PortMaster package is generated by `tools/package_portmaster.sh` and has not been run on handheld hardware for
  this game yet.
