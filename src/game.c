// SPDX-License-Identifier: MIT
// Copyright (c) 2026 the Parrot Cart contributors
#include "game.h"

#include "arcade/arcdac.h"
#include "arcade/arclist.h"
#include "nescv/nescv.h"
#include "tones.h"
#include "view.h"
#include "ws.h"

#define MARGIN_US 1500              // kept in hand in every list
#define LIST_US   2500              // the list's own making, at worst
#define STUCK     12                // lists without a picture before one is made anyway

game_stats_t game_stats;
static nescv_t enc;
static arc_dac_t dac;
static bool samples, drawing;
static int after;                   // lists still to make on the way from samples to tones
static uint32_t since;              // lists since a picture was given
static uint32_t owed_q8;            // the tones' lists: cycles still to run, in 1/256ths

nescv_t *game_encoder(void) { return &enc; }
void game_first(void) { nescv_init(&enc); }

void game_view(int mode) {
    drawing = false;
    view_start(&enc, mode);
}

// ---- the plugin's own pages -----------------------------------------------------------------
void game_pause(void) {
    drawing = false;
    if (samples) after = 2;
}
size_t game_page_list(uint8_t *out) {
    static const uint8_t quiet[4] = {0x9F, 0xBF, 0xDF, 0xFF};
    if (after) {
        after--;
        return arc_list_after(out, quiet, sizeof quiet);
    }
    return nescv_tv_frame(&enc, quiet, sizeof quiet, out);
}
void game_resume(void) {
    since = STUCK;
    game_view(view_mode());
    game_sound(samples);
    after = 0;
}

void game_sound(bool on) {
    if (samples && !on) after = 2;
    samples = on;
    ws_snd_quiet(!on);
    if (on) arc_dac_init(&dac);
    else tones_start();
    const uint64_t list_q16 = (uint64_t)ARC_PCM_PERIOD_T * WS_CLOCK * 65536 / ARC_CONSOLE_HZ;
    ws_snd_rate((uint32_t)(list_q16 / ARC_PCM_N));
}
bool game_samples(void) { return samples; }

void game_start(int view, bool on) {
    game_stats = (game_stats_t){.base_us = 8000, .draw_us = 6000, .band_us = 300};
    after = 0;
    since = STUCK;
    owed_q8 = 0;
    samples = on;
    game_view(view);
    game_sound(on);
    after = 0;
}

static inline uint32_t blend(uint32_t was, uint32_t now) { return now > was ? (was + 3 * now) >> 2 : (7 * was + now) >> 3; }

// can a picture start going in? The encoder is about to take one
static bool wants(void) {
    if (view_busy() || enc.has_latest) return false;
    return !enc.has_target || (uint32_t)(enc.up_tail - enc.up_head) < (samples ? 24u : 70u);
}

size_t WS_HOT game_list(uint8_t *out, uint32_t deadline) {
    game_stats_t *const g = &game_stats;
    const uint32_t t0 = game_us();
    uint32_t extra = 0;
    int32_t left = 0, all;                              // the list's machine time still to run
    if (samples) {
        all = 202;                                      // its lines, about
    } else {
        // a TV frame of the console's, in the machine's cycles
        owed_q8 += (uint32_t)((uint64_t)ARC_FRAME_T * WS_CLOCK * 256 / ARC_CONSOLE_HZ);
        all = left = (int32_t)(owed_q8 / (WS_LINE_T * 256));
        owed_q8 -= (uint32_t)left * WS_LINE_T * 256;
    }
    since++;
    int32_t done = 0;
    while (samples ? ws_snd_ready() < ARC_PCM_N : left-- > 0) {
        const int y = ws.line;
        if (y == 0) {
            g->frames++;
            ws_vid_frame();
            drawing = false;
            if (wants()) {
                const uint32_t rest = done < all ? g->base_us * (uint32_t)(all - done) / (uint32_t)all : 0;
                const int32_t spare = (int32_t)(deadline - game_us()) - (int32_t)(rest + g->draw_us + MARGIN_US + LIST_US);
                drawing = spare > 0 || since >= STUCK;
                if (drawing && spare <= 0) g->forced++;
                g->drawing_us = 0;
            }
        }
        ws_line();
        done++;
        if (drawing && y < WS_H) {
            // (one line in 8 is timed, for all 8)
            const bool timed = (y & 7) == 7;
            const uint32_t a = timed ? game_us() : 0;
            view_line(y);
            if (y == WS_H - 1) {
                view_drawn();
                drawing = false;
                since = 0;
                g->drawn++;
                g->pictures += view_waits();
            }
            if (timed) {
                const uint32_t us = 8 * (game_us() - a);
                g->drawing_us += us;
                extra += us;
            }
            if (y == WS_H - 1) g->draw_us = blend(g->draw_us, g->drawing_us);
        }
    }
    if (view_waits() && nescv_wants_picture(&enc)) {
        uint32_t a = game_us();
        bool one = false;
        while (view_waits() && (!one || (int32_t)(deadline - a) > (int32_t)(g->band_us + MARGIN_US + LIST_US))) {
            view_band();
            one = true;
            const uint32_t b = game_us();
            g->band_us = blend(g->band_us, b - a);
            extra += b - a;
            a = b;
        }
    }
    size_t n;
    if (samples) {
        int16_t s[ARC_PCM_N];
        ws_snd_take(s, ARC_PCM_N);
        n = nescv_pcm_list(&enc, arc_dac_samples(&dac, s, ARC_PCM_N), out);
    } else {
        uint8_t psg[12];
        const int k = tones_list(psg);
        if (after) after--, n = arc_list_after(out, psg, k);
        else n = nescv_tv_frame(&enc, psg, k, out);
    }
    const uint32_t us = game_us() - t0;
    g->lists++;
    g->base_us = blend(g->base_us, us > extra ? us - extra : 0);
    if (us > g->worst_us) g->worst_us = us;
    return n;
}
