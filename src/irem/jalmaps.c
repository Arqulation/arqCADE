/* Copyright (c) Luca Elia
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's jaleco/ms1_tmap.cpp (BSD-3-Clause). */

#include "jalmaps.h"
#include "../simd.h"

#include <string.h>

enum { SMALL = 0x10, PAGE = 256 };
static const struct { uint8_t across, down; } pages[2][4] = {
	{ { 16, 2 }, { 8, 4 }, { 4, 8 }, { 2, 16 } },
	{ { 8, 1 }, { 4, 2 }, { 4, 2 }, { 2, 4 } },
};

bool jalMapLoad(struct JalMapWires* w, const char* tag, unsigned small, unsigned colorBits) {
	const struct ArcMemory* const rom = arcMemory(tag);
	w->small = (uint8_t) small, w->large = 4, w->colorBits = (uint8_t) colorBits;
	if (!rom || rom->size < 32) {
		return false;
	}
	struct ArcLayout const l = {
		.width = 8, .height = 8, .planes = 4, .count = rom->size / 32, .step = 256, .plane = { 0, 1, 2, 3 },
		.x = { 0, 4, 8, 12, 16, 20, 24, 28 }, .y = { 0, 32, 64, 96, 128, 160, 192, 224 },
	};
	return arcTilesLoad(&w->tiles, rom, &l);
}

void jalMapPower(struct JalMap* m) {
	memset(m, 0, sizeof(*m));
	memset(m->ram, 0xFF, sizeof(m->ram));  // (one of the driving games never fills the lower half, and shows no tiles there)
}

void jalMapLine(const struct JalMap* m, const struct JalMapWires* w, unsigned line, uint16_t* to, unsigned width) {
	bool const small = m->scroll[2] & SMALL;
	unsigned const wide = pages[small][m->scroll[2] & 3].across, high = pages[small][m->scroll[2] & 3].down;
	unsigned const y = (line + m->scroll[1]) & (high * PAGE - 1), row = y >> 3, shift = 16 - w->colorBits;
	unsigned const left = m->scroll[0] & 7, tiles = (left + width + 7) >> 3, first = m->scroll[0] >> 3;
	uint16_t room[JAL_WIDEST + 16];
	for (unsigned i = 0; i < tiles; i++) {
		unsigned const column = (first + i) & (wide * PAGE / 8 - 1);
		unsigned word, tile;
		if (small) {                       // (both count down a page's columns first, one after the other)
			word = m->ram[((column & 31) * 32 + ((row >> 5) * wide + (column >> 5)) * 1024 + (row & 31)) & (JAL_MAP - 1)];
			tile = ((word & 0xFFF) + m->bank * 4096u) * w->small;
		} else {
			word = m->ram[((column >> 1 & 15) * 16 + ((row >> 5) * wide + (column >> 5)) * 256 + (row >> 1 & 15)) & (JAL_MAP - 1)];
			tile = ((word & 0xFFF) + m->bank * 4096u) * w->large + (row & 1) + (column & 1) * 2;
		}
		const uint8_t* const from = w->tiles.dots + (size_t) (tile < w->tiles.count ? tile : tile % w->tiles.count) * 64 + (y & 7) * 8;
		dotsStore(room + 8 * i, dotsWide(from) | (uint16_t) (word >> shift << 4));
	}
	memcpy(to, room + left, width * sizeof(*to));
}
