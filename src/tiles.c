/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

#include "tiles.h"
#include "simd.h"

#include <stdlib.h>
#include <string.h>

static unsigned bitAt(const struct ArcMemory* m, uint64_t bit) {
	return bit >> 3 < m->size ? m->data[bit >> 3] >> (~bit & 7) & 1 : 0;
}

bool arcTilesLoad(struct ArcTiles* t, const struct ArcMemory* from, const struct ArcLayout* l) {
	size_t const each = (size_t) l->width * l->height;
	t->width = l->width, t->height = l->height, t->count = l->count || !from ? l->count : (uint32_t) ((uint64_t) from->size * 8 / l->step);
	t->planes = l->planes;
	t->dots = from && t->count ? malloc(t->count * each) : NULL;
	if (!t->dots) {
		t->count = 0;
		return false;
	}
	uint8_t* to = t->dots;
	for (uint32_t n = 0; n < t->count; n++) {
		for (unsigned y = 0; y < l->height; y++) {
			for (unsigned x = 0; x < l->width; x++) {
				unsigned dot = 0;
				for (unsigned p = 0; p < l->planes; p++) {
					dot = dot << 1 | bitAt(from, (uint64_t) n * l->step + l->plane[p] + l->y[y] + l->x[x]);
				}
				*to++ = (uint8_t) dot;
			}
		}
	}
	return true;
}

void arcTilesFree(struct ArcTiles* t) {
	free(t->dots);
	*t = (struct ArcTiles) { 0 };
}

void arcWires(const struct ArcWire* wires, unsigned count, uint8_t levels[][256]) {
	uint64_t parts[4][8], most = 1;  // (in whole numbers, for every machine to have the same)
	for (unsigned n = 0; n < count && n < 4; n++) {
		const struct ArcWire* const w = &wires[n];
		uint64_t const femto = UINT64_C(1000000000000000), down = w->down ? femto / w->down : 0, up = w->up ? femto / w->up : 0;
		uint64_t all = down + up, sum = 0;
		for (unsigned i = 0; i < w->count; i++) {
			all += femto / w->ohms[i];
		}
		for (unsigned i = 0; i < w->count; i++) {
			parts[n][i] = ((femto / w->ohms[i] + up) << 16) / (all >> 8 ? all >> 8 : 1);
			sum += parts[n][i];
		}
		most = most > sum ? most : sum;
	}
	for (unsigned n = 0; n < count && n < 4; n++) {
		for (unsigned bits = 0; bits < 1u << wires[n].count; bits++) {
			uint64_t sum = 0;
			for (unsigned i = 0; i < wires[n].count; i++) {
				sum += bits >> i & 1 ? parts[n][i] : 0;
			}
			levels[n][bits] = (uint8_t) ((sum * 510 + most) / (2 * most));
		}
	}
}

void arcCanvasStart(struct ArcCanvas* c, uint16_t color) {
	c->left = c->top = 0, c->right = c->width, c->bottom = c->height;
	for (int i = 0; i < c->width * c->height; i++) {
		c->dots[i] = color;
	}
}

// Pens are mostly numbers that follow each other, the first one perhaps clear: then a dot's color is its number and a sum. SLOPE: that number is what the
// second pen has less one, and SLOPE_CLEAR: the first is clear. SLOPE_LAST: the last is, and not the first.
enum Pens { ANY, SLOPE, SLOPE_CLEAR, SLOPE_LAST };
static enum Pens kindOf(const uint16_t* pens, unsigned planes) {
	unsigned const count = 1u << planes;
	if (!planes || planes > 6 || pens[1] == 0 || pens[1] + count - 2 >= ARC_CLEAR) {
		return ANY;
	}
	uint16_t const start = (uint16_t) (pens[1] - 1);
	bool const last = planes > 1 && pens[count - 1] == ARC_CLEAR;
	unsigned apart = 0;
	if (planes < 3) {
		for (unsigned i = 1; i < count - last; i++) {
			apart |= pens[i] ^ (start + i);
		}
	} else {
		static const Dots first = { 0, 1, 2, 3, 4, 5, 6, 7 };
		Dots all = { 0 };
		for (unsigned i = 0; i < count; i += 8) {
			Dots now = dotsLoad(pens + i) ^ (first + (uint16_t) (start + i));
			now[0] = i ? now[0] : 0;
			now[7] = last && i + 8 == count ? 0 : now[7];
			all |= now;
		}
		uint64_t half[2];
		memcpy(half, &all, sizeof(half));
		apart = (half[0] | half[1]) != 0;
	}
	if (last) {
		return !apart && pens[0] == start ? SLOPE_LAST : ANY;
	}
	return apart ? ANY : pens[0] == ARC_CLEAR ? SLOPE_CLEAR : pens[0] == start ? SLOPE : ANY;
}

// Up to sixteen pens of any kind, looked up eight at a time where the processor can
#ifdef __aarch64__
#include <arm_neon.h>
enum { LOOKS_UP = 4 };           // the most bits of a dot
typedef uint8x16x2_t Table;      // the pens' lower bytes, and their upper ones
static inline Table tableOf(const uint16_t* pens, unsigned planes) {
	uint16_t all[16] = { 0 };
	memcpy(all, pens, sizeof(uint16_t) << planes);
	return vld2q_u8((const uint8_t*) all);
}
static inline Dots tableDots(const Table* t, uint64_t eight) {
	uint8x8_t const at = vcreate_u8(eight);
	return (Dots) vcombine_u8(vzip1_u8(vqtbl1_u8(t->val[0], at), vqtbl1_u8(t->val[1], at)), vzip2_u8(vqtbl1_u8(t->val[0], at), vqtbl1_u8(t->val[1], at)));
}
#else
enum { LOOKS_UP = 0 };
typedef const uint16_t* Table;
static inline Table tableOf(const uint16_t* pens, unsigned planes) {
	(void) planes;
	return pens;
}
static inline Dots tableDots(const Table* t, uint64_t eight) {
	(void) t, (void) eight;
	return (Dots) { 0 };             // (never asked for: LOOKS_UP)
}
#endif

// A tile's rows that are seen from side to side, in pens that follow each other: what to do is the same for all of them. Gives the row that it came to:
// one that has dots with bits that a board has added is left to the slower way.
static inline int rowsDraw(const uint8_t* line, int next, uint16_t* to, int wide, int width, int rows, bool flip, enum Pens kind, uint16_t start, uint16_t clear,
		uint64_t beyond) {
	uint64_t const allClear = clear * UINT64_C(0x0101010101010101);
	int j = 0;
	for (; j < rows; j++, line += next, to += wide) {
		if (beyond) {
			uint64_t bits = 0, eight;
			for (int i = 0; i < width; i += 8) {
				memcpy(&eight, line + i, sizeof(eight));
				bits |= eight;
			}
			if (bits & beyond) {
				break;
			}
		}
		for (int i = 0; i < width; i += 8) {
			uint64_t eight;
			memcpy(&eight, flip ? line + width - 8 - i : line + i, sizeof(eight));
			if (kind != SLOPE && eight == allClear) {
				continue;
			}
			Dots const dots = dotsBytes(flip ? __builtin_bswap64(eight) : eight), now = dots + start;
			dotsStore(to + i, kind == SLOPE ? now : dotsPick((Dots) (dots != clear), now, dotsLoad(to + i)));
		}
	}
	return j;
}

void arcDraw(struct ArcCanvas* c, const struct ArcTiles* t, uint32_t tile, const uint16_t* pens, bool flipX, bool flipY, int x, int y) {
	int const width = t->width, height = t->height;
	int const left = x < c->left ? c->left - x : 0, right = x + width > c->right ? c->right - x : width;
	int const top = y < c->top ? c->top - y : 0, bottom = y + height > c->bottom ? c->bottom - y : height;
	if (left >= right || top >= bottom) {
		return;
	}
	const uint8_t* const from = t->dots + (size_t) (tile % t->count) * (unsigned) (width * height);
	bool const seeThrough = pens[0] == ARC_CLEAR, looksUp = t->planes && t->planes <= LOOKS_UP;
	enum Pens const kind = kindOf(pens, t->planes);
	uint64_t const beyond = UINT64_C(0x0101010101010101) * (uint8_t) ~((1u << (t->planes < 8 ? t->planes : 8)) - 1);  // (bits that a board has added itself)
	uint16_t const start = (uint16_t) (pens[1] - 1), clear = kind == SLOPE_LAST ? (uint16_t) ((1u << t->planes) - 1) : 0;
	uint64_t const allClear = kind == SLOPE_LAST ? UINT64_C(0x0101010101010101) * clear : 0;
	Table const table = kind == ANY && looksUp ? tableOf(pens, t->planes) : tableOf(pens, 0);
	int first = top;
	if (kind != ANY && !left && right == width && !(width & 7)) {
		const uint8_t* const line = from + (flipY ? height - 1 - top : top) * width;
		uint16_t* const to = c->dots + (y + top) * c->width + x;
		int const next = flipY ? -width : width, rows = bottom - top;
		if (kind == SLOPE) {
			first += width == 8 ? rowsDraw(line, next, to, c->width, 8, rows, flipX, SLOPE, start, 0, beyond)
				: rowsDraw(line, next, to, c->width, width, rows, flipX, SLOPE, start, 0, beyond);
		} else {
			first += width == 8 ? rowsDraw(line, next, to, c->width, 8, rows, flipX, SLOPE_CLEAR, start, clear, beyond)
				: rowsDraw(line, next, to, c->width, width, rows, flipX, SLOPE_CLEAR, start, clear, beyond);
		}
	}
	for (int j = first; j < bottom; j++) {
		const uint8_t* const line = from + (flipY ? height - 1 - j : j) * width;
		uint16_t* const to = c->dots + (y + j) * c->width + x;
		int i = left;
		for (; i + 8 <= right; i += 8) {
			uint64_t eight;
			memcpy(&eight, flipX ? line + width - 8 - i : line + i, sizeof(eight));
			if (eight == allClear && (seeThrough || allClear)) {  // (many are clear)
				continue;
			}
			eight = flipX ? __builtin_bswap64(eight) : eight;
			bool const plain = eight & beyond;
			if (kind == ANY || plain) {
				if (looksUp && !plain) {
					Dots const found = tableDots(&table, eight);
					dotsStore(to + i, dotsPick((Dots) (found != ARC_CLEAR), found, dotsLoad(to + i)));
					continue;
				}
				uint8_t at[8];
				memcpy(at, &eight, sizeof(at));
				Dots const found = { pens[at[0]], pens[at[1]], pens[at[2]], pens[at[3]], pens[at[4]], pens[at[5]], pens[at[6]], pens[at[7]] };
				dotsStore(to + i, dotsPick((Dots) (found != ARC_CLEAR), found, dotsLoad(to + i)));
				continue;
			}
			Dots const dots = dotsBytes(eight), now = dots + start;
			dotsStore(to + i, kind == SLOPE ? now : dotsPick((Dots) (dots != clear), now, dotsLoad(to + i)));
		}
		for (; i < right; i++) {
			uint16_t const pen = pens[line[flipX ? width - 1 - i : i]];
			to[i] = pen == ARC_CLEAR ? to[i] : pen;
		}
	}
}

void arcMap(struct ArcCanvas* c, const struct ArcTiles* t, unsigned columns, unsigned rows, unsigned x, unsigned y, bool turnX, bool turnY,
		struct ArcCell (*cell)(unsigned column, unsigned row)) {
	int const width = t->width, height = t->height;
	for (int down = -(int) (y % t->height), row = (int) (y / t->height); down < c->height; down += height, row++) {
		int const top = turnY ? c->height - height - down : down;
		if (top >= c->bottom || top + height <= c->top) {
			continue;
		}
		for (int across = -(int) (x % t->width), column = (int) (x / t->width); across < c->width; across += width, column++) {
			int const left = turnX ? c->width - width - across : across;
			if (left < c->right && left + width > c->left) {
				struct ArcCell const now = cell((unsigned) column % columns, (unsigned) row % rows);
				arcDraw(c, t, now.tile, now.pens, now.flipX != turnX, now.flipY != turnY, left, top);
			}
		}
	}
}

void arcCanvasShow(const struct ArcCanvas* c, int left, int top, const uint32_t* colors) {
	int const width = arcOutput.width, height = arcOutput.height;
	uint32_t* restrict to = arcPicture;
	for (int y = 0; y < height; y++, to += width) {
		const uint16_t* const from = c->dots + (top + y) * c->width + left;
		int x = 0;
		for (; x + 4 <= width; x += 4) {  // (four numbers in one read)
			uint64_t four;
			memcpy(&four, from + x, sizeof(four));
			to[x] = colors[four & 0xFFFF], to[x + 1] = colors[four >> 16 & 0xFFFF], to[x + 2] = colors[four >> 32 & 0xFFFF], to[x + 3] = colors[four >> 48];
		}
		for (; x < width; x++) {
			to[x] = colors[from[x]];
		}
	}
}
