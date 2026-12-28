/* Copyright (c) Fabio Priuli, Acho A. Tang, R. Belmont
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's konami/k052109.cpp (BSD-3-Clause). */

#include "k052109.h"

#include "../simd.h"

#include <string.h>

enum {
	MAP = 0x1C00, SCROLL = 0x1C80, ASKS = 0x1D00, BANKS_01 = 0x1D80, TEST_COLOR = 0x1E00, TURN = 0x1E80, BANKS_23 = 0x1F00,
	TEST_01 = 0x3D80, TEST_COLOR_2 = 0x3E00, TEST_23 = 0x3F00, REGISTERS = 0x1800, SCROLL_Y = 0x1800, SCROLL_X = 0x1A00, OTHER = 0x2000,
	WHOLE_Y = 12,                 // the first byte of the vertical scroll that is looked at
	MAP_KEEPS_COLOR = 0x40, TURNED = 1, TURN_X = 2, TURN_Y = 4,
	COLUMNS = 64, ROWS = 32, TILE = 8,
	ASIDE = 96, ASIDE_MOVING = 90,  // where the maps' first columns lie, left of the count's zero
};

bool k052109Load(struct K052109Wiring* w, const char* tag) {
	const struct ArcMemory* const rom = arcMemory(tag);
	struct ArcLayout layout = { .width = 8, .height = 8, .planes = 4, .step = 256, .plane = { 24, 16, 8, 0 },
		.x = { 0, 1, 2, 3, 4, 5, 6, 7 }, .y = { 0, 32, 64, 96, 128, 160, 192, 224 } };
	if (!rom || rom->size < 32 || (rom->size & (rom->size - 1))) {
		return false;
	}
	layout.count = (uint32_t) (rom->size / 32);
	w->rom = rom->data, w->size = (uint32_t) rom->size;
	return arcTilesLoad(&w->tiles, rom, &layout);
}

void k052109Free(struct K052109Wiring* w) {
	arcTilesFree(&w->tiles);
}

void k052109Power(struct K052109* k) {
	memset(k, 0, sizeof(*k));
}

uint8_t k052109Read(const struct K052109* k, const struct K052109Wiring* w, unsigned address) {
	if (!k->romRead) {
		return address < K052109_RAM ? k->ram[address] : 0;
	}
	unsigned const which = k->testColor >> 2 & 3;
	struct K052109Cell cell = { .code = (address & 0x1FFF) >> 5, .color = k->testColor };
	if (k->more) {
		cell.code |= cell.color << 8;
	} else {
		w->cell(0, k->bank[which] >> 2 | k->testBank[which] >> 2, &cell);
	}
	return w->rom[(cell.code << 5 | (address & 31)) & (w->size - 1)];
}

static void banks(uint8_t* pair, uint8_t data) {
	pair[0] = data & 15, pair[1] = data >> 4;
}

void k052109Write(struct K052109* k, const struct K052109Wiring* w, unsigned address, uint8_t data) {
	if (address >= K052109_RAM) {
		return;
	}
	uint8_t const before = k->ram[address];
	k->ram[address] = data;
	if ((address & 0x1FFF) < REGISTERS) {
		k->more |= address >= K052109_WINDOW;
		return;
	}
	switch (address) {
	case ASKS:
		for (unsigned which = K052109_NMI; which <= K052109_IRQ; which <<= 1) {
			if (before & (uint8_t) ~data & which) {
				w->line(which, false);
			}
		}
		break;
	case BANKS_01: banks(k->bank, data); break;
	case BANKS_23: banks(k->bank + 2, data); break;
	case TEST_01: banks(k->testBank, data); break;
	case TEST_23: banks(k->testBank + 2, data); break;
	case TEST_COLOR: case TEST_COLOR_2: k->testColor = data; break;
	default: break;
	}
}

void k052109Begins(struct K052109* k) {
	k->shownScroll = k->ram[SCROLL];
	for (unsigned i = 0; i < 2; i++) {
		memcpy(k->shownX[i], k->ram + SCROLL_X + i * OTHER, sizeof(k->shownX[i]));
		memcpy(k->shownY[i], k->ram + SCROLL_Y + i * OTHER, sizeof(k->shownY[i]));
	}
}

void k052109Beam(struct K052109* k, const struct K052109Wiring* w, unsigned line) {
	uint8_t const asks = k->ram[ASKS];
	if (line == K052109_BLANK && (asks & K052109_IRQ)) {
		w->line(K052109_IRQ, true);
	}
	if (line == K052109_SEEN) {
		k052109Begins(k);
	}
	if (!(line & 1) && (asks & K052109_FIRQ)) {
		w->line(K052109_FIRQ, true);
	}
	// Every 32 lines, eight times a frame. MAME counts on from the last of a frame to the first of the next.
	if (arcMameLike ? line == k->nmiLine : !(line & 31) && line < 256) {
		k->nmiLine = (uint16_t) ((line + 32) % K052109_LINES);
		if (asks & K052109_NMI) {
			w->line(K052109_NMI, true);
		}
	}
}

struct Shown {
	const uint8_t* dots;
	uint16_t color;
	uint8_t turnX, turnY;  // 7 for the other way round
	uint8_t drawn;
};

static void shownMake(const struct K052109* k, const struct K052109Wiring* w, unsigned layer, unsigned place, int kind, struct Shown* s) {
	uint8_t const turn = k->ram[TURN];
	unsigned const at = layer * 0x800 + place;
	uint32_t color = k->ram[at];
	unsigned const bank = k->bank[color >> 2 & 3];
	if (!(k->ram[MAP] & MAP_KEEPS_COLOR)) {
		color = (color & 0xF3) | (bank & 3) << 2;
	}
	struct K052109Cell cell = { .code = k->ram[0x2000 + at] | (uint32_t) k->ram[0x4000 + at] << 8, .color = color };
	w->cell(layer, bank >> 2, &cell);
	s->dots = w->tiles.dots + (size_t) (cell.code % w->tiles.count) * (TILE * TILE);
	s->color = (uint16_t) (cell.color * 16);
	s->turnX = cell.turnX && (turn & TURN_X) ? 7 : 0;
	s->turnY = (color & 2) && (turn & TURN_Y) ? 7 : 0;
	s->drawn = kind == K052109_ALL || kind == cell.kind;
}

typedef uint8_t Eight __attribute__((vector_size(8)));

void k052109Draw(const struct K052109* k, const struct K052109Wiring* w, struct KonamiPicture* p, unsigned layer, int kind, bool opaque, uint8_t mark) {
	static struct Shown shown[COLUMNS * ROWS];
	uint32_t made[COLUMNS * ROWS / 32];
	unsigned const how = layer ? k->shownScroll >> (3 * (layer - 1)) & 7 : 0;
	unsigned const rows = (how & 3) < 2 ? 0 : (how & 3) == 2 ? 0xF8 : 0xFF;
	const uint8_t* const scrollX = layer ? k->shownX[layer - 1] : NULL;
	const uint8_t* const scrollY = layer ? k->shownY[layer - 1] : NULL;
	bool const turned = k->ram[TURN] & TURNED, columns = how & 4;
	uint8_t const keeps = mark & KONAMI_ALONE ? 0 : 0xFF, leaves = mark & KONAMI_MARKS;
	int const endX = 2 * p->left + p->width - 1, endY = 2 * p->top + p->height - 1;
	memset(made, 0, sizeof(made));
	for (int line = p->from; line < p->to; line++) {
		int const y = turned ? endY - (p->top + line) : p->top + line;
		unsigned const row = 2 * ((unsigned) y & rows);
		unsigned const right = layer ? scrollX[row] | (unsigned) scrollX[row + 1] << 8 : 0;
		uint16_t* to = p->dots + (size_t) line * (size_t) p->width;
		uint8_t* marks = p->marks + (size_t) line * (size_t) p->width;
		for (int x = 0; x < p->width; ) {
			int const at = turned ? endX - (p->left + x) : p->left + x;
			unsigned const mapX = ((unsigned) at + (layer ? ASIDE_MOVING : ASIDE) + right) & (COLUMNS * TILE - 1);
			unsigned const column = mapX / TILE;
			unsigned const down = columns ? scrollY[(column - right / TILE) & (COLUMNS - 1)] : layer ? scrollY[WHOLE_Y] : 0;
			unsigned const mapY = ((unsigned) y + down) & (ROWS * TILE - 1);
			unsigned const place = mapY / TILE * COLUMNS + column;
			struct Shown* const s = &shown[place];
			if (!(made[place / 32] >> (place % 32) & 1)) {
				shownMake(k, w, layer, place, kind, s);
				made[place / 32] |= 1u << (place % 32);
			}
			const uint8_t* const from = s->dots + ((mapY & 7) ^ s->turnY) * TILE;
			int in = (int) (mapX & 7);
			int count = turned ? in + 1 : TILE - in;
			count = count < p->width - x ? count : p->width - x;
			if (s->drawn && count == TILE) {
				Dots const pens = dotsTurned(from, turned != (s->turnX != 0)), where = opaque ? ~(Dots) { 0 } : (Dots) (pens != 0);
				dotsStore(to, dotsPick(where, pens + s->color, dotsLoad(to)));
				Dots const old = dotsWide(marks);
				Eight const eight = __builtin_convertvector(dotsPick(where, (old & keeps) | leaves, old), Eight);
				memcpy(marks, &eight, sizeof(eight));
			} else if (s->drawn) {
				for (int i = 0; i < count; i++) {
					uint8_t const dot = from[(turned ? in - i : in + i) ^ s->turnX];
					if (dot || opaque) {
						to[i] = (uint16_t) (s->color + dot), marks[i] = (marks[i] & keeps) | leaves;
					}
				}
			}
			x += count, to += count, marks += count;
		}
	}
}

void k052109Loaded(struct K052109* k) {
	for (unsigned i = 0; i < 4; i++) {
		k->bank[i] &= 15, k->testBank[i] &= 15;
	}
	k->nmiLine %= K052109_LINES;
	k->romRead &= 1, k->more &= 1;
}
