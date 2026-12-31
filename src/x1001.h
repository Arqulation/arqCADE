/* Copyright (c) Luca Elia, David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's devices/video/x1_001.cpp (BSD-3-Clause). */

// Seta's X1-001 and X1-002: 512 sprites of 16 x 16 dots, and up to sixteen columns of 2 x 16 more, each column with a place of its own,
// which games use as a background. Boards of Seta's and of Taito's have the pair.

#ifndef ARQCADE_X1001_H
#define ARQCADE_X1001_H

#include <stdbool.h>
#include <stdint.h>

enum { X1001_CODES = 0x2000, X1001_LINES = 0x300, X1001_WIDTH = 512, X1001_HEIGHT = 256 };
struct X1001 {                     // part of a board's state
	uint16_t codes[X1001_CODES];   // two banks: numbers and turns, places across and colors, and the columns' of both
	uint8_t lines[X1001_LINES];    // the sprites' places down; from 0x200 on the columns'
	uint8_t control[4];
	uint8_t opaque;                // bit 7: the columns' dots of 0 are drawn too
	uint8_t spare[3];
};
struct X1001Rom {
	const uint64_t* tiles;         // sixteen lines each, the left dot in the lowest half byte
	uint32_t count;
	uint16_t bank;                 // how far on the second bank is
	uint16_t top, bottom, width;   // the lines and dots of its picture that are seen
	int8_t down, downTurned;       // where the sprites are, by a board's wiring, and turned over; and the columns
	int8_t backDown, backDownTurned;
	int8_t across, acrossTurned;   // the sprites again, to the right
	int8_t backAcross, backAcrossTurned;  // and the columns
	bool banked;                   // two bits of a sprite's color say which 16,384 tiles its number is one of
	bool together;                 // at the blank the columns are copied the same way as the sprites
	uint16_t color;                // the first color
};

void x1001Power(struct X1001* x);
void x1001Blank(struct X1001* x, const struct X1001Rom* rom);  // on boards that have the pair copy one bank to the other at each blank, if the program lets it
void x1001Draw(const struct X1001* x, const struct X1001Rom* rom, uint16_t picture[X1001_HEIGHT][X1001_WIDTH]);  // over what is there
void x1001DrawLines(const struct X1001* x, const struct X1001Rom* rom, int from, int to, uint16_t picture[X1001_HEIGHT][X1001_WIDTH]);  // without the last

#endif
