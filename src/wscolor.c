// SPDX-License-Identifier: MIT
// Copyright (c) 2026 the Parrot Cart contributors
//
// Each colour goes to one of its own family: a dull one to black, grey or
// white, the others to the console's two or three of their hue, by how
// light they are. The nearest colour by distance alone would turn most of
// a dark picture black and most of a pale one grey.
#include "wscolor.h"

uint8_t ws_color15[4096];
uint8_t ws_shade15[16];

enum { BLACK = 1, GREEN, LGREEN, BLUE, LBLUE, DRED, CYAN, RED, LRED, YELLOW, LYELLOW, DGREEN, MAGENTA, GREY, WHITE };

static uint8_t pick(int r, int g, int b) {              // 0-15 each
    const int hi = r > g ? (r > b ? r : b) : (g > b ? g : b), lo = r < g ? (r < b ? r : b) : (g < b ? g : b);
    const int d = hi - lo, y = 5 * r + 9 * g + 2 * b;   // y: 0-240
    if (hi <= 2) return BLACK;
    if (d * 5 <= hi || d <= 1) return y < 108 ? BLACK : y < 200 ? GREY : WHITE;
    // the hue, 0-95: red 0, yellow 16, green 32, cyan 48, blue 64, magenta 80
    int h;
    if (hi == r) h = 16 * (g - b) / d;
    else if (hi == g) h = 32 + 16 * (b - r) / d;
    else h = 64 + 16 * (r - g) / d;
    if (h < 0) h += 96;
    const int pale = d * 5 < 2 * hi;                 // under 40% of the way to a full colour
    if (pale && hi >= 14 && y >= 205) return h >= 8 && h < 24 && d >= 4 ? LYELLOW : WHITE;
    if (pale && hi <= 5) return BLACK;
    if (h < 6 || h >= 90) return hi <= 3 ? BLACK : hi <= 9 ? DRED : pale || lo >= 7 ? LRED : RED;
    if (h < 11) {                                       // oranges, browns, skin
        if (hi <= 3) return BLACK;
        if (hi >= 14) return y > 165 ? LYELLOW : lo >= 7 ? LRED : g >= 9 ? YELLOW : RED;
        if (hi <= 10 && d * 4 > hi * 3) return DRED;    // a full dark orange
        return y > 175 ? LYELLOW : y >= 84 ? YELLOW : DRED;
    }
    if (h < 21) return hi <= 3 ? BLACK : hi <= 6 ? DGREEN : y < 165 ? YELLOW : LYELLOW;
    if (h < 42) return hi <= 3 ? BLACK : hi <= 9 ? DGREEN : pale || lo >= 7 || hi >= 15 ? LGREEN : GREEN;
    if (h < 56) return hi <= 3 ? BLACK : hi <= 6 ? (h < 48 ? DGREEN : BLUE) : hi <= 9 ? (h < 48 ? DGREEN : LBLUE) : CYAN;
    if (h < 72) return hi <= 3 && d <= 2 ? BLACK : hi <= 10 ? BLUE : g >= 11 ? CYAN : LBLUE;
    return hi <= 3 ? BLACK : hi <= 5 ? (h < 80 ? BLUE : DRED) : MAGENTA;
}

void ws_color_start(void) {
    for (int c = 0; c < 4096; c++) ws_color15[c] = pick(c >> 8, c >> 4 & 15, c & 15);
    for (int s = 0; s < 16; s++) ws_shade15[s] = s < 2 ? WHITE : s < 6 ? WS_PALE : s < 10 ? GREY : s < 13 ? WS_DARK : BLACK;
}
