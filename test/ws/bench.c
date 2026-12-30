// SPDX-License-Identifier: MIT
// Copyright (c) 2026 the Parrot Cart contributors
//
// test/ws/bench.c: how long a list's work takes on the cart, for
// tools/armcount (test/README.md): a game from a state the host saved
// (host.c -state), its lines into the encoder, its samples into a list.
//   --load 0x11000000=GAME --load bench_state=STATE
#include <string.h>

#include "arcade/arcdac.h"
#include "benchclock.h"
#include "nescv/nescv.h"
#include "ws.h"
#include "wscolor.h"

#ifndef BENCH_ROM
#define BENCH_ROM 0x400000
#endif
uint8_t bench_state[110000] = {1};
uint32_t pictures, frames, bench_idle, late_us;
static nescv_t enc;
static arc_dac_t dac;
static uint8_t list[NESCV_LIST_MAX], band[8][256] __attribute__((aligned(4)));
static uint8_t sram[0x8000];
static uint16_t eep[1024];
void __attribute__((noinline)) bench_mark(void) { __asm volatile(""); }

int main(void) {
    ws_vid_init();
    for (int i = 0; i < 4096; i++) ws_color15[i] = (uint8_t)(1 + (i * 7 >> 5) % 15);
    ws_open((const uint8_t *)0x11000000, BENCH_ROM, sram, sizeof sram, eep, true);
    ws_reset();
    uint32_t k;
    void *const snd = ws_snd_state(&k);
    const uint8_t *q = bench_state;
    memcpy(snd, q, k);
    q += k;
    memcpy((uint8_t *)&ws + WS_STATE_AT, q, WS_STATE_SIZE);
    q += WS_STATE_SIZE;
    memcpy(sram, q, sizeof sram);
    memcpy(eep, q + sizeof sram, sizeof eep);
    ws_remap();
    ws_snd_rate((uint32_t)(518.02 * 65536));
    nescv_init(&enc);
    arc_dac_init(&dac);
    bool drawing = false;
    uint64_t index = 0;
    memset(band, 1, sizeof band);
    for (;;) {
        while (ws_snd_ready() < ARC_PCM_N) {
            const int y = ws.line;
            if (y == 0) {
                drawing = nescv_wants_picture(&enc);
                if (drawing) nescv_band_start(&enc);
                ws_vid_frame();
            }
            ws_line();
            if (drawing && y < WS_H) {
                ws_draw_line(y, &band[y & 7][16]);
                if ((y & 7) == 7) nescv_band_cols(&enc, 3 + (y >> 3), &band[0][0], 256, NULL, 2, 30);
                if (y == WS_H - 1) nescv_band_done(&enc, ++index, 1), drawing = false, pictures++;
            }
            if (y == WS_H) frames++;
        }
        int16_t s[ARC_PCM_N];
        ws_snd_take(s, ARC_PCM_N);
        nescv_pcm_list(&enc, arc_dac_samples(&dac, s, ARC_PCM_N), list);
        bench_idle = ws.idle;
        bench_mark();
    }
}
extern uint32_t __stack_top;
void __attribute__((naked, noreturn)) _start(void) { __asm volatile("ldr sp, =__stack_top\n bl main\n b ."); }
void *_sbrk(int n) { (void)n; return (void *)-1; }
