/* Copyright (c) Luca Elia, David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's kaneko/kaneko_spr.cpp (BSD-3-Clause). */

#include "kanspr.h"

#include <string.h>

enum { TILE = 16, COLOR = 0x3FFF };
enum { TURN_Y = 1 << 0, TURN_X = 1 << 1, CLEARED = 1 << 2 };                        // the first register
enum { DOWN = 1, OFFSETS = 8 };                                                     // the others
enum { FROM_LAST = 1 << 13, COLOR_AS_LAST = 1 << 14, NEXT_TILE = 1 << 15 };         // a sprite's first word

bool kanSpritesLoad(struct KanSpritesWiring* w, const char* tag) {
	const struct ArcMemory* const from = arcMemory(tag);
	struct ArcLayout layout = { .width = TILE, .height = TILE, .planes = 4, .step = 1024, .plane = { 0, 1, 2, 3 },
		.x = { 4, 0, 12, 8, 20, 16, 28, 24, 260, 256, 268, 264, 276, 272, 284, 280 },
		.y = { 0, 32, 64, 96, 128, 160, 192, 224, 512, 544, 576, 608, 640, 672, 704, 736 } };
	if (w->second) {
		layout.planes = 8, layout.step = 2048;
		for (unsigned i = 0; i < 8; i++) {
			layout.plane[i] = i;
			layout.x[i] = i * 8, layout.x[8 + i] = 512 + i * 8;
			layout.y[i] = i * 64, layout.y[8 + i] = 1024 + i * 64;
		}
	}
	layout.count = from ? (uint32_t) (from->size / (layout.step / 8)) : 0;
	return layout.count && arcTilesLoad(&w->tiles, from, &layout);
}

void kanSpritesPower(struct KanSprites* s) {
	memset(s, 0, sizeof(*s));
}

void kanSpritesLoaded(struct KanSprites* s) {
	s->shown &= 1;
}

static int dotOf(uint16_t place) {
	return (int16_t) place >> 6;
}

struct Sprite {
	uint16_t x, y, color;  // (the color with the priority)
	uint32_t tile;
	bool turnX, turnY;
	uint16_t right, down;  // what its offset adds
};

static void drawSprite(uint16_t (*to)[KANSPR_WIDTH], const struct KanSpritesWiring* w, const struct Sprite* s, int x, int y) {
	const uint8_t* const from = w->tiles.dots + (size_t) (s->tile % w->tiles.count) * TILE * TILE;
	unsigned const flipX = s->turnX ? TILE - 1 : 0, flipY = s->turnY ? TILE - 1 : 0;
	int const first = x < 0 ? -x : 0, last = x + TILE > w->width ? w->width - x : TILE;
	for (int row = y < 0 ? -y : 0; row < TILE && y + row < w->height; row++) {
		uint16_t* const line = to[y + row];
		const uint8_t* const dots = from + (row ^ flipY) * TILE;
		for (int k = first; k < last; k++) {
			uint8_t const dot = dots[k ^ flipX];
			if (dot) {
				line[x + k] = (uint16_t) (s->color + dot);
			}
		}
	}
}

void kanSpritesDraw(struct KanSprites* s, const struct KanSpritesWiring* w, const uint16_t* list, unsigned words) {
	bool const turnX = s->registers[0] & TURN_X, turnY = s->registers[0] & TURN_Y;
	s->shown ^= 1;
	uint16_t (*const to)[KANSPR_WIDTH] = s->dots[s->shown];
	if (w->second || (s->registers[0] & CLEARED)) {
		memset(to, 0, sizeof(s->dots[0]));
	}
	struct Sprite now = { 0 };
	for (unsigned at = 0; at + 4 <= words; at += 4) {
		uint16_t const how = list[at];
		struct Sprite const last = now;
		const uint16_t* const offset = s->registers + OFFSETS + (how >> 11 & 3) * 2;
		now = (struct Sprite) { .x = list[at + 2], .y = list[at + 3], .tile = list[at + 1], .right = offset[0], .down = (uint16_t) (offset[1] - s->registers[DOWN]) };
		if (w->second) {
			now.color = (uint16_t) ((how & 0x3F) << 8 | (how & 0xC0) << 8);
			now.turnX = how >> 9 & 1, now.turnY = how >> 8 & 1;
			now.tile |= (uint32_t) (now.y & 1) << 16;
		} else {
			now.color = (uint16_t) ((how & 0xFC) << 2 | (how & 0x300) << 6);
			now.turnX = how >> 1 & 1, now.turnY = how & 1;
		}
		if (how & NEXT_TILE) {
			now.tile = last.tile + 1;
		}
		if (how & COLOR_AS_LAST) {
			now.color = last.color, now.right = last.right, now.down = last.down;
			if (!w->own) {
				now.turnX = last.turnX, now.turnY = last.turnY;
			}
		}
		if (how & FROM_LAST) {
			now.x += last.x, now.y += last.y;
		}
		struct Sprite shown = now;
		uint16_t x = (uint16_t) (now.x + now.right + w->right), y = (uint16_t) (now.y + now.down + w->down);
		if (turnX) {
			x = (uint16_t) ((w->across - TILE) * 64 - x), shown.turnX = !shown.turnX;
		}
		if (turnY) {
			y = (uint16_t) ((w->across - TILE) * 64 - y), shown.turnY = !shown.turnY;
		}
		int const left = dotOf(x) - w->left, top = dotOf(y);
		if (left > -TILE && left < w->width && top > -TILE && top < w->height) {
			drawSprite(to, w, &shown, left, top);
		}
	}
}

void kanSpritesLine(const struct KanSprites* s, const struct KanSpritesWiring* w, int y, uint16_t* dots, const uint8_t* front, const uint8_t* level) {
	const uint16_t* const from = s->dots[s->shown][y];
	for (unsigned x = 0; x < w->width; x++) {
		uint16_t const color = from[x] & COLOR;
		if (color && w->over[from[x] >> 14] > level[front[x]]) {
			dots[x] = (uint16_t) (w->colors + color);
		}
	}
}
