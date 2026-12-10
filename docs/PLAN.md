# Symphony68k — plan and status

Recompilation of **Bubble Bobble II / Bubble Symphony** (Taito F3, 1994) on top of the C decompilation in
[Taitof3Decomp](https://github.com/DanimanX/Taitof3Decomp) and the host/menu/porting layer of
[ReplicantGaiden](https://github.com/DanimanX/ReplicantGaiden).

## Where the game comes from

| Source | What it provides |
|---|---|
| `Taitof3Decomp/bublbob2` | 2180 of 2180 main-CPU functions translated to C (165 840 of 165 840 code bytes), each verified bit-exact against MAME captures by the decomp's own harness. 1935 routines export the register-level ABI `int Bb_XXXXXX(const f3mem_t *, f3regs_t *)`; the rest are internal helpers and object routines with different signatures. |
| `Taitof3Decomp/bublbob2/work` | Function list, not-code list, executed traces (`trace_r*.calls/jmps/pcs`) and the capture recipes used during verification. |
| `ReplicantGaiden` | Machine layer (F3 bus, EEPROM, watchdog, IRQ timing), MAME-derived video and Taito EN sound ports, audio remaster DSP, HD xBR upscaler, menu/settings, SDL2/SDL3 compatibility layer, PortMaster packaging. |

## Architecture

```
bublbob2.zip ──► romset.c (CRC32 match, MAME layout)
                    │
                    ▼
                 f3.c ── main CPU: Musashi 68EC020 + instruction hook ──► f3_native.c
                    │                                                     │  633 translated
                    │                                                     ▼  routines (journal
                    │                                                   bsnative + f3mem_shim)
                    ├── video RAM (pal, spr, pf, text, chr, line, pivot) ──► f3_video.c (320×224, extend)
                    ├── DPRAM 0xC00000 ──► taito_en.c (68000 + ES5505 + ES5510 + MB87078)
                    └── EEPROM 93C46, inputs, watchdog
```

The interpreter is always present. Native code is an optimisation: each hooked call either completes (and its result is
committed) or returns `-1`, in which case its RAM writes are rolled back and the interpreter replays it. A call is only
dispatched natively when the profile carries a measured cycle cost for that routine, and it resumes where the
translation says (its own `RTS`, or another task for the cooperative scheduler). See
[`NATIVE_TABLE.md`](NATIVE_TABLE.md).

The host also reads a few game globals for the bezel HUD (A5 = 0x408000): score `A5+0x230`, high score `A5+0x220`
(both in units of 10 points, so the readout multiplies by 10 like the game's own digits), lives `A5+0x272`, round
`A5+0x104` (1-based; `(round-1)/6` is the world letter).

## Phases

| # | Work | Status |
|---|---|---|
| 1 | Machine layer retargeted to the `bublbob2` ROM set (sizes, CRCs, region layout) | **Done (0.0.1)** |
| 2 | Video retargeted to `BUBSYMPH`: 320 × 224 from line 31, extend playfields, sprite lag 1 | **Done (0.0.1)**, synthetic tests pass; frame-compared against MAME |
| 3 | Host retargeted: inputs, telemetry, bezel from the supplied cabinet art, settings, menu | **Done (0.0.1)** |
| 4 | Native dispatch with an evidenced call-entry set + journal rollback | **Done (0.0.1)**, 633 routines |
| 5 | End-to-end run, MAME frame comparison, `--native-verify` profile | **Done**: boot + attract demo on a real `bublbob2.zip`, interpreter frame 97.9 % pixel-identical to MAME at frame 600 (differences are 1-pixel circle edges), profile of 173 routines measured (169 clean). Fixed: interrupt mask dropped on native return, scheduler context switches resumed at the caller's return address, unmeasured native calls charged zero cycles |
| 6 | Work-RAM telemetry in the bezel (score, high score, lives, round) | **Done**: offsets confirmed against the game's own HUD on a scored run (A5+0x230/0x220/0x272/0x104), shown on the right panel with the live control overlay on the left |
| 7 | Handheld validation (PortMaster build on real firmware) | Planned |

## Design decisions

1. **Hybrid, not pure.** The port keeps Musashi underneath at all times: the decompilation's translations are verified
   per routine, but the integration is not, so anything unproven must fall back cleanly. That is why a native call is
   journalled and rolled back rather than trusted.
2. **Only call entries are hooked.** The ABI puts a return address at SP. Hooking a routine that the ROM reaches by
   jump would be wrong, so the table is restricted to addresses with evidence of call entry (traces and callee sites),
   and the rest stays interpreted.
3. **No guessed HUD.** The bezel shows host facts only until game-state offsets are confirmed on a running ROM.
4. **"Improve the textures" means internal resolution and xBR upscaling at run time**, not AI-upscaled ROM packs: the
   game's own 4 bpp graphics are re-rasterised at 1×–4×.
5. **Bring your own ROM.** Nothing game-derived is committed; the native table holds addresses only and the verification
   profile, once generated, holds addresses and cycle counts.
