// SPDX-License-Identifier: MIT
// Copyright (c) 2026 the Parrot Cart contributors
//
// load.h: a game from a file into memory, as it is or out of a zip, read a
// sector at a time and unpacked as it comes, so nothing but the game itself
// has to fit.
#pragma once
#include <stdbool.h>
#include <stdint.h>

// sector k of the file into buf (512 bytes): false if the card didn't read
typedef bool (*load_read_fn)(uint32_t k, uint8_t *buf);
// called often: 0 to 1000, how far it is
typedef void (*load_tick_fn)(uint32_t permille);

typedef enum { LOAD_OK, LOAD_READ, LOAD_NO_GAME, LOAD_BAD_ZIP, LOAD_BIG, LOAD_DAMAGED } load_result_t;
typedef struct {
    uint32_t size;                  // the game's bytes
    uint32_t room;                  // the space it takes: a power of two, 64K at least. Its last byte is the space's last
    bool mono;                      // a .ws file
    uint32_t crc;                   // its CRC-32
} load_game_t;

#define LOAD_WORK 4096
// work: LOAD_WORK bytes, a multiple of 4 its address, for the time it takes.
// name: the file's. to: room for max bytes (a power of two).
load_result_t load_game(const char *name, uint32_t file_size, uint8_t *to, uint32_t max, load_read_fn read, load_tick_fn tick, void *work,
                        load_game_t *g);
uint32_t load_crc(uint32_t crc, const uint8_t *p, uint32_t n);      // CRC-32, 0 to start
