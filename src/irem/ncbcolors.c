/* Copyright (c) Carlos A. Lozano
 * Copyright (c) Luca Elia, Olivier Galibert
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's nichibutsu/terracre.cpp, galivan.cpp and cop01.cpp (BSD-3-Clause). */

#include "ncbcolors.h"

void ncbColors(const uint8_t* proms, uint32_t colors[NCB_COLORS]) {
	for (unsigned i = 0; i < NCB_COLORS; i++) {
		colors[i] = (proms[i] & 15u) * 0x110000 | (proms[0x100 + i] & 15u) * 0x1100 | (proms[0x200 + i] & 15u) * 0x11;
	}
}

void ncbBanked(uint16_t pens[16][16], unsigned first, unsigned clear) {
	for (unsigned i = 0; i < 256; i++) {
		unsigned const dot = i & 15, row = dot & 8 ? i >> 6 : i >> 4 & 3;
		pens[i >> 4][dot] = dot == clear ? ARC_CLEAR : (uint16_t) (first | row << 4 | dot);
	}
}

void ncbBodyPens(const uint8_t* lookup, uint16_t pens[256][16], unsigned clear) {
	for (unsigned i = 0; i < 0x1000; i++) {
		unsigned const dot = i & 15, row = dot & 8 ? i >> 10 : i >> 8 & 3;
		pens[i >> 4][dot] = dot == clear ? ARC_CLEAR : (uint16_t) (0x80 | row << 4 | (lookup[i & 0xFF] & 15));
	}
}

bool ncbTiles(struct ArcTiles* t, const char* tag, unsigned side) {
	const struct ArcMemory* const from = arcMemory(tag);
	unsigned const bits = side * side * 4;
	struct ArcLayout l = { .width = (uint8_t) side, .height = (uint8_t) side, .planes = 4, .step = bits, .plane = { 0, 1, 2, 3 } };
	for (unsigned i = 0; i < side; i++) {
		l.x[i] = (i ^ 1) * 4, l.y[i] = i * side * 4;
	}
	l.count = from ? (uint32_t) from->size * 8 / bits : 0;
	return l.count && arcTilesLoad(t, from, &l);
}

bool ncbBodies(struct ArcTiles* t, const char* tag, const uint8_t order[4]) {
	const struct ArcMemory* const from = arcMemory(tag);
	struct ArcLayout l = { .width = 16, .height = 16, .planes = 4, .step = 512, .plane = { 0, 1, 2, 3 } };
	uint32_t const half = from ? (uint32_t) from->size * 4 : 0;
	for (unsigned i = 0; i < 16; i++) {
		unsigned const dot = order[i & 3];
		l.x[i] = (dot & 2 ? half : 0) + (i / 4 * 2 + (dot & 1)) * 4, l.y[i] = i * 32;
	}
	l.count = half / 512;
	return l.count && arcTilesLoad(t, from, &l);
}
