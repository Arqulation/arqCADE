/* Copyright (c) Luca Elia, Paul Priest, David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's devices/video/tmap038.cpp and atlus/cave_v.cpp (BSD-3-Clause). */

#include "tile038.h"

#include <string.h>

enum { TURN_OFF = 0x8000, BY_LINE = 0x4000, LARGE = 0x2000 };  // registers 0 (across) and 1 (down), beside 9 bits of scroll; LARGE only in 1

void tile038Line(const struct Tile038* t, const struct Tile038Of* of, unsigned lessX, unsigned lessY, int line, uint16_t* dots, uint8_t* marks) {
	bool const turnX = !(t->regs[0] & TURN_OFF), turnY = !(t->regs[1] & TURN_OFF);
	bool const large = !of->smallOnly && t->regs[1] & LARGE;
	unsigned const down = (t->regs[1] & 0x1FFu) - lessY + (unsigned) of->y[turnY] + (unsigned) (turnY ? of->high - 1 - line : line);
	const uint16_t* const own = t->ram + TILE038_LINES + ((down + (unsigned) of->lineY[turnY]) & 0x1FF) * 2;
	unsigned across = (t->regs[0] & 0x1FFu) - lessX + (unsigned) of->x[turnX][large] + (unsigned) (turnX ? of->wide - 1 - of->left : of->left);
	across += !of->smallOnly && t->regs[0] & BY_LINE ? own[0] : 0;
	unsigned const row = (!of->smallOnly && t->regs[1] & BY_LINE ? own[1] : down) & 0x1FF;
	across &= 0x1FF;

	unsigned column = across >> 3;
	int x = turnX ? (int) (across & 7) - 7 : -(int) (across & 7);
	for (; x < of->width; x += 8, column = (column + (turnX ? 63 : 1)) & 63) {
		const uint16_t* entry;
		uint32_t tile;
		if (large) {
			entry = t->ram + TILE038_LARGE + ((row >> 4) * 32 + (column >> 1)) * 2;
			tile = entry[1] * 4u + (row >> 3 & 1) * 2 + (column & 1);
		} else {
			entry = t->ram + (of->smallOnly ? 0 : TILE038_SMALL) + ((row >> 3) * 64 + column) * 2;
			tile = (entry[0] & 3u) << 16 | entry[1];
			tile += tile < 0x10000 ? of->bank : 0;
		}
		if (tile >= of->tiles) {
			tile %= of->tiles;
		}
		const uint8_t* const from = of->dots + (size_t) tile * 64 + (row & 7) * 8;
		uint64_t all;
		memcpy(&all, from, sizeof(all));
		if (!all) {
			continue;
		}
		unsigned const mark = (entry[0] >> 14) + 1u, first = of->pens[entry[0] >> 8 & 63];
		for (int i = 0; i < 8; i++) {
			unsigned const dot = from[turnX ? 7 - i : i];
			if (dot && mark >= marks[x + i]) {
				dots[x + i] = (uint16_t) (first + dot);
				marks[x + i] = (uint8_t) mark;
			}
		}
	}
}
