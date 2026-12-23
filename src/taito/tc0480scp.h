/* Copyright (c) Nicola Salmoria
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's taito/tc0480scp.cpp (BSD-3-Clause). */

// Taito's TC0480SCP: four backgrounds of 16 x 16 tiles from ROM, each of any size and with lines that scroll on their own (two of
// them with lines each of its own size too), and a layer of text whose characters are in its RAM.

#ifndef ARQCADE_TC0480SCP_H
#define ARQCADE_TC0480SCP_H

#include <stdbool.h>
#include <stdint.h>

enum { TC0480_RAM = 0x10000, TC0480_TEXT = 4, TC0480_LAYERS = 5 };
struct Tc0480Rom {
	const uint8_t* tiles;
	uint32_t count;
	uint16_t colors;        // where its colors start
	int8_t x, y, textX, textY, turnedX, turnedY;
};
struct Tc0480 {             // part of a board's state
	uint16_t ram[TC0480_RAM / 2];
	uint16_t control[24];
};

bool tc0480RomSet(struct Tc0480Rom* rom, const uint8_t* tiles, uint32_t size);  // false for no ROM at all
void tc0480Write(struct Tc0480* t, unsigned n, uint16_t data, uint16_t mask);   // to its registers
uint16_t tc0480Order(const struct Tc0480* t);  // the four backgrounds' numbers from the back to the front, four bits each
// (whole: a background's dots that are 0 as well)
void tc0480Line(const struct Tc0480* t, const struct Tc0480Rom* rom, unsigned layer, int y, int width, bool whole, uint16_t* line, uint8_t* over, uint8_t bit);

#endif
