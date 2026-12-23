/* Copyright (c) Bryan McPhail, ywy, 12Me21
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's taito/taito_f3_v.cpp (BSD-3-Clause). */

// Taito's TC0630FDP: four backgrounds of 16 x 16 tiles, a layer of 8 x 8 ones or of plain dots, and sprites, all with what each of
// their lines does in a RAM of its own: where it is, how large, how it is cut, how it goes over the others and how far it lets
// them through.

#ifndef ARQCADE_TC0630FDP_H
#define ARQCADE_TC0630FDP_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum { TC0630_WIDTH = 320, TC0630_LINES = 256, TC0630_COLORS = 0x2000, TC0630_SPRITES = 0x400 };
enum { TC0630_WIDE = 0x80 };     // the backgrounds are 64 tiles across, not 32, and half as many
struct Tc0630Rom {
	const uint8_t* tiles;    // a byte a dot, 256 a tile
	const uint8_t* pieces;   // the sprites', the same
	uint32_t tileCount, pieceCount;
	int top, bottom;         // the lines that are seen
	uint8_t late;            // how many frames the sprites are behind their list
};
struct Tc0630 {              // part of a board's state
	uint16_t sprites[0x8000];
	uint16_t fields[0x6000], text[0x1000], characters[0x1000];  // (one after the other, as the processor has them)
	uint16_t lines[0x8000];
	uint16_t dots[0x8000];
	uint16_t control[16];        // where the layers are, and TC0630_WIDE in the last
	uint8_t turned, bank, trails, planes;  // what the sprites' list last chose
	uint32_t count;
	struct Tc0630Sprite {    // a list that is drawn a frame later
		int32_t x, y;        // in 1/256 of a dot
		uint32_t number;
		uint16_t wide, high;  // a dot's size, the same
		uint8_t color, flips;
		uint8_t spare[2];
	} list[TC0630_SPRITES];
	uint16_t drawn[TC0630_LINES][TC0630_WIDTH];  // the sprites, before they are mixed with the rest
};

// A byte a dot from the ROMs as they are: four bits a dot, and two more in the other (NULL for none). malloc'd.
enum Tc0630Kind { TC0630_TILES, TC0630_PIECES };
uint8_t* tc0630Decode(enum Tc0630Kind kind, const uint8_t* low, size_t size, const uint8_t* high, size_t highSize);
// The frame's end: the picture, a line to `pitch` dots of `to` from the first that is seen on. colors: their RAM, two words each
void tc0630Show(struct Tc0630* t, const struct Tc0630Rom* rom, const uint16_t* colors, uint32_t* to, size_t pitch);
void tc0630Loaded(struct Tc0630* t);

#endif
