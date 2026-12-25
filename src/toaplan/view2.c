/* Copyright (c) Luca Elia, David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's kaneko/kaneko_tmap.cpp (BSD-3-Clause). */

#include "view2.h"
#include "dots.h"

enum { MAP = 0x800, LINES = 512, TILE = 16, TILES = 32, CONTROL = 4 };  // words in a map, and what is where in it
enum { HIDDEN = 0x10, BY_LINES = 0x08, TURN_X = 0x200, TURN_Y = 0x100 };

bool view2Load(struct View2Wiring* w, const char* tag) {
	const struct ArcMemory* const from = arcMemory(tag);
	struct ArcLayout layout = { .width = TILE, .height = TILE, .planes = 4, .step = 1024, .plane = { 0, 1, 2, 3 },
		.x = { 4, 0, 12, 8, 20, 16, 28, 24, 260, 256, 268, 264, 276, 272, 284, 280 },
		.y = { 0, 32, 64, 96, 128, 160, 192, 224, 512, 544, 576, 608, 640, 672, 704, 736 } };
	layout.count = from ? (uint32_t) (from->size / 128) : 0;
	return layout.count && arcTilesLoad(&w->tiles, from, &layout);
}

void view2Levels(uint8_t* levels, unsigned chips, bool under) {
	for (unsigned i = 0; i < VIEW2_DEPTHS; i++) {
		levels[i] = under && (i / 2) % chips ? 0 : (uint8_t) (i / (2 * chips));
	}
}

void view2Line(const struct View2* v, const struct View2Wiring* w, int y, int width, uint16_t* dots, uint8_t* front) {
	uint16_t const control = v->registers[CONTROL];
	bool const turnX = !(control & TURN_X) == w->turns, turnY = !(control & TURN_Y) == w->turns;
	for (unsigned map = 0; map < 2; map++) {
		uint8_t const flags = (uint8_t) (map ? control : control >> 8);
		if (flags & HIDDEN) {
			continue;
		}
		const uint16_t* const cells = v->memory + (map ? 0 : MAP);
		const uint16_t* const lines = v->memory + (map ? 2 * MAP : 3 * MAP);
		const uint16_t* const scroll = v->registers + (map ? 0 : 2);
		int const down = scroll[1] >> 6;
		unsigned const line = (unsigned) (down + (turnY ? w->turnedDown - w->down - y : w->down + y)) % LINES;
		int const right = (uint16_t) (scroll[0] + (flags & BY_LINES ? lines[line] : 0)) >> 6, place = w->right + (map ? 2 : 0);
		unsigned x = (unsigned) (right + (turnX ? w->turnedRight - place : place)) % LINES;
		uint8_t const order = (uint8_t) (w->chip * 2 + map);
		const uint16_t* const row = cells + (line / TILE * TILES) * 2;
		for (int i = 0; i < width;) {
			const uint16_t* const cell = row + x / TILE * 2;
			uint8_t const depth = (uint8_t) ((cell[0] >> 8 & 7) * w->chips * 2 + order);
			uint32_t const tile = w->tile ? w->tile(map, cell[1]) : cell[1];
			const uint8_t* const from = w->tiles.dots + (size_t) (tile % w->tiles.count) * TILE * TILE + (cell[0] & 1 ? TILE - 1 - line % TILE : line % TILE) * TILE;
			uint16_t const color = (uint16_t) (w->colors + (cell[0] >> 2 & 63) * 16);
			unsigned const flip = cell[0] & 2 ? TILE - 1 : 0;
			unsigned const some = turnX ? x % TILE + 1 : TILE - x % TILE;
			bool const whole = some == TILE && i + TILE <= width;
			if (whole) {
				dotsRow(from, turnX != (flip != 0), color, depth, dots + i, front + i);
				i += TILE;
			}
			for (unsigned k = 0; k < some && i < width && !whole; k++, i++) {
				uint8_t const dot = from[(turnX ? x % TILE - k : x % TILE + k) ^ flip];
				if (dot && depth >= front[i]) {
					dots[i] = color + dot, front[i] = depth;
				}
			}
			x = (turnX ? x - some : x + some) % LINES;
		}
	}
}
