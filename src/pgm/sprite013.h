/* Copyright (c) Luca Elia
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's atlus/sprite013.cpp (BSD-3-Clause). */

// NEC's 013 draws sprites into a picture of its own, while the one before it is shown. A sprite is a rectangle of up to 31 by 31 blocks of
// 16 by 16 dots, that come one line after the other in the ROM. It can be made smaller or larger, and then each of its dots is still drawn
// once at most: a sprite made larger has gaps. The time it has for a picture is limited: what comes too late in the list isn't drawn.

#ifndef ARQCADE_SPRITE013_H
#define ARQCADE_SPRITE013_H

#include <stdbool.h>
#include <stdint.h>

enum { SPRITE013_LIST = 0x2000, SPRITE013_REGS = 0x40, SPRITE013_WIDE = 512, SPRITE013_HIGH = 240 };  // a list and the registers in words
struct Sprite013Of {              // what is around it on a board
	const uint8_t* dots;          // a byte to a dot
	uint32_t size, mask;          // how many there are, and the address lines of them all
	bool plain;                   // the sprites are of the kind without a size
	int16_t y;                    // how far down each is moved
	int16_t wide, high;           // the screen, beyond which a sprite takes no time and which it is turned over in
	int16_t left, width, height;  // what is seen of it
	uint32_t clocks;              // the time it has for a picture
};
// Clears what is seen and draws a list there. A dot is its number, its color from bit 8 on and its priority from bit 14 on; 0 where there is none.
void sprite013Draw(uint16_t picture[SPRITE013_HIGH][SPRITE013_WIDE], const struct Sprite013Of* of, const uint16_t* list, const uint16_t* regs);

#endif
