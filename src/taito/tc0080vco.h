/* Copyright (c) Nicola Salmoria, Yochizo
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's taito/tc0080vco.cpp and taito/taito_h_v.cpp (BSD-3-Clause). */

// Taito's TC0080VCO: two backgrounds of 16 x 16 tiles that can be made larger and smaller, a layer of text whose characters are in its
// RAM, and sprites of up to 4 x 4 of the same tiles, each looked up in its RAM too. All of it is in one RAM, its registers as well.

#ifndef ARQCADE_TC0080VCO_H
#define ARQCADE_TC0080VCO_H

#include <stdbool.h>
#include <stdint.h>

enum {
	TC0080_RAM = 0x21000, TC0080_SPRITES = 0x20400, TC0080_REGS = 0x20800,
	TC0080_WIDTH = 512, TC0080_HEIGHT = 448,  // the most of its picture that a board shows, from its first dot
	TC0080_TEXT = 2, TC0080_TEXT_COLOR = 0x200,
};
struct Tc0080Rom {
	uint64_t* tiles;        // sixteen lines each, the left dot in the lowest half byte
	uint32_t count;
	uint16_t top, bottom, left, right;  // the part of its picture that is seen
};
enum Tc0080Which { TC0080_ALL, TC0080_LATE, TC0080_EARLY, TC0080_MARKED, TC0080_UNMARKED };  // (the last two: by a bit of each)

void tc0080RomSet(struct Tc0080Rom* rom, uint8_t* tiles, uint32_t size);  // turns the ROM's bytes around, once
// Draws background 0 or 1 or the text over a picture; all of it, or the dots that aren't 0.
void tc0080Layer(const uint16_t* ram, const struct Tc0080Rom* rom, unsigned layer, bool whole, uint16_t picture[TC0080_HEIGHT][TC0080_WIDTH]);
void tc0080Sprites(const uint16_t* ram, const struct Tc0080Rom* rom, enum Tc0080Which which, bool ownHeight, uint16_t picture[TC0080_HEIGHT][TC0080_WIDTH]);

#endif
