/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// Namco's CUS42 and CUS43: two maps of 64 by 32 characters of eight colors with their own memory, moved by any number of dots. What they show is mirrored
// by the board, and where they start depends on the board as well.

#ifndef ARQCADE_CUS4X_H
#define ARQCADE_CUS4X_H

#include "../tiles.h"

enum { CUS4X_RAM = 0x2000 };
struct Cus4x {                       // part of a board's state
	uint8_t ram[CUS4X_RAM];          // two bytes a character: the number, then its two highest bits and, with all bits, the color
	uint16_t x[2];
	uint8_t y[2], spare[2];
};
struct Cus4xView {                   // how a board has them wired
	struct ArcTiles tiles[2];        // each map's characters
	uint32_t (*tile)(unsigned map, uint32_t tile);  // which one a number means, or NULL
	int left, turnedLeft, top, turnedTop;           // MAME's offsets: left is the first map's, the other lies two dots further to the right
	int column, line;                // the first ones that are seen
};

void cus4xMove(struct Cus4x* c, unsigned map, unsigned at, uint8_t data);  // its three registers
// One of the maps with the colors 0 to 2047, eight for each of 256 sets; the last of each set is clear, or (solid) drawn as well
void cus4xDraw(struct ArcCanvas* to, const struct Cus4x* c, const struct Cus4xView* v, unsigned map, bool solid, bool turned);

#endif
