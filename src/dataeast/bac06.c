/* Copyright (c) Bryan McPhail, David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's dataeast/decbac06.cpp and dataeast/decmxc06.cpp (BSD-3-Clause). */

#include "bac06.h"

#include <string.h>

// The control registers: the first one's bits, and what the others hold
enum { SMALL = 1, ROWS_FIRST = 2, BY_ROWS = 4, BY_COLUMNS = 8, FLIPPED = 0x80 };
enum { MODES, UNKNOWN, BANK, SHAPE };
enum { ACROSS, DOWN, COLUMN_SHIFT, ROW_SHIFT };

static uint16_t* wordAt(struct Bac06* b, enum Bac06Part part, unsigned word) {
	switch (part) {
	case BAC06_CONTROL: return &b->control[word & 3];
	case BAC06_SCROLL: return &b->scroll[word & 3];
	case BAC06_COLUMNS: return &b->columns[word & 0x3F];
	case BAC06_ROWS: return &b->rows[word & 0x1FF];
	default: return &b->map[b->control[BANK] & 1][word & 0xFFF];
	}
}

uint16_t bac06Read(const struct Bac06* b, enum Bac06Part part, unsigned word) {
	return *wordAt((struct Bac06*) b, part, word);
}

void bac06Write(struct Bac06* b, enum Bac06Part part, unsigned word, uint16_t data, uint16_t mask) {
	uint16_t* const w = wordAt(b, part, word);
	*w = (uint16_t) ((*w & ~mask) | (data & mask));
}

bool bac06Flipped(const struct Bac06* b) {
	return b->control[MODES] & FLIPPED;
}

// Where in its RAM the tile of a column and a row is. The map is of squares of 16 by 16 tiles (32 by 32 small ones), four times as wide as high,
// twice each way, or four times as high.
static unsigned largePlace(unsigned shape, bool rowsFirst, unsigned columns, unsigned column, unsigned row) {
	switch (shape) {
	case 0:
		return rowsFirst ? (column & 15) + (row << 4) + ((column & 0x1F0) << 4) : row + ((columns - 1 - column) << 4);
	case 1: return (column & 15) + (row << 4) + ((column & 0xF0) << 5);
	default: return (column & 15) + (row << 4) + ((column & 0x70) << 6);
	}
}

static unsigned smallPlace(unsigned shape, unsigned column, unsigned row) {
	switch (shape) {
	case 0: return (column & 31) + (row << 5) + ((column & 0x60) << 5);
	case 1: return (column & 31) + ((row & 31) << 5) + ((row & 32) << 5) + ((column & 32) << 6);
	default: return column + (row << 5);
	}
}

void bac06Line(const struct Bac06* b, const struct Bac06Look* look, bool flipped, int y, uint8_t dots[BAC06_WIDTH]) {
	bool const small = b->control[MODES] & SMALL ? look->small != NULL : look->large == NULL;
	const struct ArcTiles* const tiles = small ? look->small : look->large;
	bool const rowsFirst = b->control[MODES] & ROWS_FIRST;
	bool const byRows = b->control[MODES] & BY_ROWS && !look->plain, byColumns = b->control[MODES] & BY_COLUMNS && !look->plain;
	unsigned const shape = (b->control[SHAPE] & 3) == 3 ? 1 : b->control[SHAPE] & 3;
	unsigned const columns = small ? 128u >> shape : (64u << look->wide) >> shape, rows = small ? 32u << shape : 16u << shape;
	unsigned const size = small ? 8 : 16, width = columns * size, height = rows * size;
	unsigned const rowShift = b->scroll[ROW_SHIFT] & 15, columnShift = b->scroll[COLUMN_SHIFT] & 15;
	const uint16_t* const map = b->map[b->control[BANK] & 1];
	if (!tiles || !tiles->count) {
		memset(dots, 0, BAC06_WIDTH);
		return;
	}

	// (With the columns first, what it scrolls across goes the other way, and each tile is the other way round.)
	int across = rowsFirst ? b->scroll[ACROSS] : -(int) b->scroll[ACROSS] - 0x100;
	int const down = (flipped ? (int) height - 256 - b->scroll[DOWN] : b->scroll[DOWN]) + y;
	across += byRows ? b->rows[(down >> rowShift) & (0x1FF >> rowShift)] : 0;
	across = flipped ? (int) width - 256 - across : across;
	bool const mirrored = (small || !look->turned ? !rowsFirst : rowsFirst) != flipped;
	for (int x = 0; x < BAC06_WIDTH;) {
		int const from = across + x;
		int n = 8 - (from & 7);
		n = n < BAC06_WIDTH - x ? n : BAC06_WIDTH - x;
		int const line = down + (byColumns ? b->columns[((from >> 3) >> columnShift) & (0x3F >> columnShift)] : 0);
		unsigned dotX = (unsigned) from & (width - 1), dotY = (unsigned) line & (height - 1);
		dotX = flipped ? width - 1 - dotX : dotX, dotY = flipped ? height - 1 - dotY : dotY;
		unsigned const column = dotX / size, row = dotY / size;
		unsigned const tile = map[(small ? smallPlace(shape, column, row) : largePlace(shape, rowsFirst, columns, column, row)) & 0xFFF];
		uint8_t const color = (uint8_t) (tile >> 12 << 4);
		const uint8_t* const its = tiles->dots + (size_t) ((tile & 0xFFF) % tiles->count) * size * size + dotY % size * size;
		unsigned const first = rowsFirst ? dotX % size : size - 1 - dotX % size;
		const uint8_t* dot = its + (look->turned && !small ? size - 1 - first : first);
		int const step = mirrored ? -1 : 1;
		for (; n; n--, dot += step) {
			dots[x++] = color | *dot;
		}
	}
}

void mxc06Draw(const uint16_t* list, unsigned words, const struct ArcTiles* tiles, bool flipped, bool odd, int top, int bottom, uint8_t (*lines)[BAC06_WIDTH]) {
	enum { SHOWN = 0x8000, FLIP_Y = 0x4000, FLIP_X = 0x2000, FLICKERS = 0x800 };
	memset(lines, 0, (size_t) (bottom - top) * BAC06_WIDTH);
	if (!tiles->count) {
		return;
	}
	for (unsigned at = 0; at + 4 <= words;) {
		const uint16_t* const s = list + at;
		if (!(s[0] & SHOWN)) {
			at += 4;
			continue;
		}
		int const high = 1 << (s[0] >> 11 & 3), wide = 1 << (s[0] >> 9 & 3);
		uint8_t const color = (uint8_t) (s[2] >> 12 << 4);
		bool const flipX = !(s[0] & FLIP_X) != !flipped, flipY = !(s[0] & FLIP_Y) != !flipped;
		bool const seen = !(s[2] & FLICKERS) || odd;
		int x = s[2] & 0x1FF, y = s[0] & 0x1FF;
		x = 240 - (x >= 256 ? x - 512 : x), y = 240 - (y >= 256 ? y - 512 : y);
		int const step = flipped ? 16 : -16;
		x = flipped ? 240 - x : x, y = flipped ? 240 - y : y;
		// Each column takes the next four words, but only its first tile from them.
		for (int column = 0; column < wide && at + 4 <= words; column++, at += 4, x += step) {
			unsigned code = list[at + 1] & 0x1FFF & ~(unsigned) (high - 1);
			int const next = s[0] & FLIP_Y ? 1 : -1;
			code += next < 0 ? (unsigned) high - 1 : 0;
			if (!seen || x <= -16 || x >= BAC06_WIDTH) {
				continue;
			}
			int const left = x < 0 ? -x : 0, right = x > BAC06_WIDTH - 16 ? BAC06_WIDTH - x : 16;
			for (int n = 0; n < high; n++) {
				const uint8_t* const its = tiles->dots + (size_t) ((code + (unsigned) (n * next)) % tiles->count) * 256;
				int const tileY = y + n * step;
				for (int j = tileY < top ? top - tileY : 0; j < 16 && tileY + j < bottom; j++) {
					const uint8_t* const from = its + (flipY ? 15 - j : j) * 16;
					uint8_t* const to = lines[tileY + j - top];
					for (int i = left; i < right; i++) {
						uint8_t const dot = from[flipX ? 15 - i : i];
						if (dot) {
							to[x + i] = color | dot;
						}
					}
				}
			}
		}
	}
}
