/* Copyright (c) Luca Elia
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's jaleco/ms1_tmap.cpp (BSD-3-Clause). */

// The maps of Jaleco's Mega System 1 and of its driving games: a pair of gate arrays each, with 16 KiB of RAM and three registers. The third
// says how large the tiles are, and how the map's pages of 256 by 256 dots lie beside each other.

#ifndef ARQCADE_IREM_JALMAPS_H
#define ARQCADE_IREM_JALMAPS_H

#include "../tiles.h"

enum { JAL_MAP = 0x2000, JAL_CLEAR = 15, JAL_WIDEST = 256 };  // words; the number of a dot through which what is below can be seen; the widest line
struct JalMap {                 // part of a board's state
	uint16_t ram[JAL_MAP];
	uint16_t scroll[3];         // across, down, and how the map is laid out
	uint16_t bank;              // added to every tile's number, times 4096
};
struct JalMapWires {
	struct ArcTiles tiles;      // of 8 by 8 dots
	uint8_t small, large;       // the tiles that a number stands for, where it is one of 8 by 8 dots and where it is one of 16 by 16
	uint8_t colorBits;
};
bool jalMapLoad(struct JalMapWires* w, const char* tag, unsigned small, unsigned colorBits);  // false if the ROMs are missing
void jalMapPower(struct JalMap* m);
// The dots of a line, from the screen's column 0 on: a tile's color above its dot's number
void jalMapLine(const struct JalMap* m, const struct JalMapWires* w, unsigned line, uint16_t* to, unsigned width);

#endif
