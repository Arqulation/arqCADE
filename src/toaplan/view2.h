/* Copyright (c) Luca Elia, David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's kaneko/kaneko_tmap.cpp (BSD-3-Clause). */

// Kaneko's VIEW2: two maps of 32 x 32 tiles of 16 x 16 dots, each tile with one of eight places in the order of what is in front, and each of the
// 512 lines of a map with a scroll of its own besides the map's.

#ifndef ARQCADE_VIEW2_H
#define ARQCADE_VIEW2_H

#include "../tiles.h"

enum { VIEW2_WORDS = 0x2000, VIEW2_REGISTERS = 16 };
struct View2 {                          // part of a board's state
	uint16_t memory[VIEW2_WORDS];       // plain memory for the processor: the second map, the first, their lines' scrolls in the same order
	uint16_t registers[VIEW2_REGISTERS];
};
struct View2Wiring {
	struct ArcTiles tiles;
	uint32_t (*tile)(unsigned map, uint32_t tile);  // which it is in the ROMs; NULL for the number itself
	uint16_t colors;                    // its first
	int16_t right, down;                // the map's dot at the picture's corner
	int16_t turnedRight, turnedDown;    // and what is added to that when a map is turned
	bool turns;                         // the bits that turn them mean the opposite
	uint8_t chip, chips;                // which of the board's it is: their tiles are in the same order
};

bool view2Load(struct View2Wiring* w, const char* tag);
// Which tiles' priority a sprite sees for each of view2Line's depths; `under`: to a sprite the second chip's tiles are all of the lowest
enum { VIEW2_DEPTHS = 32 };
void view2Levels(uint8_t* levels, unsigned chips, bool under);
// The picture's line y, over what is there: for each dot its color, and how far in front it is, 0 for nothing or the first of a
// chip's maps at the back
void view2Line(const struct View2* v, const struct View2Wiring* w, int y, int width, uint16_t* dots, uint8_t* front);

#endif
