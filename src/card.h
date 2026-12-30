// SPDX-License-Identifier: MIT
// Copyright (c) 2026 the Parrot Cart contributors
//
// card.h: what the plugin keeps on the card. A game's save (the cartridge's
// RAM or EEPROM) and its saved state are beside the game. The WonderSwan's
// own EEPROM and each game's options are in the home folder.
//
// A save has two copies in its file, and a new one goes over the older one,
// its header last. So the power can go at any time and one is good.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "cvlaunch.h"

enum { OPT_TONES = 1, OPT_VIEW_AT = 1, OPT_VIEW = 6, OPT_SET = 0x80 };    // options: the sound; the view, 0-2

typedef void (*card_tick_fn)(uint32_t permille);

// mounts the card and opens the game's file: FS_OK or an error
int card_open_game(const cvl_t *b, uint32_t *size);
bool card_read_game(uint32_t k, uint8_t *buf);          // sector k of it

// After ws_open(): the game's save into its RAM or EEPROM. crc: the game's. spare: PSRAM
// for a copy of the RAM while it is written, or NULL. False if the game has
// a save and its file won't do (*why).
bool card_save_open(uint32_t crc, uint8_t *spare, card_tick_fn tick, const char **why);
bool card_unit_open(card_tick_fn tick);          // after ws_reset(): the unit's EEPROM, or a new one, and the options
uint8_t card_options(void);         // this game's (0: none kept)
void card_set_options(uint8_t v);

// Once a list: a little of what's to be written, if there's time for it
// (us: the time to spare). A game's save goes a second and a half after its last change.
void card_step(uint32_t us);
void card_flush(void);              // all of it now (on the way out)

// saved states: 0 or what went wrong
const char *card_state_save(card_tick_fn tick);
const char *card_state_load(card_tick_fn tick);
