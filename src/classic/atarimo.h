/* Copyright (c) Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's atari/atarimo.cpp (BSD-3-Clause). */

// Atari's motion objects, the sprites of its 68000 boards of 1984 to 1991: entries of four words that name the next one, in a list of their own for
// every band of a few lines (whose first entries the "slip" RAM has). What the bits of an entry mean is each board's own wiring.
//
// They are drawn into a picture of their own, which the board puts together with its maps dot by dot.

#ifndef ARQCADE_ATARIMO_H
#define ARQCADE_ATARIMO_H

#include "../tiles.h"

enum { ATARI_NO_OBJECT = ARC_CLEAR };      // a dot without an object. Those of objects have their color numbers in the low 12 bits,
enum { ATARI_PRIORITY = 12 };              // and the object's priority above them
enum { ATARI_COLOR = (1 << ATARI_PRIORITY) - 1 };

struct AtariMoWiring {
	bool linked, split;                    // an entry names the next one; its words are far apart, in four parts of the memory
	bool reversed;                         // the first entry of a list is drawn last
	bool byColumns;                        // an object's tiles go down first
	bool movesNext;                        // `beside` counts for the entry behind it
	uint16_t band, first;                  // lines that share a list, 0 for one list for all of them; and the line at which the first band begins
	uint16_t most;                         // entries that a list can have, 0 for as many as there are
	uint16_t colors;                       // the first color number
	uint16_t special;                      // what `isSpecial` reads as for entries that only the board looks at
	// Which bits of the four words are what
	uint16_t link[4], tile[4], tileHigh[4], color[4], colorHigh[4], x[4], y[4], width[4], height[4], flipX[4], flipY[4], priority[4];
	uint16_t beside[4];                    // it stands to the right of the one before it
	uint16_t still[4];                     // it doesn't scroll
	uint16_t isSpecial[4];
};
struct AtariMoPart {
	uint8_t word, shift;
	uint16_t mask;
};
struct AtariMo {                           // no part of a state: load it with the board
	const struct AtariMoWiring* w;
	const struct ArcTiles* tiles;
	// What the board makes of an entry's tile and color, where PROMs stand between; or NULL
	void (*look)(uint32_t* tile, unsigned* color, const struct ArcTiles** tiles);
	struct AtariMoPart link, tile, tileHigh, color, colorHigh, x, y, width, height, flipX, flipY, priority, beside, still, isSpecial;
	uint8_t tileBits, colorBits, bandShift;
	uint16_t entries, across, down;        // entries that a list can choose from; and the masks of places
};
struct AtariMoView {
	const uint16_t *list, *bands;          // the entries' memory from the bank in use on, and the bands' first ones
	int x, y;                              // the scroll
	int moved;                             // how far to the right all of them are
	int left, top;                         // the place that is seen in the picture's corner
};
void atariMoLoad(struct AtariMo* m, const struct AtariMoWiring* w, const struct ArcTiles* tiles);
void atariMoDraw(const struct AtariMo* m, const struct AtariMoView* v, struct ArcCanvas* to);  // on the lines from to->top to to->bottom, which it clears
// Objects of priority 4 and up stain what is behind them, from one with bit 1 to one with bit 2: `line` from its dot x on, whose objects are these
void atariMoStain(uint16_t* line, const uint16_t* objects, int x, int width);

#endif
