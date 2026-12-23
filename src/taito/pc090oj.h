/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's taito/pc090oj.cpp (BSD-3-Clause). */

// Taito's PC090OJ: 256 sprites of 16 x 16 dots.

#ifndef ARQCADE_PC090OJ_H
#define ARQCADE_PC090OJ_H

#include <stdbool.h>
#include <stdint.h>

enum { PC090_RAM = 0x4000, PC090_WORDS = 0x400, PC090_WIDTH = 320, PC090_LINES = 256, PC090_DRAWN = 0x80 };
struct Pc090Rom {           // how one is wired up
	const uint8_t* dots;    // 128 bytes each, a line after another, the left dot in the upper half of a byte
	uint32_t count;
	uint16_t colors;        // how many sets of 16 there are, a power of two
	int8_t y;
	bool delayed;           // it draws the list as it was when the last picture was done
};
struct Pc090 {              // part of a board's state
	uint16_t ram[PC090_RAM / 2];
	uint16_t before[PC090_WORDS];
};

// Draws them over lines `top` to `bottom` - 1 of a picture. A dot is hidden where `over` has any of the bits in `under`, and marks
// its place there, so that no sprite after it shows through.
void pc090Draw(const struct Pc090* p, const struct Pc090Rom* rom, unsigned bank, uint8_t under, int top, int bottom,
	uint16_t picture[PC090_LINES][PC090_WIDTH], uint8_t over[PC090_LINES][PC090_WIDTH]);
void pc090Blank(struct Pc090* p);  // the picture is done

#endif
