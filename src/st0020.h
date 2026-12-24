/* Copyright (c) Luca Elia, David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's seta/st0020.cpp (BSD-3-Clause). */

// Seta's ST-0020: sprites of any size, and four maps of tiles of 16x16 dots, all from 4 MB of RAM that it fills from ROMs of its own.

#ifndef ARQCADE_ST0020_H
#define ARQCADE_ST0020_H

#include <stddef.h>
#include <stdint.h>

enum { ST0020_DOTS = 0x400000, ST0020_BANK = 0x100000, ST0020_SPRITES = 0x40000, ST0020_REGS = 0x80 };
struct St0020 {                               // part of a board's state; so are its ST0020_DOTS bytes of tiles, which the board keeps apart
	uint16_t sprites[ST0020_SPRITES];         // and the maps
	uint16_t regs[ST0020_REGS];
};

static inline uint8_t* st0020Seen(const struct St0020* s, uint8_t* dots) {  // the megabyte of the tiles that the processor sees
	return dots + (s->regs[0x8A / 2] & 3u) * (size_t) ST0020_BANK;
}
void st0020Write(struct St0020* s, uint8_t* dots, const uint8_t* rom, size_t size, unsigned reg, uint16_t data, uint16_t mask);
// Draws lines from to to - 1 over what is there; pitch: from one line to the next. Colors of 15 bits
void st0020Draw(const struct St0020* s, const uint8_t* dots, int width, int from, int to, uint16_t* picture, size_t pitch);

#endif
