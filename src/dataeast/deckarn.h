/* Copyright (c) Bryan McPhail, David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's dataeast/deckarn.cpp (BSD-3-Clause). */

// The sprites of Data East's boards of 1986 and 1987: 16 by 16 dots, or 16 by 32.

#ifndef ARQCADE_DECKARN_H
#define ARQCADE_DECKARN_H

#include "../tiles.h"

enum { DECKARN_WIDTH = 256 };  // of a line

// A list of sprites of four words each into the lines from top on, up to bottom. A dot is its color's number above its own, or 0 for none. Of two
// the later is over the earlier.
void deckarnTile(const struct ArcTiles* tiles, uint32_t code, uint8_t color, bool flipX, bool flipY, int x, int y, int top, int bottom,
	uint8_t (*lines)[DECKARN_WIDTH]);  // one of them; color: in the upper four bits
void deckarnDraw(const uint16_t* list, unsigned words, const struct ArcTiles* tiles, bool flipped, int top, int bottom, uint8_t (*lines)[DECKARN_WIDTH]);

#endif
