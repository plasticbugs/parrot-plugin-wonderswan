// SPDX-License-Identifier: MIT
// Copyright (c) 2026 the Parrot Cart contributors
#include "view.h"

#include <string.h>

#include "scalen/scfit.h"
#include "ws.h"

#define SIDE_X 56                                       // the turned picture's 144 columns: 7 cells in
static struct {
    nescv_t *enc;
    int mode, top, want_top;
    bool ready;                                         // a drawn picture is on its way in
    bool all;                                           // the whole screen goes, borders too
    uint32_t todo;                                      // the screen's bands still to give
    scfit_squeeze_t sq;
} V;
// The picture, 4 bits a pixel to save 16 KB: a word has 8 pixels, the first 4
// in its bytes' low halves and the next 4 in the high ones.
#define ROW (WS_W / 8)
#define LOW 0x0F0F0F0Fu
static uint32_t fb32[ROW * WS_H];
uint64_t view_index;
uint32_t band_buf[BAND_BUF / 4];
static uint32_t row_new[WS_H / 8];                      // not 0: the band of 8 lines changed
static uint32_t col_new[WS_W / 4];                      // not 0: the 4 columns changed
static const uint8_t black[256] __attribute__((aligned(4))) = {
#define B16 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1
    B16, B16, B16, B16, B16, B16, B16, B16, B16, B16, B16, B16, B16, B16, B16, B16};

int view_mode(void) { return V.mode; }

void view_start(nescv_t *enc, int mode) {
    V.enc = enc;
    V.mode = mode;
    V.top = V.want_top = 16;
    V.ready = false;
    V.all = true;
    V.todo = 0;
    memset(fb32, 0x11, sizeof fb32);
    memset(row_new, 0, sizeof row_new);
    memset(col_new, 0, sizeof col_new);
    scfit_squeeze_init(&V.sq, WS_W, 192, 0, 0);
}

void view_top(int line) { V.want_top = line < 0 ? 0 : line > WS_W - 192 ? WS_W - 192 : line; }
bool view_busy(void) { return V.ready; }
bool view_waits(void) { return V.ready; }

void WS_HOT view_line(int y) {
    static uint32_t line[WS_W / 4];
    ws_draw_line(y, (uint8_t *)line);
    uint32_t *to = fb32 + y * ROW;
    const uint32_t *from = line;
    if (V.mode == VIEW_UPRIGHT) {
        uint32_t d = 0;
        for (uint32_t i = ROW; i; i--, from += 2) {
            const uint32_t a = from[0] | from[1] << 4;
            d |= a ^ *to;
            *to++ = a;
        }
        row_new[y >> 3] |= d;
    } else {
        for (uint32_t i = 0; i < ROW; i++) {
            const uint32_t a = from[2 * i] | from[2 * i + 1] << 4, d = a ^ to[i];
            if (d) {
                col_new[2 * i] |= d & LOW;
                col_new[2 * i + 1] |= d & ~LOW;
                to[i] = a;
            }
        }
    }
}

// the lines of the turned picture that band b of the screen is made from
static void band_src(int b, int *lo, int *hi) {
    if (V.mode == VIEW_FIT) *lo = V.sq.band_lo[b], *hi = V.sq.band_hi[b];
    else *lo = V.top + 8 * b, *hi = *lo + 7;
}

void view_drawn(void) {
    if (V.mode == VIEW_MOVE && V.top != V.want_top) {
        V.top = V.want_top;
        memset(col_new, 1, sizeof col_new);
    }
    uint32_t todo = 0;
    if (V.all) {
        todo = 0xFFFFFF;
    } else if (V.mode == VIEW_UPRIGHT) {
        for (int b = 0; b < WS_H / 8; b++)
            if (row_new[b]) todo |= 8u << b;
    } else {
        for (int b = 0; b < 24; b++) {
            int lo, hi;
            band_src(b, &lo, &hi);
            for (int i = (WS_W - 1 - hi) >> 2; i <= (WS_W - 1 - lo) >> 2; i++)
                if (col_new[i]) todo |= 1u << b;
        }
    }
    memset(row_new, 0, sizeof row_new);
    memset(col_new, 0, sizeof col_new);
    V.todo = todo;
    V.ready = todo != 0;
    if (V.ready) nescv_band_start(V.enc);
}

static void WS_HOT turned(int b) {
    uint8_t (*const win)[WS_H] = (uint8_t (*)[WS_H])band_buf, (*const out)[WS_H] = win + 12;
    _Static_assert(BAND_BUF >= 20 * WS_H && BAND_BUF >= 8 * WS_W, "a band");
    int lo, hi;
    band_src(b, &lo, &hi);
    for (int s = lo; s <= hi; s++) {
        const uint32_t x = (uint32_t)(WS_W - 1 - s), half = x & 4;
        const uint8_t *from = (const uint8_t *)(fb32 + (x >> 3)) + (x & 3);
        uint8_t *to = win[s - lo];
        for (uint32_t n = WS_H / 4; n; n--, from += 4 * WS_W / 2, to += 4) {
            to[0] = from[0] >> half & 15;
            to[1] = from[WS_W / 2] >> half & 15;
            to[2] = from[WS_W] >> half & 15;
            to[3] = from[3 * WS_W / 2] >> half & 15;
        }
    }
    const uint8_t *px = &win[0][0];
    if (V.mode == VIEW_FIT) {
        for (int r = 0; r < 8; r++) scfit_squeeze_row_win(&V.sq, &win[0][0], WS_H, WS_H, lo, hi - lo + 1, 8 * b + r, out[r]);
        px = &out[0][0];
    }
    nescv_band_cols(V.enc, b, px - SIDE_X, WS_H, NULL, SIDE_X / 8, (SIDE_X + WS_H) / 8);
}

void WS_HOT view_band(void) {
    if (!V.ready) return;
    int b = 0;
    while (!(V.todo >> b & 1)) b++;
    V.todo &= ~(1u << b);
    if (V.mode == VIEW_UPRIGHT) {
        if (b < 3 || b >= 21) {
            nescv_band_cols(V.enc, b, black, 0, NULL, 0, 32);
        } else {
            const uint32_t *from = fb32 + (b - 3) * 8 * ROW;
            uint32_t *to = band_buf + 4;
            for (uint32_t n = 8 * ROW; n; n--, to += 2) {
                const uint32_t a = *from++;
                to[0] = a & LOW;
                to[1] = a >> 4 & LOW;
            }
            nescv_band_cols(V.enc, b, (const uint8_t *)band_buf, WS_W, NULL, 2, 30);
            if (V.all) {
                nescv_band_cols(V.enc, b, black, 0, NULL, 0, 2);
                nescv_band_cols(V.enc, b, black, 0, NULL, 30, 32);
            }
        }
    } else {
        turned(b);
        if (V.all) {
            nescv_band_cols(V.enc, b, black, 0, NULL, 0, SIDE_X / 8);
            nescv_band_cols(V.enc, b, black, 0, NULL, (SIDE_X + WS_H) / 8, 32);
        }
    }
    if (V.todo) return;
    V.ready = V.all = false;
    nescv_band_done(V.enc, ++view_index, 1);
}
