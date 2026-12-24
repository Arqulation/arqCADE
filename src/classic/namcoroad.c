/* Copyright (c) Phil Stroffolino, Aaron Giles, Alex W. Jackson
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's namco/namco_c45road.cpp (BSD-3-Clause). */

#include "namcoroad.h"

enum {
	ACROSS = 1024, DOWN = 8192, SHOWN = 704, TILES = 1000,            // SHOWN: how much of a line of the picture there is to be seen
	TILES_AT = 0x8000, LINES_AT = 0xFD00, FIRST = 15,                 // in words; FIRST: which entry is the screen's first line
	PLACE = 0, SOURCE = 0x100, SCROLL = 0x1FF, WIDTHS = 0x200,        // the tables from LINES_AT on
};

void namcoRoadDraw(struct ArcCanvas* c, uint8_t* marks, uint8_t mark, const uint16_t ram[NAMCO_ROAD_WORDS], const struct NamcoRoadView* v, unsigned layer) {
	const uint16_t* const lines = ram + LINES_AT;
	for (int y = 0; y < c->height; y++) {
		unsigned const at = (unsigned) y + FIRST, place = lines[PLACE + at], wide = lines[WIDTHS + at] & 0x3FF;
		if (place >> 12 != layer || !wide || y < c->top || y >= c->bottom) {
			continue;
		}
		unsigned const row = (unsigned) (lines[SOURCE + at] + lines[SCROLL]) % DOWN;
		const uint16_t *const map = ram + (row >> 4) * (ACROSS / 16), *const tiles = ram + TILES_AT + (row & 15) * 2;
		uint32_t const step = ((uint32_t) ACROSS << 16) / wide;
		uint32_t from = 0;
		int x = (int) ((place & 0xFFF) ^ 0x800) - 0x800 + v->left, end = x + (int) (((uint32_t) SHOWN << 16) / step);
		if (x < c->left) {
			from = step * (uint32_t) (c->left - x), x = c->left;
		}
		end = end > c->right ? c->right : end;
		uint16_t* const to = c->dots + y * c->width;
		for (; x < end; x++, from += step) {
			unsigned const dot = from >> 16, cell = map[dot >> 4 & (ACROSS / 16 - 1)];
			unsigned const word = tiles[(cell & 0x3FF) % TILES * 32 + (dot >> 3 & 1)] >> (~dot & 7);
			uint16_t const pen = v->pens[cell >> 10 << 2 | (word >> 7 & 2) | (word & 1)];
			if (pen != ARC_CLEAR) {
				to[x] = pen;
				if (marks) {
					marks[y * c->width + x] = mark;
				}
			}
		}
	}
}
