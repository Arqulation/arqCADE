/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// Data East's sprite chip 52 as many small boards of the nineties copied it: 256 sprites of four words each, one or two tiles wide and one to eight high.

#ifndef ARQCADE_DECOCOPY_H
#define ARQCADE_DECOCOPY_H

#include "../tiles.h"

enum { DECOCOPY_WORDS = 0x400 };
struct DecoCopy {
	const struct ArcTiles* tiles;
	uint16_t pens;               // of a color
	uint16_t base, colors;       // the first color's first pen, and how many colors there are
	int right, down;             // the board's own place for them
	bool turned;                 // every sprite is turned left to right
	bool other;                  // bits 10 and 12 have changed places
};
// Those that flash aren't seen in an odd frame.
void decoCopyDraw(struct ArcCanvas* c, const struct DecoCopy* s, const uint16_t* list, bool odd);

#endif
