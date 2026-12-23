/* Copyright (c) Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's sega/segaic16_road.cpp (BSD-3-Clause). */

#include "s16road.h"

#include <stdlib.h>
#include <string.h>

enum { WIDTH = 320, ROW = 512, ROWS = 256 };

bool s16RoadLoad(struct S16RoadRom* rom, enum S16RoadKind kind, const uint8_t* data, uint32_t size) {
	unsigned const roads = kind == S16_ROAD_CHIP ? 2 : 1;
	rom->kind = kind;
	rom->dots = size ? malloc((size_t) (roads * ROWS + 1) * ROW) : NULL;
	if (!rom->dots) {
		return false;
	}
	for (unsigned y = 0; y < roads * ROWS; y++) {
		uint8_t* const row = rom->dots + (size_t) y * ROW;
		uint32_t const at = (y & 0xFF) * 0x40 + (y >> 8) * 0x8000;
		for (unsigned x = 0; x < ROW; x++) {
			unsigned const low = data[(at + x / 8) % size] >> (~x & 7) & 1, high = data[(at + x / 8 + 0x4000) % size] >> (~x & 7) & 1;
			row[x] = (uint8_t) (low | high << 1);
			if (kind == S16_ROAD_CHIP && x >= 248 && x < 256 && row[x] == 3) {
				row[x] = 7;  // the stripe in its middle
			}
		}
	}
	memset(rom->dots + (size_t) roads * ROWS * ROW, 3, ROW);  // a row of nothing
	return true;
}

void s16RoadSwap(struct S16Road* r) {
	for (unsigned i = 0; i < 0x800; i++) {
		uint16_t const t = r->ram[i];
		r->ram[i] = r->shown[i], r->shown[i] = t;
	}
}

// The board of plain logic, by its counters and flip-flops
static void plainRoad(const struct S16Road* r, const struct S16RoadRom* rom, unsigned y, bool front, uint16_t* out) {
	uint16_t const control = r->ram[y];
	unsigned const n = control & 0xFF;
	if ((control >> 10 & 3 ? true : false) != front) {
		return;
	}
	unsigned const place = r->ram[0x100 + n], beside = r->ram[0x200 + n], look = r->ram[0x300 + n];
	uint16_t colors[2][4], ground[2];
	for (unsigned late = 0; late < 2; late++) {
		ground[late] = (uint16_t) (rom->ground | (beside >> (late ? 0 : 8) & 0x3F));
		for (unsigned dot = 0; dot < 4; dot++) {
			unsigned const d = look & 0x80 && dot == 3 ? 0 : dot;
			colors[late][dot] = (uint16_t) (rom->colors | late << 3 | d << 1 | (look >> (d << 1 | late) & 1));
		}
	}
	const uint8_t* const row = rom->dots + (size_t) n * ROW;
	bool const none = rom->kind == S16_ROAD_SHARRIER && (control & 0x200);
	bool const plain = rom->kind == S16_ROAD_HANGON && !(control & 0x200);
	unsigned dot8 = place & 7, byte = place >> 3 & 0xFF, shift = 0;
	bool forward = place >> 11 & 1, outside = true;
	for (int x = -24; x < WIDTH; x++) {
		bool const next = dot8 == 7;
		forward = (forward && byte != 0xFF) || !(control & 0x100);
		outside |= plain;
		unsigned dot = 3;
		if (!none && (byte & 0xC0) == 0xC0) {
			dot = row[(byte & 0x3F) << 3 | (shift & 1 ? dot8 : dot8 ^ 7)];
		}
		if (x >= 0) {
			unsigned const late = shift >> 3 & 1;
			out[x] = outside && dot == 3 ? ground[late] : colors[late][dot];
		}
		dot8 = (dot8 + 1) & 7;
		if (next) {
			byte = (forward ? byte + 1 : byte - 1) & 0xFF;
		}
		outside = !(!forward && (shift & 0x80));
		shift = (shift << 1 | forward) & 0xFF;
	}
}

// The chip's two roads. For the dots of both, which of them is in front: bit n for the second's dot n.
static const uint8_t before[2][8] = { { 0x80, 0x81, 0x81, 0x87, 0, 0, 0, 0x00 }, { 0x81, 0x81, 0x81, 0x8F, 0, 0, 0, 0x80 } };

static void chipRoad(const struct S16Road* r, const struct S16RoadRom* rom, unsigned y, bool front, uint16_t* out) {
	uint16_t const which[2] = { r->shown[y], r->shown[0x100 + y] };
	bool const plain[2] = { which[0] & 0x800, which[1] & 0x800 };
	unsigned const control = r->control & 3;
	if (!front) {
		static const int8_t first[4] = { 0, 0, 1, 1 }, second[4] = { -1, 1, 0, -1 };
		int const road = plain[first[control]] ? first[control] : second[control] >= 0 && plain[second[control]] ? second[control] : -1;
		for (unsigned x = 0; road >= 0 && x < WIDTH; x++) {
			out[x] = (uint16_t) (rom->sky | (which[road] & 0x7F));
		}
		return;
	}
	if (plain[0] && plain[1]) {
		return;
	}
	const uint8_t* row[2];
	unsigned at[2];
	uint16_t colors[2][8] = { { 0 } };
	for (unsigned i = 0; i < 2; i++) {
		unsigned const n = r->control & 4 ? 0x100 * i + y : which[i] & 0x1FFu;
		unsigned const look = r->shown[0x600 + n], shift = 4 * i;
		row[i] = rom->dots + (size_t) (plain[i] ? 2 * ROWS : i * ROWS + (which[i] >> 1 & 0xFF)) * ROW;
		at[i] = (r->shown[0x200 * (i + 1) + n] - (0x5F8u + (unsigned) rom->left)) & 0xFFF;
		for (unsigned dot = 0; dot < 3; dot++) {
			colors[i][dot] = (uint16_t) (rom->colors ^ (8 * i + 2 * dot) ^ (look >> (shift + dot) & 1));
		}
		colors[i][7] = (uint16_t) (rom->colors ^ (8 * i + 6) ^ (look >> (shift + 3) & 1));
		colors[i][3] = which[i] & 0x200 ? colors[i][0] : (uint16_t) (rom->ground ^ (16 * i) ^ (look >> 8 & 15));
	}
	if (control == 0 || control == 3) {
		unsigned const i = control & 1;
		for (unsigned x = 0; !plain[i] && x < WIDTH; x++, at[i] = (at[i] + 1) & 0xFFF) {
			out[x] = colors[i][at[i] < ROW ? row[i][at[i]] : 3];
		}
		return;
	}
	for (unsigned x = 0; x < WIDTH; x++) {
		unsigned const a = at[0] < ROW ? row[0][at[0]] : 3, b = at[1] < ROW ? row[1][at[1]] : 3;
		out[x] = before[control - 1][a] >> b & 1 ? colors[1][b] : colors[0][a];
		at[0] = (at[0] + 1) & 0xFFF, at[1] = (at[1] + 1) & 0xFFF;
	}
}

void s16RoadLine(const struct S16Road* r, const struct S16RoadRom* rom, unsigned y, bool front, uint16_t* out) {
	if (rom->kind == S16_ROAD_CHIP) {
		chipRoad(r, rom, y, front, out);
	} else {
		plainRoad(r, rom, y, front, out);
	}
}
