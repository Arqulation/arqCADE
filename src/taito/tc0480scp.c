/* Copyright (c) Nicola Salmoria
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's taito/tc0480scp.cpp (BSD-3-Clause). */

#include "tc0480scp.h"

#include <string.h>

enum { ZOOM = 8, TEXT_X = 12, TEXT_Y = 13, CONTROL = 15, FINE_X = 16, FINE_Y = 20 };
enum { WIDE = 0x80, TURNED = 0x40, SAME_SIZE = 0x7F };

bool tc0480RomSet(struct Tc0480Rom* rom, const uint8_t* tiles, uint32_t size) {
	rom->tiles = tiles, rom->count = size / 128;
	return tiles && rom->count;
}

void tc0480Write(struct Tc0480* t, unsigned n, uint16_t data, uint16_t mask) {
	if (n < 24) {
		t->control[n] = (uint16_t) ((t->control[n] & ~mask) | (data & mask));
	}
}

uint16_t tc0480Order(const struct Tc0480* t) {
	static const uint16_t orders[8] = { 0x0123, 0x1230, 0x2301, 0x3012, 0x3210, 0x2103, 0x1032, 0x0321 };
	return orders[t->control[CONTROL] >> 2 & 7];
}

static void textLine(const struct Tc0480* t, const struct Tc0480Rom* rom, int y, int width, uint16_t* line, uint8_t* over, uint8_t bit) {
	bool const turned = t->control[CONTROL] & TURNED, wide = t->control[CONTROL] & WIDE;
	unsigned const row = (unsigned) (turned ? 511 - (y - rom->y + t->control[TEXT_Y] + rom->textY) : y - rom->y - t->control[TEXT_Y] + rom->textY);
	int const first = turned ? (wide ? -3 : -4) + rom->x + t->control[TEXT_X] + rom->textX : 3 + rom->x - t->control[TEXT_X] + rom->textX;
	for (int i = 0; i < width; i++) {
		unsigned const x = (unsigned) (turned ? 511 - (first + i) : first + i) & 511;
		uint16_t const attribute = t->ram[0x6000 + (row >> 3 & 63) * 64 + (x >> 3)];
		unsigned const tileX = attribute & 0x4000 ? ~x & 7 : x & 7, tileY = attribute & 0x8000 ? ~row & 7 : row & 7;
		unsigned const dot = t->ram[0x7000 + (attribute & 0xFF) * 16 + tileY * 2 + (tileX >> 2)] >> (4 * (tileX & 3)) & 15;
		if (dot) {
			line[i] = (uint16_t) (rom->colors + ((attribute >> 8 & 0x3F) << 4 | dot));
			over[i] |= bit;
		}
	}
}

void tc0480Line(const struct Tc0480* t, const struct Tc0480Rom* rom, unsigned layer, int y, int width, bool whole, uint16_t* line, uint8_t* over, uint8_t bit) {
	if (layer == TC0480_TEXT) {
		textLine(t, rom, y, width, line, over, bit);
		return;
	}
	uint16_t const control = t->control[CONTROL], zoom = t->control[ZOOM + layer];
	bool const wide = control & WIDE, turned = control & TURNED;
	unsigned const lists = wide ? 0x4000 : 0x2000, columns = wide ? 1023 : 511;
	const uint16_t* const map = t->ram + layer * (wide ? 0x1000 : 0x800);
	const uint16_t* const scroll = t->ram + lists + layer * 0x200;
	// All in 65536ths of a dot of the layer. (The backgrounds start four dots apart.)
	uint32_t const stepX = 0x10000u - (zoom & 0xFF00), stepY = 0x10000u - ((uint32_t) (zoom & 0xFF) - 0x7F) * 512;
	int const apart = (int) (layer * 4);
	uint32_t x = (uint32_t) (15 - t->control[layer] + (turned ? rom->turnedX : 0)) << 16;
	x += (0xFFu - (t->control[FINE_X + layer] & 0xFF)) << 8;
	x += (uint32_t) (rom->x - 15 - apart) * stepX;
	uint32_t rowAt = (uint32_t) (t->control[4 + layer] + (turned ? rom->turnedY : 0)) << 16;
	rowAt += (uint32_t) (t->control[FINE_Y + layer] & 0xFF) << 8;
	rowAt -= (uint32_t) (rom->y - y) * stepY;
	unsigned row = rowAt >> 16;
	uint32_t step = stepX;
	if (layer >= 2) {
		unsigned const place = (unsigned) (y - rom->y) & 511;
		row += t->ram[lists + 0x1400 + (layer - 2) * 0x200 + (turned ? 511 - place : place)];
	}
	row = (turned ? ~row : row) & 511;
	x -= (uint32_t) scroll[row] << 16;
	if (layer >= 2 || zoom != SAME_SIZE) {
		x -= (uint32_t) scroll[row + 0x800] << 8 & 0xFFFF;
	}
	if (layer >= 2 && (control & (layer - 1))) {
		uint32_t const own = (uint32_t) (t->ram[lists + 0x1000 + (layer - 2) * 0x200 + row] & 0xFF) << 8;
		x -= (uint32_t) (rom->x - 0x1F + apart) * own;
		step -= own;
	}
	unsigned tile = ~0u;
	uint64_t dots = 0;
	uint16_t color = 0;
	const uint16_t* const rowMap = map + 2 * (row >> 4) * ((columns + 1) >> 4);
	for (int i = 0; i < width; i++, x += step) {
		unsigned const at = (turned ? ~(x >> 16) : x >> 16) & columns;
		if (at >> 4 != tile) {
			tile = at >> 4;
			uint16_t const attribute = rowMap[2 * tile];
			unsigned const inside = attribute & 0x8000 ? ~row & 15 : row & 15;
			memcpy(&dots, rom->tiles + (rowMap[2 * tile + 1] & 0x7FFFu) % rom->count * 128 + inside * 8, 8);
			if (attribute & 0x4000) {  // (the left dot is the first byte's lower half)
				dots = __builtin_bswap64(dots);
				dots = (dots >> 4 & 0x0F0F0F0F0F0F0F0F) | (dots & 0x0F0F0F0F0F0F0F0F) << 4;
			}
			color = (uint16_t) (rom->colors + ((attribute & 0xFF) << 4));
		}
		unsigned const dot = dots >> (4 * (at & 15)) & 15;
		if (dot || whole) {
			line[i] = color | (uint16_t) dot;
			over[i] |= bit;
		}
	}
}
