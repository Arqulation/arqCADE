/* Copyright (c) David Haywood, Luca Elia
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's kaneko/kan_pand.cpp (BSD-3-Clause). */

#include "pandora.h"

#include <string.h>

enum { FAR_RIGHT = 1, FAR_DOWN = 2, FROM_LAST = 4 };  // a sprite's byte 3, below its color
enum { TILE = 16 };

bool pandoraTiles(struct ArcTiles* tiles, const char* tag, bool lowerFirst) {
	const struct ArcMemory* const from = arcMemory(tag);
	struct ArcLayout layout = { .width = TILE, .height = TILE, .planes = 4, .step = 1024, .plane = { 0, 1, 2, 3 } };
	for (unsigned i = 0; i < TILE; i++) {
		unsigned const across = lowerFirst ? i ^ 1 : i;
		layout.x[i] = (across & 7) * 4 + (across & 8) * 32, layout.y[i] = (i & 7) * 32 + (i & 8) * 64;
	}
	layout.count = from ? (uint32_t) (from->size / 128) : 0;
	return layout.count && arcTilesLoad(tiles, from, &layout);
}

void pandoraPower(struct Pandora* p) {
	memset(p, 0, sizeof(*p));
}

void pandoraLoaded(struct Pandora* p) {
	p->seen &= 1, p->keeps &= 1, p->turned &= 1;
}

static void draw(uint8_t* to, const struct ArcTiles* t, uint32_t tile, uint8_t color, bool flipX, bool flipY, int x, int y) {
	const uint8_t* const dots = t->dots + (size_t) (tile % t->count) * TILE * TILE;
	for (int j = y < 0 ? -y : 0; j < TILE && y + j < PANDORA_SIDE; j++) {
		const uint8_t* const row = dots + (flipY ? TILE - 1 - j : j) * TILE;
		for (int i = x < 0 ? -x : 0; i < TILE && x + i < PANDORA_SIDE; i++) {
			uint8_t const dot = row[flipX ? TILE - 1 - i : i];
			if (dot) {
				to[(y + j) * PANDORA_SIDE + x + i] = color | dot;
			}
		}
	}
}

void pandoraBlank(struct Pandora* p, const struct PandoraWiring* w) {
	int x = 0, y = 0;
	p->seen ^= 1;
	uint8_t* const to = p->dots[p->seen];
	if (!p->keeps) {
		memset(to, w->back, sizeof(p->dots[0]));
	}
	for (const uint8_t* s = p->list; s < p->list + PANDORA_LIST; s += 8) {
		int const right = s[4] | (s[3] & FAR_RIGHT ? 0x100 : 0), down = s[5] | (s[3] & FAR_DOWN ? 0x100 : 0);
		x = right + (s[3] & FROM_LAST ? x : 0), y = down + (s[3] & FROM_LAST ? y : 0);
		int const left = (p->turned ? 240 - x : x) + w->right, top = (p->turned ? 240 - y : y) + w->down;
		draw(to, w->tiles, (uint32_t) (s[7] & 0x3F) << 8 | s[6], s[3] & 0xF0, (s[7] >> 7) ^ p->turned, (s[7] >> 6 & 1) ^ p->turned,
			((left + 0x100) & 0x1FF) - 0x100, ((top + 0x100) & 0x1FF) - 0x100);
	}
}

void pandoraShow(const struct Pandora* p, struct ArcCanvas* c, int left, int top, uint16_t colors) {
	const uint8_t* const from = p->dots[p->seen];
	for (int y = 0; y < c->height && y + top < PANDORA_SIDE; y++) {
		const uint8_t* const row = from + (y + top) * PANDORA_SIDE;
		uint16_t* const to = c->dots + y * c->width;
		for (int x = 0; x < c->width && x + left < PANDORA_SIDE; x++) {
			to[x] = row[x + left] ? (uint16_t) (colors + row[x + left]) : to[x];
		}
	}
}
