/* Copyright (c) Bryan McPhail, David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's dataeast/deckarn.cpp (BSD-3-Clause). */

#include "deckarn.h"

#include <string.h>

enum { SIZE = 16 };

void deckarnTile(const struct ArcTiles* tiles, uint32_t code, uint8_t color, bool flipX, bool flipY, int x, int y, int top, int bottom,
	uint8_t (*lines)[DECKARN_WIDTH]) {
	const uint8_t* const its = tiles->dots + (size_t) (code % tiles->count) * SIZE * SIZE;
	int const left = x < 0 ? -x : 0, right = x > DECKARN_WIDTH - SIZE ? DECKARN_WIDTH - x : SIZE;
	for (int j = y < top ? top - y : 0; j < SIZE && y + j < bottom; j++) {
		const uint8_t* const from = its + (flipY ? SIZE - 1 - j : j) * SIZE;
		uint8_t* const to = lines[y + j - top];
		for (int i = left; i < right; i++) {
			uint8_t const dot = from[flipX ? SIZE - 1 - i : i];
			if (dot) {
				to[x + i] = color | dot;
			}
		}
	}
}

void deckarnDraw(const uint16_t* list, unsigned words, const struct ArcTiles* tiles, bool flipped, int top, int bottom, uint8_t (*lines)[DECKARN_WIDTH]) {
	enum { SHOWN = 0x8000, HIGH = 0x800, SHOWN_TOO = 1, FLIP_Y = 2, FLIP_X = 4 };
	memset(lines, 0, (size_t) (bottom - top) * DECKARN_WIDTH);
	if (!tiles->count) {
		return;
	}
	for (unsigned at = 0; at + 4 <= words; at += 4) {
		const uint16_t* const s = list + at;
		if (!(s[0] & SHOWN) || !(s[1] & SHOWN_TOO)) {
			continue;
		}
		bool const high = s[0] & HIGH;
		bool flipX = s[1] & FLIP_X, flipY = s[1] & FLIP_Y;
		uint32_t const code = s[3] & (high ? 0xFFEu : 0xFFFu);
		uint8_t const color = (uint8_t) (s[3] >> 12 << 4);
		int x = 256 - (((s[2] & 0x1FF) + 16) & 0x1FF), y = 256 - (((s[0] & 0x1FF) + (high ? 32 : 16)) & 0x1FF);
		if (flipped) {
			x = 240 - x, y = 240 - y - (high ? SIZE : 0);
			flipX = !flipX, flipY = !flipY;
		}
		uint32_t const upper = high && flipY;
		deckarnTile(tiles, code | upper, color, flipX, flipY, x, y, top, bottom, lines);
		if (high) {
			deckarnTile(tiles, code | !upper, color, flipX, flipY, x, y + SIZE, top, bottom, lines);
		}
	}
}
