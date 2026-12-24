/* Copyright (c) Bryan McPhail, David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's dataeast/decbac06.cpp and dataeast/decmxc06.cpp (BSD-3-Clause). */

// Data East's BAC 06, which draws one map of tiles, and its MXC 06, which draws sprites: the picture of its boards from 1987 to 1990. What is
// over what is left to PALs beside them, so both give the dots of a line as they come out: a color's number in the upper four bits and a dot's
// in the lower four.

#ifndef ARQCADE_BAC06_H
#define ARQCADE_BAC06_H

#include "../tiles.h"

enum { BAC06_WIDTH = 256 };       // of a line
enum Bac06Part { BAC06_CONTROL, BAC06_SCROLL, BAC06_COLUMNS, BAC06_ROWS, BAC06_MAP };
struct Bac06 {                    // part of a board's state
	uint16_t map[2][0x1000];      // (the second only on boards with that much RAM)
	uint16_t rows[0x200], columns[0x40];
	uint16_t control[4], scroll[4];
};
struct Bac06Look {                // how the chip is wired
	const struct ArcTiles *small, *large;  // its tiles of 8 by 8 dots and of 16 by 16; NULL: the board has only the others
	uint8_t wide;                 // the maps of large tiles are twice as wide (1), or four times (2)
	bool plain;                   // no scrolling by lines or columns
	bool turned;                  // its large tiles are the other way round than elsewhere
};
uint16_t bac06Read(const struct Bac06* b, enum Bac06Part part, unsigned word);
void bac06Write(struct Bac06* b, enum Bac06Part part, unsigned word, uint16_t data, uint16_t mask);
bool bac06Flipped(const struct Bac06* b);  // it asks for the whole picture to be turned over
void bac06Line(const struct Bac06* b, const struct Bac06Look* look, bool flipped, int y, uint8_t dots[BAC06_WIDTH]);

// A list of sprites of four words each into the lines from top on, up to bottom; 0 is a dot of none. Of two the later is over the earlier.
// Some flicker: they are drawn in odd frames.
void mxc06Draw(const uint16_t* list, unsigned words, const struct ArcTiles* tiles, bool flipped, bool odd, int top, int bottom, uint8_t (*lines)[BAC06_WIDTH]);

#endif
