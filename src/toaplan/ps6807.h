/* Copyright (c) David Haywood, Paul Priest
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's psikyo/psikyo4.cpp, psikyo4_v.cpp and psikyo4.h (BSD-3-Clause). */

// Psikyo's PS6807, the video chip of the board PS4: sprites of up to 16 x 16 tiles of 16 x 16 dots and nothing else, for two screens. Each sprite
// is on one of them. Each screen has a color behind the sprites and a brightness.

#ifndef ARQCADE_PS6807_H
#define ARQCADE_PS6807_H

#include <stdint.h>

enum { PS6807_WIDTH = 320, PS6807_COLORS = 0x800 };
struct Ps6807 {                                // part of a board's state
	uint16_t sprite[0x3800 / 2];           // the sprites, and the list that they are drawn in
	uint16_t color[2 * PS6807_COLORS];     // red and green, then blue
	uint16_t regs[0x10];                   // from 3FE0 on
};
struct Ps6807Rom {
	const uint8_t* data;
	uint32_t size;
};

// One screen (0 or 1) into a picture that is `wide` dots wide
void ps6807Draw(const struct Ps6807* v, const struct Ps6807Rom* rom, unsigned screen, uint32_t* to, unsigned wide, unsigned lines);

#endif
