/* Copyright (c) Luca Elia, David Haywood, Angelo Salese
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's devices/video/imagetek_i4100.cpp (BSD-3-Clause). */

// Imagetek's I4100, I4220 and I4300: three layers, each a window that moves over a map larger than itself, 511 sprites of 8 to 64 dots a side that
// are made smaller or larger, and a unit that writes tile maps from a packed form in the picture ROMs. The tiles in the maps are numbers in a table,
// whose 512 entries give 16 tiles of the ROMs and their color each. The two later chips have tiles of 16 dots a side and of 256 colors too.

#ifndef ARQCADE_I4100_H
#define ARQCADE_I4100_H

#include "../board.h"

enum I4100Kind { I4100, I4220, I4300 };
enum { I4100_SPACE = 0x80000, I4100_MAP = 0x10000, I4100_COLORS = 0x1000, I4100_SPRITES = 0x800, I4100_WIDEST = 384, I4100_HIGHEST = 240 };

struct I4100 {                      // part of a board's state
	uint16_t map[3][I4100_MAP];
	uint16_t scratch[0x1000];       // of no known use
	uint16_t colors[I4100_COLORS];
	uint16_t sprites[I4100_SPRITES];
	uint16_t shown[I4100_SPRITES];  // the sprites of the picture before, on boards that show those
	uint16_t table[0x400];
	uint16_t blit[7];
	uint16_t window[3][2], scroll[3][2];  // each layer's: down, then across
	uint16_t count;                 // of the sprites
	uint16_t priorities;            // of the sprites
	uint16_t left, top;             // of the sprites
	uint16_t spriteColors;
	uint16_t order;                 // of the layers, two bits each: 0 the first
	uint16_t behind;                // the color where nothing is
	uint16_t middleX, middleY;      // half the picture's size, less one
	uint16_t bank;                  // of the ROMs' window
	uint16_t control;
	uint16_t lines, dots;           // what its timing is set to; not used
	uint8_t asked, masked;          // interrupts, a bit each
	uint8_t unlocked;               // its timing can be written
	uint8_t level[8], vector[8];    // of each interrupt on the I4300
	uint8_t spare[3];
	uint32_t work;                  // that unpacking the last map took: bytes read and places written
};
struct I4100Wiring {
	enum I4100Kind kind;
	const uint8_t* rom;
	uint32_t size;
	int width, height;              // of the picture
	int right[3], down[3];          // how far each layer is off
	int turnedWidth, turnedHeight;  // MAME's layers turn around the middle of this, or 0 for the picture's
	bool late;                      // the sprites shown are those of the picture before
};
// What a write does that the board has to know of
enum { I4100_BLITS = 1, I4100_ASKS = 2, I4100_PINS = 4, I4100_SHOWS = 8 };

void i4100Power(struct I4100* v);
void i4100Map(struct I4100* v, struct Arc68kBus* bus, uint32_t base);      // its plain memories, into the 68000's pages
uint16_t i4100Read(const struct I4100* v, const struct I4100Wiring* w, uint32_t at);  // the rest, by the place in its 512 KB
unsigned i4100Write(struct I4100* v, const struct I4100Wiring* w, uint32_t at, uint16_t data, uint16_t mask);
bool i4100Changes(const struct I4100* v, const struct I4100Wiring* w, uint32_t at, uint16_t data, uint16_t mask);  // that write would change the picture

void i4100Ask(struct I4100* v, unsigned n);    // interrupt n: 0 the picture's blank, 1 a line's, 2 or 3 the packed maps' unit, others the board's
void i4100Quiet(struct I4100* v, unsigned n);
unsigned i4100Level(const struct I4100* v, const struct I4100Wiring* w);  // what it asks for: 0 or 1, or the I4300's level
void i4100Blank(struct I4100* v);              // the picture is over: the next one's sprites are taken

// Lines from to to (without it) of the picture into arcPicture. under: draws what lies between the color where nothing is and the layers, or NULL
void i4100Draw(const struct I4100* v, const struct I4100Wiring* w, int from, int to, void (*under)(uint16_t* dots, uint8_t* marks, int from, int to));

#endif
