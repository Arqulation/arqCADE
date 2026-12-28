/* Copyright (c) Bryan McPhail
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * How the tiles lie in the memories: after MAME's dataeast/cninja.cpp, dataeast/cbuster.cpp, dataeast/rohga.cpp, dataeast/captaven.cpp and
 * dataeast/fghthist.cpp (BSD-3-Clause). */

#include "decolines.h"
#include "decoace.h"
#include "../simd.h"

#include <string.h>

struct DecoLines deco;

void decoFill(uint32_t* out, unsigned color) {
	uint32_t const hue = deco.hues[color];
	unsigned const width = deco.width;
	for (unsigned x = 0; x < width; x++) {
		out[x] = hue;
	}
	memset(deco.level, 0, sizeof(deco.level));
}

bool decoField(unsigned n, int y) {
	return deco16Line(&deco.chips[n >> 1], n & 1, &deco.look[n], deco.turned, y, deco.width, deco.dots[n]);
}

bool decoBoth(unsigned chip, int y, uint16_t (*mix)(unsigned one, unsigned two)) {
	return deco16Both(&deco.chips[chip], &deco.look[2 * chip], deco.turned, y, deco.width, mix, deco.dots[2 * chip]);
}

// Whether one of eight dots is anything: most of a line of sprites is nothing
static inline bool dotsAny(const uint16_t dots[8]) {
	uint64_t two[2];
	memcpy(two, dots, sizeof(two));
	return two[0] | two[1];
}

// Which of eight dots have this bit, a byte for each; dots and level come in eights, and out is as wide
static inline uint64_t solidOf(Dots dots) {
	typedef uint8_t Bytes __attribute__((vector_size(8)));
	Bytes const b = __builtin_convertvector((Dots) ((dots & 0x8000) != 0), Bytes);
	uint64_t eight;
	memcpy(&eight, &b, sizeof(eight));
	return eight;
}

void decoPut(const uint16_t* from, uint32_t* out, uint8_t as) {
	_Static_assert(DECO52_WIDE % 8 == 0, "level is read in eights");
	uint64_t const all = as * UINT64_C(0x0101010101010101);
	for (unsigned x = 0; x < deco.width; x += 8) {
		uint64_t const solid = solidOf(dotsLoad(from + x));
		if (!solid) {
			continue;
		}
		uint64_t level;
		memcpy(&level, deco.level + x, sizeof(level));
		level |= solid & all;
		memcpy(deco.level + x, &level, sizeof(level));
		if (solid == UINT64_MAX) {
			for (unsigned i = x; i < x + 8; i++) {
				out[i] = deco.hues[from[i] & (DECO_HUES - 1)];
			}
		} else {
			for (unsigned i = x; i < x + 8; i++) {
				out[i] = from[i] & DECO16_SOLID ? deco.hues[from[i] & (DECO_HUES - 1)] : out[i];
			}
		}
	}
}

void decoPutAll(const uint16_t* from, uint32_t* out, uint8_t as) {
	for (unsigned x = 0; x < deco.width; x++) {
		out[x] = deco.hues[from[x] & (DECO_HUES - 1)];
	}
	for (unsigned x = 0; x < DECO52_WIDE; x++) {
		deco.level[x] |= as;
	}
}

void decoOver(unsigned n, int y, uint32_t* out, uint8_t as) {
	if (decoField(n, y)) {
		decoPut(deco.dots[n], out, as);
	}
}

void decoUnder(unsigned n, int y, uint32_t* out, uint8_t as) {
	if (decoField(n, y)) {
		decoPutAll(deco.dots[n], out, as);
	}
}

void decoSprites(unsigned chip, int y, uint32_t* out, uint16_t mask, uint16_t is, unsigned colors, unsigned bits, unsigned seen) {
	const uint16_t* const from = decoSpriteLine(chip, y);
	for (unsigned x = 0; x < deco.width; x++) {
		while (!(x & 7) && x < deco.width && !dotsAny(from + x)) {
			x += 8;
		}
		if (x < deco.width && from[x] && (from[x] & mask) == is) {
			uint32_t const hue = deco.hues[decoHue(from[x], colors, bits, 4)];
			out[x] = seen < 256 ? decoBlend(out[x], hue, seen) : hue;
		}
	}
}

void decoSpritesAmong(unsigned chip, int y, uint32_t* out, const uint8_t behind[4], unsigned shift, unsigned colors, unsigned bits, unsigned planes) {
	const uint16_t* const from = decoSpriteLine(chip, y);
	for (unsigned x = 0; x < deco.width; x++) {
		while (!(x & 7) && x < deco.width && !dotsAny(from + x)) {
			x += 8;
		}
		if (x < deco.width && from[x] && !(deco.level[x] & behind[from[x] >> shift & 3])) {
			out[x] = deco.hues[decoHue(from[x], colors, bits, planes)];
		}
	}
}

bool decoSetLoad(struct ArcTiles* tiles, const struct DecoSet* set) {
	static const struct {
		uint8_t side, planes, parts, row;  // parts: of the memory, with some of the planes each; row: the bits from one line to the next
		uint8_t order[8];                  // of each plane from the highest on: the part, and in the lowest bit the word's byte; with one part the byte
	} kinds[] = {
		[DECO_SMALL] = { 8, 4, 2, 16, { 3, 2, 1, 0 } }, [DECO_LARGE] = { 16, 4, 2, 16, { 3, 2, 1, 0 } },
		[DECO_SMALL_BACK] = { 8, 4, 2, 16, { 1, 0, 3, 2 } }, [DECO_LARGE_BACK] = { 16, 4, 2, 16, { 1, 0, 3, 2 } },
		[DECO_SMALL_BYTES] = { 8, 4, 1, 32, { 3, 2, 1, 0 } }, [DECO_LARGE_BYTES] = { 16, 4, 1, 32, { 3, 2, 1, 0 } },
		[DECO_LARGE_5] = { 16, 5, 3, 16, { 4, 3, 2, 1, 0 } }, [DECO_LARGE_6] = { 16, 6, 3, 16, { 5, 4, 3, 2, 1, 0 } },
		[DECO_LARGE_8] = { 16, 8, 4, 16, { 7, 6, 5, 4, 3, 2, 1, 0 } }, [DECO_LARGE_5_BYTES] = { 16, 5, 1, 40, { 0, 1, 2, 3, 4 } },
	};
	const struct ArcMemory* const from = set->kind == DECO_NO_TILES ? NULL : arcMemory(set->tag);
	if (!from || !from->size) {
		*tiles = (struct ArcTiles) { NULL, 0, 0, 0, 0 };
		return set->kind == DECO_NO_TILES;
	}
	if (set->kind == DECO_LARGE_NIBBLES) {
		enum { SIDE = 16, ROW = 64 };
		static const uint8_t across[SIDE] = { 48, 52, 56, 60, 32, 36, 40, 44, 16, 20, 24, 28, 0, 4, 8, 12 };
		struct ArcLayout l = { .width = SIDE, .height = SIDE, .planes = 4, .count = (uint32_t) (from->size / (SIDE * ROW / 8)), .step = SIDE * ROW, .plane = { 0, 1, 2, 3 } };
		for (unsigned i = 0; i < SIDE; i++) {
			l.x[i] = across[i], l.y[i] = i * ROW;
		}
		return arcTilesLoad(tiles, from, &l);
	}
	unsigned const side = kinds[set->kind].side, row = kinds[set->kind].row, parts = kinds[set->kind].parts;
	uint32_t const part = (uint32_t) (from->size / parts) * 8;
	struct ArcLayout l = { .width = (uint8_t) side, .height = (uint8_t) side, .planes = kinds[set->kind].planes, .step = row * (side == 8 ? 8 : 32) };
	l.count = part / l.step;
	for (unsigned i = 0; i < l.planes; i++) {
		unsigned const at = kinds[set->kind].order[i];
		l.plane[i] = parts == 1 ? at * 8 : at / 2 * part + (at & 1) * 8;
	}
	for (unsigned i = 0; i < side; i++) {
		l.x[i] = side == 8 ? i : i < 8 ? row * 16 + i : i - 8;
		l.y[i] = i * row;
	}
	return arcTilesLoad(tiles, from, &l);
}
