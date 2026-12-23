/* Copyright (c) Angelo Salese, Olivier Galibert
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later AND GPL-2.0-or-later
 *
 * After MAME's devices/machine/tc009xlvc.cpp (LGPL-2.1-or-later). */

// Taito's TC0090LVC: a Z80 and all of a picture in one chip. Two backgrounds of 64 x 32 tiles from ROM, a text layer whose
// characters are in RAM, 125 sprites, or in place of them all a picture of 512 x 256 dots; and 256 colors. The Z80 (which the board
// runs, as it runs its others) sees the RAM of all this through four windows of 4 KB.

#ifndef ARQCADE_TC0090LVC_H
#define ARQCADE_TC0090LVC_H

#include "../board.h"

enum { TC0090_WIDTH = 320, TC0090_TOP = 16, TC0090_HEIGHT = 224, TC0090_COLORS = 256, TC0090_BLACK = 256 };
struct Tc0090 {                  // part of a board's state
	uint8_t video[0x10000];      // characters; from 0x8000 on the backgrounds, the text and the sprites
	uint8_t dots[0x20000];
	uint8_t color[0x200];
	uint8_t sprites[0x400];      // the sprites as they were at the last blank
	uint8_t regs[0x100];
	uint8_t vector[3], enable;   // what each of its three interrupts puts on the bus, and which are on
	uint8_t window[4], bank;
	uint8_t spare[7];
};
struct Tc0090Rom {
	const uint32_t* tiles;       // eight lines each, the left dot in the lowest half byte
	uint32_t count;
};

void tc0090Rom(struct Tc0090Rom* rom, uint8_t* data, uint32_t size);  // sets the lines out as above, where they are
void tc0090Power(struct Tc0090* t);
void tc0090Windows(struct Tc0090* t, struct ArcZ80Bus* bus);          // after one is moved, or a state is put back
void tc0090Draw(const struct Tc0090* t, const struct Tc0090Rom* rom, unsigned more, uint16_t picture[TC0090_HEIGHT][TC0090_WIDTH]);
                                                                      // more: is ored into the tiles' numbers
void tc0090Blank(struct Tc0090* t);                                   // after tc0090Draw

#endif
