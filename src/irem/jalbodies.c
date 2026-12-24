/* Copyright (c) Luca Elia
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's jaleco/jaleco_zoomspr.cpp (BSD-3-Clause). */

#include "jalbodies.h"

enum { SIDE = 16, HIDDEN = 0x1000, FLIPPED = 0x1000, SHADOWS = 0x1000, CLEAR = 15 };

bool jalBodiesLoad(struct JalBodyWires* w, unsigned colors, unsigned palettes, bool first) {
	const struct ArcMemory* const rom = arcMemory("sprites");
	w->colors = (uint16_t) colors, w->palettes = (uint8_t) (palettes - 1), w->first = first;
	if (!rom || rom->size < 128) {
		return false;
	}
	struct ArcLayout l = { .width = SIDE, .height = SIDE, .planes = 4, .count = rom->size / 128, .step = 1024, .plane = { 0, 1, 2, 3 } };
	for (unsigned i = 0; i < SIDE; i++) {      // (the left half's 16 lines, then the right half's)
		l.x[i] = (i & 7) * 4 + (i >> 3) * 512, l.y[i] = i * 32;
	}
	return arcTilesLoad(&w->tiles, rom, &l);
}

struct Side {                       // one tile's columns or lines on the screen
	int at, count;
	int32_t from, step;         // of its own dots, in 65536ths
};

static bool sideSet(struct Side* s, int at, int32_t tile, bool flip, int low, int high) {
	int32_t scale = tile >> 4;
	scale += scale & 0xFFFF ? 0x1000 : 0;  // (a little more, so that no gap is left between two tiles)
	int const size = (scale * SIDE + 0x8000) >> 16;
	if (size < 1 || at >= high || at + size <= low) {
		return false;
	}
	s->step = (SIDE << 16) / size, s->from = flip ? (size - 1) * s->step : 0;
	s->step = flip ? -s->step : s->step;
	int const cut = at < low ? low - at : 0;
	s->at = at + cut, s->from += cut * s->step;
	s->count = (at + size < high ? at + size : high) - s->at;
	return true;
}

static void tileDraw(uint16_t* dots, const uint8_t* tile, const struct Side* across, const struct Side* down, uint16_t color, bool shadow) {
	int32_t v = down->from;
	for (int y = down->at; y < down->at + down->count; y++, v += down->step) {
		uint16_t* const line = dots + y * JAL_BODY_WIDTH + across->at;
		const uint8_t* const row = tile + (v >> 16) * SIDE;
		int32_t u = across->from;
		for (int x = 0; x < across->count; x++, u += across->step) {
			unsigned const dot = row[u >> 16];
			if (!dot && shadow) {
				line[x] |= JAL_SHADOW;
			} else if (dot != CLEAR) {
				line[x] = (uint16_t) (color + dot);
			}
		}
	}
}

static int place(unsigned word, unsigned bits) {
	return (int) (word & ((1u << bits) - 1)) - (int) ((word >> (bits - 1) & 1) << bits);
}

void jalBodies(uint16_t* dots, int top, int bottom, const uint16_t* list, const struct JalBodyWires* w, unsigned from, unsigned to) {
	for (const uint16_t* s = list; s < list + JAL_BODY_WORDS; s += 8) {
		unsigned const number = s[7] >> 8 & 7;
		if (s[0] & HIDDEN || number < from || number > to) {
			continue;
		}
		unsigned const wide = w->first ? s[1] & 0xFF : s[1] & 0x1FF, high = w->first ? s[1] >> 8 : s[2] & 0x1FF;
		int32_t const width = (int32_t) ((SIDE << 16) / 128 * wide), height = (int32_t) ((SIDE << 16) / 128 * high);  // a tile's
		if (width < 0x10000 || height < 0x10000) {
			continue;
		}
		bool const flipX = (w->first ? s[2] : s[1]) & FLIPPED, flipY = (w->first ? s[3] : s[2]) & FLIPPED;
		int const columns = (s[0] & 15) + 1, rows = (s[0] >> 4 & 15) + 1;
		int const left = (w->first ? place(s[2], 9) : place(s[3], 11)) * 65536;
		int const first = (w->first ? place(s[3], 9) : place(s[4], 11)) * 65536 - (w->first ? 0 : height * rows);  // (the later ones' lowest line is given)
		uint16_t const color = (uint16_t) (w->colors + (s[7] & w->palettes) * 16);
		uint32_t tile = s[6];
		for (int j = 0; j < rows; j++, tile += (uint32_t) columns) {
			struct Side down, across;
			if (!sideSet(&down, (first + (flipY ? rows - 1 - j : j) * height) >> 16, height, flipY, top, bottom)) {
				continue;
			}
			for (int i = 0; i < columns; i++) {
				if (sideSet(&across, (left + (flipX ? columns - 1 - i : i) * width) >> 16, width, flipX, 0, JAL_BODY_WIDTH)) {
					const uint8_t* const at = w->tiles.dots + (size_t) ((tile + (uint32_t) i) % w->tiles.count) * SIDE * SIDE;
					tileDraw(dots, at, &across, &down, color, s[7] & SHADOWS);
				}
			}
		}
	}
}
