// SPDX-License-Identifier: MIT
// Copyright (c) 2026 the Parrot Cart contributors
//
// tones.h: the WonderSwan's four channels on the console's three tones and
// noise, a list at a time. Voices and wave shapes are lost, but the lists
// carry about three times the picture that they do with samples.
#pragma once
#include <stdint.h>

void tones_start(void);
int tones_list(uint8_t *psg);       // the whole chip's bytes for this list (11 at most)
