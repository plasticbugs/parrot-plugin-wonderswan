// SPDX-License-Identifier: MIT
// Copyright (c) 2026 the Parrot Cart contributors
//
// page.h: the plugin's pages of text, 24 rows of 28, through the game's encoder.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define PAGE_COLS 28
enum { PAGE_DIM = 14, PAGE_TEXT = 15, PAGE_TITLE = 11, PAGE_PICK = 7, PAGE_BAD = 9 };

void page_clear(void);
void page_row(int row, uint8_t color, const char *fmt, ...) __attribute__((format(printf, 3, 4)));
void page_bar(int row, uint32_t permille);
void page_step(void);           // once a list: into the encoder, if it can take a picture
bool page_shown(void);          // the last change is in the encoder
