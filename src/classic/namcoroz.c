/* Copyright (c) David Haywood, Phil Stroffolino
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's namco/namco_c169roz.cpp (BSD-3-Clause). */

#include "namcoroz.h"

#include "../simd.h"

enum {
	FIELDS = 2, EACH = 8, SIDE = 4096, HIDDEN = 0x8000, BY_LINES = 0x8000,
	LINES_AT = 0xE080 / 2, GROUP = 0x100 / 2,   // the numbers for each line, eight words of them, in groups of eight lines
	AHEAD = 36, ABOVE = 3,                      // dots of the picture between where its numbers count from and what is seen
};
struct Turn {                                   // in 1/65536 of a dot
	uint32_t x, y, acrossX, acrossY, downX, downY;
	uint32_t size, left, top;                   // the part of the field that is shown again and again
	uint16_t color;
	uint8_t layer;
};

static int32_t step(uint16_t word) {            // twelve bits and a sign, which is above three others
	return (int16_t) (word & 0x8000 ? word | 0xF000 : word & 0x0FFF);
}
static struct Turn turnOf(const uint16_t w[EACH], const struct NamcoC169View* v) {
	int32_t const acrossX = step(w[2]), acrossY = step(w[3]), downX = step(w[4]), downY = step(w[5]);
	int32_t const x = (int16_t) w[6] * 16 + AHEAD * acrossX + ABOVE * downX, y = (int16_t) w[7] * 16 + AHEAD * acrossY + ABOVE * downY;
	return (struct Turn) {
		.x = (uint32_t) x << 8, .y = (uint32_t) y << 8, .acrossX = (uint32_t) acrossX << 8, .acrossY = (uint32_t) acrossY << 8,
		.downX = (uint32_t) downX << 8, .downY = (uint32_t) downY << 8, .size = 512u << (w[1] >> 8 & 3), .left = (w[2] & 0x7000u) >> 3,
		.top = (w[3] & 0x7000u) >> 3, .color = (uint16_t) (v->base + (w[1] & v->banks) * 256u), .layer = w[1] >> 4 & 15,
	};
}

static void linesDraw(struct ArcCanvas* c, uint8_t* marks, uint8_t mark, const uint16_t* ram, const struct NamcoC169View* v, const struct Turn* t,
	unsigned field, int top, int bottom) {
	// (Copies: as far as the compiler knows, the marks that are written could be any of these)
	uint32_t const mask = t->size - 1, words = v->words - 1, tiles = v->count, outlines = v->maskCount;
	uint32_t const acrossX = t->acrossX, acrossY = t->acrossY, left = t->left, above = t->top;
	uint16_t const color = t->color;
	int const right = c->right;
	for (int y = top; y < bottom; y++) {
		uint32_t x0 = t->x + (uint32_t) c->left * t->acrossX + (uint32_t) y * t->downX, y0 = t->y + (uint32_t) c->left * t->acrossY + (uint32_t) y * t->downY;
		uint16_t* const to = c->dots + y * c->width;
		uint8_t* const marked = marks + y * c->width;
		unsigned known = SIDE * SIDE;           // the tile whose dots these are
		const uint8_t *tile = NULL, *outline = NULL;
		int begin = c->left;
		// A line of the field as it is: eight dots at a time, from one such group of the field on
		for (int count; t->acrossX == 0x10000 && !t->acrossY && begin < c->right; begin += count, x0 += (uint32_t) count << 16) {
			unsigned const fromX = ((x0 >> 16 & mask) + t->left) & (SIDE - 1), fromY = ((y0 >> 16 & mask) + t->top) & (SIDE - 1), in = fromX & 7;
			unsigned const column = fromX >> 4, at = ((column & 0x80) << 8 | (fromY >> 4) << 7 | (column & 0x7F)) & (v->words - 1);
			uint16_t const code = ram[at] & 0x3FFF;
			count = 8 - (int) in < c->right - begin ? 8 - (int) in : c->right - begin;
			uint8_t const bits = v->masks[(size_t) ((v->mask ? v->mask(code, field) : code) % v->maskCount) * 32 + (fromY & 15) * 2 + (fromX >> 3 & 1)];
			if (!bits) {
				continue;
			}
			const uint8_t* const from = v->tiles + (size_t) ((v->tile ? v->tile(code, field) : code) % v->count) * 256 + (fromY & 15) * 16 + (fromX & 15);
			if (count == 8) {
				dotsOutlined(from, bits, false, t->color, mark, to + begin, marked + begin);
				continue;
			}
			for (int i = 0; i < count; i++) {
				if (bits & 0x80 >> (in + (unsigned) i)) {
					to[begin + i] = (uint16_t) (t->color + from[i]), marked[begin + i] = mark;
				}
			}
		}
		for (int x = begin; x < right; x++, x0 += acrossX, y0 += acrossY) {
			unsigned const fromX = ((x0 >> 16 & mask) + left) & (SIDE - 1), fromY = ((y0 >> 16 & mask) + above) & (SIDE - 1);
			unsigned const column = fromX >> 4, row = fromY >> 4, at = ((column & 0x80) << 8 | row << 7 | (column & 0x7F)) & words;
			if (at != known) {
				uint16_t const code = ram[at] & 0x3FFF;
				uint32_t const which = v->tile ? v->tile(code, field) : code, its = v->mask ? v->mask(code, field) : code;
				known = at;
				tile = v->tiles + (size_t) (which < tiles ? which : which % tiles) * 256;
				outline = v->masks + (size_t) (its < outlines ? its : its % outlines) * 32;
			}
			if (outline[(fromY & 15) * 2 + (fromX >> 3 & 1)] & 0x80 >> (fromX & 7)) {
				to[x] = (uint16_t) (color + tile[(fromY & 15) * 16 + (fromX & 15)]);
				marked[x] = mark;
			}
		}
	}
}

void namcoC169Draw(struct ArcCanvas* c, uint8_t* marks, uint8_t mark, const uint16_t* ram, const uint16_t control[NAMCO_C169_CONTROLS],
	const struct NamcoC169View* v, unsigned layer) {
	for (unsigned field = FIELDS; field--;) {
		const uint16_t* const w = &control[field * EACH];
		if (w[1] & HIDDEN) {
			continue;
		}
		if (field == 1 && control[0] == BY_LINES) {
			for (int y = c->top; y < c->bottom; y++) {
				const uint16_t* const its = &ram[LINES_AT + (unsigned) (y >> 3) * GROUP + (unsigned) (y & 7) * EACH];
				if (!(its[1] & HIDDEN) && (its[1] >> 4 & 15) == layer) {
					struct Turn const t = turnOf(its, v);
					linesDraw(c, marks, mark, ram, v, &t, field, y, y + 1);
				}
			}
		} else if ((w[1] >> 4 & 15) == layer) {
			struct Turn const t = turnOf(w, v);
			linesDraw(c, marks, mark, ram, v, &t, field, c->top, c->bottom);
		}
	}
}
