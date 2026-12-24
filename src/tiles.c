/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

#include "tiles.h"

#include <stdlib.h>
#include <string.h>

static unsigned bitAt(const struct ArcMemory* m, uint64_t bit) {
	return bit >> 3 < m->size ? m->data[bit >> 3] >> (~bit & 7) & 1 : 0;
}

bool arcTilesLoad(struct ArcTiles* t, const struct ArcMemory* from, const struct ArcLayout* l) {
	size_t const each = (size_t) l->width * l->height;
	t->width = l->width, t->height = l->height, t->count = l->count || !from ? l->count : (uint32_t) ((uint64_t) from->size * 8 / l->step);
	t->dots = from && t->count ? malloc(t->count * each) : NULL;
	if (!t->dots) {
		t->count = 0;
		return false;
	}
	uint8_t* to = t->dots;
	for (uint32_t n = 0; n < t->count; n++) {
		for (unsigned y = 0; y < l->height; y++) {
			for (unsigned x = 0; x < l->width; x++) {
				unsigned dot = 0;
				for (unsigned p = 0; p < l->planes; p++) {
					dot = dot << 1 | bitAt(from, (uint64_t) n * l->step + l->plane[p] + l->y[y] + l->x[x]);
				}
				*to++ = (uint8_t) dot;
			}
		}
	}
	return true;
}

void arcTilesFree(struct ArcTiles* t) {
	free(t->dots);
	*t = (struct ArcTiles) { NULL, 0, 0, 0 };
}

void arcWires(const struct ArcWire* wires, unsigned count, uint8_t levels[][256]) {
	uint64_t parts[4][8], most = 1;  // (in whole numbers, for every machine to have the same)
	for (unsigned n = 0; n < count && n < 4; n++) {
		const struct ArcWire* const w = &wires[n];
		uint64_t const femto = UINT64_C(1000000000000000), down = w->down ? femto / w->down : 0, up = w->up ? femto / w->up : 0;
		uint64_t all = down + up, sum = 0;
		for (unsigned i = 0; i < w->count; i++) {
			all += femto / w->ohms[i];
		}
		for (unsigned i = 0; i < w->count; i++) {
			parts[n][i] = ((femto / w->ohms[i] + up) << 16) / (all >> 8 ? all >> 8 : 1);
			sum += parts[n][i];
		}
		most = most > sum ? most : sum;
	}
	for (unsigned n = 0; n < count && n < 4; n++) {
		for (unsigned bits = 0; bits < 1u << wires[n].count; bits++) {
			uint64_t sum = 0;
			for (unsigned i = 0; i < wires[n].count; i++) {
				sum += bits >> i & 1 ? parts[n][i] : 0;
			}
			levels[n][bits] = (uint8_t) ((sum * 510 + most) / (2 * most));
		}
	}
}

void arcCanvasStart(struct ArcCanvas* c, uint16_t color) {
	c->left = c->top = 0, c->right = c->width, c->bottom = c->height;
	for (int i = 0; i < c->width * c->height; i++) {
		c->dots[i] = color;
	}
}

void arcDraw(struct ArcCanvas* c, const struct ArcTiles* t, uint32_t tile, const uint16_t* pens, bool flipX, bool flipY, int x, int y) {
	int const width = t->width, height = t->height;
	int const left = x < c->left ? c->left - x : 0, right = x + width > c->right ? c->right - x : width;
	int const top = y < c->top ? c->top - y : 0, bottom = y + height > c->bottom ? c->bottom - y : height;
	const uint8_t* const from = t->dots + (size_t) (tile % t->count) * (unsigned) (width * height);
	bool const seeThrough = pens[0] == ARC_CLEAR;
	for (int j = top; j < bottom; j++) {
		const uint8_t* const line = from + (flipY ? height - 1 - j : j) * width;
		uint16_t* const to = c->dots + (y + j) * c->width + x;
		int i = left;
		for (; i + 8 <= right; i += 8) {  // (a quick look at eight: many are clear)
			const uint8_t* const dots = flipX ? line + width - 8 - i : line + i;
			uint64_t eight;
			memcpy(&eight, dots, sizeof(eight));
			for (int k = 0; k < 8 && (eight || !seeThrough); k++) {
				uint16_t const pen = pens[dots[flipX ? 7 - k : k]];
				to[i + k] = pen == ARC_CLEAR ? to[i + k] : pen;
			}
		}
		for (; i < right; i++) {
			uint16_t const pen = pens[line[flipX ? width - 1 - i : i]];
			to[i] = pen == ARC_CLEAR ? to[i] : pen;
		}
	}
}

void arcMap(struct ArcCanvas* c, const struct ArcTiles* t, unsigned columns, unsigned rows, unsigned x, unsigned y, bool turnX, bool turnY,
		struct ArcCell (*cell)(unsigned column, unsigned row)) {
	int const width = t->width, height = t->height;
	for (int down = -(int) (y % t->height), row = (int) (y / t->height); down < c->height; down += height, row++) {
		int const top = turnY ? c->height - height - down : down;
		if (top >= c->bottom || top + height <= c->top) {
			continue;
		}
		for (int across = -(int) (x % t->width), column = (int) (x / t->width); across < c->width; across += width, column++) {
			int const left = turnX ? c->width - width - across : across;
			if (left < c->right && left + width > c->left) {
				struct ArcCell const now = cell((unsigned) column % columns, (unsigned) row % rows);
				arcDraw(c, t, now.tile, now.pens, now.flipX != turnX, now.flipY != turnY, left, top);
			}
		}
	}
}

void arcCanvasShow(const struct ArcCanvas* c, int left, int top, const uint32_t* colors) {
	uint32_t* to = arcPicture;
	for (int y = 0; y < arcOutput.height; y++) {
		const uint16_t* const from = c->dots + (top + y) * c->width + left;
		for (int x = 0; x < arcOutput.width; x++) {
			*to++ = colors[from[x]];
		}
	}
}
