/* Copyright (c) Fabio Priuli, Acho A. Tang, R. Belmont
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's konami/k007342.cpp and k007420.cpp (BSD-3-Clause). */

#include "k007342.h"

enum { TILE = 8, ACROSS = 64, HALF = 32, HIGH = 256 };
enum { BY_COLUMNS = 0x0C, BY_LINES = 0x14, HOW = 0x1C, WRAPS = 0x80 };  // register 2
enum { SPRITE_BYTES = 8, BANK = 0x400, PLAIN = 0x80 };

static bool tilesLoad(struct ArcTiles* t, const char* tag) {
	const struct ArcMemory* const rom = arcMemory(tag);
	struct ArcLayout layout = { .width = TILE, .height = TILE, .planes = 4, .step = 256, .plane = { 0, 1, 2, 3 } };
	if (!rom) {
		return false;
	}
	for (unsigned i = 0; i < TILE; i++) {
		layout.x[i] = 4 * i, layout.y[i] = 32 * i;
	}
	layout.count = (uint32_t) (rom->size / 32);
	return arcTilesLoad(t, rom, &layout);
}

bool k007342Load(struct K007342Wiring* w, const char* tiles, const char* sprites) {
	return tilesLoad(&w->tiles, tiles) && tilesLoad(&w->sprites, sprites);
}

void k007342Free(struct K007342Wiring* w) {
	arcTilesFree(&w->tiles);
	arcTilesFree(&w->sprites);
}

void k007342MapDraw(const struct K007342* k, const struct K007342Wiring* w, struct KonamiPicture* p, unsigned map, enum K007342Which which, bool opaque) {
	const uint8_t* const r = k->registers;
	const uint8_t* const ram = k->ram + map * (K007342_RAM / 2);
	unsigned const how = map ? 0 : r[2] & HOW;
	unsigned const right = r[map ? 5 : 3] | (r[2] >> map & 1u) << 8, down = r[map ? 6 : 4];
	for (int line = p->from; line < p->to; line++) {
		unsigned const y = (unsigned) (p->top + line);
		uint16_t* const to = p->dots + line * p->width;
		const uint8_t* const own = &k->scrolls[2 * (y % HIGH)];
		unsigned const x0 = how == BY_LINES ? own[0] | (unsigned) own[1] << 8 : right;
		for (int x = 0; x < p->width;) {
			unsigned const at = (unsigned) (p->left + x) + x0, column = at / TILE % ACROSS;
			// (Its columns are those of the picture: each has its number, whatever is scrolled sideways.)
			unsigned const place = (unsigned) (p->left + x) / TILE, row = y + (how == BY_COLUMNS ? k->scrolls[2 * (place % HALF)] : down);
			unsigned const cell = column % HALF + row / TILE % HALF * HALF + column / HALF * (K007342_CELLS / 2);
			uint8_t const colors = ram[cell];
			int run = TILE - (int) (at % TILE);
			int const same = TILE - (p->left + x) % TILE;
			run = how == BY_COLUMNS && same < run ? same : run;
			run = run < p->width - x ? run : p->width - x;
			if (which & (colors & 0x80 ? K007342_FRONT : K007342_BACK)) {
				struct K007342Cell c;
				w->tile(k, map, colors, ram[K007342_CELLS + cell], &c);
				unsigned const inside = colors & 0x20 ? TILE - 1 - row % TILE : row % TILE;
				const uint8_t* const dots = w->tiles.dots + (size_t) (c.tile % w->tiles.count) * TILE * TILE + inside * TILE;
				for (int i = 0; i < run; i++) {
					unsigned const n = at % TILE + (unsigned) i, dot = dots[colors & 0x10 ? TILE - 1 - n : n];
					if (dot || opaque) {
						to[x + i] = c.pens[dot];
					}
				}
			}
			x += run;
		}
	}
}

// One block of a sprite, drawn width x height large
static void blockDraw(struct KonamiPicture* p, const uint8_t* dots, const uint16_t* pens, bool turnX, bool turnY, int x, int y, int width, int height) {
	if (width < 1 || height < 1) {
		return;
	}
	int const stepX = (TILE << 16) / width, stepY = (TILE << 16) / height;
	x -= p->left, y -= p->top;
	for (int j = y < p->from ? p->from - y : 0; j < height && y + j < p->to; j++) {
		const uint8_t* const from = dots + ((turnY ? height - 1 - j : j) * stepY >> 16) * TILE;
		uint16_t* const to = p->dots + (y + j) * p->width;
		for (int i = x < 0 ? -x : 0; i < width && x + i < p->width; i++) {
			unsigned const dot = from[(turnX ? width - 1 - i : i) * stepX >> 16];
			if (dot) {
				to[x + i] = pens[dot];
			}
		}
	}
}

static int edge(uint32_t zoom, int block) {  // where a block begins, in dots from the sprite's own place
	return (int) ((zoom * (uint32_t) block + (1u << 12)) >> 13);
}

static void spriteDraw(const struct K007342Wiring* w, struct KonamiPicture* p, const uint8_t* s, bool wraps) {
	static const uint8_t across[4] = { 0, 1, 4, 5 }, down[4] = { 0, 2, 8, 10 };
	unsigned const size = s[4] >> 4 & 7, shrink = s[5] | (s[4] & 3u) << 8;
	if (!shrink) {
		return;
	}
	uint32_t const zoom = 0x10000 * PLAIN / shrink;
	int const wide = size == 0 || size == 2 ? 2 : size == 4 ? 4 : 1, high = size == 0 || size == 1 ? 2 : size == 4 ? 4 : 1;
	unsigned const ignored = size == 0 ? 3 : size == 1 ? 2 : size == 2 ? 1 : size == 4 ? 15 : 0;
	bool const turnX = s[4] & 4, turnY = s[4] & 8;
	int const x = s[3] - (s[4] & 0x80 ? 256 : 0), y = 256 - s[0];
	struct K007342Cell c;
	w->sprite(s[2], s[1], &c);
	uint32_t const bank = c.tile & ~(BANK - 1u), first = c.tile & (BANK - 1u) & ~ignored;
	for (int j = 0; j < high; j++) {
		for (int i = 0; i < wide; i++) {
			unsigned const block = first + across[turnX ? wide - 1 - i : i] + down[turnY ? high - 1 - j : j];
			if (block >= BANK) {
				continue;
			}
			const uint8_t* const dots = w->sprites.dots + (size_t) ((bank + block) % w->sprites.count) * TILE * TILE;
			int const left = edge(zoom, i), top = edge(zoom, j), width = edge(zoom, i + 1) - left, height = edge(zoom, j + 1) - top;
			blockDraw(p, dots, c.pens, turnX, turnY, x + left, y + top, width, height);
			if (wraps) {
				blockDraw(p, dots, c.pens, turnX, turnY, x + left, y + top - HIGH, width, height);
			}
		}
	}
}

void k007420Draw(const struct K007342* k, const struct K007342Wiring* w, struct KonamiPicture* p) {
	for (int n = K007420_RAM / SPRITE_BYTES - 1; n >= 0; n--) {
		spriteDraw(w, p, k->sprites + n * SPRITE_BYTES, k->registers[2] & WRAPS);
	}
}
