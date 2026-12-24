/* Copyright (c) David Graves
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's taito/wgp.cpp (BSD-3-Clause). */

// The road and the sprites of Taito's racing board of 1989: three backgrounds of 16 x 16 tiles, each of whose lines has a place, a
// size and colors of its own, and sprites of any size, put together from pieces that a RAM lists. All of it is one picture, which
// is then shown at an angle: the rider leans, and the world tilts. (MAME shows it upright, and smaller than it is.)

#ifndef ARQCADE_PIV_H
#define ARQCADE_PIV_H

#include <stdbool.h>
#include <stdint.h>

enum { PIV_RAM = 0x18000, PIV_OBJECTS = 0xE000, PIV_WIDTH = 320, PIV_LINES = 256 };
struct PivRom {
	const uint8_t* tiles;       // sixteen dots in eight bytes, the left one in the lowest half byte
	const uint8_t* pieces;      // the sprites', the same
	uint32_t tileCount, pieceCount;
};
struct Piv {                    // part of a board's state
	uint16_t ram[PIV_RAM / 2];
	uint16_t objects[PIV_OBJECTS / 2];
	uint16_t control[16];
	uint16_t turn[8];           // how the picture is turned
	uint16_t turnAt;            // the next of those to be written
	uint16_t spare[3];
};

void pivTurn(struct Piv* p, unsigned n, uint16_t data);  // a write to the port of what turns it
// The picture from line `top` to the last. (upright: as MAME has it, whatever the board has been told)
void pivShow(const struct Piv* p, const struct PivRom* rom, int top, bool upright, uint16_t picture[PIV_LINES][PIV_WIDTH]);

#endif
