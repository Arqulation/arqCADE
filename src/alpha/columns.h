/* Copyright (c) Bryan McPhail, Acho A. Tang, Nicola Salmoria
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's shared/alpha68k_spr.cpp (BSD-3-Clause). */

// The objects of Alpha Denshi's and SNK's 68000 boards before the Neo Geo, and of a copy of them: nothing but columns of 32 tiles of 16 by 16 dots,
// which begin anywhere and go round after 512 lines. There are 32 of them in each of three groups.

#ifndef ARQCADE_ALPHA_COLUMNS_H
#define ARQCADE_ALPHA_COLUMNS_H

#include "../tiles.h"

enum { COLUMNS_WORDS = 0x2000 };          // of their RAM: where the columns are, and from 800 on each group's tiles, a color and a number for each
struct ColumnsLook {
	uint8_t fine;                     // how many of the lowest bits of a column's place across are the highest of its word for the place down
	const struct ArcTiles* (*look)(uint16_t tile, uint8_t color, struct ArcCell* cell);  // what a tile of theirs looks like, and out of which tiles
	int16_t left, top;                // the canvas's first dot
};
// The columns of group 1, 2 or 3 from `first` on up to `end` (of 32), a later one over an earlier
void columnsDraw(struct ArcCanvas* c, const uint16_t* ram, const struct ColumnsLook* how, unsigned group, unsigned first, unsigned end, bool turned);

#endif
