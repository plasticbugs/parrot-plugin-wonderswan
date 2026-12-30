// SPDX-License-Identifier: MIT
// Copyright (c) 2026 the Parrot Cart contributors
#include "page.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "font8.h"
#include "game.h"
#include "nescv/nescv.h"
#include "view.h"

#define ROWS 24
#define BLACK 1
static char text[ROWS][PAGE_COLS];
static uint8_t ink[ROWS];
static uint8_t bar[ROWS];       // 0: text; else a bar, this - 1 of 224 long
static uint32_t dirty = 0xFFFFFF;
static uint64_t shown;

void page_clear(void) {
    memset(text, ' ', sizeof text);
    memset(bar, 0, sizeof bar);
    dirty = 0xFFFFFF;
}
void page_row(int row, uint8_t color, const char *fmt, ...) {
    char s[PAGE_COLS + 1], *p = s;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(s, sizeof s, fmt, ap);
    va_end(ap);
    char line[PAGE_COLS];
    memset(line, ' ', sizeof line);
    for (int i = 0; *p && i < PAGE_COLS; i++, p++) {
        char c = *p >= 'a' && *p <= 'z' ? (char)(*p - 32) : *p;     // the font is capitals
        line[i] = c >= ' ' && c < 96 ? c : '?';
    }
    if (!bar[row] && ink[row] == color && !memcmp(text[row], line, sizeof line)) return;
    memcpy(text[row], line, sizeof line);
    ink[row] = color;
    bar[row] = 0;
    dirty |= 1u << row;
}
void page_bar(int row, uint32_t permille) {
    const uint8_t n = (uint8_t)(1 + permille * 224 / 1000);
    if (bar[row] == n) return;
    bar[row] = n;
    dirty |= 1u << row;
}
bool page_shown(void) { return !dirty; }

void page_step(void) {
    nescv_t *const e = game_encoder();
    if (!dirty || !nescv_wants_picture(e) || e->has_latest) return;
    uint8_t (*const px)[256] = (uint8_t (*)[256])band_buf;
    nescv_band_start(e);
    for (int r = 0; r < ROWS; r++) {
        if (!(dirty >> r & 1)) continue;
        memset(px, BLACK, 8 * 256);
        for (int y = 0; y < 8; y++) {
            if (bar[r]) {
                if (y > 0 && y < 7) memset(px[y] + 16, y == 1 || y == 6 ? PAGE_DIM : BLACK, 224);
                if (y > 1 && y < 6) memset(px[y] + 16, PAGE_PICK, bar[r] - 1u);
                continue;
            }
            for (int i = 0; i < PAGE_COLS; i++) {
                const uint8_t b = font8[text[r][i] - 32][y];
                for (int x = 0; x < 8; x++) if (b << x & 0x80) px[y][16 + 8 * i + x] = ink[r];
            }
        }
        nescv_band_cols(e, r, &px[0][0], 256, NULL, 0, 32);
    }
    dirty = 0;
    nescv_band_done(e, (uint64_t)1 << 40 | ++shown, BLACK);
}
