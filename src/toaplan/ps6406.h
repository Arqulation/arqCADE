/* Copyright (c) David Haywood, Paul Priest
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's psikyo/psikyosh_v.cpp and psikyosh.h (BSD-3-Clause). */

// Psikyo's PS6406B, the video chip of the boards PS3, PS5 and PS5v2. It has 64 KiB in 32 banks: the sprites with their list, maps of tiles, and
// tables with a value for each line. Each of its four layers is a map that is chosen, moved, enlarged, made transparent and put before or behind
// the sprites, all of it for the whole picture or line by line. Sprites have up to 16 x 16 tiles and any size. Below everything a color for each
// line, and somewhere between the layers another one that the picture is mixed with.

#ifndef ARQCADE_PS6406_H
#define ARQCADE_PS6406_H

#include <stddef.h>
#include <stdint.h>

enum { PS6406_WIDTH = 320, PS6406_LINES = 240, PS6406_COLORS = 0x1400, PS6406_SPRITES = 0x400 };
struct Ps6406 {                                // part of a board's state
	uint16_t ram[0x8000];
	uint16_t color[2 * PS6406_COLORS];     // red and green, then blue
	uint16_t zoom[0x100];                  // for each of the sprites' sizes: how far apart in the tiles two dots of the screen are, in 1/1024
	uint16_t regs[0x10];
	uint16_t sprite[PS6406_SPRITES][6];    // those of the list at the last blank
	uint32_t sprites;
	uint32_t spare;
};
struct Ps6406Rom {
	const uint8_t* data;
	uint32_t size;
};

void ps6406List(struct Ps6406* v);             // at a blank, after the picture: it reads the sprites' list for the next
void ps6406Draw(const struct Ps6406* v, const struct Ps6406Rom* rom, uint32_t* to, unsigned lines);
void ps6406Loaded(struct Ps6406* v);

#endif
