/* Copyright (c) Mirko Buffoni, Nicola Salmoria, Bryan McPhail, David Haywood, R. Belmont, Alex Marshall, Angelo Salese, Luca Elia
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's nmk/nmk16.cpp, nmk16_v.cpp and nmk16spr.cpp (BSD-3-Clause). */

#include "nmkvideo.h"

#include <string.h>

enum { CLEAR = 15, NOTHING = 0xFFFF, CELL = 32, PER_ENTRY = 16, PER_TILE = 128 };  // (the last two: the sprites' chip's clocks)

static uint16_t sprites[NMK_LINES][NMK_WIDEST];
static uint32_t colors[NMK_COLORS];

// --- Colors: four bits of each, and below them their lowest ---

void nmkColor(const struct NmkPicture* p, unsigned n) {
	uint16_t const x = p->color[n];
	unsigned const red = (x >> 11 & 30) | (x >> 3 & 1), green = (x >> 7 & 30) | (x >> 2 & 1), blue = (x >> 3 & 30) | (x >> 1 & 1);
	colors[n] = (red << 3 | red >> 2) << 16 | (green << 3 | green >> 2) << 8 | (blue << 3 | blue >> 2);
}

void nmkColors(const struct NmkPicture* p) {
	for (unsigned n = 0; n < NMK_COLORS; n++) {
		nmkColor(p, n);
	}
}

// --- Tiles ---

// Eight dots of a cell's line; `across` 7 for the other way round
static inline void cellLine(const struct NmkCells* c, uint32_t cell, unsigned y, unsigned across, uint8_t* out) {
	const uint8_t* const from = c->data + (cell % c->count) * CELL + y * 4;
	for (unsigned x = 0; x < 8; x++) {
		uint8_t const pair = from[x >> 1];
		out[x ^ across] = x & 1 ? pair & 15 : pair >> 4;
	}
}

// Which cell of a tile of 16 by 16 dots a dot is in: they go down first
static inline uint32_t cellOf(uint32_t tile, unsigned x, unsigned y) {
	return tile * 4 + (x >> 3) * 2 + (y >> 3);
}

// The maps of 16 by 16 dot tiles are 256 of them wide and 32 high, in pages of 16 by 16
static inline unsigned tileAt(unsigned column, unsigned row) {
	return (row & 15) | (column & 0xFF) << 4 | (row & 16) << 8;
}

struct Seen {        // a line of a map
	int across;      // the map's dot that is at the picture's left
	unsigned down;
	bool clear;      // color 15 of each tile is
};

static void tilesLine(const struct NmkWiring* w, const struct NmkCells* c, const uint16_t* map, uint32_t bank, uint16_t base, struct Seen s, uint16_t* dots) {
	unsigned const row = s.down >> 4 & 31, y = s.down & 15;
	int x = -(s.across & 7);
	for (unsigned at = (unsigned) s.across >> 3; x < w->width; at++, x += 8) {
		uint8_t line[8];
		uint16_t const entry = map[tileAt(at >> 1, row)];
		uint32_t const low = entry & ((1u << w->bankBits) - 1);
		uint16_t const color = (uint16_t) (base + (w->bankBits == 11 ? (entry >> 12 | (entry >> 7 & 16)) : entry >> 12) * 16);
		cellLine(c, cellOf(low | bank, at << 3 & 8, y), y & 7, 0, line);
		for (int i = x < 0 ? -x : 0; i < 8 && x + i < w->width; i++) {
			if (!s.clear || line[i] != CLEAR) {
				dots[x + i] = color + line[i];
			}
		}
	}
}

// The first map with tiles of eight bits a dot: the ROM's first half has the upper four of each
static void bytesLine(const struct NmkPicture* p, const struct NmkWiring* w, struct Seen s, uint16_t* dots) {
	unsigned const row = s.down >> 4 & 31, y = s.down & 15;
	struct NmkCells const upper = { w->tiles.data, w->tiles.count / 2 }, lower = { w->tiles.data + w->tiles.count / 2 * CELL, w->tiles.count / 2 };
	int x = -(s.across & 7);
	for (unsigned at = (unsigned) s.across >> 3; x < w->width; at++, x += 8) {
		uint8_t high[8], low[8];
		uint32_t const cell = cellOf(p->back[tileAt(at >> 1, row)], at << 3 & 8, y);
		cellLine(&upper, cell, y & 7, 0, high);
		cellLine(&lower, cell, y & 7, 0, low);
		for (int i = x < 0 ? -x : 0; i < 8 && x + i < w->width; i++) {
			dots[x + i] = (uint16_t) (w->backBase + (high[i] << 4 | low[i]));
		}
	}
}

// A map of characters: 32 to a column. As the first map, they come from two ROMs
static void charactersLine(const struct NmkPicture* p, const struct NmkWiring* w, bool first, struct Seen s, uint16_t* dots) {
	const uint16_t* const map = first ? p->back : p->text;
	unsigned const row = s.down >> 3 & 31, columns = first ? 64 : w->textColumns;
	uint16_t const base = first ? w->backBase : w->textBase;
	int x = -(s.across & 7);
	for (unsigned at = (unsigned) s.across >> 3; x < w->width; at++, x += 8) {
		uint8_t line[8];
		uint16_t const entry = map[(at & (columns - 1)) * 32 + row];
		bool const other = first && entry & 0x800;
		cellLine(other ? &w->tiles : &w->characters, first ? (entry & 0x7FFu) + (other ? (uint32_t) p->bank << 11 : 0) : entry & 0xFFFu, s.down & 7, 0, line);
		for (int i = x < 0 ? -x : 0; i < 8 && x + i < w->width; i++) {
			if (first || line[i] != CLEAR) {
				dots[x + i] = (uint16_t) (base + (entry >> 12) * 16 + line[i]);
			}
		}
	}
}

// --- Sprites: a later one of the list is in front of an earlier one ---

static void tileDraw(const struct NmkWiring* w, uint32_t tile, uint16_t color, bool flipX, bool flipY, int left, int top) {
	for (int y = top < 0 ? -top : 0; y < 16 && top + y < w->lines; y++) {
		unsigned const row = (unsigned) (flipY ? 15 - y : y);
		uint8_t line[16];
		cellLine(&w->sprites, cellOf(tile, 0, row), row & 7, flipX ? 7 : 0, line + (flipX ? 8 : 0));
		cellLine(&w->sprites, cellOf(tile, 8, row), row & 7, flipX ? 7 : 0, line + (flipX ? 0 : 8));
		uint16_t* const out = sprites[top + y];
		for (int x = left < 0 ? -left : 0; x < 16 && left + x < w->width; x++) {
			if (line[x] != CLEAR) {
				out[left + x] = color + line[x];
			}
		}
	}
}

void nmkSprites(const struct NmkPicture* p, const struct NmkWiring* w) {
	const uint16_t* const list = p->list[!w->once];
	int const mask = w->wide ? 0x3FF : 0x1FF;
	uint32_t clocks = 0;
	memset(sprites, 0xFF, sizeof(sprites));
	for (unsigned at = 0; at < NMK_LIST; at += 8) {
		const uint16_t* const s = list + at;
		clocks += PER_ENTRY;
		if (clocks >= w->clocks) {
			break;
		}
		if (!(s[0] & 1)) {
			continue;
		}
		int const columns = s[1] & 15, rows = s[1] >> 4 & 15;
		clocks += (uint32_t) (arcMameLike ? PER_TILE * columns * rows : PER_TILE * (columns + 1) * (rows + 1));  // (MAME counts one column and one row less)
		if (clocks >= w->clocks) {
			break;
		}
		bool const flipX = w->flips == NMK_BOTH ? s[1] >> 8 & 1 : w->flips == NMK_ACROSS && s[1] >> 12 & 1, flipY = w->flips == NMK_BOTH && s[1] >> 9 & 1;
		uint32_t tile = w->flips == NMK_ACROSS ? (s[3] & 0x7FFFu) | (s[1] & 0x100u) << 7 : s[3];
		uint16_t const color = (uint16_t) (w->spriteBase + (s[7] & w->spriteColors) * 16);
		for (int row = 0; row <= rows; row++) {
			int const top = ((s[6] - w->top + (flipY ? rows - row : row) * 16 + 16) & mask) - 16;
			for (int column = 0; column <= columns; column++, tile++) {
				int const left = ((s[4] + w->shift + (flipX ? columns - column : column) * 16 + 16) & mask) - 16;
				if (left < w->width && top < w->lines) {
					tileDraw(w, tile, color, flipX, flipY, left, top);
				}
			}
		}
	}
}

void nmkCopy(struct NmkPicture* p, const uint16_t* list) {
	memcpy(p->list[1], p->list[0], sizeof(p->list[1]));
	memcpy(p->list[0], list, sizeof(p->list[0]));
}

// --- A line of the picture ---

static void backLine(const struct NmkPicture* p, const struct NmkWiring* w, unsigned line, uint16_t* dots) {
	struct Seen s = { p->across[0] - w->shift, p->down[0] + line, false };
	if (w->rows) {
		s.across = p->rows[0] + p->rows[line] - w->shift, s.down = p->rows[0x100] + p->rows[0x100 + line] + line;
	}
	if (w->back == NMK_CHARACTERS) {
		charactersLine(p, w, true, s, dots);
	} else if (w->back == NMK_BYTES) {
		bytesLine(p, w, s, dots);
	} else if (w->fixed) {
		tilesLine(w, &w->others, w->map + p->fixedBank * NMK_SECOND % w->mapSize, 0, w->secondBase, s, dots);
	} else {
		tilesLine(w, &w->tiles, p->back + p->part * 0x2000, (uint32_t) p->bank << w->bankBits, w->backBase, s, dots);
	}
}

void nmkLine(const struct NmkPicture* p, const struct NmkWiring* w, unsigned y) {
	uint16_t dots[NMK_WIDEST];
	unsigned const line = y + w->top;
	const uint16_t* const front = sprites[y];
	backLine(p, w, line, dots);
	if (w->second) {
		struct Seen const s = { p->across[1] - w->shift, p->down[1] + line, true };
		if (w->fixed) {
			tilesLine(w, &w->tiles, p->second, (uint32_t) p->bank << w->bankBits, w->backBase, s, dots);
		} else {
			tilesLine(w, &w->others, p->second, 0, w->secondBase, s, dots);
		}
	}
	for (unsigned x = 0; x < w->width; x++) {
		dots[x] = front[x] == NOTHING ? dots[x] : front[x];
	}
	if (w->text) {
		charactersLine(p, w, false, (struct Seen) { p->textAcross - w->shift, p->textDown + line, true }, dots);
	}
	uint32_t* const out = arcPicture + (p->turnY ? w->lines - 1u - y : y) * w->width;
	for (unsigned x = 0; x < w->width; x++) {
		out[p->turnX ? w->width - 1 - x : x] = colors[dots[x] % NMK_COLORS];
	}
}

// --- Loading ---

static bool cellsLoad(struct NmkCells* c, const char* tag) {
	const struct ArcMemory* const m = arcMemory(tag);
	*c = (struct NmkCells) { m ? m->data : NULL, m ? (uint32_t) m->size / CELL : 0 };
	return c->count;
}

// Most boards have the text's characters in a ROM of their own, powerinsc behind the tiles in the same ones.
static bool charactersLoad(struct NmkWiring* w) {
	uint32_t const behind = 0x280000 / CELL, count = 0x20000 / CELL;
	if (arcMemory("fgtile") || w->tiles.count < behind + count) {
		return cellsLoad(&w->characters, "fgtile");
	}
	w->characters = (struct NmkCells) { w->tiles.data + behind * CELL, count };
	w->tiles.count = behind;
	return true;
}

bool nmkPictureLoad(struct NmkWiring* w) {
	struct ArcMemory* const map = w->fixed ? arcMemory("tilerom") : NULL;
	bool const others = !w->second || cellsLoad(&w->others, "bg2tile");
	w->map = NULL, w->mapSize = 0;
	if (map) {
		arcWordsToHost(map->data, map->size);
		w->map = (const uint16_t*) map->data, w->mapSize = (uint32_t) map->size / 2 / NMK_SECOND * NMK_SECOND;
	}
	return (!w->fixed || w->mapSize) && others && cellsLoad(&w->tiles, "bgtile") && charactersLoad(w) &&
		cellsLoad(&w->sprites, "sprites");
}
