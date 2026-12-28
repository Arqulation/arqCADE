/* Copyright (c) Alex W. Jackson, David Haywood, Phil Stroffolino
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's namco/namco_c116.cpp and namco_c123tmap.cpp (BSD-3-Clause). */

#include "namcovideo.h"

#include "../simd.h"

// --- C116 ---

enum { PART = 0x1800, PAGE = 0x7FF };                 // which of the three colors an address is of, and where in it

bool namcoC116IsRam(unsigned at) {
	return (at & PART) != PART;
}

uint8_t namcoC116Read(const struct NamcoC116* v, unsigned at) {
	at &= NAMCO_C116_RAM - 1;
	return namcoC116IsRam(at) ? v->ram[at] : (uint8_t) (v->registers[at >> 1 & 7] >> (at & 1 ? 0 : 8));
}

void namcoC116Write(struct NamcoC116* v, unsigned at, uint8_t data) {
	at &= NAMCO_C116_RAM - 1;
	if (namcoC116IsRam(at)) {
		v->ram[at] = data;
		return;
	}
	uint16_t* const r = &v->registers[at >> 1 & 7];
	*r = (uint16_t) (at & 1 ? (*r & 0xFF00) | data : (*r & 0xFF) | data << 8);
}

void namcoC116Colors(const struct NamcoC116* v, uint32_t colors[NAMCO_C116_COLORS + 1]) {
	for (unsigned i = 0; i < NAMCO_C116_COLORS; i++) {
		const uint8_t* const red = &v->ram[(i >> 11) << 13 | (i & PAGE)];
		colors[i] = (uint32_t) red[0] << 16 | (uint32_t) red[0x800] << 8 | red[0x1000];
	}
	colors[NAMCO_C116_BLACK] = 0;
}

bool namcoC116Window(const struct NamcoC116* v, struct ArcCanvas* c, int column, int line) {
	int const left = v->registers[0] - 1 - column, right = v->registers[1] - 1 - column;
	int const top = v->registers[2] - 0x11 - line, bottom = v->registers[3] - 0x11 - line;
	c->left = left > 0 ? left : 0, c->right = right < c->width ? right : c->width;
	c->top = top > 0 ? top : 0, c->bottom = bottom < c->height ? bottom : c->height;
	return c->left < c->right && c->top < c->bottom;
}

// --- C123 ---

enum { WIDE = 64, FIXED = 4, FIXED_COLUMNS = 36, FIXED_AT = 8, HIDDEN = 8, LAYERS = 0x10, PENS = 0x18 };  // LAYERS, PENS: the control registers

static uint16_t wordAt(const struct NamcoC123* m, bool bytes, unsigned at) {
	const uint8_t* const two = (const uint8_t*) &m->ram[at];
	return bytes ? (uint16_t) (two[0] << 8 | two[1]) : m->ram[at];
}

static void mapDraw(struct ArcCanvas* c, uint8_t* marks, uint8_t mark, const struct NamcoC123* m, const struct NamcoC123View* v, unsigned map, bool turned) {
	static const uint8_t ahead[FIXED] = { 48, 46, 45, 44 };   // dots that each map is ahead of the picture
	bool const moves = map < FIXED;
	unsigned const first = moves ? map << 12 : (v->half ? 0x3800 : 0x4000) + (map & 1) * 0x400 + FIXED_AT;
	unsigned const columns = moves ? WIDE : FIXED_COLUMNS, down = moves && !(map == 3 && v->half) ? 511 : 255;
	int x0 = 0, y0 = 0;
	if (moves) {
		const uint16_t* const r = &m->control[4 * map];
		int const x = v->bytes ? (r[0] & 0xFF) << 8 | (r[1] & 0xFF) : r[1], y = v->bytes ? (r[2] & 0xFF) << 8 | (r[3] & 0xFF) : r[3];
		x0 = turned ? -(288 + ahead[map] + x) : ahead[map] + x, y0 = turned ? -(224 + 24 + y) : 24 + y;
	}
	uint16_t const pens = (uint16_t) (v->base + ((m->control[PENS + map] & 7u) << 8));
	int const step = turned ? -1 : 1;
	for (int y = c->top; y < c->bottom; y++) {
		unsigned const line = (unsigned) ((turned ? c->height - 1 - y : y) + y0) & down, row = first + (line >> 3) * columns;
		uint16_t* const to = c->dots + y * c->width;
		uint8_t* const marked = marks ? marks + y * c->width : NULL;
		for (int x = c->left; x < c->right;) {
			unsigned const along = (unsigned) ((turned ? c->width - 1 - x : x) + x0) & 511, in = along & 7;
			int const next = x + (int) (turned ? in + 1 : 8 - in), end = next < c->right ? next : c->right;
			uint16_t const code = wordAt(m, v->bytes, row + (along >> 3));
			uint8_t const mask = v->masks[(v->mask ? v->mask(code) : code) % v->maskCount * 8 + (line & 7)];
			if (mask) {
				const uint8_t* from = &v->tiles[(size_t) ((v->tile ? v->tile(code) : code) % v->count) * 64 + (line & 7) * 8 + in];
				if (end - x == 8) {
					dotsOutlined(from - (turned ? 7 : 0), mask, turned, pens, mark, to + x, marked ? marked + x : NULL);
					x = end;
				}
				for (unsigned bit = 0x80u >> in; x < end; x++, from += step, bit = turned ? bit << 1 : bit >> 1) {
					if (mask & bit) {
						to[x] = (uint16_t) (pens + *from);
						if (marked) {
							marked[x] = mark;
						}
					}
				}
			}
			x = end;
		}
	}
}

void namcoC123Draw(struct ArcCanvas* c, uint8_t* marks, uint8_t mark, const struct NamcoC123* m, const struct NamcoC123View* v, unsigned layer, bool turned) {
	for (unsigned map = 0; map < NAMCO_C123_MAPS; map++) {
		unsigned const how = m->control[LAYERS + map];
		if ((how & 7) == layer && !(how & HIDDEN)) {
			mapDraw(c, marks, mark, m, v, map, turned);
		}
	}
}
