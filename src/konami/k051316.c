/* Copyright (c) Fabio Priuli, Acho A. Tang, R. Belmont
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's devices/video/k051316.cpp (BSD-3-Clause). */

#include "k051316.h"

#include <string.h>

#include "../simd.h"

enum { COLUMNS = 32, TILE = 16, SIDE = COLUMNS * TILE, COLORS = 0x400, FRACTION = 11 };
enum { SETUP = 14, ROM_LOW = 12, ROM_HIGH = 13, NO_ROM = 1, TURN_X = 2, TURN_Y = 4, TILE_TURN_X = 0x40, TILE_TURN_Y = 0x80 };

bool k051316Load(struct K051316Wiring* w, const char* tag) {
	const struct ArcMemory* const rom = arcMemory(tag);
	unsigned const bits = w->bits;
	struct ArcLayout layout = { .width = 16, .height = 16, .planes = (uint8_t) bits };
	unsigned const step = bits == 4 ? 4 : 8, bytes = 32 * step;
	if (!rom || rom->size < bytes || (rom->size & (rom->size - 1))) {
		return false;
	}
	for (unsigned i = 0; i < bits; i++) {
		layout.plane[i] = step - bits + i;
	}
	for (unsigned i = 0; i < 16; i++) {
		layout.x[i] = i * step, layout.y[i] = i * 16 * step;
	}
	layout.step = bytes * 8, layout.count = (uint32_t) (rom->size / bytes);
	w->rom = rom->data, w->size = (uint32_t) rom->size;
	return arcTilesLoad(&w->tiles, rom, &layout);
}

void k051316Free(struct K051316Wiring* w) {
	arcTilesFree(&w->tiles);
}

void k051316Power(struct K051316* k) {
	memset(k, 0, sizeof(*k));
}

uint8_t k051316RomRead(const struct K051316* k, const struct K051316Wiring* w, unsigned n) {
	uint32_t const at = (n & 0x7FF) + ((uint32_t) k->registers[ROM_LOW] << 11) + ((uint32_t) k->registers[ROM_HIGH] << 19);
	return k->registers[SETUP] & NO_ROM ? 0 : w->rom[(w->bits == 4 ? at / 2 : at) & (w->size - 1)];
}

struct Shown {
	const uint8_t* dots;
	uint32_t color;
	uint8_t turnX, turnY, made;
};

static void shownMake(const struct K051316* k, const struct K051316Wiring* w, unsigned place, struct Shown* s) {
	uint8_t const color = k->ram[COLORS + place], setup = k->registers[SETUP];
	struct K051316Cell cell = { k->ram[place], color };
	w->cell(&cell);
	s->dots = w->tiles.dots + (size_t) (cell.code % w->tiles.count) * (TILE * TILE);
	s->color = cell.color << w->bits;
	s->turnX = (setup & TURN_X) && (color & TILE_TURN_X) ? TILE - 1 : 0;
	s->turnY = (setup & TURN_Y) && (color & TILE_TURN_Y) ? TILE - 1 : 0;
	s->made = 1;
}

static int32_t word(const struct K051316* k, unsigned n) {
	return (int16_t) (k->registers[n] << 8 | k->registers[n + 1]);
}

void k051316Draw(const struct K051316* k, const struct K051316Wiring* w, struct KonamiPicture* p, enum K051316Part part, uint8_t mark) {
	static struct Shown shown[COLUMNS * COLUMNS];
	int32_t const dotX = word(k, 2), lineX = word(k, 4), dotY = word(k, 8), lineY = word(k, 10);
	int32_t const aside = 7 - w->right + p->left, below = p->top + p->from - 16 - w->down;
	uint32_t startX = (uint32_t) (256 * word(k, 0) + below * lineX + aside * dotX);
	uint32_t startY = (uint32_t) (256 * word(k, 6) + below * lineY + aside * dotY);
	// 24 bits are counted, of which the upper 13 are the dot. (MAME counts 27.)
	uint32_t const counted = arcMameLike ? 0x7FFFFFF : 0xFFFFFF;
	typedef uint8_t Eight __attribute__((vector_size(8)));
	bool const endless = k->endless;
	uint8_t const halves = w->halves;
	int const width = p->width;
	memset(shown, 0, sizeof(shown));
	for (int line = p->from; line < p->to; line++, startX += (uint32_t) lineX, startY += (uint32_t) lineY) {
		uint32_t x = startX, y = startY;
		uint16_t* const to = p->dots + (size_t) line * (size_t) width;
		uint8_t* const marks = p->marks + (size_t) line * (size_t) width;
		struct Shown s = { 0 };
		unsigned last = COLUMNS * COLUMNS;
		for (int i = 0, count; i < width; i += count, x += (uint32_t) count * (uint32_t) dotX, y += (uint32_t) count * (uint32_t) dotY) {
			uint32_t const mapX = (x & counted) >> FRACTION, mapY = (y & counted) >> FRACTION;
			// Where the map is neither turned nor resized: eight dots at once
			bool const eight = dotX == 1 << FRACTION && !dotY && !(mapX & 7) && i + 8 <= width;
			count = eight ? 8 : 1;
			if (!endless && ((mapX | mapY) >= SIDE)) {
				continue;
			}
			unsigned const place = (mapY & (SIDE - 1)) / TILE * COLUMNS + (mapX & (SIDE - 1)) / TILE;
			if (place != last) {
				if (!shown[place].made) {
					shownMake(k, w, place, &shown[place]);
				}
				s = shown[place], last = place;
			}
			const uint8_t* const at = s.dots + ((mapY & 15) ^ s.turnY) * TILE + ((mapX & 15) ^ s.turnX);
			if (eight) {
				Dots const d = dotsTurned(at - (s.turnX ? 7 : 0), s.turnX != 0), front = (Dots) ((d & halves) == halves);
				Dots const seen = part == K051316_ALL ? ~(Dots) { 0 } : part == K051316_SEEN ? (Dots) (d != 0) : part == K051316_FRONT ? front : ~front;
				Eight m;
				memcpy(&m, marks + i, sizeof(m));
				m |= __builtin_convertvector(seen & mark, Eight);
				memcpy(marks + i, &m, sizeof(m));
				dotsStore(to + i, dotsPick(seen, d + (uint16_t) s.color, dotsLoad(to + i)));
				continue;
			}
			uint8_t const dot = *at;
			if (part == K051316_ALL || (part == K051316_SEEN ? dot != 0 : ((dot & halves) == halves) == (part == K051316_FRONT))) {
				to[i] = (uint16_t) (s.color + dot), marks[i] |= mark;
			}
		}
	}
}
