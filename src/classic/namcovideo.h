/* Copyright (c) Alex W. Jackson, David Haywood, Phil Stroffolino
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's namco/namco_c116.cpp and namco_c123tmap.cpp (BSD-3-Clause). */

// Two of Namco's chips for the picture: the C116, which has the colors and says which part of the picture is seen, and the C123 with its six maps, four that
// move and two that don't, of tiles with 256 colors whose outline is in a ROM of its own.

#ifndef ARQCADE_NAMCOVIDEO_H
#define ARQCADE_NAMCOVIDEO_H

#include "../tiles.h"

enum { NAMCO_C116_RAM = 0x8000, NAMCO_C116_COLORS = 0x2000, NAMCO_C116_BLACK = NAMCO_C116_COLORS };  // BLACK: the color outside of what is seen
struct NamcoC116 {                 // part of a board's state
	uint8_t ram[NAMCO_C116_RAM];   // in four parts, each 2 KiB of red, green and blue, and the registers' place
	uint16_t registers[8];
};
bool namcoC116IsRam(unsigned at);  // of the 32 KiB
uint8_t namcoC116Read(const struct NamcoC116* v, unsigned at);
void namcoC116Write(struct NamcoC116* v, unsigned at, uint8_t data);
void namcoC116Colors(const struct NamcoC116* v, uint32_t colors[NAMCO_C116_COLORS + 1]);
// Leaves only what is seen to be drawn in; false if that is nothing. column, line: of the canvas's first dot, as the chip counts
bool namcoC116Window(const struct NamcoC116* v, struct ArcCanvas* c, int column, int line);

enum { NAMCO_C123_WORDS = 0x8000, NAMCO_C123_CONTROLS = 0x20, NAMCO_C123_MAPS = 6 };
struct NamcoC123 {                 // part of a board's state
	uint16_t ram[NAMCO_C123_WORDS]; // as numbers, or as the bytes that an 8-bit processor has put there, high ones first
	uint16_t control[NAMCO_C123_CONTROLS];
};
struct NamcoC123View {             // how a board has it wired
	const uint8_t *tiles, *masks;  // 64 bytes a tile, and 8 bytes with a bit for each dot that is drawn
	uint32_t count, maskCount;
	uint32_t (*tile)(uint16_t code);   // which of them a code of the map stands for; NULL: that number
	uint32_t (*mask)(uint16_t code);
	uint16_t base;                 // the first color's number
	bool bytes, half;              // the memory is written in bytes; the fourth map is half as high, and the last two begin 2 KiB earlier
};
// The maps whose place among the layers (0 to 7) is this one. marks: gets mark for each dot that is drawn, or NULL
void namcoC123Draw(struct ArcCanvas* c, uint8_t* marks, uint8_t mark, const struct NamcoC123* m, const struct NamcoC123View* v, unsigned layer, bool turned);

#endif
