// SPDX-License-Identifier: MIT
// Copyright (c) 2026 the Parrot Cart contributors
//
// test/ws/bench.c: how long a list's work takes on the cart, for
// tools/armcount (test/README.md): a game from a state the host saved
// (host.c -state), its lines into the encoder, its samples into a list.
//   --load 0x11000000=GAME --load bench_state=STATE
#include <string.h>

#include "benchclock.h"
#include "game.h"
#include "nescv/nescv.h"
#include "view.h"
#include "ws.h"
#include "wscolor.h"

#ifndef BENCH_ROM
#define BENCH_ROM 0x400000
#endif
#ifndef BENCH_VIEW
#define BENCH_VIEW 0
#endif
#ifndef BENCH_SAMPLES
#define BENCH_SAMPLES 1
#endif
uint8_t bench_state[110000] = {1};
uint32_t pictures, drawn, frames, bench_idle, forced, draw_us, band_us, base_us, bench_late;
static uint8_t list[NESCV_LIST_MAX];
#ifndef BENCH_SRAM
#define BENCH_SRAM 0
#endif
static uint8_t sram[0x8000];
static uint16_t eep[1024];
void __attribute__((noinline)) bench_mark(void) { __asm volatile(""); }
uint32_t game_us(void) { return bench_us(); }

int main(void) {
    ws_color_start();
    ws_vid_init();
    ws_open((const uint8_t *)0x11000000, BENCH_ROM, BENCH_SRAM ? (uint8_t *)0x11000000 + BENCH_ROM : sram, BENCH_SRAM ? BENCH_SRAM : sizeof sram, eep, true);   // (a big one is in the PSRAM, after the ROM)
    ws_reset();
    game_first();
    game_start(BENCH_VIEW, BENCH_SAMPLES);
    uint32_t k;
    void *const snd = ws_snd_state(&k);
    const uint8_t *q = bench_state;
    memcpy(snd, q, k);
    q += k;
    memcpy(&ws, q, WS_STATE_1);
    q += WS_STATE_1;
    memcpy((uint8_t *)&ws + WS_STATE_2, q, WS_STATE_N2);
    q += WS_STATE_N2;
    memcpy(sram, q, sizeof sram);
    memcpy(eep, q + sizeof sram, sizeof eep);
    ws_remap();
    game_sound(BENCH_SAMPLES);
    // the console: a list running and one waiting, as main.c's loop has it
    uint32_t deadline = bench_us() + 2 * GAME_LIST_US;
    for (;;) {
        (void)game_list(list, deadline);
        const uint32_t now = bench_us();
        if ((int32_t)(now - deadline) > 0) bench_late++, deadline = now;
        deadline += GAME_LIST_US;
        // (more than two lists ahead: the plugin would wait)
        extern uint32_t bench_wait;
        const int32_t ahead = (int32_t)(deadline - now) - 2 * GAME_LIST_US;
        if (ahead > 0) bench_wait += (uint32_t)ahead, deadline -= (uint32_t)ahead;
        pictures = game_stats.pictures, drawn = game_stats.drawn, frames = game_stats.frames, forced = game_stats.forced;
        draw_us = game_stats.draw_us, band_us = game_stats.band_us, base_us = game_stats.base_us;
        bench_idle = ws.idle;
        bench_mark();
    }
}
uint32_t bench_wait;
extern uint32_t __stack_top;
void __attribute__((naked, noreturn)) _start(void) { __asm volatile("ldr sp, =__stack_top\n bl main\n b ."); }
void *_sbrk(int n) { (void)n; return (void *)-1; }
