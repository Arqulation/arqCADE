/* Copyright (c) Bryan McPhail, David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's shared/decospr.cpp (BSD-3-Clause). */

#include "decocopy.h"

void decoCopyDraw(struct ArcCanvas* c, const struct DecoCopy* s, const uint16_t* list, bool odd) {
	uint16_t pens[32];
	for (unsigned at = 0; at < DECOCOPY_WORDS; at += 4) {
		unsigned const y = list[at], x = list[at + 2], color = (x >> 9 & 31) % s->colors;
		unsigned const tallBit = y >> (s->other ? 9 : 10) & 1, lowBit = y >> (s->other ? 12 : 9) & 1;
		int const tall = 1 << (tallBit << 1 | lowBit), columns = y & 0x800 ? 2 : 1;
		bool const flipX = (y & 0x2000) != 0, flipY = (y & 0x4000) != 0;
		int left = (int) (x + (unsigned) s->right) & 0x1FF, top = (int) (y + (unsigned) s->down) & 0x1FF;
		if (y >> (s->other ? 10 : 12) & odd) {
			continue;
		}
		left = 304 - (left >= 320 ? left - 512 : left), top = 240 - (top >= 256 ? top - 512 : top);
		left = s->turned ? 304 - left : left;
		for (unsigned i = 0; i < s->pens; i++) {
			pens[i] = i ? (uint16_t) (s->base + color * s->pens + i) : ARC_CLEAR;
		}
		for (int row = 0; row < tall; row++) {
			uint32_t const tile = list[at + 1] + (uint32_t) (flipY ? tall - 1 - row : row);
			for (int column = 0; column < columns; column++) {
				arcDraw(c, s->tiles, tile - (uint32_t) (column * tall), pens, flipX != s->turned, flipY, left - 16 * column, top - 16 * (tall - 1 - row));
			}
		}
	}
}
