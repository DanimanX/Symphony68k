# Taito EN sound board

Bubble Bobble II's sound program runs on the Taito EN board: a 15,238,090 Hz 68000, an Ensoniq ES5505 (four native
stereo pairs, up to 32 PCM voices), an ES5510 effects DSP, an MB87078 volume control and an MC68681 DUART. Pair 0
bypasses the ES5510; pairs 1–3 feed its serial inputs and serial pair 3 returns the processed stereo signal. The ES5510
executes the firmware-uploaded program against delay RAM (that is where the reverb lives). The mixer produces samples at
the board's native rate (29,761 Hz initially) and converts them to interleaved 48 kHz signed 16-bit stereo.

The port is C11, derived from MAME's `taito_en.cpp`, `es5506.cpp`, `mb87077.cpp` and `es5510.cpp`; those derived files
keep their BSD-3-Clause terms in [`src/sound/LICENSE-MAME`](../src/sound/LICENSE-MAME). The integration header and the
host side are MIT.

## Main CPU integration

- `en_create(rs.audiocpu, rs.ensoniq)` after loading the ROM set. It borrows the big-endian 0x180000-byte program and
  0x800000-byte PCM arrays, so destroy the board before freeing the ROMs.
- The main bus owns the global Musashi memory callbacks. Each callback calls `en_musashi_active()` first and forwards to
  `en_musashi_bus` when the sound CPU is running; otherwise it dispatches to the 68020 bus. Whole 16/32-bit operations
  are forwarded so ES5505 register side effects happen at the right access width (`write32_pd` for predecrement).
- Musashi is built with `-DM68K_EMULATE_INT_ACK=1`: the sound 68000 needs the DUART-programmed IRQ6 vector.
- `0xC00000..0xC007FF` maps to `en_dpram_read8` / `en_dpram_write8`; wider main-CPU accesses are split into big-endian
  byte lanes. A write to `0xC80000..0xC80003` releases the sound CPU from reset, `0xC80100..0xC80103` asserts it. The
  board powers on held in reset.
- The CPUs are interleaved in short slices on the emulation thread. `en_run` is called outside a Musashi execution and
  receives elapsed board-clock cycles, including while reset is asserted; the fractional remainder of the main-to-sound
  cycle conversion is carried between slices.
- Audio is drained with `en_render` into the host queue. The board FIFO holds 65,536 stereo frames and drops the oldest
  frames on overrun.

### Sound CPU address map

| 68000 address | Device |
| --- | --- |
| `000000–03FFFF`, `FF0000–FFFFFF` | Mirrored 64 KiB RAM, seeded with reset vectors at board creation |
| `140000–140FFF` | MB8421 dual-port RAM on the upper byte lane |
| `200000–20001F` | ES5505 word registers |
| `260000–2601FF` | ES5510 host port on the lower byte lane |
| `280000–28001F` | MC68681 DUART on the lower byte lane |
| `300000–30003F` | Per-voice PCM bank selectors |
| `340000–340003` | MB87078 channel select and gain on the upper byte lane |
| `C00000–C7FFFF` | Program ROM from audio region offset `0x100000` |

The DUART drives IRQ6 and its output bit 6 controls ESP HALT. The Taito EN reference leaves both MB8421 interrupt pins
and the ES5505 voice interrupt pin disconnected.

## Host side

- The emulation thread renders the exact number of frames the wall clock asks for (48 kHz × 58.94 Hz per game frame) and
  pushes them to SDL's audio stream. A rate-control loop nudges the playback ratio by ±1 % to keep the queue near its
  target instead of dropping or starving.
- The board mix peaks around −21 dBFS, so the host applies an adjustable boost (default +18 dB, 0 to +24 dB) with a soft
  limiter, then the optional Studio Remaster DSP chain (DC blocker, 3-band EQ, exciter, mid/side widener, plate reverb,
  compressor/limiter), crossfaded when switched live in the menu.
- Pausing or opening the menu pauses the audio device so the queued sound is kept rather than played out and underrun.

## Verification

`tools/sound_test.c` replays MAME's captured DPRAM traffic through this board and compares the resulting WAV against
MAME's, with `tools/sound_dump.lua` as the MAME autoboot script. It needs a `bublbob2.zip` and MAME, so **it was not run
for 0.0.1** (no ROM was available where the release was built). The device models are unchanged from the port they came
from; what is unverified here is the integration with this game's sound program.
