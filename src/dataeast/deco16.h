/* Copyright (c) Bryan McPhail
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's dataeast/deco16ic.cpp (BSD-3-Clause). */

// Data East's chips 55, 56, 74 and 141, which are one but for how the tiles behind them are encrypted: two playfields of tiles each, that scroll
// by lines and by columns, and can be put together to one of 256 colors. What is over what is left to the board, so a line comes out as the
// numbers of its dots' colors.

#ifndef ARQCADE_DECO16_H
#define ARQCADE_DECO16_H

#include "../tiles.h"
#include "../simd.h"

enum { DECO16_SOLID = 0x8000 };    // of a dot: it isn't its tile's transparent one
enum Deco16Part { DECO16_CONTROL, DECO16_ROWS, DECO16_MAP };

struct Deco16 {                    // part of a board's state
	uint16_t map[2][0x1000];
	uint16_t rows[2][0x400];       // what each line scrolls by, and from 200 on each column
	uint16_t control[8];
};

struct Deco16Look {                // how one of the two playfields is wired
	const struct ArcTiles *small, *large;  // its tiles of 8 by 8 dots, and of 16 by 16
	uint16_t smallColors, largeColors;     // where their colors begin
	uint8_t mask;                  // which bits of a tile's color reach the colors
	uint8_t planes;                // of its tiles: 4, 5 or 8
	bool narrow, tall;             // its map is 32 tiles wide, not 64; or 64 high, not 32
	uint8_t rows;                  // whose rows it scrolls by: 0 or 1, or 2 for none
	int8_t moved[2];               // to the right, as it is and with the picture turned over
	uint32_t (*bank)(unsigned bits);                  // which tiles its register's eight bits choose; may be NULL
	void (*tile)(uint32_t* code, unsigned* color);    // what else the board does to a tile; may be NULL
};

uint16_t deco16Read(const struct Deco16* d, unsigned field, enum Deco16Part part, unsigned word);
void deco16Write(struct Deco16* d, unsigned field, enum Deco16Part part, unsigned word, uint16_t data, uint16_t mask);

// A line of a playfield; false if it is switched off, and then dots stay as they are
bool deco16Line(const struct Deco16* d, unsigned field, const struct Deco16Look* look, bool flipped, int y, unsigned width, uint16_t* dots);
// A line of both of them as one, whose tiles are large and scroll as the first says. mix: a color's number out of theirs, or NULL
bool deco16Both(const struct Deco16* d, const struct Deco16Look looks[2], bool flipped, int y, unsigned width, Dots (*mix)(Dots one, Dots two),
	uint16_t* dots);

#endif
