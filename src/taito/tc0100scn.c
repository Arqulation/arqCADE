/* Copyright (c) Nicola Salmoria
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's taito/tc0100scn.cpp (BSD-3-Clause). */

#include "tc0100scn.h"

#include "../simd.h"

#include <stddef.h>
#include <stdlib.h>

enum { WIDE = 0x10, TURNED = 1 };
enum { MOST = 1024, EIGHT = 8 };  // dots: of a line, and of a tile

bool tc0100RomSet(struct Tc0100Rom* rom, const uint8_t* tiles, uint32_t size, bool oneBit) {
	rom->tiles = tiles, rom->count = size / (oneBit ? 8 : 32), rom->oneBit = oneBit;
	return tiles && rom->count;
}

void tc0100Write(struct Tc0100* t, unsigned n, uint16_t data, uint16_t mask) {
	t->control[n & 7] = (uint16_t) ((t->control[n & 7] & ~mask) | (data & mask));
}

// Eight dots of a tile, the left one in the upper four bits
static uint32_t romDots(const struct Tc0100Rom* rom, uint32_t code, unsigned row) {
	code = code < rom->count ? code : code % rom->count;
	if (!rom->oneBit) {
		const uint8_t* const p = rom->tiles + code * 32 + row * 4;
		return (uint32_t) p[0] << 24 | (uint32_t) p[1] << 16 | (uint32_t) p[2] << 8 | p[3];
	}
	uint32_t const bits = rom->tiles[code * 8 + row];
	uint32_t dots = 0;
	for (unsigned i = 0; i < 8; i++) {
		dots |= (bits >> i & 1) << (4 * i);
	}
	return dots;
}

uint8_t* tc0100Joined(const uint8_t* tiles, const uint8_t* high, uint32_t count) {
	uint8_t* const joined = malloc((size_t) count * TC0100_JOINED);
	if (!joined) {
		return NULL;
	}
	for (size_t at = 0; at < (size_t) count * TC0100_JOINED; at++) {
		unsigned const low = tiles[at >> 1] >> (at & 1 ? 0 : 4) & 15, two = high[at >> 2] >> (6 - 2 * (at & 3)) & 3;
		joined[at] = (uint8_t) (two << 4 | low);
	}
	return joined;
}

static uint32_t textDots(uint16_t word) {
	uint32_t dots = 0;
	for (unsigned i = 0; i < 8; i++) {
		dots |= ((uint32_t) (word >> (8 + i) & 1) << 1 | (word >> i & 1)) << (4 * i);
	}
	return dots;
}

static inline __attribute__((always_inline)) void lineOf(const struct Tc0100* t, const struct Tc0100Rom* rom, unsigned layer, int y, int width, bool whole, uint16_t* line, uint8_t* over, uint8_t bit, bool six) {
	unsigned const shift = six ? 6 : 4;  // from a color's number to its first dot's
	bool const wide = t->control[6] & WIDE, turned = t->control[7] & TURNED, text = layer == TC0100_TEXT;
	// The picture turned over is the same picture from its other corner, with offsets of its own.
	bool const second = rom->second && !wide;
	int const own = 16 + rom->x + (wide ? rom->wideX : second ? 2 : 0), down = rom->y - (second ? 1 : 8);
	int const dx = turned ? 32 - own + (text ? rom->turnedTextX + 7 : rom->turnedX) : own;
	int const dy = turned ? -down + (text ? rom->turnedTextY : 0) : down;
	unsigned const screenY = (unsigned) ((turned ? 255 - y : y) + dy);
	unsigned columns = (wide ? 1024 : 512) - 1, rows = (wide && text ? 256 : 512) - 1;
	unsigned x = (unsigned) (dx - t->control[layer]);
	unsigned const row = screenY - t->control[3 + layer];
	const uint16_t* map;
	const uint16_t* column = NULL;
	const uint16_t* characters = NULL;
	if (text) {
		map = t->ram + (wide ? 0x9000 : 0x2000);
		characters = t->ram + (wide ? 0x8800 : 0x3000);
	} else {
		map = t->ram + (layer ? 0x4000 : 0);
		x -= t->ram[(wide ? 0x8000 : 0x6000) + layer * 0x200 + (screenY & 0x1FF)];
		column = layer ? t->ram + (wide ? 0x8400 : 0x7000) : NULL;
	}
	// Whole tiles, one after the other: 0 for a clear dot, unless all are drawn
	uint16_t room[MOST + EIGHT], back[MOST];
	unsigned const inside = x & 7;
	Dots const all = (Dots) { 0 } + (uint16_t) (whole ? 0xFFFF : 0);
	x &= ~7u;
	uint32_t any = whole;
	for (unsigned at = 0; at < inside + (unsigned) width; at += EIGHT) {
		unsigned const tileX = ((x + at) & columns) >> 3;
		unsigned const cy = (row - (column ? column[tileX & 127] : 0u)) & rows;
		unsigned const place = (cy >> 3) * ((columns + 1) >> 3) + tileX;
		uint16_t const attribute = text ? map[place] : map[2 * place];
		unsigned const tileY = attribute & 0x8000 ? ~cy & 7 : cy & 7;
		bool const straight = !(attribute & 0x4000);
		uint32_t dots = 0;  // (a clear tile's are 0 whichever way it is turned)
		uint64_t joined = 0;
		uint16_t color;
		if (text) {
			dots = textDots(characters[(attribute & 0xFF) * 8 + tileY]);
			color = (uint16_t) (rom->colors[layer] + ((attribute >> 8 & 0x3F) << shift));
		} else {
			uint16_t const code = map[2 * place + 1];
			uint32_t const number = t->banked ? (code & 0x7FFFu) | (uint32_t) t->bank << 15 : code;
			if (six) {
				memcpy(&joined, rom->joined + (size_t) (number < rom->count ? number : number % rom->count) * TC0100_JOINED + tileY * EIGHT, sizeof(joined));
			} else {
				dots = romDots(rom, number, tileY);
			}
			color = (uint16_t) (rom->colors[layer] + ((attribute & 0xFF) << shift));
		}
		any |= dots | (joined != 0);
		if (!(dots | whole) && !joined) {
			dotsStore(room + at, (Dots) { 0 });
			continue;
		}
		Dots const each = six && !text ? dotsBytes(straight ? joined : __builtin_bswap64(joined)) : dotsOf(dots, straight);
		dotsStore(room + at, ((Dots) (each != 0) | all) & (each + color));
	}
	if (!any) {
		return;  // as most lines of most games' layers are
	}
	const uint16_t* from = room + inside;
	if (turned) {
		int i = 0;
		for (; i + EIGHT <= width; i += EIGHT) {
			dotsStore(back + i, dotsReversed(dotsLoad(from + width - EIGHT - i)));
		}
		for (; i < width; i++) {
			back[i] = from[width - 1 - i];
		}
		from = back;
	}
	dotsTake(line, over, from, width, whole, bit);
}

void tc0100Line(const struct Tc0100* t, const struct Tc0100Rom* rom, unsigned layer, int y, int width, bool whole, uint16_t* line, uint8_t* over, uint8_t bit) {
	if (t->control[6] >> layer & 1) {
		return;
	} else if (rom->joined) {
		lineOf(t, rom, layer, y, width, whole, line, over, bit, true);
	} else {
		lineOf(t, rom, layer, y, width, whole, line, over, bit, false);
	}
}
