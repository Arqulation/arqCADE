/* Copyright (c) David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's konami/k053246_k053247_k055673.cpp and .h (BSD-3-Clause). */

#include "k055673.h"

enum { ROM_LOW = 4, ROM_HIGH = 6, ROM_MIDDLE = 7, BLOCK = 128, PART = 0x400000, PARTS = 5 };

// How much of the ROMs is dots' lower four bits: four parts of five, of whole megabytes
static uint32_t foursOf(uint32_t size, bool fives) {
	return fives ? size / (PART / 4) / PARTS * PART : size;
}

bool k055673Load(struct K053247Wiring* w, const char* tag, bool fives) {
	struct ArcLayout layout = { .width = 16, .height = 16, .planes = 4, .step = 8 * BLOCK, .plane = { 24, 16, 8, 0 },
		.x = { 0, 1, 2, 3, 4, 5, 6, 7, 32, 33, 34, 35, 36, 37, 38, 39 },
		.y = { 0, 64, 128, 192, 256, 320, 384, 448, 512, 576, 640, 704, 768, 832, 896, 960 } };
	const struct ArcMemory* const rom = arcMemory(tag);
	uint32_t const size = rom ? (uint32_t) rom->size : 0, fours = foursOf(size, fives);
	layout.count = fours / BLOCK;
	if (!layout.count || !arcTilesLoad(&w->tiles, rom, &layout)) {
		return false;
	}
	w->rom = rom->data, w->size = size;
	for (size_t half = 0; fives && half < fours / 4; half++) {  // (half a line of a block)
		for (unsigned x = 0; x < 8; x++) {
			w->tiles.dots[half * 8 + x] |= (uint8_t) ((rom->data[fours + half] >> (7 - x) & 1) << 4);
		}
	}
	return true;
}

static uint16_t wordAt(const struct K053247Wiring* w, uint32_t n) {
	uint32_t const at = 2 * n % w->size;
	return (uint16_t) (w->rom[at] | w->rom[at + 1] << 8);
}

uint16_t k055673Rom(const struct K053247* k, const struct K053247Wiring* w, bool fives, unsigned n) {
	const uint8_t* const r = k->registers;
	uint32_t const at = (uint32_t) r[ROM_HIGH] << 16 | (uint32_t) r[ROM_MIDDLE] << 8 | r[ROM_LOW];
	if (!fives) {
		return wordAt(w, (at & ~3u) + (n & 4 ? 0 : 2) + (n & 3));
	}
	if (n & 2) {
		return w->rom[(foursOf(w->size, fives) + at / 2 + (n & 4 ? 0 : 1)) % w->size];
	}
	return wordAt(w, at + (n & 4 ? 0 : 2) + (n & 1));
}
