/* Copyright (c) Nicola Salmoria
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's taito/pc090oj.cpp (BSD-3-Clause). */

#include "pc090oj.h"

#include <string.h>

enum { CONTROL = 0xDFF, UPRIGHT = 1 };  // (a word of its RAM; without that bit the picture is turned over)

static uint64_t rowOf(const uint8_t* from, bool turned) {
	uint64_t dots = 0;
	for (unsigned i = 0; i < 8; i++) {
		dots = dots << 8 | from[i];
	}
	if (turned) {
		dots = __builtin_bswap64(dots);
		dots = (dots >> 4 & 0x0F0F0F0F0F0F0F0F) | (dots & 0x0F0F0F0F0F0F0F0F) << 4;
	}
	return dots;
}

void pc090Draw(const struct Pc090* p, const struct Pc090Rom* rom, unsigned bank, uint8_t under, int top, int bottom,
	uint16_t picture[PC090_LINES][PC090_WIDTH], uint8_t over[PC090_LINES][PC090_WIDTH]) {
	const uint16_t* const list = rom->delayed ? p->before : p->ram;
	bool const upright = p->ram[CONTROL] & UPRIGHT;
	for (const uint16_t* s = list; s < list + PC090_WORDS; s += 4) {
		int x = s[3] & 0x1FF, y = s[1] & 0x1FF;
		x -= x > 0x140 ? 0x200 : 0, y -= y > 0x140 ? 0x200 : 0;
		x = upright ? x : PC090_WIDTH - 16 - x, y = (upright ? y : PC090_LINES - 16 - y) + rom->y;
		bool const turnedX = !(s[0] & 0x4000) == !upright, turnedY = !(s[0] & 0x8000) == !upright;
		if (x <= -16 || x >= PC090_WIDTH || y + 16 <= top || y >= bottom) {
			continue;
		}
		const uint8_t* const dots = rom->dots + (s[2] & 0x1FFFu) % rom->count * 128;
		uint16_t const color = (uint16_t) ((((s[0] & 15u) | bank) & (rom->colors - 1u)) << 4);
		for (int line = y < top ? top - y : 0; line < 16 && y + line < bottom; line++) {
			uint64_t row = rowOf(dots + (turnedY ? 15 - line : line) * 8, turnedX);
			uint16_t* const to = picture[y + line];
			uint8_t* const there = over[y + line];
			for (int at = x; row; at++, row <<= 4) {
				unsigned const dot = row >> 60;
				if (!dot || at < 0 || at >= PC090_WIDTH || (there[at] & PC090_DRAWN)) {
					continue;
				}
				to[at] = there[at] & under ? to[at] : (uint16_t) (color | dot);
				there[at] |= PC090_DRAWN;
			}
		}
	}
}

void pc090Blank(struct Pc090* p) {
	memcpy(p->before, p->ram, sizeof(p->before));
}
