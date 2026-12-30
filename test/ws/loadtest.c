// SPDX-License-Identifier: MIT
// loadtest.c: load.c on real files. loadtest FILE...: size, CRC and result of each
#include <stdio.h>
#include <stdlib.h>
#include "../../src/load.h"
static FILE *f;
static unsigned ticks;
static bool rd(uint32_t k, uint8_t *b) { return !fseek(f, (long)k * 512, SEEK_SET) && fread(b, 1, 512, f) > 0; }
static void tick(uint32_t p) { ticks++; if (p > 1000) abort(); }
int main(int argc, char **argv) {
    uint8_t *m = malloc(8 << 20);
    int bad = 0;
    for (int i = 1; i < argc; i++) {
        if (!(f = fopen(argv[i], "rb"))) return 1;
        fseek(f, 0, SEEK_END);
        const uint32_t n = (uint32_t)ftell(f);
        static uint32_t work[LOAD_WORK / 4];
        load_game_t g;
        const load_result_t r = load_game(argv[i], n, m, 8 << 20, rd, tick, work, &g);
        if (r != LOAD_OK) bad++;
        printf("%d size %u room %u mono %d crc %08X %s\n", r, g.size, g.room, g.mono, g.crc, r == LOAD_OK ? "" : argv[i]);
        fclose(f);
    }
    free(m);
    printf("%d of %d didn't load\n", bad, argc - 1);
    return bad != 0;
}
