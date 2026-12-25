/* Copyright (c) David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's kaneko/kaneko_rlespr.cpp (BSD-3-Clause). */

// Kaneko's sprites of 1995 and later (the SPCII-A and SPCII-B, or CG24143 and CG24173): up to 64 by 64 dots, packed in their ROM as runs, and
// drawn smaller than they are there or stretched. The chips fill one of two pictures from the list while the screen shows the other.

#ifndef ARQCADE_RLESPR_H
#define ARQCADE_RLESPR_H

#include <stdbool.h>
#include <stdint.h>

enum { RLE_WIDTH = 320, RLE_HEIGHT = 240, RLE_SPRITE_WORDS = 8, RLE_REGISTERS = 16 };
struct RleSprites {                     // part of a board's state
	uint16_t dots[2][RLE_HEIGHT][RLE_WIDTH];  // a dot's color, of 64 times 256, and from bit 14 on its place in front; 0 in the lower byte is none
	uint8_t shown;                      // the picture that was made last
	uint8_t spare[7];
};
struct RleWiring {
	const uint8_t* rom;
	uint32_t size;                      // a power of 2
	uint8_t low;                        // which halfword of a 32-bit word has its lower bits
	int16_t right, down;                // the first dot's place, in dots
};

// Makes the next picture from a list of that many sprites and the chip's 16 registers, both of 32-bit words as pairs of halfwords
void rleDraw(struct RleSprites* s, const struct RleWiring* w, const uint16_t* list, unsigned sprites, const uint16_t* registers);
static inline const uint16_t* rleLine(const struct RleSprites* s, int y) {
	return s->dots[s->shown & 1][y];
}

#endif
