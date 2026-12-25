/* Copyright (c) David Haywood, Luca Elia, Yochizo, Jarek Parchanski
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's jaleco/jalblend.cpp, jaleco/argus_v.cpp and jaleco/psychic5.cpp (BSD-3-Clause). */

// How NMK's boards for Jaleco of 1986 to 1988 put a picture together. A color is two bytes: red and green, then blue and what its dots do to those under
// them: they take their place, or each gun's level is added to what is there, or taken from it. The rear map's colors all have one more color added or
// taken away before, and can be without a hue. The colors here have the three bits of the guns that take away, and the one that turns it on, on top.

#ifndef ARQCADE_IREM_JALBLEND_H
#define ARQCADE_IREM_JALBLEND_H

#include "../board.h"
#include "../tiles.h"

enum { JAL_SIDE = 256, JAL_NONE = 16 };  // the picture's width and height; and the number of clear dots in a map without any
struct JalCell {                         // what is at one place of a map
	uint32_t tile;
	const uint32_t* colors;              // the 16 of its dots
	bool flipX, flipY;
};

uint32_t jalColor(uint8_t first, uint8_t second);
uint32_t jalTint(uint32_t color, uint32_t with, bool gray);  // the rear map's: `with` is a color too
bool jalTilesLoad(struct ArcTiles* t, const char* tag, unsigned side);  // of 8 or 16 dots a side
// A map of so many columns and rows of tiles, seen from its dot (x, y) on
void jalMap(uint32_t* dots, const struct ArcTiles* t, unsigned columns, unsigned rows, unsigned x, unsigned y, unsigned clear,
	struct JalCell (*cell)(unsigned column, unsigned row));
void jalBody(uint32_t* dots, const struct ArcTiles* t, const struct JalCell* c, unsigned clear, int x, int y);  // one tile of a sprite
void jalShow(const uint32_t* dots, unsigned top, bool turned);  // as many lines as the picture has

#endif
