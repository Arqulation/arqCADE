/* Copyright (c) Luca Elia, Paul Priest, David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's devices/video/tmap038.cpp and atlus/cave_v.cpp (BSD-3-Clause). */

// NEC's 038 makes one layer of a picture, 512 by 512 dots. It has two maps, one of tiles of 16 by 16 dots and one of 8 by 8, and shows one of
// them. Each line of the picture can have a scroll of its own, and can be any line of the map. A tile has one of 64 colors and four priorities.

#ifndef ARQCADE_TILE038_H
#define ARQCADE_TILE038_H

#include <stdbool.h>
#include <stdint.h>

// What its memory has where, in words: the map of large tiles (32 by 32, two words each), for each line its scroll and which line of the map
// it is, nothing that it reads, and the map of small tiles (64 by 64)
enum { TILE038_LARGE = 0, TILE038_LINES = 0x800, TILE038_SPARE = 0xC00, TILE038_SMALL = 0x2000, TILE038_WORDS = 0x4000 };
struct Tile038 {             // part of a board's state
	uint16_t ram[TILE038_WORDS];
	uint16_t regs[3];
	uint16_t spare;
};
struct Tile038Of {           // what is around it on a board
	const uint8_t* dots;     // the tiles, of 8 by 8 dots with a byte each; four make a large one
	uint32_t tiles;
	uint32_t bank;           // added to the number of a small tile below 10000
	uint16_t pens[64];       // the color number of each color's dot 0
	int16_t x[2][2];         // which dot of the map the picture's first one is when the scroll is 0: [turned over][large tiles]
	int16_t y[2], lineY[2];  // likewise which line, and which line's scroll it has: [turned over]
	int16_t wide, high;      // the screen that it is turned over in
	int16_t left, width;     // what is seen of it
	bool smallOnly;          // the board has the map of small tiles and nothing else, at the memory's start
};
enum { TILE038_MARGIN = 8 };  // the room that a line needs before its first dot and after its last

// Draws one line of it. dots: color numbers. marks: the priority of what is there, 1 to 4, or 0 for nothing; what is higher stays.
// lessX, lessY: what the board takes away from the scroll
void tile038Line(const struct Tile038* t, const struct Tile038Of* of, unsigned lessX, unsigned lessY, int line, uint16_t* dots, uint8_t* marks);
static inline bool tile038Seen(const struct Tile038* t) {
	return !(t->regs[2] & 0x10);
}
static inline unsigned tile038Order(const struct Tile038* t) {  // which layer is in front of which, for tiles of the same priority
	return t->regs[2] & 3;
}

#endif
