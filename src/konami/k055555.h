/* Copyright (c) David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's konami/k055555.h and .cpp (BSD-3-Clause). */

// Konami's 055555: of eight sources of dots, four maps, the sprites and three more, it lets the one through whose number is the lowest, gives each
// its first color, and tells the 054338 what is mixed, shaded and made brighter.

#ifndef ARQCADE_K055555_H
#define ARQCADE_K055555_H

#include <stdint.h>

enum K055555Register {
	K055555_BEHIND_COLORS, K055555_CONTROL,
	K055555_NUMBER_A = 7, K055555_NUMBER_B = 10, K055555_NUMBER_C = 13, K055555_NUMBER_D, K055555_NUMBER_SPRITES, K055555_NUMBER_1, K055555_NUMBER_2,
	K055555_NUMBER_3, K055555_NUMBER_INSIDE,    // which bits of a sprite's number come from the register, not from the sprite
	K055555_COLORS_A = 23, K055555_COLORS_SPRITES = 27, K055555_COLORS_1, K055555_COLORS_2, K055555_COLORS_3,
	K055555_BLENDS = 33, K055555_BLENDS_ALWAYS, K055555_OTHER_BLENDS, K055555_OTHER_BLENDS_ALWAYS,  // the maps', two bits each, and the other sources'
	K055555_SHADOW_NUMBER, K055555_SHADOWS_ON = 40, K055555_SHADOWS_WHICH,
	K055555_BRIGHT, K055555_OTHER_BRIGHT, K055555_OTHER_BRIGHT_ALWAYS,
	K055555_SOURCES,                            // those that are on: a bit each, the maps', the sprites' and the others'
	K055555_REGISTERS = 128,
};
enum { K055555_MAP_A = 0x01, K055555_SPRITES = 0x10, K055555_SOURCE_1 = 0x20, K055555_SOURCE_2 = 0x40, K055555_SOURCE_3 = 0x80 };

struct K055555 {                                    // part of a board's state
	uint8_t registers[K055555_REGISTERS];
};

#endif
