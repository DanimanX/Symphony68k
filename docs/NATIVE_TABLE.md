# Native entry table

`BS_NATIVE=ON` (the default) makes the port run the game's translated C routines in place of the 68020 interpreter
wherever it can. `cmake/native.cmake` runs `tools/gen_native_table.py` at configure time; the generator writes
`generated/bs_native_table.c` into the build directory and `bsnative` compiles it together with every
`bublbob2/src/bb_*.c` translation from the Taitof3Decomp checkout. The host supplies `src/native/f3mem_shim.c` in place
of the decomp's own `src/common/f3mem.c`, so translated code reads and writes the real machine bus.

Nothing ROM-derived is stored in this repository: the generated table holds addresses, routine names and symbols only.

## The ABI, and why entry matters

Every translation is

```c
int Bb_XXXXXX(const f3mem_t *m, f3regs_t *r);
```

with the register file at the call, **SP pointing at the return address the caller pushed**, and SP advanced past it
after the ROM's `rts` (the same convention as the decomp's own test harness, `bublbob2/tests/fn_auto.inc`, where each
routine is verified bit-exact against a MAME capture).

That contract is why the table is not simply "every translated address". A routine entered by a **jump** has no return
address on the stack, so running its translation there would compute with a wrong SP. The generator therefore emits a
routine only when there is evidence that the ROM reaches it **by call**:

1. `push_long(m, r, ret); Bb_XXXXXX(m, r);` inside another verified translation — that is how the translations model
   `jsr`/`bsr`, so the callee is a call target in the real ROM too;
2. call targets from the executed traces MAME recorded while the decompilation was verified
   (`bublbob2/work/trace_r*.calls`), **minus** anything that also appears in `trace_r*.jmps`, because an address reached
   both ways is ambiguous.

In the current checkout that yields **633 dispatchable routines out of 1935 translated** (one address, `01BA8E`, is
excluded as ambiguous). `--all` emits the full translated set for builds that will be validated with `--native-verify`,
where a mis-entered routine shows up as a mismatch instead of corrupting state.

## Runtime behaviour

`src/machine/f3_native.c` installs a Musashi instruction hook. When the PC reaches a table entry:

- the routine runs against the real bus inside a write journal;
- if it returns `0`, the registers are stored and execution continues where the translation says: at its own `PC`
  when it modelled the control transfer (its `RTS`, or a scheduler resuming another task), otherwise at the return
  address on the stack. The interrupt mask and `S`/trace bits of the translated `SR` are written back; the condition
  codes stay with the CPU, because a few translations do not reproduce a routine's final CCR;
- if it returns `-1` (a path the translation does not cover), the journalled RAM writes are rolled back and the call is
  replayed in the interpreter. MMIO writes that were already issued cannot be undone and are counted
  (`mmio_dirty_bailouts`);
- a routine is dispatched only when the profile carries a measured cycle cost for it, and only the routines marked
  `clean` are hooked. A native call with no measured cost would spend no emulated time: the VBlank handshake, EEPROM
  busy periods and sound board are all cycle-driven, and the game desynchronised and stalled about every three seconds
  until the watchdog reset it.

The sound 68000 shares the Musashi hook; its PCs are filtered out before any lookup.

## Verifying and profiling

```sh
# differential: run each native call on the side, then let the interpreter do it and diff registers, RAM, MMIO
./bubblesymphony bublbob2.zip --headless 2000 out.ppm --native-verify --native-report

# record what came out clean (addresses + cycle costs; no ROM data), then use it for normal runs
./bubblesymphony bublbob2.zip --headless 4000 out.ppm --native-profile-out build/native_profile.tsv
./bubblesymphony bublbob2.zip --native-profile build/native_profile.tsv
```

`src/native/native_profile.tsv` is embedded at build time by `tools/embed_profile.py`. The copy that ships was measured
over 3000 frames (power-on, Taito screen, attract demo): **173 routines, 169 clean**, and everything else stays in the
interpreter. Regenerate and commit it with your own ROM to widen the set — it is the mechanism ReplicantGaiden uses, and
it is what turns "translated and individually verified" into "verified in this integration". A profile with no entries
behaves exactly like `--interpreter`.

`--native-only` / `--native-skip` take comma-separated hex addresses; `--native-force` clears a profile's `dirty`
verdicts for development.
