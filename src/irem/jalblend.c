/* Copyright (c) David Haywood, Luca Elia, Yochizo, Jarek Parchanski
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's jaleco/jalblend.cpp, jaleco/argus_v.cpp and jaleco/psychic5.cpp (BSD-3-Clause). */

#include "jalblend.h"

#include <string.h>

enum { MIX = 8 };                        // the bit of a color's highest byte that has its dots mixed with those under them; below it red, green and blue

static uint32_t mix(uint32_t under, uint32_t color, unsigned how) {
	uint32_t out = 0;
	for (unsigned gun = 0; gun < 3; gun++) {  // (blue first)
		int const a = (int) (under >> gun * 8 & 0xFF), b = (int) (color >> gun * 8 & 0xFF), sum = how >> gun & 1 ? a - b : a + b;
		out |= (uint32_t) (sum < 0 ? 0 : sum > 255 ? 255 : sum) << gun * 8;
	}
	return out;
}

uint32_t jalColor(uint8_t first, uint8_t second) {
	return (second & 15u) << 24 | (first >> 4) * 0x11u << 16 | (first & 15u) * 0x11u << 8 | (second >> 4) * 0x11u;
}

uint32_t jalTint(uint32_t color, uint32_t with, bool gray) {
	uint32_t const level = ((color >> 16 & 0xFF) + (color >> 8 & 0xFF) + (color & 0xFF)) / 3;
	return mix(gray ? level * 0x010101 : color, with, with >> 24);
}

bool jalTilesLoad(struct ArcTiles* t, const char* tag, unsigned side) {
	const struct ArcMemory* const from = arcMemory(tag);
	struct ArcLayout l = { .width = (uint8_t) side, .height = (uint8_t) side, .planes = 4, .step = side * side * 4, .plane = { 0, 1, 2, 3 } };
	l.count = from ? (uint32_t) (from->size / (side * side / 2)) : 0;
	for (unsigned i = 0; i < 16; i++) {
		l.x[i] = (i & 7) * 4 + (i >> 3) * 512, l.y[i] = i * 32;
	}
	return l.count && arcTilesLoad(t, from, &l);
}

// Whether eight dots of a tile are all clear
static bool isEmpty(const uint8_t* from, unsigned clear) {
	uint64_t eight;
	memcpy(&eight, from, sizeof(eight));
	return eight == clear * UINT64_C(0x0101010101010101);
}

void jalMap(uint32_t* dots, const struct ArcTiles* t, unsigned columns, unsigned rows, unsigned x, unsigned y, unsigned clear,
		struct JalCell (*cell)(unsigned column, unsigned row)) {
	unsigned const side = t->width, inX = x % side, inY = y % side;
	for (unsigned row = 0; row * side < JAL_SIDE + inY; row++) {
		for (unsigned column = 0; column * side < JAL_SIDE + inX; column++) {
			struct JalCell const c = cell((x / side + column) % columns, (y / side + row) % rows);
			const uint8_t* const tile = t->dots + (size_t) (c.tile % t->count) * side * side;
			int const left = (int) (column * side) - (int) inX, top = (int) (row * side) - (int) inY, size = (int) side;
			int const first = left < 0 ? -left : 0, end = left + size > JAL_SIDE ? JAL_SIDE - left : size;
			int const under = top + size > JAL_SIDE ? JAL_SIDE - top : size;
			unsigned const turnX = c.flipX ? side - 1 : 0, turnY = c.flipY ? side - 1 : 0;  // (a side is 8 or 16)
			for (int line = top < 0 ? -top : 0; line < under; line++) {
				const uint8_t* const from = tile + ((unsigned) line ^ turnY) * side;
				uint32_t* const to = dots + (top + line) * JAL_SIDE;
				for (int i = first; i < end; i++) {
					if (!(i & 7) && i + 8 <= end && isEmpty(from + (((unsigned) i ^ turnX) & ~7u), clear)) {
						i += 7;
						continue;
					}
					unsigned const dot = from[(unsigned) i ^ turnX];
					if (dot != clear) {
						to[left + i] = c.colors[dot];
					}
				}
			}
		}
	}
}

void jalBody(uint32_t* dots, const struct ArcTiles* t, const struct JalCell* c, unsigned clear, int x, int y) {
	int const side = t->width;
	const uint8_t* const tile = t->dots + (size_t) (c->tile % t->count) * t->width * t->width;
	for (int line = y < 0 ? -y : 0; line < side && y + line < JAL_SIDE; line++) {
		const uint8_t* const from = tile + (c->flipY ? side - 1 - line : line) * side;
		uint32_t* const to = dots + (y + line) * JAL_SIDE;
		for (int i = x < 0 ? -x : 0; i < side && x + i < JAL_SIDE; i++) {
			if (!(i & 7) && isEmpty(from + (c->flipX ? side - 8 - i : i), clear)) {
				i += 7;
				continue;
			}
			unsigned const dot = from[c->flipX ? side - 1 - i : i];
			if (dot != clear) {
				uint32_t const color = c->colors[dot];
				to[x + i] = color >> 24 & MIX ? mix(to[x + i], color, color >> 24) : color;
			}
		}
	}
}

void jalShow(const uint32_t* dots, unsigned top, bool turned) {
	unsigned const width = arcOutput.width, height = arcOutput.height;
	for (unsigned y = 0; y < height; y++) {
		const uint32_t* const from = dots + (turned ? JAL_SIDE - 1 - top - y : top + y) * JAL_SIDE;
		uint32_t* const to = arcPicture + y * width;
		if (turned) {
			for (unsigned x = 0; x < width; x++) {
				to[x] = from[JAL_SIDE - 1 - x] & 0xFFFFFF;
			}
		} else {
			for (unsigned x = 0; x < width; x++) {
				to[x] = from[x] & 0xFFFFFF;
			}
		}
	}
}
