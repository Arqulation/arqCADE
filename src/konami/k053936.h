/* Copyright (c) David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's devices/video/k053936.cpp (BSD-3-Clause). */

// Konami's 053936: it goes through a large map in steps of its own for each dot and each line, so that the map is turned, made larger or smaller,
// and leaned over. The start and the steps are the same for the whole picture, or come from a table with an entry for each line.

#ifndef ARQCADE_K053936_H
#define ARQCADE_K053936_H

#include "picture.h"

enum { K053936_REGISTERS = 16, K053936_LINES = 512 };

struct K053936 {                                     // part of a board's state
	uint16_t registers[K053936_REGISTERS];
	uint16_t lines[K053936_LINES * 4];
};
struct K053936Cell {
	const uint8_t* dots;                             // of a tile
	uint32_t color;                                  // its first
	uint8_t turnX;                                   // 15 (of a small one 7) for one that is turned left to right; of a large one also 0xF0 for upside down
};
struct K053936Wiring {
	unsigned columns, rows;                          // of the map, in tiles: powers of two
	int right, down;                                 // how far the board's timing moves it
	bool small;                                      // tiles of 8 x 8 dots, not of 16 x 16
	bool endless;                                    // beyond the map's edges is the map again
	bool spills;                                     // or each time around downwards is a dot to the right, and to the right is nothing (MAME, for GX)
	bool noWindow;                                   // the picture's part that the registers name is all of it
	uint8_t clear;                                   // the number of the dots that aren't drawn
	bool clips;                                      // only the map's dots within these are seen, which the board says
	uint16_t fromX, toX, fromY, toY;                 // (with the last ones)
	void (*cell)(unsigned column, unsigned row, struct K053936Cell* c);
};

void k053936Draw(const struct K053936* k, const struct K053936Wiring* w, struct KonamiPicture* p, bool solid, uint8_t mark);  // solid: with those dots

#endif
