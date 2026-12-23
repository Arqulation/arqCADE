/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's taito/pc080sn.cpp (BSD-3-Clause). */

// Taito's PC080SN: two backgrounds of 8 x 8 tiles, whose lines scroll each on its own. The TC0100SCN came after it.

#ifndef ARQCADE_PC080SN_H
#define ARQCADE_PC080SN_H

#include <stdbool.h>
#include <stdint.h>

enum { PC080_RAM = 0x10000 };
struct Pc080Rom {           // how one is wired up
	const uint8_t* tiles;   // 32 bytes each, a line after another, the left dot in the upper half of a byte
	uint32_t count;
	uint16_t colors;        // which bits of a tile's color it has
	uint8_t clear[2];       // the dot of each background's that shows what is behind
	bool upward;            // it is told how far down the other way around
	bool still;             // the second background's place down is 0 whatever it is told
	bool wide;              // the backgrounds are of twice the width, and no line has a scroll of its own
};
struct Pc080 {              // part of a board's state
	uint16_t ram[PC080_RAM / 2];
	uint16_t control[8];    // each background's place across, each one's down, and bit 0 turns the picture over
};

void pc080Write(struct Pc080* p, unsigned n, uint16_t data, uint16_t mask);  // n: as in control
// Draws `width` dots of a background's line over `line` (all of them, or those that aren't clear), and sets `bit` in `over` for each.
void pc080Line(const struct Pc080* p, const struct Pc080Rom* rom, unsigned layer, int y, int width, bool whole, uint16_t* line, uint8_t* over, uint8_t bit);

#endif
