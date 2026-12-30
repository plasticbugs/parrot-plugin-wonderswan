// SPDX-License-Identifier: MIT
// Copyright (c) 2026 the Parrot Cart contributors
//
// wsvid.c: the WonderSwan's picture, a line at a time: the background
// colour, the two scrolling screens (the second with a window), and 128
// sprites, from the internal RAM and the ports as they are at that line. So
// what a game changes between lines (scroll, windows, palettes) shows.
//
// A line is made as 224 palette places (palette << 4 | colour), and then
// each place is looked up as one of the console's 15 colours.
#include "ws.h"

#include <string.h>

#include "wscolor.h"

#define P ws.port

static uint32_t SPREAD[256];        // two bit planes' nibbles as 4 pixels, a byte each, the leftmost first
static uint8_t pal15[256] __attribute__((aligned(4)));          // each palette place's console colour
static uint32_t pal_seen[128];      // the palettes pal15 was made from
static uint8_t pal_mode;

#define BUF_X 16                    // room for a tile that starts left of the line
static uint32_t line32[(BUF_X + WS_W + 16) / 4], under32[(BUF_X + WS_W + 16) / 4];
static uint32_t opaque32[(BUF_X + WS_W + 16) / 4];  // 0xFF where screen 2 covers

void ws_vid_init(void) {
    for (uint32_t i = 0; i < 256; i++) {
        uint8_t b[4];
        for (int k = 0; k < 4; k++) b[k] = (uint8_t)((i >> (3 - k) & 1) | (i >> (7 - k) & 1) << 1);
        memcpy(&SPREAD[i], b, 4);
    }
    pal_mode = 0xFF;
}

static uint32_t shade_of(uint32_t n) { return P[0x1C + (n >> 1 & 3)] >> (n & 1 ? 4 : 0) & 15; }

static void __attribute__((noinline)) WS_HOT palettes(void) {
    if (P[0x60] & 0x80) {
        if (!ws.pal_new && pal_mode == 1) return;
        ws.pal_new = 0;
        const uint32_t *now = (const uint32_t *)(const void *)(ws.iram + 0xFE00);
        uint32_t *seen = pal_seen;
        const bool all = pal_mode != 1;
        for (uint32_t i = 0; i < 256; i += 2, now++, seen++) {
            const uint32_t v = *now;
            if (v == *seen && !all) continue;
            *seen = v;
            pal15[i] = ws_color15[v & 0xFFF];
            pal15[i + 1] = ws_color15[v >> 16 & 0xFFF];
        }
        pal_mode = 1;
    } else {
        for (uint32_t p = 0; p < 16; p++) {
            const uint32_t v = P[0x20 + 2 * p] | (uint32_t)P[0x21 + 2 * p] << 8;
            for (uint32_t k = 0; k < 4; k++) pal15[p << 4 | k] = ws_shade15[shade_of(v >> (4 * k) & 7)];
        }
        pal_mode = 0;
    }
}

// each byte's bits the other way round
static inline uint32_t mirror(uint32_t v) {
#if defined(__arm__)
    __asm__("rbit %0, %0" : "+r"(v));
    return __builtin_bswap32(v);
#else
    v = (v >> 1 & 0x55555555u) | (v & 0x55555555u) << 1;
    v = (v >> 2 & 0x33333333u) | (v & 0x33333333u) << 2;
    return (v >> 4 & 0x0F0F0F0Fu) | (v & 0x0F0F0F0Fu) << 4;
#endif
}

// a tile's row as 8 pixels of 0-15 (0-3), into px[0] and px[1]
static inline void tile_row(uint32_t mode, uint32_t tile, uint32_t row, uint32_t flip, uint32_t *a, uint32_t *b) {
    uint32_t lo, hi;
    if (mode & 2) {                                     // 4 bits a pixel
        const uint8_t *q = ws.iram + ((0x4000 + (tile << 5) + (row << 2)) & 0xFFFF);
        if (mode & 1) {                                 // two pixels a byte
            const uint32_t w = *(const uint32_t *)(const void *)q;
            uint32_t a4 = w & 0xFFFF, b4 = w >> 16;
            a4 = (a4 | a4 << 8) & 0x00FF00FF;
            b4 = (b4 | b4 << 8) & 0x00FF00FF;
            lo = (a4 >> 4 & 0x000F000F) | (a4 & 0x000F000F) << 8;
            hi = (b4 >> 4 & 0x000F000F) | (b4 & 0x000F000F) << 8;
            if (flip) {
                const uint32_t t = __builtin_bswap32(lo);
                lo = __builtin_bswap32(hi);
                hi = t;
            }
        } else {
            uint32_t w = *(const uint32_t *)(const void *)q;    // the four planes
            if (flip) w = mirror(w);
            uint32_t l = w >> 4 & 0x0F0F0F0Fu, r = w & 0x0F0F0F0Fu;
            l |= l >> 4;                                // (planes 0 and 1 in byte 0, 2 and 3 in byte 2)
            r |= r >> 4;
            lo = SPREAD[l & 255] | SPREAD[l >> 16 & 255] << 2;
            hi = SPREAD[r & 255] | SPREAD[r >> 16 & 255] << 2;
        }
    } else {
        const uint8_t *q = ws.iram + 0x2000 + (tile << 4) + (row << 1);
        if (mode & 1) {
            uint8_t b8[8];
            for (int i = 0; i < 8; i++) b8[i] = q[i >> 2] >> (6 - 2 * (i & 3)) & 3;
            memcpy(&lo, b8, 4);
            memcpy(&hi, b8 + 4, 4);
            if (flip) {
                const uint32_t t = __builtin_bswap32(lo);
                lo = __builtin_bswap32(hi);
                hi = t;
            }
        } else {
            uint32_t w = q[0] | (uint32_t)q[1] << 8;
            if (flip) w = mirror(w);
            lo = SPREAD[(w >> 4 & 15) | (w >> 8 & 0xF0)];
            hi = SPREAD[(w & 15) | (w >> 4 & 0xF0)];
        }
    }
    *a = lo;
    *b = hi;
}

// 0xFF in each byte of v (0-15) that isn't 0
static inline uint32_t solid(uint32_t v) {
    const uint32_t m = (v + 0x7F7F7F7Fu) >> 7 & 0x01010101u;
    return (m << 8) - m;
}

typedef uint32_t __attribute__((aligned(1), may_alias)) u32u;
static inline void put(uint8_t *at, uint32_t v, uint32_t m, uint32_t pal) {
    if (!m) return;
    u32u *const d = (u32u *)(void *)at;
    *d = (*d & ~m) | ((v | pal) & m);
}

// v (0-15 a byte) with its palette over what's at `at`, where v isn't 0
static inline void over(uint8_t *at, uint32_t v, uint32_t pal) {
#if defined(__arm__)
    u32u *const d = (u32u *)(void *)at;
    uint32_t t = *d, x;
    __asm__("uadd8 %1, %2, %4\n\tsel %0, %3, %0" : "+r"(t), "=&r"(x) : "r"(v), "r"(v | pal), "r"(~0u) : "cc");
    *d = t;
#else
    put(at, v, solid(v), pal);
#endif
}

// one of the two screens: mark, where it covers
static inline __attribute__((always_inline)) void screen_in(uint32_t mode, uint32_t map, uint32_t sx, uint32_t sy, uint8_t *line, uint8_t *mark) {
    const uint8_t *const row = ws.iram + map + ((sy >> 3) << 6);
    uint32_t col = sx >> 3;
    const uint32_t fine = sy & 7, banks = P[0x60] & 0x80;
    uint8_t *d = line - (sx & 7);
    uint32_t last = ~0u, lo = 0, hi = 0;
    for (; d < line + WS_W; d += 8, col++) {
        const uint32_t e = *(const uint16_t *)(const void *)(row + ((col & 31) << 1));
        const uint32_t pal = (e >> 9 & 15) * 0x10101010u;
        uint32_t tile = e & 0x1FF;
        if (banks && e & 0x2000) tile += 512;
        const uint32_t key = e & 0xE1FF;
        if (key != last) {
            tile_row(mode, tile, e & 0x8000 ? 7 - fine : fine, e & 0x4000, &lo, &hi);
            last = key;
        }
        if (!(mode & 2) && !(e & 0x0800)) {             // 2 bits a pixel, palettes 0-3 and 8-11: colour 0 is a colour
            ((u32u *)(void *)d)[0] = lo | pal;
            ((u32u *)(void *)d)[1] = hi | pal;
            if (mark) ((u32u *)(void *)(mark + (d - line)))[0] = ((u32u *)(void *)(mark + (d - line)))[1] = ~0u;
        } else {
            if (!(lo | hi)) {
                if (mark) ((u32u *)(void *)(mark + (d - line)))[0] = ((u32u *)(void *)(mark + (d - line)))[1] = 0;
                continue;
            }
            over(d, lo, pal);
            over(d + 4, hi, pal);
            if (mark) ((u32u *)(void *)(mark + (d - line)))[0] = solid(lo), ((u32u *)(void *)(mark + (d - line)))[1] = solid(hi);
        }
    }
}

static void __attribute__((noinline)) WS_HOT screen_planar(uint32_t map, uint32_t sx, uint32_t sy, uint8_t *line, uint8_t *mark) {
    screen_in(2, map, sx, sy, line, mark);
}
static void __attribute__((noinline)) WS_HOT screen_packed(uint32_t map, uint32_t sx, uint32_t sy, uint8_t *line, uint8_t *mark) {
    screen_in(3, map, sx, sy, line, mark);
}
static void __attribute__((noinline)) WS_HOT screen_2bit(uint32_t mode, uint32_t map, uint32_t sx, uint32_t sy, uint8_t *line, uint8_t *mark) {
    screen_in(mode & 1, map, sx, sy, line, mark);
}
static void WS_HOT screen(uint32_t mode, uint32_t map, uint32_t sx, uint32_t sy, uint8_t *line, uint8_t *mark) {
    if (mode == 2) screen_planar(map, sx, sy, line, mark);
    else if (mode == 3) screen_packed(map, sx, sy, line, mark);
    else screen_2bit(mode, map, sx, sy, line, mark);
}

static uint32_t spr_on[WS_H][4];    // the sprites on each line, a bit each, the first the highest
static uint8_t spr_any[WS_H];

// the frame's latched sprites, by line
static void WS_HOT sprites_sort(void) {
    memset(spr_on, 0, sizeof spr_on);
    memset(spr_any, 0, sizeof spr_any);
    for (uint32_t i = 0; i < ws.spr_n; i++) {
        const uint32_t bit = 0x80000000u >> (i & 31);
        uint32_t y = ws.spr[4 * i + 2];
        for (uint32_t k = 8; k; k--, y = (y + 1) & 0xFF)
            if (y < WS_H) spr_on[y][i >> 5] |= bit, spr_any[y] = 1;
    }
}

static void __attribute__((noinline)) WS_HOT sprites(uint32_t y, uint32_t mode, uint8_t *line, const uint8_t *cover) {
    // the ones on this line, the first 32 of them; then drawn the last first
    uint8_t on[32];
    uint32_t n = 0, low_any = 0;
    for (uint32_t w = 0; w < 4 && n < 32; w++)
        for (uint32_t m = spr_on[y][w]; m && n < 32;) {
            const uint32_t b = (uint32_t)__builtin_clz(m);
            m &= ~(0x80000000u >> b);
            const uint32_t i = w * 32 + b;
            low_any |= ~(uint32_t)ws.spr[4 * i + 1] & 0x20;
            on[n++] = (uint8_t)i;
        }
    if (!low_any) cover = NULL;
    const bool straight = !cover;                       // nothing of screen 2 over any: straight onto the line
    const uint32_t wins = P[0x00] & 0x08;
    const uint32_t wx1 = P[0x0C], wy1 = P[0x0D], wx2 = P[0x0E], wy2 = P[0x0F];
    const bool in_y = y >= wy1 && y <= wy2;
    // A sprite under screen 2 still hides the sprites after it, so the
    // sprites meet each other first, then the screens.
    static uint32_t spr32[(BUF_X + 256 + 16) / 4], low32[(BUF_X + 256 + 16) / 4];
    uint8_t *const sp = straight ? line : (uint8_t *)spr32 + BUF_X, *const low = (uint8_t *)low32 + BUF_X;
    if (!straight) memset(spr32, 0, sizeof spr32);
    bool any_low = false;
    for (uint32_t k = n; k-- > 0;) {
        const uint8_t *const s = ws.spr + 4 * on[k];
        const uint32_t e = s[0] | (uint32_t)s[1] << 8;
        uint32_t lo, hi, x = s[3];
        const uint32_t row = (uint8_t)(y - s[2]);
        tile_row(mode, e & 0x1FF, e & 0x8000 ? 7 - row : row, e & 0x4000, &lo, &hi);
        const uint32_t pal = (8 + (e >> 9 & 7)) * 0x10101010u;
        int32_t at = (int32_t)x;
        if (at > 248) at -= 256;
        else if (at >= WS_W) continue;
        if (straight && mode & 2 && !wins) {
            if (lo) over(sp + at, lo, pal);
            if (hi) over(sp + at + 4, hi, pal);
            continue;
        }
        uint32_t ml = solid(lo), mh = solid(hi);
        if (!(mode & 2) && !(e & 0x0800)) ml = mh = ~0u;
        if (wins) {                                     // e bit 12: shown outside the window, else inside
            uint8_t m8[8];
            memcpy(m8, &ml, 4);
            memcpy(m8 + 4, &mh, 4);
            for (int32_t i = 0; i < 8; i++) {
                const uint32_t px = (uint32_t)(at + i) & 0xFF;
                const bool in = in_y && px >= wx1 && px <= wx2;
                if (in == ((e & 0x1000) != 0)) m8[i] = 0;
            }
            memcpy(&ml, m8, 4);
            memcpy(&mh, m8 + 4, 4);
        }
        put(sp + at, lo, ml, pal);
        put(sp + at + 4, hi, mh, pal);
        if (cover) {
            if (!any_low) {
                memset(low32, 0, sizeof low32);
                any_low = true;
            }
            const uint32_t under = e & 0x2000 ? 0 : ~0u;
            put(low + at, under, ml, 0);
            put(low + at + 4, under, mh, 0);
        }
    }
    if (straight) return;
    const uint32_t *q = (const uint32_t *)(const void *)sp, *l = (const uint32_t *)(const void *)low;
    const uint32_t *cv = (const uint32_t *)(const void *)cover;
    uint32_t *d = (uint32_t *)(void *)line;
    for (uint32_t i = 0; i < WS_W / 4; i++) {
        const uint32_t v = q[i];
        if (!v) continue;
        uint32_t m = v >> 7 & 0x01010101u;              // (a sprite's palettes are 8-15: bit 7)
        m = (m << 8) - m;
        if (any_low) m &= ~(l[i] & cv[i]);
        d[i] = (d[i] & ~m) | (v & m);
    }
}

void ws_vid_frame(void) {
    pal_mode = 0xFF;
    sprites_sort();
}

void WS_HOT ws_draw_line(int yy, uint8_t *out) {
    const uint32_t y = (uint32_t)yy;
    if (!(P[0x14] & 1)) {                               // the LCD is off
        memset(out, P[0x60] & 0x80 ? 1 : 15, WS_W);
        return;
    }
    palettes();
    const bool color = P[0x60] & 0x80;
    const uint32_t mode = color ? P[0x60] >> 5 & 3 : 0, disp = P[0x00];
    uint8_t *const line = (uint8_t *)line32 + BUF_X, *const cover = (uint8_t *)opaque32 + BUF_X;
    uint32_t back = P[0x01];
    if (!color) back = 0;
    memset(line32, (int)back, sizeof line32);
    if (!color) pal15[0xF0 | 15] = ws_shade15[shade_of(P[0x01] & 7)], memset(line32, 0xFF, sizeof line32);
    const uint32_t bases = P[0x07];
    if (disp & 1) screen(mode, (bases & (color ? 15u : 7u)) << 11, P[0x10], (y + P[0x11]) & 0xFF, line, NULL);
    // is anything of screen 2 over a sprite?
    const bool spr = disp & 4 && spr_any[y];
    bool covers = false;
    if (disp & 2) {
        const uint32_t map = (bases >> 4 & (color ? 15u : 7u)) << 11, sx = P[0x12], sy = (y + P[0x13]) & 0xFF;
        uint8_t *const mark = spr ? cover : NULL;
        covers = spr;
        if (disp & 0x20) {                              // its window: bit 4, shown outside it, else inside
            const uint32_t x1 = P[0x08], y1 = P[0x09], x2 = P[0x0A], y2 = P[0x0B];
            const bool out_ = disp & 0x10, in_y = y >= y1 && y <= y2;
            memcpy(under32, line32, sizeof line32);
            screen(mode, map, sx, sy, line, mark);
            const uint8_t *const under = (const uint8_t *)under32 + BUF_X;
            // the columns [a, b) of the window on this line
            uint32_t a = in_y ? x1 : 0, b = in_y ? x2 + 1 : 0;
            if (a > WS_W) a = WS_W;
            if (b > WS_W) b = WS_W;
            if (b < a) b = a;
            if (out_) {
                memcpy(line + a, under + a, b - a);
                if (mark) memset(cover + a, 0, b - a);
            } else {
                memcpy(line, under, a);
                memcpy(line + b, under + b, WS_W - b);
                if (mark) memset(cover, 0, a), memset(cover + b, 0, WS_W - b);
            }
        } else {
            screen(mode, map, sx, sy, line, mark);
        }
    }
    if (spr) sprites(y, mode, line, covers ? cover : NULL);
    const uint32_t *from = (const uint32_t *)(const void *)line;
    uint32_t *to = (uint32_t *)(void *)out;             // (out is on a word)
    for (uint32_t i = WS_W / 4; i; i--) {
        const uint32_t v = *from++;
        *to++ = pal15[v & 255] | (uint32_t)pal15[v >> 8 & 255] << 8 | (uint32_t)pal15[v >> 16 & 255] << 16 | (uint32_t)pal15[v >> 24] << 24;
    }
    if (color) return;
    // black and white: the shades between are two colors by turns
    static const uint8_t MIX[2][4] = {{0, 1, 15, 14}, {0, 1, 14, 1}};
    for (uint32_t i = 0; i < WS_W; i++)
        if (out[i] < 4) out[i] = MIX[(i ^ y) & 1][out[i]];
}

// The palette places themselves, for the tests: call after ws_draw_line()
const uint8_t *ws_vid_places(void) { return (const uint8_t *)line32 + BUF_X; }
