// SPDX-License-Identifier: MIT
// Copyright (c) 2026 the Parrot Cart contributors
//
// game.h: the game's loop, a list at a time: the machine for the list's
// time, the picture's lines and cells in the time that's left over, and
// the list itself. The game always runs at its own speed. Only pictures
// give way.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "nescv/nescv.h"

#define GAME_LIST_US 16860          // a list's time on the console

typedef struct {
    uint32_t lists, frames, drawn, pictures; // lists made, the WonderSwan's frames, pictures drawn, and those that changed
    uint32_t base_us;                   // a list's work without pictures, lately
    uint32_t worst_us;                  // the longest list
    uint32_t draw_us, band_us;          // what a picture's lines take, and a band of cells
    uint32_t drawing_us;                // the picture being drawn, so far
    uint32_t forced;                    // pictures drawn though time was short
} game_stats_t;
extern game_stats_t game_stats;

nescv_t *game_encoder(void);
void game_first(void);                      // the encoder's start, once, before any list
void game_start(int view, bool samples);    // the lists' start, after ws_reset() or a page
void game_sound(bool samples);              // the other sound, from the next list on
bool game_samples(void);
void game_view(int mode);
// the next list into out (NESCV_LIST_MAX bytes): its length. deadline: when it
// must be with the console, by game_us()
size_t game_list(uint8_t *out, uint32_t deadline);
uint32_t game_us(void);                     // the caller's clock, microseconds

// the plugin's own pages (page.h): silent lists, whatever sound the game has
void game_pause(void);
size_t game_page_list(uint8_t *out);
void game_resume(void);                     // the game's picture all again, and its sound
