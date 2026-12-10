/* romcheck: loads a bublbob2 zip and prints the main CPU reset vectors (SP, PC). */
#include "romset.h"
#include <stdio.h>
int main(int argc, char **argv) {
    bs_romset_t rs; char err[256];
    if (argc < 2) { fprintf(stderr, "usage: romcheck bublbob2.zip\n"); return 2; }
    if (bs_romset_load(&rs, argv[1], err, sizeof err)) { fprintf(stderr, "error: %s\n", err); return 1; }
    const uint8_t *m = rs.maincpu;
    printf("maincpu: SP=%02x%02x%02x%02x PC=%02x%02x%02x%02x\n", m[0],m[1],m[2],m[3], m[4],m[5],m[6],m[7]);
    bs_romset_free(&rs);
    return 0;
}
