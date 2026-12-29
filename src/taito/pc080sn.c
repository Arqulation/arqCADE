/* Copyright (c) Nicola Salmoria
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's taito/pc080sn.cpp (BSD-3-Clause). */

#include "pc080sn.h"
#include "../simd.h"

enum { TURNED = 1, ROW_SCROLL = 0x2000, WIDE_CODES = 0x2000, SECOND = 0x4000 };
enum { MOST = 1024 };                                // dots of a line

void pc080Write(struct Pc080* p, unsigned n, uint16_t data, uint16_t mask) {
	p->control[n & 7] = (uint16_t) ((p->control[n & 7] & ~mask) | (data & mask));
}

void pc080Line(const struct Pc080* p, const struct Pc080Rom* rom, unsigned layer, int y, int width, bool whole, uint16_t* line, uint8_t* over, uint8_t bit) {
	const uint16_t* const map = p->ram + layer * SECOND;
	bool const turned = p->control[4] & TURNED;
	unsigned const screenY = (unsigned) (turned ? 255 - y : y);
	unsigned const down = rom->upward ? 0u - p->control[2 + layer] : p->control[2 + layer];
	unsigned const row = (rom->still && layer ? screenY : screenY - down) & 511;
	unsigned const scrolled = rom->still && layer ? (row + down) & 511 : screenY;  // (each line's own scroll is by its place on the screen)
	unsigned x = rom->wide ? (turned ? 32u : 0u) - p->control[layer] : 16u - p->control[layer] - map[ROW_SCROLL + scrolled];
	unsigned const around = rom->wide ? 1023 : 511;
	uint32_t const clear = rom->clear[layer] * 0x11111111u;
	uint16_t room[MOST + 8], seen[MOST + 8];             // whole tiles, from the left or, if it is turned, from the right
	unsigned const inside = x & 7;
	Dots const all = (Dots) { 0 } + (uint16_t) (whole ? 0xFFFF : 0), none = { 0 };
	uint32_t any = whole;
	for (unsigned at = 0; at < inside + (unsigned) width; at += 8) {
		unsigned const across = (x + at) & around;
		const uint16_t* const tile = rom->wide ? map + (row >> 3) * 128 + (across >> 3) : map + 2 * ((row >> 3) * 64 + (across >> 3));
		unsigned const line8 = tile[0] & 0x8000 ? ~row & 7 : row & 7;
		const uint8_t* const from = rom->tiles + (tile[rom->wide ? WIDE_CODES : 1] & 0x3FFFu) % rom->count * 32 + line8 * 4;
		uint32_t const dots = (uint32_t) from[0] << 24 | (uint32_t) from[1] << 16 | (uint32_t) from[2] << 8 | from[3];
		any |= dots ^ clear;
		if (dots == clear && !whole) {
			dotsStore(seen + at, none);
			continue;
		}
		Dots const each = dotsOf(dots, !(tile[0] & 0x4000));
		dotsStore(seen + at, (Dots) (each != (none + rom->clear[layer])) | all);
		dotsStore(room + at, each | (uint16_t) ((tile[0] & rom->colors) << 4));
	}
	if (!any) {
		return;
	}
	int i = 0;
	for (; i + 8 <= width; i += 8) {
		unsigned const at = inside + (unsigned) (turned ? width - 8 - i : i);
		Dots dots = dotsLoad(room + at), where = dotsLoad(seen + at);
		dots = turned ? dotsReversed(dots) : dots, where = turned ? dotsReversed(where) : where;
		dotsStore(line + i, dotsPick(where, dots, dotsLoad(line + i)));
		dotsMark(over + i, where & bit);
	}
	for (; i < width; i++) {
		unsigned const at = inside + (unsigned) (turned ? width - 1 - i : i);
		line[i] = seen[at] ? room[at] : line[i];
		over[i] |= seen[at] ? bit : 0;
	}
}
