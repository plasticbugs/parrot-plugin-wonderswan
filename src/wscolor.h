// SPDX-License-Identifier: MIT
// Copyright (c) 2026 the Parrot Cart contributors
//
// wscolor.h: the WonderSwan Color's 4,096 colours, and the black and white
// one's 16 shades, as the console's 15 (1-15).
#pragma once
#include <stdint.h>

extern uint8_t ws_color15[4096];
extern uint8_t ws_shade15[16];      // 0 the lightest; and two mixes, which ws_draw_line() turns into
enum { WS_PALE = 2, WS_DARK = 3 };  // white and grey by turns, grey and black by turns
void ws_color_start(void);
