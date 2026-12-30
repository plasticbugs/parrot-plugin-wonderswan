// SPDX-License-Identifier: MIT
// Copyright (c) 2026 the Parrot Cart contributors
#include "tones.h"

#include <string.h>

#include "ws.h"

#define P ws.port
static int noise_sent;

void tones_start(void) { noise_sent = -1; }

// a level (the wave's size times the channel's volume, 0-6750) as the
// chip's attenuation, 2 dB a step
static uint32_t attenuation(uint32_t level) {
    static const uint16_t STEP[15] = {4252, 3378, 2683, 2131, 1693, 1345, 1068, 848, 674, 535, 425, 338, 268, 213, 169};
    uint32_t a = 0;
    while (a < 15 && level < STEP[a]) a++;
    return a;
}

typedef struct {
    uint32_t level, n;              // the tone's size, and the console's period for it
} tone_t;

static tone_t tone_of(uint32_t ch) {
    tone_t t = {0, 0};
    const uint8_t *const w = ws.iram + ((uint32_t)P[0x8F] << 6) + (ch << 4);
    int32_t v[32], mean = 0, size = 0;
    for (int i = 0; i < 16; i++) v[2 * i] = w[i] & 15, v[2 * i + 1] = w[i] >> 4;
    for (int i = 0; i < 32; i++) mean += v[i];
    for (int i = 0; i < 32; i++) size += v[i] * 32 > mean ? v[i] * 32 - mean : mean - v[i] * 32;
    // size: 32 x 32 x the mean distance from the middle; 7680 for a full square wave
    const uint32_t vol = (P[0x88 + ch] >> 4) + (P[0x88 + ch] & 15u);
    t.level = (uint32_t)size * vol >> 5;
    // a wave that repeats inside its 32 steps is an octave up, or two
    uint32_t times = 1;
    if (!memcmp(w, w + 8, 8)) times = !memcmp(w, w + 4, 4) ? 4 : 2;
    const uint32_t period = 2048 - ((P[0x80 + 2 * ch] | (uint32_t)P[0x81 + 2 * ch] << 8) & 0x7FF);
    t.n = (period * 76363u >> 16) / times;              // 3579545 / 32 over 3072000 / 32
    if (t.n < 8) t.level = 0;                           // over 14 kHz
    while (t.n > 1023) t.n >>= 1;                       // below the chip's lowest: an octave up
    return t;
}

int tones_list(uint8_t *psg) {
    const uint32_t on = P[0x91] & 0x09 ? P[0x90] : 0;
    tone_t t[4];
    int n = 0;
    for (uint32_t ch = 0; ch < 4; ch++) {
        t[ch] = (tone_t){0, 0};
        if (!(on >> ch & 1) || (ch == 1 && on & 0x20) || (ch == 3 && on & 0x80)) continue;
        t[ch] = tone_of(ch);
    }
    // four waves at once: the quietest of the first three gives way to the fourth, if it's quieter
    if (t[3].level) {
        int q = 0;
        for (int i = 1; i < 3; i++) if (t[i].level < t[q].level) q = i;
        if (t[q].level < t[3].level) t[q] = t[3];
    }
    for (uint32_t i = 0; i < 3; i++) {
        const uint32_t a = attenuation(t[i].level), p = t[i].n ? t[i].n : 1;
        psg[n++] = (uint8_t)(0x80 | i << 5 | (p & 15));
        psg[n++] = (uint8_t)(p >> 4);
        psg[n++] = (uint8_t)(0x90 | i << 5 | a);
    }
    uint32_t na = 15;
    if (on & 8 && on & 0x80 && P[0x8E] & 0x10) {
        const uint32_t period = 2048 - ((P[0x86] | (uint32_t)P[0x87] << 8) & 0x7FF);
        const int kind = 4 | (period < 40 ? 0 : period < 90 ? 1 : 2);
        if (kind != noise_sent) {
            noise_sent = kind;                          // (writing it starts the noise again)
            psg[n++] = (uint8_t)(0xE0 | kind);
        }
        na = attenuation(((P[0x8B] >> 4) + (P[0x8B] & 15u)) * 170);
    }
    psg[n++] = (uint8_t)(0xF0 | na);
    return n;
}
