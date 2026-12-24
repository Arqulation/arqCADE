/* Copyright (c) Fabio Priuli, Acho A. Tang, R. Belmont
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's konami/k007121.cpp (BSD-3-Clause). */

#include "k007121.h"

#include <stdlib.h>
#include <string.h>

enum { SPRITE_BYTES = 5, BLOCKS = 264, TILE = 8, LINES_NMI = 16, BLANK = 240 };
enum { ROW_CELLS = 32, MAP_DOTS = 256 };
enum { LINE_NMI = 1, LINE_IRQ = 2, LINE_FIRQ = 4, NMI_HALF = 16 };  // register 7

bool k007121Load(struct K007121Wiring* w, const char* tag) {
	const struct ArcMemory* const rom = arcMemory(tag);
	struct ArcLayout layout = { .width = TILE, .height = TILE, .planes = 4, .step = 256, .plane = { 0, 1, 2, 3 } };
	if (!rom) {
		return false;
	}
	for (unsigned i = 0; i < TILE; i++) {
		layout.x[i] = 4 * i, layout.y[i] = 32 * i;
	}
	layout.count = (uint32_t) (rom->size / 32);
	w->tilePens = calloc(K007121_COLORS, sizeof(w->tilePens[0]));
	w->spritePens = calloc(K007121_COLORS, sizeof(w->spritePens[0]));
	return w->tilePens && w->spritePens && arcTilesLoad(&w->tiles, rom, &layout);
}

void k007121Free(struct K007121Wiring* w) {
	free(w->tilePens);
	free(w->spritePens);
	w->tilePens = w->spritePens = NULL;
	arcTilesFree(&w->tiles);
}

void k007121Reset(struct K007121* k, const struct K007121Wiring* w) {
	for (unsigned i = 0; i < K007121_REGISTERS; i++) {
		k007121Write(k, w, i, 0);
	}
}

void k007121Write(struct K007121* k, const struct K007121Wiring* w, unsigned n, uint8_t data) {
	n &= K007121_REGISTERS - 1;
	uint8_t const ends = (uint8_t) (k->registers[n] & ~data);
	k->registers[n] = data;
	if (n == 7 && w->line) {
		if (ends & LINE_IRQ) {
			w->line(K007121_IRQ, false);
		}
		if (ends & LINE_FIRQ) {
			w->line(K007121_FIRQ, false);
		}
		if (ends & LINE_NMI) {
			w->line(K007121_NMI, false);
		}
	}
}

void k007121Beam(struct K007121* k, const struct K007121Wiring* w, unsigned line) {
	uint8_t const how = k->registers[7];
	unsigned const place = how & NMI_HALF ? 2 * LINES_NMI : LINES_NMI;
	if ((how & LINE_NMI) && line % (2 * place) == place && w->line) {
		w->line(K007121_NMI, true);
	}
	if (line != BLANK) {
		return;
	}
	if ((how & LINE_FIRQ) && k->odd && w->line) {
		w->line(K007121_FIRQ, true);
	}
	if ((how & LINE_IRQ) && w->line) {
		w->line(K007121_IRQ, true);
	}
	k->odd ^= 1;
	// (It draws the sprites into RAM now, for the frame that comes: as good as keeping the list)
	memcpy(k->list, k->ram + K007121_LISTS + (k->registers[3] & 8 ? K007121_LIST : 0), K007121_LIST);
}

// --- Tiles ---

uint32_t k007121Tile(const struct K007121* k, uint8_t colors, uint8_t number, bool alone) {
	uint8_t const from = k->registers[5], fixed = alone ? 0 : k->registers[4];
	unsigned bank = 0;
	for (unsigned i = 0; i < 4; i++) {  // (each of four bits is one of the four in the colors' middle)
		bank |= (unsigned) (colors >> ((from >> 2 * i & 3) + 3) & 1) << i;
	}
	unsigned const held = fixed >> 4;
	bank = (bank & ~held) | (fixed & held);
	return number | (unsigned) (colors >> 7) << 8 | bank << 9 | (alone ? 0 : (unsigned) (k->registers[3] & 1) << 13);
}

struct Row {                     // a line of the picture
	uint16_t* dots;
	uint8_t* marks;
};

static struct Row rowAt(const struct KonamiPicture* p, int x, int y) {
	size_t const at = (size_t) (y - p->top) * (size_t) p->width + (size_t) (x - p->left);
	return (struct Row) { p->dots + at, p->marks + at };
}

static void lineDraw(const struct K007121* k, const struct K007121Wiring* w, struct KonamiPicture* p, const struct KonamiClip* c, const struct K007121Map* m,
		const struct K007121Cell* cells, int y) {
	struct Row const to = rowAt(p, c->left, y);
	unsigned const row = (unsigned) (y + m->y) % MAP_DOTS / TILE;
	int const own = m->rows ? k->scrolls[row] : 0;
	for (int x = c->left; x < c->right;) {
		unsigned const across = (unsigned) (x + m->x + own) % MAP_DOTS, column = across / TILE;
		unsigned const down = m->columns ? (unsigned) (y + k->scrolls[(column - m->shift) % ROW_CELLS]) % MAP_DOTS : (unsigned) (y + m->y) % MAP_DOTS;
		const struct K007121Cell* const cell = &cells[down / TILE * ROW_CELLS + column];
		int const run = TILE - (int) (across % TILE) < c->right - x ? TILE - (int) (across % TILE) : c->right - x;
		if (cell->front ? m->front : m->back) {
			unsigned const line = cell->flipY ? TILE - 1 - down % TILE : down % TILE;
			const uint8_t* const from = w->tiles.dots + (size_t) (cell->tile % w->tiles.count) * TILE * TILE + line * TILE;
			for (int i = 0; i < run; i++) {
				unsigned const at = across % TILE + (unsigned) i, dot = from[cell->flipX ? TILE - 1 - at : at];
				if (dot || m->opaque) {
					to.dots[x - c->left + i] = cell->pens[dot];
					to.marks[x - c->left + i] |= m->mark[cell->front];
				}
			}
		}
		x += run;
	}
}

void k007121MapDraw(const struct K007121* k, const struct K007121Wiring* w, struct KonamiPicture* p, const struct KonamiClip* c, const struct K007121Map* m) {
	static struct K007121Cell cells[K007121_CELLS];
	const uint8_t* const map = k->ram + m->at;
	unsigned const first = m->columns ? 0 : (unsigned) (c->top + m->y) % MAP_DOTS / TILE;
	unsigned const rows = m->columns || c->bottom - c->top > MAP_DOTS - 2 * TILE ? ROW_CELLS : (unsigned) (c->bottom - c->top) / TILE + 2;
	for (unsigned n = 0; n < rows * ROW_CELLS; n++) {
		unsigned const i = (first * ROW_CELLS + n) % K007121_CELLS;
		cells[i] = (struct K007121Cell) { 0, w->tilePens[0], false, false, false };
		w->cell(k, m->at + i, map[i], map[K007121_CELLS + i], &cells[i]);
	}
	for (int y = c->top; y < c->bottom; y++) {
		lineDraw(k, w, p, c, m, cells, y);
	}
}

// --- Sprites ---

struct Sprite {
	uint32_t tile;
	const uint16_t* pens;
	int x, y, width, height;     // width and height in tiles
	bool flipX, flipY;
};

static unsigned blocksOf(uint8_t size) {
	return size == 0 ? 4 : size == 8 ? 16 : size == 2 || size == 4 ? 2 : 1;
}

static struct Sprite spriteAt(const struct K007121Wiring* w, const uint8_t* from, const struct K007121Sprites* all) {
	uint8_t const how = from[4], size = how & 0x0E;
	struct Sprite s = { .pens = w->spritePens[(all->colors + (from[1] >> 4)) % K007121_COLORS], .flipX = how & 0x10, .flipY = how & 0x20 };
	s.width = size == 0 || size == 2 ? 2 : size == 8 ? 4 : 1, s.height = size == 0 || size == 4 ? 2 : size == 8 ? 4 : 1;
	uint32_t const number = (from[0] | (from[1] & 3u) << 8 | (how & 0xC0u) << 4) * 4 + (from[1] >> 2 & 3);
	s.tile = all->first + (number & ~(size == 0 ? 3u : size == 8 ? 15u : size == 2 ? 1u : size == 4 ? 2u : 0));
	s.x = from[3] - (how & 1 ? 256 : 0) + all->right;
	s.y = from[2] - (from[2] >= BLANK ? 256 : 0);
	return s;
}

static void blockDraw(const struct K007121Wiring* w, struct KonamiPicture* p, const struct KonamiClip* c, const struct K007121Sprites* all,
		const struct Sprite* s, uint32_t tile, int x, int y) {
	const uint8_t* const dots = w->tiles.dots + (size_t) (tile % w->tiles.count) * TILE * TILE;
	int const top = y < c->top ? c->top - y : 0, bottom = y + TILE > c->bottom ? c->bottom - y : TILE;
	int const left = x < c->left ? c->left - x : 0, right = x + TILE > c->right ? c->right - x : TILE;
	if (left >= right) {
		return;
	}
	for (int j = top; j < bottom; j++) {
		const uint8_t* const from = dots + (s->flipY ? TILE - 1 - j : j) * TILE;
		struct Row const to = rowAt(p, x + left, y + j);
		for (int i = left; i < right; i++) {
			uint16_t const pen = s->pens[from[s->flipX ? TILE - 1 - i : i]];
			uint8_t* const mark = &to.marks[i - left];
			if (pen == ARC_CLEAR) {
				continue;
			}
			if (all->plain || !((all->under | 1u << KONAMI_SPRITE) >> (*mark & KONAMI_MARKS) & 1)) {
				to.dots[i - left] = pen;
			}
			*mark = all->plain ? *mark : KONAMI_SPRITE;
		}
	}
}

void k007121SpritesDraw(const struct K007121* k, const struct K007121Wiring* w, struct KonamiPicture* p, const struct KonamiClip* c,
		const struct K007121Sprites* how) {
	static const uint8_t across[4] = { 0, 1, 4, 5 }, down[4] = { 0, 2, 8, 10 };
	unsigned count = 0;
	for (unsigned blocks = 0; blocks < BLOCKS; count++) {  // (it has the time for so many blocks of 64 dots)
		blocks += blocksOf(k->list[count * SPRITE_BYTES + 4] & 0x0E);
	}
	for (unsigned n = 0; n < count; n++) {
		// Later ones are in front.
		struct Sprite const s = spriteAt(w, k->list + (how->plain ? n : count - 1 - n) * SPRITE_BYTES, how);
		if (s.y >= c->bottom || s.y + s.height * TILE <= c->top) {
			continue;
		}
		for (int j = 0; j < s.height; j++) {
			for (int i = 0; i < s.width; i++) {
				unsigned const column = across[s.flipX ? s.width - 1 - i : i], row = down[s.flipY ? s.height - 1 - j : j];
				blockDraw(w, p, c, how, &s, s.tile + column + row, s.x + i * TILE, s.y + j * TILE);
			}
		}
	}
}
