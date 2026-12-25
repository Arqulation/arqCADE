/* Copyright (c) David Haywood, Phil Stroffolino
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's namco/namco_c169roz.cpp (BSD-3-Clause). */

// Namco's C169, which shows a field of 4096 by 4096 dots twice, each time turned, tilted and as large as the program likes, one of them with other
// numbers for each line where that is asked for. Its tiles have 256 colors, and their outline is in a ROM of its own.

#ifndef ARQCADE_NAMCOROZ_H
#define ARQCADE_NAMCOROZ_H

#include "../tiles.h"

enum { NAMCO_C169_CONTROLS = 16 };

struct NamcoC169View {             // how a board has it wired
	const uint8_t *tiles, *masks;  // 256 bytes a tile, and 32 bytes with a bit for each dot that is drawn
	uint32_t count, maskCount;
	uint32_t (*tile)(uint16_t code, unsigned field);  // which of them a code of the map stands for; NULL: that number
	uint32_t words;                // its memory's size, a power of two
	uint16_t base;                 // the first color's number
	uint8_t banks;                 // a mask for the number of its 256 colors: 7 or 15
	uint32_t (*mask)(uint16_t code, unsigned field);  // which outline; NULL: that of the code itself
};
// The fields whose place among the layers (0 to 15) is this one. marks: gets mark for each dot that is drawn
void namcoC169Draw(struct ArcCanvas* c, uint8_t* marks, uint8_t mark, const uint16_t* ram, const uint16_t control[NAMCO_C169_CONTROLS],
	const struct NamcoC169View* v, unsigned layer);

#endif
