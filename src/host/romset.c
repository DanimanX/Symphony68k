#include "romset.h"
#include "miniz.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef enum { L_STRAIGHT, L_BYTE16, L_BYTE32, L_WORD32 } load_t;
typedef enum { R_MAIN, R_SPR, R_SPRHI, R_TILE, R_TILEHI, R_AUDIO, R_ENS } region_t;

typedef struct {
    uint32_t crc;
    const char *name;     /* MAME name, for messages only */
    region_t region;
    load_t load;
    size_t offset;        /* ROM_LOAD offset inside the region */
    size_t size;
} rom_t;

/* ROM_START( bublbob2 ) in MAME's taito_f3.cpp: Bubble Bobble II (Ver 2.6O 1994/12/16). */
static const rom_t ROMS[] = {
    {0x2a2b771a, "d90-21.ic20", R_MAIN,   L_BYTE32, 0x000000, 0x040000},
    {0xf01f63b6, "d90-20.ic19", R_MAIN,   L_BYTE32, 0x000001, 0x040000},
    {0x86eef19a, "d90-19.ic18", R_MAIN,   L_BYTE32, 0x000002, 0x040000},
    {0xf5b8cdce, "d90-18.ic17", R_MAIN,   L_BYTE32, 0x000003, 0x040000},
    {0x6fa894a1, "d90-03",      R_SPR,    L_BYTE16, 0x000000, 0x100000},
    {0x5ab04ca2, "d90-02",      R_SPR,    L_BYTE16, 0x000001, 0x100000},
    {0x8aedb9e5, "d90-01",      R_SPRHI,  L_STRAIGHT, 0x000000, 0x100000},
    {0x25a4fb2c, "d90-08",      R_TILE,   L_WORD32, 0x000000, 0x100000},
    {0xb436b42d, "d90-07",      R_TILE,   L_WORD32, 0x000002, 0x100000},
    {0x166a72b8, "d90-06",      R_TILEHI, L_STRAIGHT, 0x000000, 0x100000},
    {0x6762bd90, "d90-13.ic32", R_AUDIO,  L_BYTE16, 0x100000, 0x040000},
    {0x8e33357e, "d90-14.ic33", R_AUDIO,  L_BYTE16, 0x100001, 0x040000},
    {0xfeee5fda, "d90-04",      R_ENS,    L_BYTE16, 0x000000, 0x200000},
    {0xc192331f, "d90-05",      R_ENS,    L_BYTE16, 0x400000, 0x200000},
};
#define NROMS (sizeof ROMS / sizeof ROMS[0])

static uint8_t **region_ptr(bs_romset_t *rs, region_t r, size_t **sz) {
    switch (r) {
    case R_MAIN:   *sz = &rs->maincpu_size;    return &rs->maincpu;
    case R_SPR:    *sz = &rs->sprites_size;    return &rs->sprites;
    case R_SPRHI:  *sz = &rs->sprites_hi_size; return &rs->sprites_hi;
    case R_TILE:   *sz = &rs->tilemap_size;    return &rs->tilemap;
    case R_TILEHI: *sz = &rs->tilemap_hi_size; return &rs->tilemap_hi;
    case R_AUDIO:  *sz = &rs->audiocpu_size;   return &rs->audiocpu;
    default:       *sz = &rs->ensoniq_size;    return &rs->ensoniq;
    }
}

static void place(uint8_t *dst, const rom_t *r, const uint8_t *src) {
    switch (r->load) {
    case L_STRAIGHT:
        memcpy(dst + r->offset, src, r->size);
        break;
    case L_BYTE16:
        for (size_t i = 0; i < r->size; i++) dst[r->offset + 2 * i] = src[i];
        break;
    case L_BYTE32:
        for (size_t i = 0; i < r->size; i++) dst[r->offset + 4 * i] = src[i];
        break;
    case L_WORD32:
        for (size_t i = 0; i < r->size / 2; i++) {
            dst[r->offset + 4 * i]     = src[2 * i];
            dst[r->offset + 4 * i + 1] = src[2 * i + 1];
        }
        break;
    }
}

static void set_err(char *err, size_t n, const char *fmt, const char *a, unsigned b) {
    if (err && n) snprintf(err, n, fmt, a, b);
}

int bs_romset_load(bs_romset_t *rs, const char *zip_path, char *err, size_t err_size) {
    static const size_t SIZES[] = {0x200000, 0x200000, 0x100000, 0x200000, 0x100000, 0x180000, 0x800000};
    memset(rs, 0, sizeof *rs);

    mz_zip_archive zip;
    memset(&zip, 0, sizeof zip);
    if (!mz_zip_reader_init_file(&zip, zip_path, 0)) {
        set_err(err, err_size, "cannot open zip '%s' (miniz %u)", zip_path, 0);
        return -1;
    }
    for (size_t i = 0; i < sizeof SIZES / sizeof SIZES[0]; i++) {
        size_t *sz;
        uint8_t **p = region_ptr(rs, (region_t)i, &sz);
        *p = (uint8_t *)calloc(1, SIZES[i]);
        *sz = SIZES[i];
        if (!*p) { mz_zip_reader_end(&zip); bs_romset_free(rs); return -1; }
    }

    int rc = 0;
    mz_uint nfiles = mz_zip_reader_get_num_files(&zip);
    for (size_t k = 0; k < NROMS && !rc; k++) {
        const rom_t *r = &ROMS[k];
        int found = -1;
        for (mz_uint f = 0; f < nfiles; f++) {
            mz_zip_archive_file_stat st;
            if (mz_zip_reader_file_stat(&zip, f, &st) && !st.m_is_directory &&
                st.m_crc32 == r->crc) { found = (int)f; break; }
        }
        if (found < 0) {
            set_err(err, err_size, "missing ROM %s (CRC %08x)", r->name, r->crc);
            rc = -1; break;
        }
        size_t got = 0;
        uint8_t *buf = (uint8_t *)mz_zip_reader_extract_to_heap(&zip, (mz_uint)found, &got, 0);
        if (!buf || got != r->size) {
            set_err(err, err_size, "bad size or extract failure for %s (%u bytes)", r->name, (unsigned)got);
            free(buf); rc = -1; break;
        }
        size_t *sz;
        uint8_t **dst = region_ptr(rs, r->region, &sz);
        place(*dst, r, buf);
        free(buf);
    }
    mz_zip_reader_end(&zip);
    if (rc) bs_romset_free(rs);
    return rc;
}

void bs_romset_free(bs_romset_t *rs) {
    free(rs->maincpu); free(rs->sprites); free(rs->sprites_hi); free(rs->tilemap);
    free(rs->tilemap_hi); free(rs->audiocpu); free(rs->ensoniq);
    memset(rs, 0, sizeof *rs);
}
