/* Copyright (c) Bryan McPhail, David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's shared/decospr.cpp (BSD-3-Clause). */

// Data East's chip 52, which draws a list of sprites of 16 by 16 dots, up to 8 of them high and 2 wide; the same with the other kind of list of its
// later boards; and the copies on other makers' boards. What it gives are a dot's number and all of its sprite's bits that aren't used here, from
// which the board makes its color and whether it is over the playfields.

#ifndef ARQCADE_DECO52_H
#define ARQCADE_DECO52_H

#include "../tiles.h"

enum { DECO52_WIDE = 320, DECO52_LINES = 256 };
struct Deco52Look {
	const struct ArcTiles* tiles;
	uint16_t width;                // of the picture: 256 or 320
	bool other;                    // the later kind of list
	bool copy;                     // a copy of the chip: high sprites may begin with any tile
	bool second;                   // the copy whose list has the height's upper bit and the flickering the other way round
	bool mirrored;                 // from right to left
	int16_t right, down;           // where the picture is, on some of the copies
};

// A list of so many words into dots, a picture of DECO52_LINES lines, of which those from top on up to bottom are drawn. A dot is 0 or its number,
// with above it from bit 8 on the color: of the first kind of list the last word's upper seven bits, and the first word's highest as an eighth
// (bit 15 of a dot); of the other the third word's lower eight. Of two sprites the later is over the earlier. Some flicker: they are there in even
// frames only.
void deco52Draw(const uint16_t* list, unsigned words, const struct Deco52Look* look, bool flipped, bool odd, int top, int bottom, uint16_t* dots);

#endif
