// SPDX-License-Identifier: MIT
// Copyright (c) 2026 the Parrot Cart contributors
//
// ctl.h: the ColecoVision's controller and a USB pad as the WonderSwan's
// buttons. Held upright, the stick is the X pad. A game for the unit on its
// side moves with the Y pad, and has the X pad's four as its buttons, so
// there the stick is the Y pad, turned as the picture is.
//
//                 upright              on its side
//   stick         X pad                Y pad, turned
//   left fire     B                    X4, the bottom one of the X pad turned
//   right fire    A                    X3, the right one
//   2 6 8 4       Y1 Y2 Y3 Y4          X2 X3 X4 X1 (up, right, down, left)
//   1 3                                A B
//   *             Start                Start
//   #             the options page     the options page
//   7 9                                the view up, down
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "cvinput.h"
#include "ws.h"

typedef struct {
    uint16_t keys;                  // ws_keys()'s
    bool page;                      // the options page's button
    int8_t move;                    // the view: -1 up, 1 down
} ctl_t;

#define CTL_STICK 820               // a pad's stick counts past 40% of its way

static inline ctl_t ctl_read(const cvin_t *in, const gamepad_t *pad, bool side) {
    ctl_t c = {0, false, 0};
    uint32_t dir = in->console_held & 15, face = 0;     // CVIN_UP, RIGHT, DOWN, LEFT; the other four, the same way round
    const int key = in->console_key;
    bool a = false, b = false, start = key == CVIN_STAR;
    c.page = key == CVIN_HASH;
    face |= key == 2 ? 1 : key == 6 ? 2 : key == 8 ? 4 : key == 4 ? 8 : 0;
    const bool fl = in->console_held & CVIN_FIRE_L, fr = in->console_held & CVIN_FIRE_R;
    if (side) {
        face |= (fl ? 4u : 0) | (fr ? 2u : 0);
        a = key == 1;
        b = key == 3;
        c.move = key == 7 ? -1 : key == 9 ? 1 : 0;
    } else {
        a = fr;
        b = fl;
    }
    if (pad) {
        const uint32_t p = pad->buttons;
        dir |= (p & GP_UP || pad->ly > CTL_STICK ? 1u : 0) | (p & GP_RIGHT || pad->lx > CTL_STICK ? 2u : 0) |
               (p & GP_DOWN || pad->ly < -CTL_STICK ? 4u : 0) | (p & GP_LEFT || pad->lx < -CTL_STICK ? 8u : 0);
        face |= (pad->ry > CTL_STICK ? 1u : 0) | (pad->rx > CTL_STICK ? 2u : 0) | (pad->ry < -CTL_STICK ? 4u : 0) |
                (pad->rx < -CTL_STICK ? 8u : 0);
        start |= (p & GP_PLUS) != 0;
        c.page |= (p & GP_MINUS) != 0;
        if (side) {
            face |= (p & GP_NORTH ? 1u : 0) | (p & GP_EAST ? 2u : 0) | (p & GP_SOUTH ? 4u : 0) | (p & GP_WEST ? 8u : 0);
            a |= (p & GP_R) != 0;
            b |= (p & GP_L) != 0;
            if (p & GP_ZL) c.move = -1;
            if (p & GP_ZR) c.move = 1;
        } else {
            a |= (p & GP_EAST) != 0;
            b |= (p & GP_SOUTH) != 0;
            face |= (p & GP_NORTH ? 1u : 0) | (p & GP_R ? 2u : 0) | (p & GP_WEST ? 4u : 0) | (p & GP_L ? 8u : 0);
        }
    }
    // X1 to X4 and Y1 to Y4 are up, right, down, left of an upright unit. On
    // its side the unit's right is up, so up is number 2, right 3, down 4, left 1.
    uint32_t x = dir, y = face;
    if (side) {
        y = (dir << 1 | dir >> 3) & 15;
        x = (face << 1 | face >> 3) & 15;
    }
    c.keys = (uint16_t)(y | x << 4 | (start ? WS_START : 0) | (a ? WS_A : 0) | (b ? WS_B : 0));
    return c;
}
