/* Copyright (c) Nicola Salmoria
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's taito/pc080sn.cpp (BSD-3-Clause). */

#include "pc080sn.h"

enum { TURNED = 1, ROW_SCROLL = 0x2000, WIDE_CODES = 0x2000, SECOND = 0x4000 };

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
	int const step = turned ? -1 : 1;
	int at = turned ? width - 1 : 0;
	for (int left = width; left > 0;) {
		unsigned const across = x & around, inside = across & 7;
		const uint16_t* const tile = rom->wide ? map + (row >> 3) * 128 + (across >> 3) : map + 2 * ((row >> 3) * 64 + (across >> 3));
		unsigned const line8 = tile[0] & 0x8000 ? ~row & 7 : row & 7;
		const uint8_t* const from = rom->tiles + (tile[rom->wide ? WIDE_CODES : 1] & 0x3FFFu) % rom->count * 32 + line8 * 4;
		uint32_t dots = (uint32_t) from[0] << 24 | (uint32_t) from[1] << 16 | (uint32_t) from[2] << 8 | from[3];
		if (tile[0] & 0x4000) {
			dots = __builtin_bswap32(dots);
			dots = (dots >> 4 & 0x0F0F0F0F) | (dots & 0x0F0F0F0F) << 4;
		}
		uint32_t seen = whole ? 0xFFFFFFFF : dots ^ clear;
		dots <<= 4 * inside, seen <<= 4 * inside;
		uint16_t const color = (uint16_t) ((tile[0] & rom->colors) << 4);
		int const some = (int) (8 - inside) < left ? (int) (8 - inside) : left;
		for (int i = 0, to = at; i < some && seen; i++, to += step, dots <<= 4, seen <<= 4) {
			if (seen >> 28) {
				line[to] = color | (uint16_t) (dots >> 28);
				over[to] |= bit;
			}
		}
		at += step * some, x += (unsigned) some, left -= some;
	}
}
