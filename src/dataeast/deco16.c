/* Copyright (c) Bryan McPhail
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's dataeast/deco16ic.cpp (BSD-3-Clause). */

#include "deco16.h"
#include "../simd.h"

enum { ACROSS = 1, DOWN = 2, STYLES = 5, MODES = 6, BANKS = 7 };  // the registers; the first two are followed by the second playfield's
enum { ON = 0x80 };                                                // in STYLES, over how many lines and how many columns one number is for
enum { SMALL = 0x80, BY_ROWS = 0x40, BY_COLUMNS = 0x20, FLIP_Y = 2, FLIP_X = 1 };  // in MODES
enum { COLUMNS = 0x200, SCREEN = 256, WIDEST = 512 };                 // (WIDEST: of the lines asked for)

uint16_t deco16Read(const struct Deco16* d, unsigned field, enum Deco16Part part, unsigned word) {
	switch (part) {
	case DECO16_CONTROL: return d->control[word & 7];
	case DECO16_ROWS: return d->rows[field][word & 0x3FF];
	default: return d->map[field][word & 0xFFF];
	}
}

void deco16Write(struct Deco16* d, unsigned field, enum Deco16Part part, unsigned word, uint16_t data, uint16_t mask) {
	uint16_t* const to = part == DECO16_CONTROL ? &d->control[word & 7] : part == DECO16_ROWS ? &d->rows[field][word & 0x3FF] : &d->map[field][word & 0xFFF];
	*to = (uint16_t) ((*to & ~mask) | (data & mask));
}

struct Field {                     // a playfield, as its registers have it now
	const struct Deco16Look* look;
	const struct ArcTiles* tiles;
	const uint16_t* map;
	uint32_t bank;
	unsigned colors, shift;        // where the tiles' colors begin; a tile's size, as a power of two
	unsigned columns, rows;        // of tiles in the map
	unsigned modes, styles;
};

static bool fieldOf(const struct Deco16* d, unsigned n, const struct Deco16Look* look, struct Field* f) {
	unsigned const modes = d->control[MODES] >> 8 * n & 0xFF, styles = d->control[STYLES] >> 8 * n & 0xFF;
	bool const small = modes & SMALL;
	*f = (struct Field) { .look = look, .tiles = small ? look->small : look->large, .map = d->map[n], .colors = small ? look->smallColors : look->largeColors,
		.shift = small ? 3 : 4, .columns = look->narrow ? 32 : 64, .rows = look->tall ? 64 : 32, .modes = modes, .styles = styles };
	f->bank = look->bank ? look->bank(d->control[BANKS] >> 8 * n & 0xFF) : 0;
	return f->tiles && f->tiles->count;
}

static inline uint32_t within(uint32_t code, uint32_t count) {  // (nearly every code is, and to divide takes long)
	return code < count ? code : code % count;
}

// The tile's dots that lie at (x, y) of the map and right of it, eight of them, or sixteen of a large one: x is where such a piece begins
static inline void pieceTo(const struct Field* f, unsigned x, unsigned y, unsigned length, uint16_t* to) {
	unsigned const size = 1u << f->shift, column = x >> f->shift, row = y >> f->shift;
	unsigned const at = f->shift == 3 ? column + row * f->columns : (column & 31) + ((row & 31) << 5) + ((column & 32) << 5) + ((row & 32) << 6);
	uint32_t code = f->map[at & 0xFFF];
	unsigned color = code >> 12, inX = x & (size - 1), inY = y & (size - 1);
	bool flip = false;
	if (color & 8 && f->modes & (FLIP_X | FLIP_Y)) {
		color &= 7;
		inY = f->modes & FLIP_Y ? size - 1 - inY : inY;
		flip = f->modes & FLIP_X;
	}
	code &= 0xFFF;
	if (f->look->tile) {
		f->look->tile(&code, &color);
	}
	uint16_t const colors = (uint16_t) (f->colors + ((color & f->look->mask) << f->look->planes));
	const uint8_t* const dots = f->tiles->dots + ((size_t) within(code + f->bank, f->tiles->count) << 2 * f->shift) + (inY << f->shift);
	uint16_t const solid = DECO16_SOLID;
	for (unsigned i = 0; i < length; i += 8) {
		Dots const eight = dotsTurned(dots + (flip ? size - 8 - inX - i : inX + i), flip);
		dotsStore(to + i, (eight + colors) | ((Dots) (eight != 0) & solid));
	}
}

static bool lineOf(const struct Deco16* d, const struct Field* f, const struct Field* second, unsigned n, bool flipped, int y, unsigned width,
	Dots (*mix)(Dots one, Dots two), uint16_t* dots) {
	if (!(f->styles & ON)) {
		return false;
	}
	unsigned const wide = f->columns << f->shift, high = f->rows << f->shift;
	const uint16_t* const scrolls = f->look->rows < 2 ? d->rows[f->look->rows] : NULL;
	bool const byRows = f->modes & BY_ROWS && scrolls, byColumns = f->modes & BY_COLUMNS && scrolls;
	unsigned const down = (unsigned) (d->control[DOWN + 2 * n] + (flipped ? SCREEN - 1 - y : y)) & (high - 1);
	unsigned across = (unsigned) (d->control[ACROSS + 2 * n] - f->look->moved[flipped]);
	if (byRows) {
		// (MAME takes a map of 1,024 lines as one of 512 with each line twice, unless it scrolls by columns too.)
		unsigned const style = f->styles >> 3 & 15;
		across += scrolls[arcMameLike && high == 1024 && !byColumns ? down >> 1 >> style : (down & (COLUMNS - 1)) >> style];
	}
	unsigned const columnShift = 3 + (f->styles & 7), length = byColumns ? 8 : 1u << f->shift, before = across & (length - 1);
	static uint16_t one[WIDEST + 2 * 16], two[WIDEST + 2 * 16];  // whole pieces, so some dots left and right of the line too
	for (unsigned x = 0; x < before + width; x += length) {
		unsigned const from = (across - before + x) & (wide - 1);
		unsigned const line = (down + (byColumns ? scrolls[COLUMNS + ((from & 0x1FF) >> columnShift)] : 0)) & (high - 1);
		pieceTo(f, from, line, length, one + x);
		if (second) {
			pieceTo(second, from, line, length, two + x);
		}
	}
	uint16_t* const line = one + before;
	const uint16_t* const other = two + before;
	if (second && mix) {
		uint16_t const solid = DECO16_SOLID, color = (uint16_t) ~solid;
		for (unsigned x = 0; x < width; x += 8) {  // (there is room for some more than the line)
			Dots const a = dotsLoad(line + x), b = dotsLoad(other + x);
			dotsStore(line + x, mix(a & color, b & color) | ((a | b) & solid));
		}
	} else if (second) {
		for (unsigned x = 0; x < width; x++) {
			line[x] = (uint16_t) (line[x] | (other[x] & 15) << 4 | (other[x] & DECO16_SOLID));
		}
	}
	if (flipped) {
		for (unsigned x = 0; x < width; x++) {
			dots[width - 1 - x] = line[x];
		}
	} else {
		memcpy(dots, line, width * sizeof(dots[0]));
	}
	return true;
}

bool deco16Line(const struct Deco16* d, unsigned field, const struct Deco16Look* look, bool flipped, int y, unsigned width, uint16_t* dots) {
	struct Field f;
	return fieldOf(d, field, look, &f) && lineOf(d, &f, NULL, field, flipped, y, width, NULL, dots);
}

bool deco16Both(const struct Deco16* d, const struct Deco16Look looks[2], bool flipped, int y, unsigned width, Dots (*mix)(Dots one, Dots two),
	uint16_t* dots) {
	struct Field one, two;
	if (!fieldOf(d, 0, &looks[0], &one) || !fieldOf(d, 1, &looks[1], &two) || one.modes & SMALL || !two.look->large || !two.look->large->count) {
		return false;
	}
	two.tiles = two.look->large, two.shift = 4, two.colors = two.look->largeColors;
	return lineOf(d, &one, &two, 0, flipped, y, width, mix, dots);
}
