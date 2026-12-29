/* Copyright (c) Bryan McPhail, David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's shared/decospr.cpp (BSD-3-Clause). */

#include "deco52.h"
#include "../simd.h"

#include <string.h>

enum { SIZE = 16 };

static struct {
	const struct ArcTiles* tiles;
	uint16_t* dots;
	int width, top, bottom;
} to;

static void tileDraw(uint32_t code, uint16_t color, bool flipX, bool flipY, int x, int y) {
	if (x <= -SIZE || x >= to.width || y <= to.top - SIZE || y >= to.bottom) {
		return;
	}
	const uint8_t* const its = to.tiles->dots + (size_t) (code % to.tiles->count) * SIZE * SIZE;
	int const left = x < 0 ? -x : 0, right = x > to.width - SIZE ? to.width - x : SIZE;
	int const last = y > to.bottom - SIZE ? to.bottom - y : SIZE;
	for (int j = y < to.top ? to.top - y : 0; j < last; j++) {
		const uint8_t* const from = its + (flipY ? SIZE - 1 - j : j) * SIZE;
		uint16_t* const line = to.dots + (y + j) * to.width + x;
		if (right - left == SIZE) {
			for (unsigned half = 0; half < 2; half++) {
				Dots const its = dotsTurned(from + 8 * (half ^ flipX), flipX);
				dotsStore(line + 8 * half, dotsPick((Dots) (its != 0), its | color, dotsLoad(line + 8 * half)));
			}
		} else if (flipX) {
			for (int i = left; i < right; i++) {
				if (from[SIZE - 1 - i]) {
					line[i] = (uint16_t) (color | from[SIZE - 1 - i]);
				}
			}
		} else {
			for (int i = left; i < right; i++) {
				if (from[i]) {
					line[i] = (uint16_t) (color | from[i]);
				}
			}
		}
	}
}

static int signedNine(unsigned x, int from) {  // from: the first number that is a negative one
	int const n = x & 0x1FF;
	return n >= from ? n - 0x200 : n;
}

static void first(const uint16_t* s, const struct Deco52Look* look, bool flipped, bool odd) {
	unsigned const word = s[0], where = s[2];
	if (word >> (look->second ? 10 : 12) & 1 && odd) {
		return;
	}
	unsigned const size = look->second ? (word >> 8 & 2) | (word >> 12 & 1) : word >> 9 & 3;
	int const high = 1 << size, edge = look->width - SIZE;
	uint16_t const color = (uint16_t) ((where >> 9 & 0x7F) << 8 | (word & 0x8000));
	int const right = flipped ? -look->right : look->right;
	int x = edge - signedNine((unsigned) ((int) where + right), look->width), y = 240 - signedNine((unsigned) ((int) word + look->down), 256);
	bool flipX = word & 0x2000, flipY = word & 0x4000;
	uint32_t code = s[1] & (look->copy ? 0xFFFF : ~(uint32_t) (high - 1));
	int const next = flipY ? 1 : -1;  // from its lowest tile up
	code += next < 0 ? (uint32_t) high - 1 : 0;
	int step = -SIZE;
	if (flipped) {
		y = 240 - y, flipY = !flipY, step = SIZE;
	}
	if (flipped != look->mirrored) {
		x = edge - x, flipX = !flipX;
	}
	for (int n = high - 1; n >= 0; n--) {
		uint32_t const tile = code + (uint32_t) (n * next);
		tileDraw(tile, color, flipX, flipY, x, y + n * step);
		if (word & 0x800) {
			tileDraw(tile - (uint32_t) high, color, flipX, flipY, flipped ? x + SIZE : x - SIZE, y + n * step);
		}
	}
}

static void second(const uint16_t* s, bool flipped, bool odd) {
	if (s[0] & 0x2000 && odd) {
		return;
	}
	int const high = s[2] >> 12, wide = s[2] >> 8 & 15;
	uint16_t const color = (uint16_t) (s[2] << 8);
	bool const flipX = !(s[0] & 0x4000) != flipped, flipY = !(s[0] & 0x8000) != flipped;
	int x, y;
	if (!flipped) {
		x = signedNine(s[1], 0x181), y = signedNine(s[0], 0x181);
		x += flipX ? SIZE * wide : -SIZE, y += flipY ? SIZE * high : -SIZE;
	} else {
		x = 304 - signedNine(s[1], 256), y = 240 - signedNine(s[0], 256);
		x -= x >= 432 ? 512 : 0, y -= y >= 384 ? 512 : 0;
		x += flipX ? SIZE : -SIZE * wide, y += flipY ? SIZE : -SIZE * high;
	}
	for (int i = 0; i < wide; i++) {
		for (int j = 0; j < high; j++) {
			int const atX = x + (flipX ? -SIZE : SIZE) * (wide - i), atY = y + (flipY ? -SIZE : SIZE) * (high - j);
			uint32_t const tile = s[3] + (uint32_t) (j + high * i);
			tileDraw(tile, color, flipX, flipY, atX, atY);
			tileDraw(tile, color, flipX, flipY, atX, atY - 512);
		}
	}
}

void deco52Draw(const uint16_t* list, unsigned words, const struct Deco52Look* look, bool flipped, bool odd, int top, int bottom, uint16_t* dots) {
	memset(dots + top * look->width, 0, (size_t) (bottom - top) * look->width * sizeof(dots[0]));
	if (!look->tiles->count) {
		return;
	}
	to.tiles = look->tiles, to.dots = dots, to.width = look->width, to.top = top, to.bottom = bottom;
	for (unsigned at = 0; at + 4 <= words; at += 4) {
		if (at && !memcmp(list + at, list + at - 4, 4 * sizeof(list[0]))) {
			continue;                              // the one before it once more, as a list that is still empty has: it changes nothing
		}
		if (look->other) {
			second(list + at, flipped, odd);
		} else {
			first(list + at, look, flipped, odd);
		}
	}
}
