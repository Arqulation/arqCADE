/* Copyright (c) Luca Elia
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's jaleco/jaleco_zoomspr.cpp (BSD-3-Clause). */

// The sprites of Jaleco's driving games and of its machines with an arm or a hammer: up to 16 by 16 tiles of 16 dots, made larger or smaller together, each
// with a number from 0 to 7 that says between which of the other pictures it lies. Color 0 can be a shadow on what is below.

#ifndef ARQCADE_IREM_JALBODIES_H
#define ARQCADE_IREM_JALBODIES_H

#include "../tiles.h"

enum { JAL_BODY_WORDS = 0x800, JAL_BODY_WIDTH = 256, JAL_SHADOW = 0x4000 };  // of the list; of the picture; and the bit of a color in the shadow
struct JalBodyWires {
	struct ArcTiles tiles;
	uint16_t colors;            // the first one's number
	uint8_t palettes;           // how many, less one
	bool first;                 // the first board's list: a byte for each side's size, and places of nine bits
};

bool jalBodiesLoad(struct JalBodyWires* w, unsigned colors, unsigned palettes, bool first);  // false if the ROMs are missing
// Those with the numbers `from` to `to`, on the lines from `top` to before `bottom`; dots: the picture's line 0
void jalBodies(uint16_t* dots, int top, int bottom, const uint16_t* list, const struct JalBodyWires* w, unsigned from, unsigned to);

#endif
