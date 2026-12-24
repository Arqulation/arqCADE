/* Copyright (c) Bryan McPhail, David Haywood, Phil Stroffolino
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's shared/namco_c355spr.cpp (BSD-3-Clause). */

// Namco's C355, which draws a list of up to 256 sprites. Each is a shape of up to 16 by 16 tiles of 16 by 16 dots, made as wide and as high as it
// is told to be, inside one of 16 windows. The tables may be anywhere in a board's memory, and what a sprite's priority means is left to it.

#ifndef ARQCADE_C355_H
#define ARQCADE_C355_H

#include <stdbool.h>
#include <stdint.h>

enum C355Part {
	C355_SPRITES,      // 8 words each: shape, tiles' offset, x, y, width and height (each with the bit for mirrored), and what else
	C355_LIST,         // a word each: which sprite, and whether it is the last
	C355_WINDOWS,      // 4 words each: left, right, top, bottom
	C355_SHAPES,       // 4 words each: its first tile's place, how many across and down, and how far its middle is from its corner
	C355_TILES,        // a word each
};
struct C355 {
	uint16_t (*read)(enum C355Part part, unsigned word);
	uint32_t (*tile)(uint32_t code);       // which one the board makes of it; may be NULL
	int (*priority)(unsigned word);        // of a sprite, by its seventh word: 0 to 15, or less than 0 if it isn't drawn
	const uint8_t* dots;                   // the tiles, a byte a dot
	uint32_t tiles;
	uint8_t clear;                         // the transparent number
	uint16_t colors, step;                 // so many colors of so many numbers each
	bool cut;                              // a tile's part of a dot is cut off, not rounded
	int left, right, top, bottom;          // what is drawn of the picture, the last ones too
	uint16_t width;                        // of its lines in memory
};
enum { C355_NONE = 0xFFFF };               // of a dot that no sprite has; else the priority is in the upper four bits
void c355Draw(const struct C355* c, uint16_t* dots);

#endif
