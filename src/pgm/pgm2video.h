/* Copyright (c) David Haywood, Xing Xing, Andreas Naive
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's igs/pgm2_v.cpp and pgm2.cpp (BSD-3-Clause). */

// IGS's 037, the video chip of the PGM2: a background of 64 x 32 tiles of 32 x 32 dots, a text layer of 96 x 64 tiles of 8 x 8, and sprites of any size
// that can shrink and grow. A sprite has a mask of one bit a dot and the colors of the dots that are set, one behind the other, in two ROMs.
//
// At the start of the vertical blank the chip draws its list of sprites into a frame of its own, which is shown with the next picture. Each dot of it has
// one sprite's color and priority, so a sprite that lies behind the background can hide one that lies before it.

#ifndef ARQCADE_PGM2VIDEO_H
#define ARQCADE_PGM2VIDEO_H

#include <stdbool.h>
#include <stdint.h>

enum { PGM2_WIDE = 512, PGM2_HIGH = 240 };
enum { PGM2_LIST = 0x2000, PGM2_BACK = 0x2000, PGM2_TEXT = 0x6000, PGM2_LIST_COLORS = 0x4000, PGM2_BACK_COLORS = 0x2000, PGM2_TEXT_COLORS = 0x800, PGM2_ZOOM = 0x200,
	PGM2_LINES = 0x400, PGM2_REGS = 0x40 };  // bytes
enum { PGM2_BACK_SCROLL = 0, PGM2_TEXT_SCROLL = 2, PGM2_SPRITE_KEY = 14 };  // registers, as longwords: scrolls have x in their low half and y in the high one
struct Pgm2Video {               // part of a board's state: the chip's memories as longwords in the host's order
	uint32_t list[PGM2_LIST / 4], back[PGM2_BACK / 4], text[PGM2_TEXT / 4];
	uint32_t listColors[PGM2_LIST_COLORS / 4], backColors[PGM2_BACK_COLORS / 4], textColors[PGM2_TEXT_COLORS / 4];
	uint32_t zoom[PGM2_ZOOM / 4], lines[PGM2_LINES / 4], regs[PGM2_REGS / 4];
	uint32_t shownList[PGM2_LIST / 4], shownZoom[PGM2_ZOOM / 4];  // what the chip's frame of sprites was drawn from
	uint32_t shownKey;           // and what the masks were xored with
	uint32_t spare;
};
struct Pgm2Rom {                 // sizes: powers of two, in bytes
	uint8_t *tiles, *backs, *masks, *colors;
	uint32_t tilesSize, backsSize, masksSize, colorsSize;
	bool plain;                  // they have been deciphered already
};

void pgm2RomDecode(struct Pgm2Rom* rom);       // the sprites' ROMs, whose lines are wired and scrambled
void pgm2Latch(struct Pgm2Video* v);           // at the blank's start
void pgm2Picture(const struct Pgm2Video* v, const struct Pgm2Rom* rom, unsigned wide, unsigned high, uint32_t* to);

#endif
