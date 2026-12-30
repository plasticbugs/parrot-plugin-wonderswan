// SPDX-License-Identifier: MIT
// Copyright (c) 2026 the Parrot Cart contributors
//
// view.h: the WonderSwan's 224 x 144 on the console's 256 x 192, in cells
// for lib/nescv. A game held upright has its picture one for one in the
// middle. A game for the unit on its side has it turned, 144 wide, and its
// 224 lines either made 192 (all of it shows) or as they are, 192 at a time.
//
// The machine draws its lines into a picture kept here, which also says
// what changed. The changed bands then go into the encoder one at a time, in
// whatever time the lists have to spare.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "nescv/nescv.h"

enum { VIEW_UPRIGHT, VIEW_FIT, VIEW_MOVE };

void view_start(nescv_t *enc, int mode);    // all of it goes again
int view_mode(void);
void view_top(int line);                    // VIEW_MOVE: the first of its 224 lines shown, 0-32 (it goes in with the next picture)
bool view_busy(void);                       // a picture is being given to the encoder: draw no lines
void view_line(int y);                      // the machine's line y as it is now, into the picture
void view_drawn(void);                      // all 144 are in
bool view_waits(void);                      // a drawn picture has bands to give
void view_band(void);                       // one of them (nescv_wants_picture() must be true)

// A band's pixels on their way into the encoder: whoever gives it one (the
// view, or a page) makes it here.
#define BAND_BUF 2880
extern uint32_t band_buf[BAND_BUF / 4];
extern uint64_t view_index;                 // the last picture's number in the encoder: they only rise
