/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

#include "cells.h"

#include <stdlib.h>
#include <string.h>

static uint16_t picture[CELLS_LINES][CELLS_WIDTH];

bool cellsReady(struct ArcMemory* m) {
	uint8_t* const from = malloc(m->size);
	if (!from) {
		return false;
	}
	memcpy(from, m->data, m->size);
	size_t const half = m->size / 2;
	for (size_t n = 0; n < half / 2; n++) {  // (a line: two bytes of each half, with four dots' bits each, a pair in either half byte)
		uint32_t dots = 0;
		for (unsigned x = 0; x < 8; x++) {
			unsigned const upper = from[half + 2 * n + (x >> 2)] >> (x & 3), lower = from[2 * n + (x >> 2)] >> (x & 3);
			dots |= (uint32_t) ((upper >> 4 & 1) << 3 | (upper & 1) << 2 | (lower >> 4 & 1) << 1 | (lower & 1)) << (4 * x);
		}
		memcpy(m->data + 4 * n, &dots, 4);
	}
	free(from);
	return true;
}

void cellsColors(uint32_t* colors, const uint8_t* proms, unsigned count) {
	for (unsigned i = 0; i < count; i++) {
		uint32_t color = 0;
		for (unsigned part = 0; part < 3; part++) {
			unsigned const bits = proms[part * count + i];  // (four resistors)
			color = color << 8 | ((bits & 1 ? 0x0E : 0) + (bits & 2 ? 0x1F : 0) + (bits & 4 ? 0x43 : 0) + (bits & 8 ? 0x8F : 0));
		}
		colors[i] = color;
	}
}

void cellsStart(uint16_t color) {
	for (unsigned x = 0; x < CELLS_WIDTH; x++) {
		picture[CELLS_TOP][x] = color;
	}
	for (unsigned y = CELLS_TOP + 1; y < CELLS_TOP + CELLS_HEIGHT; y++) {
		memcpy(picture[y], picture[CELLS_TOP], sizeof(picture[0]));
	}
}

void cellsDraw(const struct ArcMemory* m, unsigned tile, unsigned color, bool flipX, bool flipY, int x, int y) {
	if (x <= -8 || x >= CELLS_WIDTH || y <= CELLS_TOP - 8 || y >= CELLS_TOP + CELLS_HEIGHT || (size_t) (tile + 1) * 32 > m->size) {
		return;
	}
	const uint32_t* const from = (const uint32_t*) (const void*) m->data + (size_t) tile * 8;
	for (int j = 0; j < 8; j++) {
		uint32_t const dots = from[flipY ? 7 - j : j];
		if (y + j < 0 || y + j >= CELLS_LINES || dots == 0xFFFFFFFF) {
			continue;
		}
		for (int i = 0; i < 8; i++) {
			unsigned const dot = dots >> (4 * (flipX ? 7 - i : i)) & 15;
			if (dot != CELLS_CLEAR && x + i >= 0 && x + i < CELLS_WIDTH) {
				picture[y + j][x + i] = (uint16_t) (color | dot);
			}
		}
	}
}

void cellsShow(const uint32_t* colors) {
	uint32_t* to = arcPicture;
	for (unsigned y = CELLS_TOP; y < CELLS_TOP + CELLS_HEIGHT; y++) {
		for (unsigned x = 0; x < CELLS_WIDTH; x++) {
			*to++ = colors[picture[y][x]];
		}
	}
}
