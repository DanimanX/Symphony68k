/* Taito F3 main board: 68EC020 bus (MAME taito_f3.cpp f3_map), IRQ2/IRQ3, I/O ports, EEPROM. */
#include "f3.h"
#include "m68k.h"
#ifdef BS_NATIVE
#include "f3_native.h"
#endif
#include <stdio.h>
#include <string.h>

static f3_machine_t *G;  /* Musashi callbacks are global */
uint8_t *f3_ram_ptr(f3_machine_t *m, uint32_t a);

/* ---------------------------------------------------------------- I/O ports */

static uint8_t eepromin(const f3_machine_t *m) {
    /* bit0 DO, bit1 service, bit2/3 unused (high), bits4..7 coins */
    uint8_t v = (uint8_t)(m->coin_pins | 0x0C);
    v = (uint8_t)((v & 0xFE) | (bs_eeprom_do(&m->eeprom) & 1));
    return v;
}

static uint32_t io_read32(f3_machine_t *m, uint32_t word) {
    switch (word) {
    case 0: { uint32_t e = eepromin(m); return (e << 24) | (e << 16) | m->in0; }
    case 1: return ((uint32_t)m->coin_word[0] << 16) | 0xFF00u | (m->in1 & 0xFF);
    case 2: return 0xFFFF0000u;  /* analog 1 (idle, dial at 0) */
    case 3: return 0xFFFF0000u;
    case 4: return 0xFFFFFFFFu;  /* players 3/4 */
    case 5: return ((uint32_t)m->coin_word[1] << 16) | 0x0000FF00u | 0xFFu;
    }
    return 0xFFFFFFFFu;
}

static void io_write8(f3_machine_t *m, uint32_t a, uint8_t v) {
    uint32_t word = (a >> 2) & 7, lane = a & 3;
    if (word == 1 && lane < 2) { /* coin counters/lockouts, readable back in IN.1 high half */
        m->coin_word[0] = (uint16_t)((m->coin_word[0] & (lane ? 0xFF00 : 0x00FF)) | (lane ? v : v << 8));
    } else if (word == 5 && lane < 2) {
        m->coin_word[1] = (uint16_t)((m->coin_word[1] & (lane ? 0xFF00 : 0x00FF)) | (lane ? v : v << 8));
    } else if (word == 4 && lane == 3) {
        f3_eeprom_write_pins(&m->eeprom, v);
    } else if (word == 0) {
        m->wd_enabled = 1;
        m->wd_left = 3LL * F3_CPU_HZ;   /* MAME default watchdog period: 3 s */
    }
}

/* ---------------------------------------------------------------- bus */

static uint8_t rd8(f3_machine_t *m, uint32_t a) {
    a &= 0xFFFFFF;
    if (a < 0x200000) return m->rs.maincpu[a];
    if (a >= 0x400000 && a < 0x440000) return m->wram[a & 0x1FFFF];
    if (a >= 0x440000 && a < 0x448000) return m->pal[a - 0x440000];
    if (a >= 0x4A0000 && a < 0x4A0020) {
        uint32_t w = io_read32(m, (a >> 2) & 7);
        return (uint8_t)(w >> ((3 - (a & 3)) * 8));
    }
    if (a >= 0x600000 && a < 0x610000) return m->spr[a - 0x600000];
    if (a >= 0x610000 && a < 0x61C000) return m->pf[a - 0x610000];
    if (a >= 0x61C000 && a < 0x61E000) return m->text[a - 0x61C000];
    if (a >= 0x61E000 && a < 0x620000) return m->chr[a - 0x61E000];
    if (a >= 0x620000 && a < 0x630000) return m->line[a - 0x620000];
    if (a >= 0x630000 && a < 0x640000) return m->pivot[a - 0x630000];
    if (a >= 0xC00000 && a < 0xC00800) {
        if (m->snd.dpram_read8) return m->snd.dpram_read8(m->snd.ctx, a - 0xC00000);
        return m->dpram[a - 0xC00000];
    }
    if (m->unmapped_log < 20) { m->unmapped_log++; fprintf(stderr, "f3: read unmapped %06X\n", a); }
    return 0;
}

static void wr8(f3_machine_t *m, uint32_t a, uint8_t v) {
    a &= 0xFFFFFF;
    if (a < 0x200000) return;
    if (m->mmio_hook && !f3_ram_ptr(m, a)) m->mmio_hook(a, v);
    if (a >= 0x400000 && a < 0x440000) { m->wram[a & 0x1FFFF] = v; return; }
    if (a >= 0x440000 && a < 0x448000) { m->pal[a - 0x440000] = v; return; }
    if (a >= 0x4A0000 && a < 0x4A0020) { io_write8(m, a, v); return; }
    if (a >= 0x4C0000 && a < 0x4C0004) {
        uint32_t sh = (a & 1) ? 0 : 8;
        if (!(a & 2)) m->timer_ctl = (uint16_t)((m->timer_ctl & ~(0xFF << sh)) | (v << sh));
        return;
    }
    if (a >= 0x600000 && a < 0x610000) { m->spr[a - 0x600000] = v; return; }
    if (a >= 0x610000 && a < 0x61C000) { m->pf[a - 0x610000] = v; return; }
    if (a >= 0x61C000 && a < 0x61E000) { m->text[a - 0x61C000] = v; return; }
    if (a >= 0x61E000 && a < 0x620000) { m->chr[a - 0x61E000] = v; return; }
    if (a >= 0x620000 && a < 0x630000) { m->line[a - 0x620000] = v; return; }
    if (a >= 0x630000 && a < 0x640000) { m->pivot[a - 0x630000] = v; return; }
    if (a >= 0x660000 && a < 0x660020) {
        uint32_t i = (a - 0x660000) >> 2, sh = (3 - (a & 3)) * 8;
        m->vc[i] = (m->vc[i] & ~(0xFFu << sh)) | ((uint32_t)v << sh);
        return;
    }
    if (a >= 0xC00000 && a < 0xC00800) {
        if (m->snd.dpram_write8) m->snd.dpram_write8(m->snd.ctx, a - 0xC00000, v);
        else m->dpram[a - 0xC00000] = v;
        return;
    }
    if (a >= 0xC80000 && a < 0xC80004) { if (m->snd.reset_line) m->snd.reset_line(m->snd.ctx, 0); return; }
    if (a >= 0xC80100 && a < 0xC80104) { if (m->snd.reset_line) m->snd.reset_line(m->snd.ctx, 1); return; }
    /* 0x300000 sound bankswitch (Kirameki only): ignored */
}

unsigned int m68k_read_memory_8(unsigned int a)  {
    taito_en_t *e = en_musashi_active(); if (e) return en_musashi_bus.read8(e, a);
    return rd8(G, a);
}
unsigned int m68k_read_memory_16(unsigned int a) {
    taito_en_t *e = en_musashi_active(); if (e) return en_musashi_bus.read16(e, a);
    return (rd8(G, a) << 8) | rd8(G, a + 1);
}
unsigned int m68k_read_memory_32(unsigned int a) {
    taito_en_t *e = en_musashi_active(); if (e) return en_musashi_bus.read32(e, a);
    return ((unsigned)rd8(G, a) << 24) | (rd8(G, a + 1) << 16) | (rd8(G, a + 2) << 8) | rd8(G, a + 3);
}
void m68k_write_memory_8(unsigned int a, unsigned int v)  {
    taito_en_t *e = en_musashi_active(); if (e) { en_musashi_bus.write8(e, a, v); return; }
    wr8(G, a, (uint8_t)v);
}
void m68k_write_memory_16(unsigned int a, unsigned int v) {
    taito_en_t *e = en_musashi_active(); if (e) { en_musashi_bus.write16(e, a, v); return; }
    wr8(G, a, (uint8_t)(v >> 8)); wr8(G, a + 1, (uint8_t)v);
}
void m68k_write_memory_32(unsigned int a, unsigned int v) {
    taito_en_t *e = en_musashi_active(); if (e) { en_musashi_bus.write32(e, a, v); return; }
    wr8(G, a, (uint8_t)(v >> 24)); wr8(G, a + 1, (uint8_t)(v >> 16));
    wr8(G, a + 2, (uint8_t)(v >> 8)); wr8(G, a + 3, (uint8_t)v);
}
void m68k_write_memory_32_pd(unsigned int a, unsigned int v) {
    taito_en_t *e = en_musashi_active(); if (e && en_musashi_bus.write32_pd) { en_musashi_bus.write32_pd(e, a, v); return; }
    m68k_write_memory_32(a, v);
}
unsigned int m68k_read_disassembler_16(unsigned int a) { return m68k_read_memory_16(a); }
unsigned int m68k_read_disassembler_32(unsigned int a) { return m68k_read_memory_32(a); }

/* Exported bus accessors for the native-code layer (journal, shim). */
uint8_t f3_bus_rd8(f3_machine_t *m, uint32_t a) { return rd8(m, a); }
void f3_bus_wr8(f3_machine_t *m, uint32_t a, uint8_t v) { wr8(m, a, v); }
uint8_t *f3_ram_ptr(f3_machine_t *m, uint32_t a) {
    a &= 0xFFFFFF;
    if (a >= 0x400000 && a < 0x440000) return &m->wram[a & 0x1FFFF];
    if (a >= 0x440000 && a < 0x448000) return &m->pal[a - 0x440000];
    if (a >= 0x600000 && a < 0x610000) return &m->spr[a - 0x600000];
    if (a >= 0x610000 && a < 0x61C000) return &m->pf[a - 0x610000];
    if (a >= 0x61C000 && a < 0x61E000) return &m->text[a - 0x61C000];
    if (a >= 0x61E000 && a < 0x620000) return &m->chr[a - 0x61E000];
    if (a >= 0x620000 && a < 0x630000) return &m->line[a - 0x620000];
    if (a >= 0x630000 && a < 0x640000) return &m->pivot[a - 0x630000];
    if (a < 0x200000) return &m->rs.maincpu[a];
    return NULL;
}

/* ---------------------------------------------------------------- CPU / frame */

static int int_ack(int level) {
    (void)level;
    m68k_set_irq(0);               /* HOLD_LINE: released on acknowledge */
    return M68K_INT_ACK_AUTOVECTOR;
}

static uint8_t snd_dpram_r(void *c, uint32_t off) { return en_dpram_read8((taito_en_t *)c, off); }
static void snd_dpram_w(void *c, uint32_t off, uint8_t v) { en_dpram_write8((taito_en_t *)c, off, v); }
static void snd_reset(void *c, int asserted) { en_set_reset((taito_en_t *)c, asserted != 0); }

int f3_init(f3_machine_t *m, const char *zip_path, char *err, size_t err_size) {
    memset(m, 0, sizeof *m);
    if (bs_romset_load(&m->rs, zip_path, err, err_size)) return -1;
    G = m;
    f3_eeprom_init(&m->eeprom);
    m->en = en_create(m->rs.audiocpu, m->rs.ensoniq);
    if (!m->en) { if (err && err_size) snprintf(err, err_size, "cannot create sound board"); bs_romset_free(&m->rs); return -1; }
    m->snd.ctx = m->en; m->snd.dpram_read8 = snd_dpram_r; m->snd.dpram_write8 = snd_dpram_w; m->snd.reset_line = snd_reset;
    m->in0 = 0xFFFF; m->in1 = 0xFFFF; m->coin_pins = 0xFE | 0x00; m->coin_pins = 0xFE;
    m->coin_word[0] = m->coin_word[1] = 0;
    m68k_init();
    m68k_set_cpu_type(M68K_CPU_TYPE_68EC020);
    m68k_set_int_ack_callback(int_ack);
    f3_reset(m);
    return 0;
}

void f3_reset(f3_machine_t *m) {
    G = m;
    memset(m->wram, 0, sizeof m->wram);
    m->frame = 0;
    m->irq3_pending_cycles = -1;
    m->wd_enabled = 0;
    if (m->snd.reset_line) m->snd.reset_line(m->snd.ctx, 1);  /* sound CPU held in reset at power-on */
    m68k_pulse_reset();
}

long long f3_cycles_now(void) { return G->cycles_total + m68k_cycles_run(); }

void f3_soft_reset(f3_machine_t *m) {
    G = m;
    m->wd_enabled = 0;
    m->irq3_pending_cycles = -1;
    m68k_set_irq(0);
    if (m->snd.reset_line) m->snd.reset_line(m->snd.ctx, 1);
    f3_eeprom_write_pins(&m->eeprom, 0);
    m68k_pulse_reset();
}

void f3_free(f3_machine_t *m) { if (m->en) en_destroy(m->en); m->en = NULL; bs_romset_free(&m->rs); }

/* Run the main CPU for `cycles`, interleaving the sound CPU in short slices so the DPRAM
   handshake sees both sides advance together. */
/* Musashi cycles per real second: one frame (IRQ2 at line 256 + 10000 cycles) lasts 1/58.94 s. */
#define BS_FRAME_MUSASHI_CYCLES ((double)((int)F3_FRAME_CYCLES * 256 / 262 + 10000))
#define BS_TIME_HZ ((long long)(BS_FRAME_MUSASHI_CYCLES * 58.94))

/* Returns the overshoot (cycles consumed beyond the request: the last instruction or a native call charging its cost). */
static int run_cycles(f3_machine_t *m, int cycles) {
    const int SLICE = 1000;
    while (cycles > 0) {
        if (m->break_hit) return 0;
        int n = m->break_pc ? 1 : (cycles < SLICE ? cycles : SLICE);
        unsigned long long pt = bs_prof_on ? bs_prof_now() : 0;
        int done = m68k_execute(n);
        if (bs_prof_on) bs_prof_ns[0] += bs_prof_now() - pt;
        if (done <= 0 && !m->native_charged) done = n;
        done += (int)m->native_charged; m->native_charged = 0;      /* native calls spend emulated time too */
        if (m->break_pc && m68k_get_reg(NULL, M68K_REG_PC) == m->break_pc) { m->break_hit = 1; return 0; }
        cycles -= done;
        m->cycles_total += done;
        if (m->wd_enabled && (m->wd_left -= done) <= 0) f3_soft_reset(m);
        bs_eeprom_advance(&m->eeprom, (uint32_t)((long long)done * 1000000000LL / BS_TIME_HZ));
        long long sc = (long long)done * EN_CPU_HZ + m->sound_cycle_carry;
        int scyc = (int)(sc / BS_TIME_HZ);
        m->sound_cycle_carry = (int)(sc % BS_TIME_HZ);
        if (scyc > 0 && m->en) {
            unsigned long long et = bs_prof_on ? bs_prof_now() : 0;
            en_run(m->en, scyc);
            if (bs_prof_on) bs_prof_ns[1] += bs_prof_now() - et;
        }
    }
    return -cycles;
}

void f3_run_frame(f3_machine_t *m) {
    G = m;
    /* Frame structure kept from 0.0.1 because it is what reproduces MAME's game behaviour: IRQ2 at vblank (line 256 of
       262), IRQ3 10000 cycles later. That is FRAME_CYCLES Musashi cycles per frame (> F3_FRAME_CYCLES: Musashi's 68020
       instruction timing is ~1.4 % shorter than MAME's for this code, so the frame needs more of its cycles to hold the
       same amount of game logic). One frame is still exactly 1/58.94 s of real time, so time-based devices (sound board,
       EEPROM) are scaled by BS_TIME_HZ below instead of the nominal 16 MHz. */
    const int total = (int)F3_FRAME_CYCLES;          /* 271461 */
    const int to_vblank = total * 256 / 262;
    int carry = m->frame_overshoot;                   // cycles the previous frame ran past its end: repay them now
    int ov = run_cycles(m, to_vblank - carry);
#ifdef BS_NATIVE
    for (int g = 0; g < 4000 && f3_native_verify_pending(); g++) run_cycles(m, 500);   /* let a verified call finish before the IRQ */
#endif
    m68k_set_irq(2);                                  /* vblank */
    ov = run_cycles(m, 10000 - ov);
    m->frame_overshoot = ov;
    m68k_set_irq(3);                                  /* video sync, ~10000 cycles later */
    m->frame++;
}

int f3_audio_pending(const f3_machine_t *m) { return m->en ? en_audio_pending(m->en) : 0; }

int f3_audio_render(f3_machine_t *m, int16_t *stereo, int frames) {
    return m->en ? en_render(m->en, stereo, frames) : 0;
}

int f3_eeprom_load(f3_machine_t *m, const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    uint8_t raw[F3_EEP_WORDS * 2];
    size_t n = fread(raw, 1, sizeof raw, f);
    fclose(f);
    if (n != sizeof raw) return -1;
    for (unsigned i = 0; i < F3_EEP_WORDS; i++) m->eeprom.words[i] = (uint16_t)(raw[2 * i + 1] << 8 | raw[2 * i]);  /* MAME nvram: little-endian words */
    return 0;
}

int f3_eeprom_save(const f3_machine_t *m, const char *path) {
    FILE *f = fopen(path, "wb");
    if (!f) return -1;
    for (unsigned i = 0; i < F3_EEP_WORDS; i++) {
        fputc(m->eeprom.words[i] & 0xFF, f); fputc(m->eeprom.words[i] >> 8, f);
    }
    fclose(f);
    return 0;
}

void f3_snapshot_save(f3_machine_t *m, f3_snapshot_t *snap) {
    if (!m || !snap) return;
    unsigned csz = m68k_context_size();
    if (csz == 0 || csz > sizeof(snap->cpu_ctx)) {
        snap->valid = 0;
        return;
    }
    G = m;
    memcpy(snap->wram, m->wram, sizeof(m->wram));
    memcpy(snap->pal, m->pal, sizeof(m->pal));
    memcpy(snap->spr, m->spr, sizeof(m->spr));
    memcpy(snap->pf, m->pf, sizeof(m->pf));
    memcpy(snap->text, m->text, sizeof(m->text));
    memcpy(snap->chr, m->chr, sizeof(m->chr));
    memcpy(snap->line, m->line, sizeof(m->line));
    memcpy(snap->pivot, m->pivot, sizeof(m->pivot));
    memcpy(snap->dpram, m->dpram, sizeof(m->dpram));
    memcpy(snap->vc, m->vc, sizeof(m->vc));
    snap->coin_word[0] = m->coin_word[0];
    snap->coin_word[1] = m->coin_word[1];
    snap->timer_ctl = m->timer_ctl;
    snap->irq3_pending_cycles = m->irq3_pending_cycles;
    snap->sound_cycle_carry = m->sound_cycle_carry;
    snap->frame_overshoot = m->frame_overshoot;
    snap->wd_left = m->wd_left;
    snap->wd_enabled = m->wd_enabled;
    m68k_get_context(snap->cpu_ctx);
    snap->cpu_ctx_size = csz;
    snap->valid = 1;
}

int f3_snapshot_restore(f3_machine_t *m, const f3_snapshot_t *snap) {
    if (!m || !snap || !snap->valid) return -1;
    if (snap->cpu_ctx_size != m68k_context_size()) return -1;
    G = m;
    memcpy(m->wram, snap->wram, sizeof(m->wram));
    memcpy(m->pal, snap->pal, sizeof(m->pal));
    memcpy(m->spr, snap->spr, sizeof(m->spr));
    memcpy(m->pf, snap->pf, sizeof(m->pf));
    memcpy(m->text, snap->text, sizeof(m->text));
    memcpy(m->chr, snap->chr, sizeof(m->chr));
    memcpy(m->line, snap->line, sizeof(m->line));
    memcpy(m->pivot, snap->pivot, sizeof(m->pivot));
    memcpy(m->dpram, snap->dpram, sizeof(m->dpram));
    memcpy(m->vc, snap->vc, sizeof(m->vc));
    m->coin_word[0] = snap->coin_word[0];
    m->coin_word[1] = snap->coin_word[1];
    m->timer_ctl = snap->timer_ctl;
    m->irq3_pending_cycles = snap->irq3_pending_cycles;
    m->sound_cycle_carry = snap->sound_cycle_carry;
    m->frame_overshoot = snap->frame_overshoot;
    m->wd_left = snap->wd_left;
    m->wd_enabled = snap->wd_enabled;
    m->native_charged = 0;
    m68k_set_context((void *)snap->cpu_ctx);
    return 0;
}
