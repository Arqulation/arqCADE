/* Copyright (c) Nicola Salmoria
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's taito/tc0100scn.cpp (BSD-3-Clause). */

// Taito's TC0100SCN: two backgrounds of 8 x 8 tiles from ROM, whose lines scroll each on its own (and the second's columns too),
// and a layer of text whose characters are in its RAM. The TC0620SCC is the same with six bits to a dot of its tiles.

#ifndef ARQCADE_TC0100SCN_H
#define ARQCADE_TC0100SCN_H

#include <stdbool.h>
#include <stdint.h>

enum { TC0100_RAM = 0x14000, TC0100_TEXT = 2, TC0100_LAYERS = 3, TC0100_JOINED = 64 };  // (the last: bytes of a tile)
// How one is wired up: its ROM, and where a board's picture starts in its own
struct Tc0100Rom {
	const uint8_t* tiles;
	uint32_t count;
	const uint8_t* joined;  // the TC0620SCC's two ROMs as tc0100Joined makes them, of `count` tiles; or NULL
	bool oneBit;            // the ROM has a bit to a dot, not four
	bool second;            // the second of two, whose picture is 2 dots and 7 lines from the first's
	int8_t wideX;           // or this many dots from it, while the backgrounds are of twice the width
	int8_t x, y;
	int8_t turnedX, turnedTextX, turnedTextY;  // the same when the picture is turned over
	uint16_t colors[TC0100_LAYERS];            // where each layer's start
};
struct Tc0100 {             // part of a board's state
	uint16_t ram[TC0100_RAM / 2];
	uint16_t control[8];
	uint16_t bank;          // the upper bit of every tile's number, where the board has it
	uint16_t banked;        // it has
	uint16_t spare[2];
};

bool tc0100RomSet(struct Tc0100Rom* rom, const uint8_t* tiles, uint32_t size, bool oneBit);  // false for no ROM at all
// A TC0620SCC's dots have six bits: four in one ROM, and two in another. This gives a byte for each, in new memory (NULL: there is none).
uint8_t* tc0100Joined(const uint8_t* tiles, const uint8_t* high, uint32_t count);
void tc0100Write(struct Tc0100* t, unsigned n, uint16_t data, uint16_t mask);  // to its registers
static inline unsigned tc0100Bottom(const struct Tc0100* t) {  // which background is behind the other
	return t->control[6] >> 3 & 1;
}
// Draws `width` dots of a layer's line over `line` (all of them, or those that aren't 0), and sets `bit` in `over` for each it draws.
void tc0100Line(const struct Tc0100* t, const struct Tc0100Rom* rom, unsigned layer, int y, int width, bool whole, uint16_t* line, uint8_t* over, uint8_t bit);

#endif
