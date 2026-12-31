/* Copyright (c) Luca Elia
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's seta/seta.cpp and seta/downtown.cpp (BSD-3-Clause). */

#include "setavideo.h"
#include "../tiles.h"

#include <stdlib.h>
#include <string.h>

static uint16_t picture[X1001_HEIGHT][X1001_WIDTH];

// --- Tiles ---

// For each byte its bits in the lowest places of eight half bytes, the highest bit in the first
static uint32_t spread[256];

static void spreadMake(void) {
	for (unsigned byte = 0; byte < 256; byte++) {
		spread[byte] = 0;
		for (unsigned i = 0; i < 8; i++) {
			spread[byte] |= (uint32_t) (byte >> (7 - i) & 1) << (4 * i);
		}
	}
}

// Sixteen lines of a sprite, the left dot in the lowest half byte. Two bits of a dot come from each half of the ROMs, or one from each quarter.
static void spriteMake(uint64_t* to, const struct ArcMemory* from, enum SetaSprites kind, uint32_t n) {
	static const uint8_t places[][16] = {
		[SETA_WIGGIE] = { 0, 16, 4, 20, 2, 18, 6, 22, 1, 17, 5, 21, 3, 19, 7, 23 },  // (these boards have the lines crossed)
		[SETA_SUPERBAR] = { 0, 2, 16, 18, 1, 3, 17, 19, 4, 6, 20, 22, 5, 7, 21, 23 },
	};
	size_t const part = from->size / (kind == SETA_PLAIN ? 2 : 4);
	for (unsigned line = 0; line < 16; line++) {
		uint32_t half[2];
		for (unsigned side = 0; side < 2; side++) {
			const uint8_t *p, *q, *r, *s;  // the lowest bit's first
			if (kind == SETA_PLAIN) {
				p = from->data + (size_t) n * 64 + (line & 8) * 4 + (line & 7) * 2 + side * 16;
				q = p + 1, r = p + part, s = r + 1;
			} else {
				s = from->data + (size_t) n * 32 + places[kind][line] + side * 8;
				r = s + part, q = r + part, p = q + part;
			}
			half[side] = spread[*p] | spread[*q] << 1 | spread[*r] << 2 | spread[*s] << 3;
		}
		to[line] = (uint64_t) half[1] << 32 | half[0];
	}
}

static uint8_t* layerMake(const struct ArcMemory* from, enum SetaTiles kind, uint32_t* count) {
	unsigned const planes = kind == SETA_4 ? 4 : kind == SETA_8 ? 8 : 6;
	uint32_t const half = (uint32_t) (from->size / 2 * 8), line = kind == SETA_6 ? 24 : kind == SETA_8 ? 32 : 16, group = line * 8;  // bits
	struct ArcLayout l = { 16, 16, (uint8_t) planes, kind == SETA_6_APART ? half / 1024 : (uint32_t) (from->size * 8 / (line * 64)), line * 64, { 0 }, { 0 }, { 0 } };
	struct ArcTiles made = { 0 };
	const uint32_t apart[6] = { half, half + 4, 8, 12, 0, 4 };  // (four bits of a dot in one ROM, and the upper two in the other)
	for (unsigned i = 0; i < planes; i++) {
		l.plane[i] = kind == SETA_6_APART ? apart[i] : i * 4;
	}
	for (unsigned i = 0; i < 16; i++) {
		l.x[i] = (3 - i / 4) * group + i % 4;
		l.y[i] = (i & 8) * line * 4 + (i & 7) * line;
	}
	if (!arcTilesLoad(&made, from, &l)) {
		return NULL;
	}
	*count = made.count;
	return made.dots;
}

void setaVideoFree(struct SetaWiring* w) {
	free(w->spriteTiles);
	free(w->layerTiles[0]);
	free(w->layerTiles[1]);
	w->spriteTiles = NULL, w->layerTiles[0] = w->layerTiles[1] = NULL;
}

bool setaVideoLoad(struct SetaWiring* w, const struct ArcMemory* sprites, enum SetaSprites kind, const struct ArcMemory* const layers[2], const enum SetaTiles tiles[2]) {
	uint32_t const count = sprites ? (uint32_t) (sprites->size / 128) : 0;
	w->spriteTiles = count ? malloc((size_t) count * 16 * sizeof(uint64_t)) : NULL;
	if (!w->spriteTiles) {
		return false;
	}
	spreadMake();
	for (uint32_t n = 0; n < count; n++) {
		spriteMake(w->spriteTiles + (size_t) n * 16, sprites, kind, n);
	}
	w->sprites.tiles = w->spriteTiles, w->sprites.count = count;
	w->sprites.top = w->top, w->sprites.bottom = (uint16_t) (w->top + w->height), w->sprites.width = (uint16_t) (w->left + w->width);
	for (unsigned i = 0; i < w->layers; i++) {
		w->layerTiles[i] = layers[i] ? layerMake(layers[i], tiles[i], &w->layer[i].count) : NULL;
		if (!w->layerTiles[i]) {
			setaVideoFree(w);
			return false;
		}
		w->layer[i].tiles = w->layerTiles[i];
		w->layer[i].top = w->sprites.top, w->layer[i].bottom = w->sprites.bottom, w->layer[i].width = w->sprites.width;
	}
	return true;
}

// --- The picture ---

void setaVideoDraw(const struct SetaVideo* v, const struct SetaWiring* w, int from, int to) {
	bool const turned = v->sprites.control[0] & 0x40, layersTurned = turned != w->layersTurned;
	uint8_t const order = w->layers > 1 ? v->order : 0;
	unsigned const lower = order & SETA_FIRST_OVER ? 1 : 0;
	from = from < w->top ? w->top : from, to = to > w->top + w->height ? w->top + w->height : to;
	if (from >= to) {
		return;
	}
	for (int y = from; !w->layers && y < to; y++) {
		for (int x = 0; x < X1001_WIDTH; x++) {
			picture[y][x] = SETA_BEHIND;
		}
	}
	if (w->layers) {
		x1012Draw(&v->layer[lower], &w->layer[lower], layersTurned, X1012_WHOLE, from, to, picture);
	}
	if (order & SETA_SPRITES_UNDER || w->layers < 2) {
		x1001DrawLines(&v->sprites, &w->sprites, from, to, picture);
	}
	if (w->layers > 1) {
		// (Only the second layer has been seen to shade what is under it.)
		enum X1012How const how = order & SETA_SHADES && !lower && w->layer[1].shades ? X1012_SHADES : X1012_OVER;
		x1012Draw(&v->layer[!lower], &w->layer[!lower], layersTurned, how, from, to, picture);
		if (!(order & SETA_SPRITES_UNDER)) {
			x1001DrawLines(&v->sprites, &w->sprites, from, to, picture);
		}
	}
}

void setaVideoShow(const struct SetaWiring* w, const uint32_t* colors) {
	for (unsigned y = 0; y < w->height; y++) {
		const uint16_t* const dots = &picture[w->top + y][w->left];
		uint32_t* const to = arcPicture + (size_t) y * w->width;
		for (unsigned x = 0; x < w->width; x++) {
			to[x] = colors[dots[x]];
		}
	}
}

void setaColors(uint32_t* to, const uint16_t* words, unsigned n) {
	for (unsigned i = 0; i < n; i++) {
		unsigned const r = words[i] >> 10 & 31, g = words[i] >> 5 & 31, b = words[i] & 31;
		to[i] = (r << 3 | r >> 2) << 16 | (g << 3 | g >> 2) << 8 | (b << 3 | b >> 2);
	}
}
