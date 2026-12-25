/* Copyright (c) Phil Stroffolino, Aaron Giles, Alex W. Jackson
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's namco/namco_c45road.cpp (BSD-3-Clause). */

// Namco's C45, a road: a picture of 1024 by 8192 dots, made of tiles in its memory, of which each line of the screen shows one, wherever, however wide
// and as far to the front as the program likes.

#ifndef ARQCADE_NAMCOROAD_H
#define ARQCADE_NAMCOROAD_H

#include "../tiles.h"

enum { NAMCO_ROAD_WORDS = 0x10000 };   // its memory: the map, 1000 tiles, and what each line shows

struct NamcoRoadView {
	uint16_t pens[256];                // of the 64 colors' four dots, or ARC_CLEAR
	int left;                          // where a line that begins at 0 begins in the canvas
};

// The lines of one place among the layers (0 to 15). marks: gets mark for every dot that is drawn, on boards that need it, or NULL
void namcoRoadDraw(struct ArcCanvas* c, uint8_t* marks, uint8_t mark, const uint16_t ram[NAMCO_ROAD_WORDS], const struct NamcoRoadView* v, unsigned layer);

#endif
