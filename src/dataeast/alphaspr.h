/* Copyright (c) Angelo Salese, Bryan McPhail, Acho A. Tang, Nicola Salmoria
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's shared/alpha68k_spr.cpp and shared/alpha68k_palette.cpp (BSD-3-Clause). */

// The sprites and the colors of Alpha Denshi's 68000 boards and of SNK's of 1988, from which those of the Neo Geo come. A sprite is a column of 32
// tiles, 512 dots high; three banks of 32 of them lie over each other.
#pragma once

#include "../board.h"
#include "../tiles.h"

enum { ALPHA_OBJECT_WORDS = 0x4000, ALPHA_GROUPS = 256 };

struct AlphaSprites {
	const struct ArcTiles* tiles;
	const uint16_t* ram;           // the whole of it; the upper half of every other word reads as ones
	uint16_t (*pens)[16];
	uint16_t groupMask, tileMask;  // which bits of a tile's look and number count
	uint16_t acrossBit, downBit;   // and which one turns it over, or 0
	uint8_t fine;                  // how many bits of a column's place across lie with its place down: 4, or 1
	bool late;                     // the last column of the first bank is under everything, a line lower
	bool turned;
};
// The colors: 5 bits each, and one that takes a little off all three. Color 0 is the reference: everything is darker while it isn't black.
struct AlphaHues {
	uint16_t* words;               // part of the board's state, as the next one
	uint8_t* dim;                  // a bit for each: it was written, or put anew, while the reference wasn't black
	unsigned count;
};
void alphaHueWrite(const struct AlphaHues* h, unsigned n, uint16_t data, uint16_t mask);
void alphaHuesMake(const struct AlphaHues* h, uint32_t* hues);

// The picture of these boards: the sprites under 32 by 32 letters, in the last color where neither is. It shows the sprites as they are when its beam is
// there, so it is made a band at a time.
enum { ALPHA_SIDE = 256, ALPHA_TOP = 16, ALPHA_HEIGHT = 224, ALPHA_LINES = 264, ALPHA_LINE_DOTS = 384 };
struct AlphaPicture {
	struct AlphaSprites sprites;
	struct AlphaHues hues;
	const struct ArcTiles* text;
	struct ArcCell (*letter)(unsigned column, unsigned row);
};
void alphaPictureStart(void);                      // when the board is switched on
// A word of the sprites' memory, whose first one `ram` is, written while the beam is in that line from the blank's start
void alphaPictureWrite(const struct AlphaPicture* p, uint16_t* ram, unsigned n, uint16_t data, uint16_t mask, unsigned line);
void alphaPictureShow(const struct AlphaPicture* p);  // when the frame ends
