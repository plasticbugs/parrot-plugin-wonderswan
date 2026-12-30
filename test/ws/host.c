// SPDX-License-Identifier: MIT
// Copyright (c) 2026 the Parrot Cart contributors
//
// test/ws/host.c: the WonderSwan by itself on a computer, for the compare
// with MAME, the survey of games and the sound (test/README.md). It writes
// no picture or sound of a game anywhere but where it's told to.
//
//   host GAME.wsc [-boot BOOT.rom] [-mono] [-frames N] [-script FILE]
//        [-dump OUT.dump] [-pix OUT.pix -pixevery N] [-places OUT N]
//        [-trace OUT FROM TO] [-wav OUT.wav] [-ppm PREFIX -shots a,b,c]
//        [-mash SEED] [-stats] [-sum]
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../src/ws.h"
#include "../../src/wscolor.h"
#include "../../tools/mame-compare/mame_compare.h"

const uint8_t *ws_vid_places(void);
static uint32_t crc(uint32_t c, const void *q, size_t n) {
    const uint8_t *p = q;
    for (c = ~c; n; n--) {
        c ^= *p++;
        for (int k = 0; k < 8; k++) c = c & 1 ? c >> 1 ^ 0xEDB88320u : c >> 1;
    }
    return ~c;
}
// black and white: a place's shade, 0 the lightest
static uint32_t grey_of(uint8_t place) {
    const uint8_t *const P = ws.port;
    if (!(P[0x14] & 1)) return 0xFFFFFF;
    const uint32_t n = place == 0xFF ? P[0x01] & 7u : P[0x20 + 2 * (place >> 4) + (place >> 1 & 1)] >> (place & 1 ? 4 : 0) & 7u;
    return (15u - (P[0x1C + (n >> 1)] >> (n & 1 ? 4 : 0) & 15u)) * 0x111111u;
}
uint8_t *load(const char *path, long *n) {
    FILE *f = fopen(path, "rb");
    if (!f) { perror(path); exit(2); }
    fseek(f, 0, SEEK_END);
    *n = ftell(f);
    rewind(f);
    uint8_t *p = malloc((size_t)*n + 65536);
    if (fread(p, 1, (size_t)*n, f) != (size_t)*n) exit(2);
    fclose(f);
    return p;
}

#ifndef PIXLATE
#define PIXLATE 0
#endif
static FILE *trace;
static int tracing;
static bool handoff;
static uint64_t cycles_base;
void ws_trace(uint32_t cs, uint32_t ip, const uint8_t *pc, int32_t icount) {
    if (handoff && ((cs << 4) + ip) == 0xFFFF0 && ws.port[0xA0] & 1) {    // what the boot ROM leaves
        handoff = false;
        printf("at line %u frame %u: PSW %04X", ws.line, ws.frames, ws_flags());
        for (int i = 0; i < 8; i++) printf(" %04X", ws.r.w[i]);
        for (int i = 0; i < 4; i++) printf(" %04X", ws.s[i]);
        printf("\nports");
        for (int i = 0; i < 256; i++) if (ws.port[i]) printf(" %02X=%02X", i, ws.port[i]);
        printf("\nRAM");
        for (uint32_t i = 0; i < 0x10000; i++) if (ws.iram[i]) {
            uint32_t j = i;
            while (j < 0x10000 && ws.iram[j]) j++;
            printf("\n%04X:", i);
            for (uint32_t k = i; k < j && k < i + 48; k++) printf(" %02X", ws.iram[k]);
            printf(" (%u)", j - i);
            i = j;
        }
        printf("\n");
    }
    if (!tracing) return;
    fprintf(trace, "%llu %02X%02X%02X%02X %04X %04X %04X %05X: AX=%04X BX=%04X DX=%04X BP=%04X SI=%04X DI=%04X DS=%04X ES=%04X\n",
            (unsigned long long)(cycles_base + (uint64_t)(int64_t)(ws.slice_end - icount)), pc[3], pc[2], pc[1], pc[0], ws_flags(), ws.r.w[CX],
            ws.r.w[SP], ((cs << 4) + ip) & 0xFFFFF, ws.r.w[AX], ws.r.w[BX], ws.r.w[DX], ws.r.w[BP], ws.r.w[SI], ws.r.w[DI], ws.s[DS], ws.s[ES]);
}

static uint32_t rgb_of(uint32_t v) {                    // MAME's: 4 bits to 8 by repeating
    return (v >> 8 & 15) * 0x110000 | (v >> 4 & 15) * 0x1100 | (v & 15) * 0x11;
}
static const uint32_t TMS[16] = {0,        0x000000, 0x21C842, 0x5EDC78, 0x5455ED, 0x7D76FC, 0xD4524D, 0x42EBF5,
                                 0xFC5554, 0xFF7978, 0xD4C154, 0xE6CE80, 0x21B03B, 0xC95BBA, 0xCCCCCC, 0xFFFFFF};

static void ppm(const char *path, const uint32_t *px, int w, int h, int turn) {
    FILE *f = fopen(path, "wb");
    if (!f) { perror(path); exit(2); }
    fprintf(f, "P6\n%d %d\n255\n", turn ? h : w, turn ? w : h);
    if (!turn) for (int i = 0; i < w * h; i++) { fputc((int)(px[i] >> 16), f); fputc((int)(px[i] >> 8 & 255), f); fputc((int)(px[i] & 255), f); }
    else for (int x = w - 1; x >= 0; x--) for (int y = 0; y < h; y++) { uint32_t c = px[y * w + x]; fputc((int)(c >> 16), f); fputc((int)(c >> 8 & 255), f); fputc((int)(c & 255), f); }
    fclose(f);
}

int main(int argc, char **argv) {
    const char *rom = NULL, *boot = NULL, *script = NULL, *dumpf = NULL, *pixf = NULL, *tracef = NULL, *wavf = NULL, *prefix = NULL, *shots = NULL, *statef = NULL;
    uint32_t frames = 600, pixevery = 60, tfrom = 0, tto = 0;
    bool mono = false, stats = false, tms = false, sum = false;
    uint32_t sums[2] = {0, 0};
    int mash = -1;
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
#define ARG(s) (!strcmp(a, s) && i + 1 < argc)
        if (ARG("-boot")) boot = argv[++i];
        else if (ARG("-frames")) frames = (uint32_t)atoi(argv[++i]);
        else if (ARG("-script")) script = argv[++i];
        else if (ARG("-dump")) dumpf = argv[++i];
        else if (ARG("-pix")) pixf = argv[++i];
        else if (ARG("-pixevery")) pixevery = (uint32_t)atoi(argv[++i]);
        else if (ARG("-trace")) { tracef = argv[++i]; tfrom = (uint32_t)atoi(argv[++i]); tto = (uint32_t)atoi(argv[++i]); }
        else if (ARG("-wav")) wavf = argv[++i];
        else if (ARG("-ppm")) prefix = argv[++i];
        else if (ARG("-shots")) shots = argv[++i];
        else if (ARG("-state")) statef = argv[++i];
        else if (ARG("-mash")) mash = atoi(argv[++i]);
        else if (!strcmp(a, "-mono")) mono = true;
        else if (!strcmp(a, "-stats")) stats = true;
        else if (!strcmp(a, "-sum")) sum = true;
        else if (!strcmp(a, "-tms")) tms = true;
        else if (!strcmp(a, "-handoff")) handoff = true;
        else rom = a;
    }
    if (!rom) { fprintf(stderr, "host GAME.wsc ...\n"); return 2; }
    long n;
    uint8_t *r = load(rom, &n);
    static uint8_t top[0x10000];
    uint32_t sram_n, eep_n;
    ws_save_size(r + n - 10, &sram_n, &eep_n);
    if (sram_n < 0x8000) sram_n = 0x8000;
    uint8_t *const sram = calloc(1, sram_n);            // (just its size, so ASan sees a read past it)
    static uint16_t eep[1024];
    memset(eep, 0xFF, sizeof eep);                      // (as a new chip)
    if (!ws_open(r, (uint32_t)n, sram, sram_n, eep, !mono)) { fprintf(stderr, "%s: not a game\n", rom); return 1; }
    if (boot) {
        long bn;
        const uint8_t *b = load(boot, &bn);
        memcpy(top, r + n - 0x10000, 0x10000);
        memcpy(top + 0x10000 - bn, b, (size_t)bn);
        ws.boot = top;
    }
    ws_color_start();
    ws_vid_init();
    ws_reset();
    if (!WS_MAME) ws_unit_defaults();
    ws.rtc_secs = 86400u * 9000;                        // (a day in 2024)
    if (wavf) ws_snd_rate((uint32_t)(3072000.0 / 24000 * 65536));
    FILE *dump = dumpf ? fopen(dumpf, "wb") : NULL, *pix = pixf ? fopen(pixf, "wb") : NULL, *wav = wavf ? fopen(wavf, "wb") : NULL;
    if (tracef) trace = fopen(tracef, "w");
    if (wav) { static const uint8_t z[44]; fwrite(z, 1, 44, wav); }
    mc_script_t s;
    if (mc_script_load(script, &s)) { perror(script); return 2; }
    static uint32_t fb[2][WS_W * WS_H];
    unsigned hx = 0, hy = 0, hb = 0;
    uint32_t f = 0, changes = 0;
    uint64_t lines = 0;
    int cur = 0;
    long wavn = 0;
    uint32_t idle0 = 0;
    while (f < frames) {
        const int y = ws.line;
        if (y == 0) ws_vid_frame();
        cycles_base = lines * WS_LINE_T;
        tracing = trace && f + 1 >= tfrom && f + 1 <= tto;
        ws_line();
        lines++;
        const bool end = ws.line == 0;
        if (y < WS_H) {
            static uint8_t out[WS_W] __attribute__((aligned(4)));
            ws_draw_line(y, out);
            const uint8_t *p = ws_vid_places();
            for (int x = 0; x < WS_W; x++) {
                uint32_t v;
                if (tms) v = TMS[out[x]];
                else if (ws.port[0x60] & 0x80) v = ws.port[0x14] & 1 ? rgb_of(*(uint16_t *)(void *)(ws.iram + 0xFE00 + 2 * p[x])) : 0;
                else v = grey_of(p[x]);
                fb[cur][y * WS_W + x] = v;
            }
        }
        if (sum && y < WS_H) for (int x = 0; x < WS_W; x++) sums[0] = crc(sums[0], &((uint8_t *)&fb[cur][y * WS_W + x])[0], 3);
        if (ws_snd_ready()) {
            int16_t b[64];
            int k = ws_snd_ready();
            if (k > 64) k = 64;
            ws_snd_take(b, k);
            if (wav) fwrite(b, 2, (size_t)k, wav), wavn += k;
            if (sum) sums[1] = crc(sums[1], b, (size_t)k * 2);
        }
        if (!end) continue;
        f++;
        if (pix && f % pixevery == 0) mc_pix(pix, f, WS_W, WS_H, fb[cur ^ PIXLATE]);
        if (shots && prefix) {
            for (const char *q = shots; q && *q; q = strchr(q, ',') ? strchr(q, ',') + 1 : NULL)
                if ((uint32_t)atoi(q) == f) {
                    char path[1024];
                    snprintf(path, sizeof path, "%s-%u.ppm", prefix, f);
                    ppm(path, fb[cur], WS_W, WS_H, ws.vertical);
                }
        }
        changes += memcmp(fb[0], fb[1], sizeof fb[0]) != 0;
        cur ^= 1;
        for (int i = 0; i < s.n; i++)
            if (s.ev[i].frame == f) {
                if (!strcmp(s.ev[i].name, "x")) hx = s.ev[i].value & 15;
                if (!strcmp(s.ev[i].name, "y")) hy = s.ev[i].value & 15;
                if (!strcmp(s.ev[i].name, "buttons")) hb = s.ev[i].value & 14;
            }
        if (mash >= 0 && f > 200) {                     // keys by a rule: Start and A often, the directions now and then
            uint32_t t = (f / 12 + (uint32_t)mash * 7919u) * 2654435761u;
            t = (t ^ t >> 15) * 2246822519u;
            const uint32_t k = t >> 24;
            hb = hx = hy = 0;
            if (f % 12 < 6) {
                if (k < 70) hb = 2;
                else if (k < 170) hb = 4;
                else if (k < 185) hb = 8;
                else if (k < 225) hx = 1u << (k & 3);
                else hy = 1u << (k & 3);
            }
        }
        // (MAME turns both pads with a sideways game's screen)
        const bool turn = WS_MAME && ws.vertical;
        const uint32_t ky = turn ? (hy << 1 | hy >> 3) & 15 : hy, kx = turn ? (hx << 1 | hx >> 3) & 15 : hx;
        ws_keys((uint16_t)(ky | kx << 4 | hb << 8));
        if (dump) {
            mc_begin(dump, "WSWN", f);
            mc_bytes(dump, ws.iram, 0x4000);
            static uint8_t none[0xC000];                // (MAME reads 90 here until the Color's part is on)
            memset(none, 0x90, sizeof none);
            mc_bytes(dump, ws.port[0x60] & 0x80 ? ws.iram + 0x4000 : none, 0xC000);
            const uint16_t rg[14] = {ws.ip, ws.s[CS], ws.s[DS], ws.s[ES], ws.s[SS], ws.r.w[SP], ws.r.w[AX], ws.r.w[BX], ws.r.w[CX],
                                     ws.r.w[DX], ws.r.w[BP], ws.r.w[SI], ws.r.w[DI], (uint16_t)ws_flags()};
            mc_bytes(dump, rg, sizeof rg);
            uint8_t *P = ws.port;
            for (int i = 0; i < 4; i++) mc_u16(dump, 2048u - ((P[0x80 + 2 * i] | P[0x81 + 2 * i] << 8) & 0x7FF));
            for (int i = 0; i < 4; i++) mc_u8(dump, P[0x88 + i] >> 4);
            for (int i = 0; i < 4; i++) mc_u8(dump, P[0x88 + i] & 15);
            for (int i = 0; i < 4; i++) mc_u8(dump, P[0x90] >> i & 1);
            mc_u16(dump, ws_snd_in(0x92) | ws_snd_in(0x93) << 8);
            mc_u8(dump, P[0xB4]);
            mc_u8(dump, P[0xB2]);
            mc_bytes(dump, P, 256);
            const uint64_t cy = lines * WS_LINE_T - (uint64_t)(int64_t)ws.icount;
            mc_bytes(dump, &cy, 8);
        }
    }
    if (statef) {                                       // for bench.c: the machine as it is at the end
        FILE *o = fopen(statef, "wb");
        uint32_t k;
        const void *snd = ws_snd_state(&k);
        fwrite(snd, 1, k, o);
        fwrite(&ws, 1, WS_STATE_1, o);
        fwrite((const uint8_t *)&ws + WS_STATE_2, 1, WS_STATE_N2, o);
        fwrite(sram, 1, 0x8000, o);
        fwrite(eep, 1, sizeof eep, o);
        fclose(o);
        char name[1000];                                // and a cartridge RAM too big for the cart's own RAM
        snprintf(name, sizeof name, "%s.sram", statef);
        if (ws.sram && ws.sram_mask >= 0x8000 && (o = fopen(name, "wb"))) fwrite(sram, 1, ws.sram_mask + 1, o), fclose(o);
    }
    if (dump) fclose(dump);
    if (pix) fclose(pix), mc_pix_rot(pixf, 0, 0, 0);
    if (trace) fclose(trace);
    if (wav) {
        const uint32_t rate = 24000, bytes = (uint32_t)wavn * 2;
        rewind(wav);
        fwrite("RIFF", 1, 4, wav); mc_u32(wav, 36 + bytes); fwrite("WAVEfmt ", 1, 8, wav); mc_u32(wav, 16); mc_u16(wav, 1); mc_u16(wav, 1);
        mc_u32(wav, rate); mc_u32(wav, rate * 2); mc_u16(wav, 2); mc_u16(wav, 16); fwrite("data", 1, 4, wav); mc_u32(wav, bytes);
        fclose(wav);
    }
    if (sum) printf("pictures %08X sound %08X memory %08X\n", sums[0], sums[1], crc(crc(0, ws.iram, sizeof ws.iram), sram, sram_n));
    if (stats) printf("%s: idle %.0f%%\n", rom, 100.0 * (ws.idle - idle0) / ((double)lines * WS_LINE_T));
    if (stats) printf("ports 00=%02X 60=%02X at %04X:%04X halted %d pictures seen %u\n", ws.port[0], ws.port[0x60], ws.s[CS], ws.ip, ws.halted, changes);
    mc_script_free(&s);
    free(sram);
    free(r);
    return 0;
}
