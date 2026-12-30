// SPDX-License-Identifier: MIT
// Copyright (c) 2026 the Parrot Cart contributors
//
// wssnd.c: the WonderSwan's sound: four channels of 32 four-bit steps from
// the internal RAM, the second one's voice, the third one's sweep, the
// fourth one's noise, and the Color's Hyper Voice. Each of the cart's
// samples is the mean of the chip's output over the time it covers, so
// nothing above the samples' rate folds back into them.
//
// The registers as MAME 0.288 has them (its wswansound.cpp, BSD-3-Clause,
// Wilbert Pol): the noise's taps, the sweep's step, the voice's volumes.
#include "ws.h"

#include <string.h>

#define KNEE 20000

typedef struct {
    int32_t left;                   // cycles until the next step
    uint32_t i;                     // the step (0-31)
    uint32_t v;                     // its value
} chan_t;
static struct {
    chan_t ch[4];
    uint32_t lfsr, noise;
    int32_t sweep_t;
    uint8_t hy_l, hy_r, hy_right;
    int32_t acc;                    // the sample so far: the level times cycles
    int32_t t;                      // cycles of the line done
    uint32_t len, frac;             // this sample's cycles still to go; the rate's fraction (Q16)
    uint32_t cyc_q16;               // cycles a sample, Q16
    uint32_t span;                  // this sample's cycles
    int32_t dc;                     // the resting level, Q8
    int16_t out[WS_SND_MAX];
    uint32_t w, r;
} S;

static bool quiet;

#define P ws.port

void *ws_snd_state(uint32_t *size) {
    *size = sizeof S;
    return &S;
}

void ws_snd_reset(void) {
    const uint32_t q = S.cyc_q16 ? S.cyc_q16 : 518u << 16;
    memset(&S, 0, sizeof S);
    S.cyc_q16 = q;
    S.len = S.span = q >> 16;
}

void ws_snd_quiet(bool on) {
    quiet = on;
    S.r = S.w;
}

void ws_snd_rate(uint32_t cycles_q16) {
    S.cyc_q16 = cycles_q16;
    S.len = S.span = cycles_q16 >> 16;
}

static inline uint32_t wave(uint32_t ch, uint32_t i) {
    const uint32_t b = ws.iram[((uint32_t)P[0x8F] << 6) + (ch << 4) + (i >> 1)];
    return i & 1 ? b >> 4 : b & 15;
}
static inline uint32_t freq(uint32_t ch) { return (P[0x80 + 2 * ch] | (uint32_t)P[0x81 + 2 * ch] << 8) & 0x7FF; }

// one channel's steps over n cycles: the sum of its values times cycles
static uint32_t WS_HOT run_wave(uint32_t ch, int32_t n) {
    chan_t *const c = &S.ch[ch];
    const int32_t period = 2048 - (int32_t)freq(ch);
    uint32_t sum = 0;
    if (period < 12) {                                  // over 8 kHz: only its mean is left at the cart's rate
        for (uint32_t i = 0; i < 16; i++) {
            const uint32_t b = ws.iram[((uint32_t)P[0x8F] << 6) + (ch << 4) + i];
            sum += (b & 15) + (b >> 4);
        }
        return sum * (uint32_t)n >> 5;
    }
    while (n >= c->left) {
        sum += c->v * (uint32_t)c->left;
        n -= c->left;
        c->left = period;
        c->v = wave(ch, c->i);
        c->i = (c->i + 1) & 31;
    }
    c->left -= n;
    return sum + c->v * (uint32_t)n;
}
static inline void lfsr_step(void) {
    static const uint8_t TAP[8] = {14, 10, 13, 4, 8, 6, 9, 11};
    S.noise = (1 ^ S.lfsr >> 7 ^ S.lfsr >> TAP[P[0x8E] & 7]) & 1;
    S.lfsr = (S.lfsr << 1 | S.noise) & 0xFFFF;
}
// Channel 4 as noise, or as its wave while the noise's register counts
// (games read it for random numbers).
static uint32_t WS_HOT run_noise(int32_t n, bool tone) {
    chan_t *const c = &S.ch[3];
    int32_t period = 2048 - (int32_t)freq(3);
    if (period < 8) period = 8;                         // (faster is only quieter)
    uint32_t sum = 0;
    while (n >= c->left) {
        sum += c->v * (uint32_t)c->left;
        n -= c->left;
        c->left = period;
        if (tone) {
            c->v = wave(3, c->i);
            c->i = (c->i + 1) & 31;
        } else {
            c->v = S.noise ? 15 : 0;
        }
        if (P[0x8E] & 0x10) lfsr_step();
    }
    c->left -= n;
    return sum + c->v * (uint32_t)n;
}

static inline uint32_t vol(uint32_t ch) { const uint32_t v = P[0x88 + ch]; return (v >> 4) + (v & 15); }

static int32_t hyper(void) {
    const uint32_t k = P[0x6A], sh = k & 3;
    int32_t s = 0;
    for (int side = 0; side < 2; side++) {
        const uint32_t in = side ? S.hy_r : S.hy_l;
        switch (k >> 2 & 3) {
        case 0: s += (int32_t)(in << 8) >> sh; break;
        case 1: s += (int32_t)((in << 8) | 0xFFFF0000u) >> sh; break;
        case 2: s += ((int32_t)(int8_t)in * 256) >> sh; break;
        default: s += (int32_t)(int8_t)in * 256; break;
        }
    }
    return s >> 5;                                      // to the other channels' scale
}

static void sweep(int32_t k) {
    S.sweep_t += k;
    const int32_t every = 8192 * ((P[0x8D] & 31) + 1);
    while (S.sweep_t >= every) {
        S.sweep_t -= every;
        const uint32_t f = (freq(2) + (uint32_t)(int32_t)(int8_t)P[0x8C]) & 0x7FF;
        P[0x84] = (uint8_t)f;
        P[0x85] = (uint8_t)(f >> 8);
    }
}

static void WS_HOT run(int32_t n) {
    const uint32_t on = P[0x90];
    if (quiet) {                                        // the sweep's pitch and the noise's register go on
        if (P[0x91] & 0x09) {
            if ((on & 0x44) == 0x44) sweep(n);
            if (on & 8 && P[0x8E] & 0x10) (void)run_noise(n, !(on & 0x80));
        }
        return;
    }
    while (n > 0) {
        const int32_t k = n < (int32_t)S.len ? n : (int32_t)S.len;
        if (P[0x91] & 0x09) {                           // the speaker's or the headphones' output is on
            uint32_t a = 0;
            if (on & 1) a += run_wave(0, k) * vol(0);
            if (on & 2) {
                if (on & 0x20) {
                    const uint32_t d = P[0x89], v = P[0x94];
                    uint32_t l = v & 8 ? d : v & 4 ? d >> 1 : 0;
                    l += v & 2 ? d : v & 1 ? d >> 1 : 0;
                    a += l * (uint32_t)k;
                } else {
                    a += run_wave(1, k) * vol(1);
                }
            }
            if (on & 4) {
                a += run_wave(2, k) * vol(2);
                if (on & 0x40) sweep(k);
            }
            if (on & 8) a += (on & 0x80 || P[0x8E] & 0x10 ? run_noise(k, !(on & 0x80)) : run_wave(3, k)) * vol(3);
            S.acc += (int32_t)a;
            if (P[0x6A] & 0x80) S.acc += hyper() * k;
        }
        n -= k;
        S.len -= (uint32_t)k;
        if (!S.len) {
            const int32_t v = S.acc / (int32_t)S.span;  // 0 to 1800, and the voice
            S.acc = 0;
            S.dc += (v * 256 - S.dc) >> 9;             // about 2 Hz
            // as loud as MAME has it on the console's DAC; the rare peaks
            // that would go over are bent, not cut
            int32_t s = (v - (S.dc >> 8)) * 31;
            const int32_t over = (s < 0 ? -s : s) - KNEE;
            if (over > 0) {
                const int32_t b = KNEE + (int32_t)((uint32_t)over * (32767u - KNEE) / ((uint32_t)over + 32767u - KNEE));
                s = s < 0 ? -b : b;
            }
            if (S.w - S.r < WS_SND_MAX) S.out[S.w++ % WS_SND_MAX] = (int16_t)s;
            S.frac += S.cyc_q16 & 0xFFFF;
            S.span = (S.cyc_q16 >> 16) + (S.frac >> 16);
            S.frac &= 0xFFFF;
            S.len = S.span;
        }
    }
}

// up to the CPU's place in the line
void WS_HOT ws_snd_sync(void) {
    int32_t now = ws.slice_end - ws.icount;
    if (now > WS_LINE_T) now = WS_LINE_T;
    if (now > S.t) {
        run(now - S.t);
        S.t = now;
    }
}
void WS_HOT ws_snd_line(void) {
    run(WS_LINE_T - S.t);
    S.t = 0;
}

int ws_snd_ready(void) { return (int)(S.w - S.r); }
void ws_snd_take(int16_t *out, int n) {
    while (n-- > 0) {
        *out++ = S.r != S.w ? S.out[S.r % WS_SND_MAX] : 0;
        if (S.r != S.w) S.r++;
    }
}

void ws_snd_hyper(uint8_t v) {
    switch (P[0x6B] >> 5 & 3) {
    case 0:
        if (S.hy_right) S.hy_r = v; else S.hy_l = v;
        S.hy_right ^= 1;
        break;
    case 1: S.hy_l = v; break;
    case 2: S.hy_r = v; break;
    default: S.hy_l = S.hy_r = v; break;
    }
}

void WS_HOT ws_snd_out(uint32_t p, uint8_t v) {
    if (P[p] == v && p != 0x69 && p != 0x8E && p != 0x6B) return;
    ws_snd_sync();
    if (p >= 0x92 && p <= 0x93) return;                 // the noise's register is read only
    P[p] = v;
    if (p == 0x8E && v & 8) S.lfsr = S.noise = 0;
    if (p == 0x69) ws_snd_hyper(v);
    if (p == 0x6B && v & 0x10) S.hy_right = 0;
    if (p >= 0x81 && p <= 0x87 && p & 1) P[p] &= 7;
}

uint8_t ws_snd_in(uint32_t p) {
    switch (p) {
    case 0x91: return (uint8_t)((P[0x91] & 0x0F) | 0x80);   // headphones are in: the Hyper Voice plays there
    case 0x96: case 0x97: case 0x98: case 0x99: case 0x9A: case 0x9B: return 0;
    case 0x92: ws_snd_sync(); return (uint8_t)S.lfsr;
    case 0x93: ws_snd_sync(); return (uint8_t)(S.lfsr >> 8);
    case 0x8E: return P[0x8E] & 0x17;                   // (bit 3 only resets)
    default: return P[p];
    }
}
