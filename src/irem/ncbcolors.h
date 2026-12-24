/* Copyright (c) Carlos A. Lozano
 * Copyright (c) Luca Elia, Olivier Galibert
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's nichibutsu/terracre.cpp, galivan.cpp and cop01.cpp (BSD-3-Clause). */

// What the pictures of Nichibutsu's boards from 1985 on have in common: 256 colors out of three PROMs of four bits, a map's tiles whose eight lower and
// eight upper pens each choose one of four rows of colors, and sprites of 16x16 in two halves of the ROMs, whose pens go through a PROM.

#ifndef ARQCADE_IREM_NCBCOLORS_H
#define ARQCADE_IREM_NCBCOLORS_H

#include "../board.h"
#include "../tiles.h"

enum { NCB_COLORS = 256, NCB_LOOKUP = 0x300 };  // where the sprites' PROM comes in "proms"
void ncbColors(const uint8_t* proms, uint32_t colors[NCB_COLORS]);
void ncbBanked(uint16_t pens[16][16], unsigned first, unsigned clear);  // first: the first of the 64 colors; clear: the pen that isn't drawn, or 16
// By the sprite's color, and 16 times what a PROM says for its number: the row of the lower pens and, from bit 2 on, that of the upper ones
void ncbBodyPens(const uint8_t* lookup, uint16_t pens[256][16], unsigned clear);
bool ncbTiles(struct ArcTiles* t, const char* tag, unsigned side);      // 8 or 16 dots: the lower half of a byte is the left dot
bool ncbBodies(struct ArcTiles* t, const char* tag, const uint8_t order[4]);  // where the first four dots of a line are: 0 and 1 in one half's byte, 2 and 3

#endif
