/* Copyright (c) Bryan McPhail, David Haywood, Phil Stroffolino
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's shared/namco_c355spr.cpp (BSD-3-Clause). */

#include "c355.h"

#include <stddef.h>

enum { SIDE = 16, LIST = 256, LAST = 0x100, MIRRORED = 0x8000, EMPTY = 0x8000 };

struct Window {
	int left, right, top, bottom;
};

static int least(int a, int b) {
	return a < b ? a : b;
}

static int most(int a, int b) {
	return a > b ? a : b;
}

// A tile as wide and high as it is said
static void tileDraw(const struct C355* c, const struct Window* w, uint16_t* dots, uint32_t code, uint16_t color, bool flipX, bool flipY, int x, int y,
	int wide, int high) {
	if (!wide || !high) {
		return;
	}
	const uint8_t* const its = c->dots + (size_t) (code % c->tiles) * SIDE * SIDE;
	int const stepX = (SIDE << 16) / wide, stepY = (SIDE << 16) / high;
	int const left = most(x, w->left), right = least(x + wide - 1, w->right), top = most(y, w->top), bottom = least(y + high - 1, w->bottom);
	for (int j = top; j <= bottom; j++) {
		const uint8_t* const from = its + ((flipY ? high - 1 - (j - y) : j - y) * stepY >> 16) * SIDE;
		uint16_t* const to = dots + j * c->width;
		int at = (flipX ? wide - 1 - (left - x) : left - x) * stepX;
		for (int i = left; i <= right; i++, at += flipX ? -stepX : stepX) {
			uint8_t const dot = from[at >> 16];
			if (dot != c->clear) {
				to[i] = (uint16_t) (color + dot);
			}
		}
	}
}

static int signedEleven(unsigned x) {
	return (int) ((x & 0x7FF) ^ 0x400) - 0x400;
}

// How far a shape's middle is from its corner, as large as the sprite is
static int middle(unsigned word, uint32_t zoom) {
	int const far = (int) (((word & 0xFF) * zoom + 0x8000) >> 16);
	return word & 0x100 ? -far : far;
}

static void spriteDraw(const struct C355* c, unsigned which, uint16_t* dots) {
	uint16_t word[7], shape[4];
	for (unsigned i = 0; i < 7; i++) {
		word[i] = c->read(C355_SPRITES, which * 8 + i);
	}
	int const priority = c->priority(word[6]);
	unsigned wide = word[4] & 0x3FF, high = word[5] & 0x3FF;
	if (priority < 0 || !wide || !high) {
		return;
	}
	struct Window w;
	unsigned const window = (word[6] >> 8 & 15) * 4;
	w.left = most(c->read(C355_WINDOWS, window), c->left), w.right = least(c->read(C355_WINDOWS, window + 1), c->right);
	w.top = most(c->read(C355_WINDOWS, window + 2), c->top), w.bottom = least(c->read(C355_WINDOWS, window + 3), c->bottom);
	for (unsigned i = 0; i < 4; i++) {
		shape[i] = c->read(C355_SHAPES, (word[0] & 0x7FFu) * 4 + i);
	}
	unsigned const columns = shape[1] >> 4 & 15 ? shape[1] >> 4 & 15 : 16, rows = shape[1] & 15 ? shape[1] & 15 : 16;
	bool const flipX = word[4] & MIRRORED, flipY = word[5] & MIRRORED;
	int const awayX = middle(shape[2], (wide << 16) / (columns * SIDE)), awayY = middle(shape[3], (high << 16) / (rows * SIDE));
	int const startX = signedEleven(word[2]) + (flipX ? awayX : -awayX);
	int y = signedEleven(word[3]) + (flipY ? awayY : -awayY);
	uint16_t const color = (uint16_t) ((unsigned) priority << 12 | (((word[6] & (c->colors - 1u)) * c->step) & 0xFFF));
	unsigned at = shape[0], leftY = rows * SIDE;
	for (unsigned row = 0; row < rows; row++, leftY -= SIDE) {
		int const tall = (int) (SIDE * high / leftY);  // what is left of the height goes to the rows that are left
		uint32_t const zoomY = (high << 16) / leftY;
		int x = startX;
		unsigned leftX = columns * SIDE, still = wide;
		y -= flipY ? tall : 0;
		for (unsigned column = 0; column < columns; column++, leftX -= SIDE) {
			int const broad = (int) (SIDE * still / leftX);
			uint32_t const zoomX = (still << 16) / leftX;
			uint16_t const tile = c->read(C355_TILES, at++);
			x -= flipX ? broad : 0;
			if (!(tile & EMPTY)) {
				uint32_t const half = c->cut ? 0 : 0x8000;
				tileDraw(c, &w, dots, (c->tile ? c->tile(tile) : tile) + word[1], color, flipX, flipY, x, y, (int) ((zoomX * SIDE + half) >> 16),
					(int) ((zoomY * SIDE + half) >> 16));
			}
			x += flipX ? 0 : broad;
			still -= (unsigned) broad;
		}
		y += flipY ? 0 : tall;
		high -= (unsigned) tall;
	}
}

void c355Draw(const struct C355* c, uint16_t* dots) {
	for (int y = c->top; y <= c->bottom; y++) {
		for (int x = c->left; x <= c->right; x++) {
			dots[y * c->width + x] = C355_NONE;
		}
	}
	for (unsigned i = 0; i < LIST && c->tiles; i++) {
		uint16_t const word = c->read(C355_LIST, i);
		spriteDraw(c, word & 0xFF, dots);
		if (word & LAST) {
			break;
		}
	}
}
