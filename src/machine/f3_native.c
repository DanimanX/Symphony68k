/* Native-code layer: runs the decompiled C routines in place of the interpreter.
 *
 * Musashi's instruction hook sees every PC. When it hits a hooked entry address the routine runs
 * natively against the real machine bus (src/native/f3mem_shim.c) inside a write journal:
 *   - returns 0: commit, set the registers and continue at the routine's return address;
 *   - returns -1 (a path that is not decompiled): roll the RAM back and let the interpreter run
 *     the routine instead (MMIO writes already issued cannot be undone and are counted).
 * Verify mode runs each call natively on the side, then lets the interpreter do the same call and
 * diffs registers, RAM and MMIO writes. */
#include "f3_native.h"
#include "native_bus.h"
#include "bs_native_table.h"
#include "m68k.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static f3_machine_t *G;
static int g_enabled, g_verify;

/* ---------------------------------------------------------------- journal */
typedef struct { uint32_t addr; uint8_t old; } jent_t;
static jent_t *jbuf; static size_t jn, jcap;
static int jactive, jmmio;
static int suppress_mmio;                      /* verify: record native MMIO writes instead of issuing them */
typedef struct { uint32_t addr; uint8_t v; } mw_t;
static mw_t *nmmio; static size_t nmmio_n, nmmio_cap;
static mw_t *imm;   static size_t imm_n,   imm_cap;

static void mw_push(mw_t **b, size_t *n, size_t *cap, uint32_t a, uint8_t v) {
    if (*n == *cap) { *cap = *cap ? *cap * 2 : 256; *b = (mw_t *)realloc(*b, *cap * sizeof **b); }
    (*b)[(*n)++] = (mw_t){a, v};
}
static void jlog(uint32_t a, uint8_t old) {
    if (jn == jcap) { jcap = jcap ? jcap * 2 : 4096; jbuf = (jent_t *)realloc(jbuf, jcap * sizeof *jbuf); }
    jbuf[jn++] = (jent_t){a, old};
}
static void jrollback(void) {
    while (jn) { jent_t e = jbuf[--jn]; uint8_t *p = f3_ram_ptr(G, e.addr); if (p) *p = e.old; }
}

uint8_t bs_nb_rd8(uint32_t a) { return f3_bus_rd8(G, a); }
uint16_t bs_nb_rd16(uint32_t a) { return (uint16_t)(f3_bus_rd8(G, a) << 8 | f3_bus_rd8(G, a + 1)); }
uint32_t bs_nb_rd32(uint32_t a) { return (uint32_t)bs_nb_rd16(a) << 16 | bs_nb_rd16(a + 2); }
void bs_nb_wr8(uint32_t a, uint8_t v) {
    a &= 0xFFFFFF;
    if (a < 0x200000) return;                                   /* ROM */
    uint8_t *p = f3_ram_ptr(G, a);
    if (p) { if (jactive) jlog(a, *p); *p = v; return; }
    if (jactive) jmmio++;
    if (suppress_mmio) { mw_push(&nmmio, &nmmio_n, &nmmio_cap, a, v); return; }
    f3_bus_wr8(G, a, v);
}
void bs_nb_wr16(uint32_t a, uint16_t v) { bs_nb_wr8(a, (uint8_t)(v >> 8)); bs_nb_wr8(a + 1, (uint8_t)v); }
void bs_nb_wr32(uint32_t a, uint32_t v) { bs_nb_wr16(a, (uint16_t)(v >> 16)); bs_nb_wr16(a + 2, (uint16_t)v); }
uint8_t *bs_nb_ptr(uint32_t a) { static uint8_t scratch[8]; uint8_t *p = f3_ram_ptr(G, a); return p ? p : scratch; }
void bs_nb_eeprom_advance(uint32_t ns) { if (!suppress_mmio) bs_eeprom_advance(&G->eeprom, ns); }

/* ---------------------------------------------------------------- tables, stats */
#define IDX_SIZE 0x100000
static uint16_t *hook_idx;                    /* (PC >> 1) -> table index + 1 */
static uint8_t *hook_bits;                    /* 1 bit per (PC >> 1): is there a hook? 128 KB, stays in cache (hook_idx is 2 MB) */
typedef struct {
    unsigned long long calls, bail, mmio_dirty, verified, mism;
    unsigned long long cycles;               /* verify: interpreter cycles spent in verified calls */
    unsigned long long seen;                 /* verify: every entry call, to sample hot routines */
    int avg_cycles;                          /* loaded profile: cycles charged per native call */
    int dirty;                               /* loaded/verified: not hooked */
    unsigned long long charged;              /* cycles replaced by native calls */
    int mmio_diff;                           /* verify: mismatch involved MMIO writes only */
    int disabled;
} estat_t;
static estat_t *est;
static f3_native_stats_t gst;
/* The kernel idle loop would spend every spare cycle of a frame; no bublbob2 entry is excluded yet.
   A profile generated with --native-verify can add addresses here. */
static int idle_entry(uint32_t a) { (void)a; return 0; }
static const void *g_fm;

static uint32_t *only_list, *skip_list; static unsigned n_only, n_skip;
void f3_native_set_filter(const uint32_t *only, unsigned no, const uint32_t *skip, unsigned ns) {
    free(only_list); free(skip_list);
    only_list = no ? (uint32_t *)memcpy(malloc(no * 4), only, no * 4) : NULL; n_only = no;
    skip_list = ns ? (uint32_t *)memcpy(malloc(ns * 4), skip, ns * 4) : NULL; n_skip = ns;
}
static int allowed(uint32_t a) {
    for (unsigned i = 0; i < n_skip; i++) if (skip_list[i] == a) return 0;
    if (!n_only) return 1;
    for (unsigned i = 0; i < n_only; i++) if (only_list[i] == a) return 1;
    return 0;
}

/* ---------------------------------------------------------------- registers */
static void load_regs(f3regs_t *r) {
    for (int i = 0; i < 8; i++) {
        r->d[i] = m68k_get_reg(NULL, (m68k_register_t)(M68K_REG_D0 + i));
        r->a[i] = m68k_get_reg(NULL, (m68k_register_t)(M68K_REG_A0 + i));
    }
    r->pc = m68k_get_reg(NULL, M68K_REG_PC);
    r->sr = (uint16_t)m68k_get_reg(NULL, M68K_REG_SR);
}
/* Where the CPU continues after a native call. A translation that models the ROM's own control transfer (its
   rts, or a scheduler resuming another task) leaves r->pc past the entry address; one that models only the
   body leaves it untouched and the return address on the stack decides. */
static uint32_t call_target(const bs_native_entry_t *e, const f3regs_t *r, uint32_t sp0) {
    return r->pc != e->addr ? r->pc : bs_nb_rd32(sp0);
}

/* Interrupt mask, S and trace bits come from the routine; the condition codes stay as the CPU has them. The
   translations do not always reproduce a routine's final CCR (verify: 0x2700 vs 0x2704 on a plain call), but
   the mask is what the machine depends on: dropping it left the game with interrupts disabled after boot. */
static void store_regs(const f3regs_t *r, uint32_t pc) {
    for (int i = 0; i < 8; i++) {
        m68k_set_reg((m68k_register_t)(M68K_REG_D0 + i), r->d[i]);
        m68k_set_reg((m68k_register_t)(M68K_REG_A0 + i), r->a[i]);
    }
    uint32_t sr = (uint32_t)m68k_get_reg(NULL, M68K_REG_SR);
    m68k_set_reg(M68K_REG_SR, (sr & 0x001Fu) | (r->sr & 0xFFE0u));
    m68k_set_reg(M68K_REG_PC, pc);
}

/* ---------------------------------------------------------------- verify */
typedef struct {
    int active;
    const bs_native_entry_t *e; unsigned ei;
    uint32_t sp0, expect_pc;
    f3regs_t pre, post;
    long long cycles0;
    unsigned long long steps;
    uint8_t *post_ram;                        /* RAM image after the native run */
    size_t nmm;                               /* native MMIO writes recorded */
} vstate_t;
static vstate_t V;
#define RAM_TOTAL (0x20000 + 0x8000 + 0x10000 + 0xC000 + 0x2000 + 0x2000 + 0x10000 + 0x10000)
static uint8_t *pre_ram;

static void ram_pack(uint8_t *dst) {
    size_t o = 0;
    #define CP(arr) memcpy(dst + o, arr, sizeof(arr)), o += sizeof(arr)
    CP(G->wram); CP(G->pal); CP(G->spr); CP(G->pf); CP(G->text); CP(G->chr); CP(G->line); CP(G->pivot);
    #undef CP
}
static void ram_unpack(const uint8_t *src) {
    size_t o = 0;
    #define CP(arr) memcpy(arr, src + o, sizeof(arr)), o += sizeof(arr)
    CP(G->wram); CP(G->pal); CP(G->spr); CP(G->pf); CP(G->text); CP(G->chr); CP(G->line); CP(G->pivot);
    #undef CP
}
static const char *ram_region(size_t off, uint32_t *base_out, size_t *start_out) {
    static const struct { const char *n; size_t sz; uint32_t base; } R[] = {
        {"wram", 0x20000, 0x400000}, {"pal", 0x8000, 0x440000}, {"spr", 0x10000, 0x600000}, {"pf", 0xC000, 0x610000},
        {"text", 0x2000, 0x61C000}, {"chr", 0x2000, 0x61E000}, {"line", 0x10000, 0x620000}, {"pivot", 0x10000, 0x630000}};
    size_t o = 0;
    for (unsigned i = 0; i < 8; i++) { if (off < o + R[i].sz) { *base_out = R[i].base; *start_out = o; return R[i].n; } o += R[i].sz; }
    *base_out = 0; *start_out = 0; return "?";
}

static void imm_hook(uint32_t a, uint8_t v) { mw_push(&imm, &imm_n, &imm_cap, a, v); }

static void verify_finish(void) {
    f3regs_t now; load_regs(&now);
    estat_t *st = &est[V.ei];
    const bs_native_entry_t *e = V.e;
    int bad = 0;
    char msg[2048]; size_t ml = 0;
    #define LOGF(...) do { if (ml < sizeof msg - 200) ml += (size_t)snprintf(msg + ml, sizeof msg - ml, __VA_ARGS__); } while (0)
    for (int i = 0; i < 18; i++) {
        uint32_t mask = e->check_mask[i];
        if (!mask) continue;
        uint32_t a, b;
        if (i < 8) { a = now.d[i]; b = V.post.d[i]; }
        else if (i < 16) { a = now.a[i - 8]; b = V.post.a[i - 8]; }
        else if (i == 16) { a = now.pc; b = V.post.pc; }
        else { a = now.sr; b = V.post.sr; }
        if (i == 15) { a = now.a[7]; b = V.post.a[7]; }
        if ((a ^ b) & mask) { bad = 1; LOGF(" %s%d interp=%08x native=%08x;", i < 8 ? "D" : i < 15 ? "A" : "R", i < 8 ? i : i < 15 ? i - 8 : i, a, b); }
    }
    /* SP/PC for plain functions are always checked */
    if (e->kind == BS_KIND_FN && (now.a[7] != V.post.a[7])) { bad = 1; LOGF(" SP interp=%08x native=%08x;", now.a[7], V.post.a[7]); }
    /* RAM */
    uint8_t *cur = (uint8_t *)malloc(RAM_TOTAL);
    ram_pack(cur);
    unsigned nbad = 0;
    for (size_t i = 0; i < RAM_TOTAL; i++) {
        if (cur[i] == V.post_ram[i]) continue;
        uint32_t base; size_t start; const char *rn = ram_region(i, &base, &start);
        uint32_t addr = base + (uint32_t)(i - start);
        if (addr >= V.sp0 - 0x100 && addr < V.sp0 + 8) continue;         /* the callee's own stack frames */
        bad = 1;
        if (nbad++ < 6) LOGF(" %s[%06x] interp=%02x native=%02x;", rn, addr, cur[i], V.post_ram[i]);
    }
    if (nbad > 6) LOGF(" (+%u more bytes)", nbad - 6);
    free(cur);
    /* MMIO writes */
    if (imm_n != nmmio_n) { bad = 1; LOGF(" mmio writes interp=%zu native=%zu;", imm_n, nmmio_n); for (size_t k = 0; k < imm_n && k < 6; k++) LOGF(" i%06x:%02x", imm[k].addr, imm[k].v); LOGF(";"); }
    else for (size_t k = 0; k < imm_n; k++)
        if (imm[k].addr != nmmio[k].addr || imm[k].v != nmmio[k].v) { bad = 1; LOGF(" mmio[%zu] interp=%06x:%02x native=%06x:%02x;", k, imm[k].addr, imm[k].v, nmmio[k].addr, nmmio[k].v); break; }
    st->verified++; gst.verified++;
    st->cycles += (unsigned long long)(f3_cycles_now() - V.cycles0);
    if (bad) {
        if (!nbad && imm_n != nmmio_n) st->mmio_diff++;
        st->mism++; gst.mismatches++;
        if (st->mism <= 3) fprintf(stderr, "VERIFY MISMATCH %06X %s (call %llu, frame %llu):%s\n", e->addr, e->name, st->calls, (unsigned long long)G->frame, msg);
    }
    G->mmio_hook = NULL;
    free(V.post_ram); V.post_ram = NULL;
    V.active = 0;
}

int f3_native_verify_pending(void) { return V.active; }

/* ---------------------------------------------------------------- the hook */
static void bs_hook(unsigned pc) {
    /* The instruction hook is global to Musashi: the Taito EN sound 68000 (about 40 % of all executed instructions) runs through
       it too. Its PCs are unrelated to the main CPU's routines, so it must never look anything up here. */
    if (en_musashi_active()) return;
    if (V.active) {
        if (++V.steps > 4000000ull) { fprintf(stderr, "VERIFY TIMEOUT %06X\n", V.e->addr); G->mmio_hook = NULL; free(V.post_ram); V.post_ram = NULL; V.active = 0; return; }
        uint32_t sp = m68k_get_reg(NULL, M68K_REG_A7);
        int done = V.e->kind == BS_KIND_FN ? (pc == V.expect_pc && sp == V.post.a[7])
                                           : (pc == V.expect_pc);
        if (done) verify_finish();
        return;
    }
    if (pc >= 0x200000) return;
    if (!(hook_bits[pc >> 4] & (1u << ((pc >> 1) & 7)))) return;
    unsigned idx = hook_idx[pc >> 1];
    if (!idx) return;
    const bs_native_entry_t *e = &bs_native_table[idx - 1];
    estat_t *st = &est[idx - 1];
    if (st->disabled || st->dirty) return;

    f3regs_t r; load_regs(&r);
    uint32_t sp0 = r.a[7];
    if (g_verify) {
        /* hot routines: the first 300 calls, then 1 in 256; the rest run in the interpreter untouched */
        if (st->seen++ >= 300 && (st->seen & 255)) return;
        ram_pack(pre_ram);
        jn = 0; jactive = 1; jmmio = 0; nmmio_n = 0; suppress_mmio = 1;
        int rc = e->fn(g_fm, &r);
        suppress_mmio = 0; jactive = 0;
        st->calls++; gst.calls++;
        if (rc != 0) { ram_unpack(pre_ram); st->bail++; gst.bailouts++; return; }       /* nothing to compare */
        V.post_ram = (uint8_t *)malloc(RAM_TOTAL);
        ram_pack(V.post_ram);
        ram_unpack(pre_ram);                                                           /* back to the pre-call state */
        V.active = 1; V.e = e; V.ei = idx - 1; V.sp0 = sp0; V.post = r; V.steps = 0;
        V.expect_pc = call_target(e, &r, sp0);
        V.cycles0 = f3_cycles_now();
        imm_n = 0; G->mmio_hook = imm_hook;
        return;                                                                        /* interpreter does the call */
    }
    /* No measured cost means no cycle charge: the native call would spend zero emulated time and the game's
       timing (VBlank handshakes, EEPROM busy periods, sound board) would drift and eventually stall. Only
       routines with a cost measured by a --native-verify run dispatch natively; the rest stay interpreted. */
    if (!st->avg_cycles) return;
    jn = 0; jactive = 1; jmmio = 0;
    int rc = e->fn(g_fm, &r);
    jactive = 0;
    st->calls++; gst.calls++;
    if (rc != 0) {
        jrollback();
        st->bail++; gst.bailouts++;
        if (jmmio) { st->mmio_dirty++; gst.mmio_dirty_bailouts++; }
        return;                                                                        /* interpreter runs it */
    }
    jn = 0;
    uint32_t newpc = call_target(e, &r, sp0);
    store_regs(&r, newpc);
    if (st->avg_cycles) {
        m68k_modify_timeslice(-st->avg_cycles);
        G->native_charged += st->avg_cycles;
        st->charged += (unsigned long long)st->avg_cycles; gst.native_cycles += (unsigned long long)st->avg_cycles;
        if (idle_entry(e->addr)) gst.idle_cycles += (unsigned long long)st->avg_cycles;
    }
}

void f3_native_enable(f3_machine_t *m, int verify) {
    G = m; g_verify = verify;
    g_fm = bs_native_fm();
    hook_idx = (uint16_t *)calloc(IDX_SIZE, sizeof(uint16_t));
    hook_bits = (uint8_t *)calloc(IDX_SIZE / 8, 1);
    est = (estat_t *)calloc(bs_native_count + 1, sizeof *est);
    if (verify && !pre_ram) pre_ram = (uint8_t *)malloc(RAM_TOTAL);
    gst.hooked = 0;
    for (unsigned i = 0; i < bs_native_count; i++) {
        const bs_native_entry_t *e = &bs_native_table[i];
        if (e->addr >= 0x200000 || !allowed(e->addr)) continue;
        hook_idx[e->addr >> 1] = (uint16_t)(i + 1);
        hook_bits[e->addr >> 4] |= (uint8_t)(1u << ((e->addr >> 1) & 7));
        gst.hooked++;
    }
    m68k_set_instr_hook_callback(bs_hook);
    g_enabled = 1;
}

void f3_native_stats(f3_native_stats_t *out) { *out = gst; }

void f3_native_report(void *file) {
    FILE *f = (FILE *)file;
    fprintf(f, "native: %u hooks, %llu calls, %llu bailouts (%llu after MMIO writes)", gst.hooked, gst.calls, gst.bailouts, gst.mmio_dirty_bailouts);
    if (g_verify) fprintf(f, ", %llu verified, %llu mismatches", gst.verified, gst.mismatches);
    if (G && G->cycles_total) {
        double tot = (double)G->cycles_total, idle = (double)gst.idle_cycles, nat = (double)gst.native_cycles;
        fprintf(f, ", native %.1f%% of all cycles, %.1f%% of non-idle cycles", 100.0 * nat / tot, tot - idle > 0 ? 100.0 * (nat - idle) / (tot - idle) : 0.0);
    }
    fprintf(f, "\n");
    for (unsigned i = 0; i < bs_native_count; i++) {
        const estat_t *s = &est[i];
        if (!s->calls) continue;
        fprintf(f, "  %06X %-40s calls=%llu bail=%llu", bs_native_table[i].addr, bs_native_table[i].name, s->calls, s->bail);
        if (g_verify) fprintf(f, " verified=%llu mism=%llu avg_cycles=%llu", s->verified, s->mism, s->verified ? s->cycles / s->verified : 0);
        fprintf(f, "\n");
    }
}

int f3_native_profile_save(const char *path) {
    FILE *f = fopen(path, "w");
    if (!f) return -1;
    fprintf(f, "# addr\tstatus\tavg_cycles\tverified\tmismatches\tname\n");
    for (unsigned i = 0; i < bs_native_count; i++) {
        const estat_t *s = &est[i];
        if (!s->verified) continue;
        fprintf(f, "%06X\t%s\t%llu\t%llu\t%llu\t%s\n", bs_native_table[i].addr, s->mism ? "dirty" : "clean",
                s->cycles / s->verified, s->verified, s->mism, bs_native_table[i].name);
    }
    fclose(f);
    return 0;
}

static void profile_apply_line(const char *line, uint8_t *listed, unsigned *nlines) {
    unsigned addr; char status[16]; unsigned long long cyc;
    if (line[0] == '#' || sscanf(line, "%x\t%15s\t%llu", &addr, status, &cyc) != 3) return;
    for (unsigned i = 0; i < bs_native_count; i++) if (bs_native_table[i].addr == addr) {
        listed[i] = 1; (*nlines)++;
        if (!strcmp(status, "dirty")) est[i].dirty = 1;
        else est[i].avg_cycles = (int)cyc;
    }
}
static void profile_finish(uint8_t *listed, unsigned nlines) {
    /* A profile means "only what was verified clean": everything else stays in the interpreter. Without one
       the table's own entries (evidenced call sites) are used, which is what 0.0.1 ships. */
    if (nlines) for (unsigned i = 0; i < bs_native_count; i++) if (!listed[i]) est[i].dirty = 1;
    free(listed);
}

void bs_native_allow_unprofiled(void) {
    if (!est) return;
    for (unsigned i = 0; i < bs_native_count; i++) est[i].dirty = 0;
}

int f3_native_profile_load(const char *path) {
    FILE *f = fopen(path, "r");
    if (!f) return -1;
    char line[512]; unsigned nlines = 0;
    uint8_t *listed = (uint8_t *)calloc(bs_native_count + 1, 1);
    while (fgets(line, sizeof line, f)) profile_apply_line(line, listed, &nlines);
    fclose(f);
    profile_finish(listed, nlines);
    return 0;
}

int f3_native_profile_load_string(const char *text) {
    char line[512]; unsigned nlines = 0;
    uint8_t *listed = (uint8_t *)calloc(bs_native_count + 1, 1);
    while (*text) {
        size_t n = strcspn(text, "\n"); if (n >= sizeof line) n = sizeof line - 1;
        memcpy(line, text, n); line[n] = 0;
        profile_apply_line(line, listed, &nlines);
        text += strcspn(text, "\n"); if (*text) text++;
    }
    profile_finish(listed, nlines);
    return (int)nlines;
}
