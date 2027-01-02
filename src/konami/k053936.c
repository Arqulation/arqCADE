/* Copyright (c) David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's devices/video/k053936.cpp (BSD-3-Clause). */

#include "k053936.h"

#include "../simd.h"

enum { X, Y, LINE_X, LINE_Y, DOT_X, DOT_Y, COARSE, HOW, LEFT, RIGHT, TOP, BOTTOM };  // the registers
enum { COARSE_LINE = 0x4000, COARSE_DOT = 0x0040, COARSE_TABLE_X = 0x8000, COARSE_TABLE_Y = 0x0080 };
enum { BY_LINES = 0x0040, WINDOW = 0x0002 };
enum { FRACTION = 11 };

struct Walk {
	uint32_t x, y;                                   // of the picture's left edge, in 2^-FRACTION dots
	uint32_t stepX, stepY;
};

static int32_t step(uint16_t word, bool coarse) {
	return (int16_t) word * (coarse ? 256 : 1);
}

// How many steps, this one counted, begin in the tile
static inline uint32_t stay(uint32_t at, uint32_t step, uint32_t side) {
	return !step ? UINT32_MAX : (int32_t) step > 0 ? (side - at + step - 1) / step : at / (0 - step) + 1;
}

static inline __attribute__((always_inline)) void walkTiles(const struct K053936Wiring* w, struct KonamiPicture* p, const struct Walk* a, int line, int from, int to, bool solid, uint8_t mark,
		unsigned tile) {
	typedef uint8_t Eight __attribute__((vector_size(8)));
	// (Copies: as far as the compiler knows, the marks that are written could be any of these)
	const uint8_t* tileDots = NULL;
	uint32_t color = 0;
	uint8_t turnX = 0;
	uint8_t const clear = w->clear;
	bool const endless = w->endless, clips = w->clips, spills = w->spills;
	unsigned const fromX = w->fromX, toX = w->toX, fromY = w->fromY, toY = w->toY, columns = w->columns;
	uint32_t const stepX = a->stepX, stepY = a->stepY;
	unsigned last = UINT32_MAX;
	uint32_t const most = (uint32_t) tile << FRACTION >> 1;
	bool const isGentle = stepX + most < 2 * most && stepY + most < 2 * most && !clips && !spills;  // (each step, up or down, is less than half a tile)
	unsigned const width = w->columns * tile, height = w->rows * tile;
	uint32_t x = a->x + (uint32_t) from * a->stepX, y = a->y + (uint32_t) from * a->stepY;
	uint16_t* const dots = p->dots + (size_t) line * (size_t) p->width;
	uint8_t* const marks = p->marks + (size_t) line * (size_t) p->width;
	for (int i = from, count; i < to; i += count, x += (uint32_t) count * stepX, y += (uint32_t) count * stepY) {
		unsigned mapX = x >> FRACTION, mapY = y >> FRACTION;
		// Where the map is neither turned nor resized: eight dots at once
		if (spills) {
			enum { PLANE = 0x1FFF };
			mapX = (mapX & PLANE) + (mapY & PLANE) / height;
		}
		bool const eight = stepX == 1u << FRACTION && !stepY && !clips && !spills && !(mapX & 7) && i + 8 <= to;
		count = eight ? 8 : 1;
		if (spills && mapX >= width) {
			continue;
		}
		if (endless) {
			mapX &= width - 1, mapY &= height - 1;
		} else if (mapX >= width || mapY >= height) {
			continue;
		}
		if (clips && (mapX < fromX || mapX > toX || mapY < fromY || mapY > toY)) {
			continue;
		}
		unsigned const place = mapY / tile * columns + mapX / tile;
		if (place != last) {
			struct K053936Cell cell = { 0 };
			w->cell(mapX / tile, mapY / tile, &cell);
			tileDots = cell.dots, color = cell.color, turnX = cell.turnX;
			last = place;
		}
		const uint8_t* const at = tileDots + ((mapY % tile * tile + mapX % tile) ^ turnX);
		if (eight) {
			Dots const d = dotsTurned(at - (turnX & 7), turnX & 7), seen = solid ? ~(Dots) { 0 } : (Dots) (d != clear);
			Eight m;
			memcpy(&m, marks + i, sizeof(m));
			m |= __builtin_convertvector(seen & mark, Eight);
			memcpy(marks + i, &m, sizeof(m));
			dotsStore(dots + i, dotsPick(seen, d + (uint16_t) color, dotsLoad(dots + i)));
		} else if (isGentle) {  // all that the line takes from this tile
			uint32_t const side = (uint32_t) tile << FRACTION;
			uint32_t atX = x & (side - 1), atY = y & (side - 1);
			uint32_t const byX = stay(atX, stepX, side), byY = stay(atY, stepY, side), all = byX < byY ? byX : byY;
			count = all < (uint32_t) (to - i) ? (int) all : to - i;
			for (int n = i; n < i + count; n++, atX += stepX, atY += stepY) {
				uint8_t const dot = tileDots[((atY >> FRACTION) * tile + (atX >> FRACTION)) ^ turnX];
				bool const isSeen = solid || dot != clear;
				dots[n] = isSeen ? (uint16_t) (color + dot) : dots[n];
				marks[n] |= isSeen ? mark : 0;
			}
		} else if (*at != clear || solid) {
			dots[i] = (uint16_t) (color + *at), marks[i] |= mark;
		}
	}
}

static void walk(const struct K053936Wiring* w, struct KonamiPicture* p, const struct Walk* a, int line, int from, int to, bool solid, uint8_t mark) {
	if (w->small) {
		walkTiles(w, p, a, line, from, to, solid, mark, 8);
	} else {
		walkTiles(w, p, a, line, from, to, solid, mark, 16);
	}
}

void k053936Draw(const struct K053936* k, const struct K053936Wiring* w, struct KonamiPicture* p, bool solid, uint8_t mark) {
	const uint16_t* const r = k->registers;
	bool const lines = r[HOW] & BY_LINES, window = !w->noWindow && lines && (r[HOW] & WINDOW) && r[RIGHT];
	int left = 0, right = p->width, top = p->from, bottom = p->to;
	if (window) {
		int const windowLeft = r[LEFT] + w->right + 2 - p->left, windowRight = r[RIGHT] + w->right + 2 - p->left;
		int const windowTop = r[TOP] + w->down - 2 - p->top, windowBottom = r[BOTTOM] + w->down - 2 - p->top;
		left = windowLeft > left ? windowLeft : left, right = windowRight < right ? windowRight : right;
		top = windowTop > top ? windowTop : top, bottom = windowBottom < bottom ? windowBottom : bottom;
	}
	if (w->spills && top < 1) {
		top = 1;                                     // (MAME leaves the first line of the picture out there)
	}
	for (int line = top; line < bottom; line++) {
		int const y = p->top + line - w->down, x = p->left - w->right;
		struct Walk a;
		if (lines) {
			const uint16_t* const entry = &k->lines[4 * ((unsigned) y & (K053936_LINES - 1))];
			a.stepX = (uint32_t) step(entry[2], r[COARSE] & COARSE_TABLE_X), a.stepY = (uint32_t) step(entry[3], r[COARSE] & COARSE_TABLE_Y);
			a.x = (uint32_t) (256 * (int16_t) (entry[0] + r[X])), a.y = (uint32_t) (256 * (int16_t) (entry[1] + r[Y]));
		} else {
			a.stepX = (uint32_t) step(r[DOT_X], r[COARSE] & COARSE_DOT), a.stepY = (uint32_t) step(r[DOT_Y], r[COARSE] & COARSE_DOT);
			a.x = (uint32_t) (256 * (int16_t) r[X] + y * step(r[LINE_X], r[COARSE] & COARSE_LINE));
			a.y = (uint32_t) (256 * (int16_t) r[Y] + y * step(r[LINE_Y], r[COARSE] & COARSE_LINE));
		}
		a.x += (uint32_t) x * a.stepX, a.y += (uint32_t) x * a.stepY;
		walk(w, p, &a, line, left, right, solid, mark);
	}
}
