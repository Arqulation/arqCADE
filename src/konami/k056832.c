/* Copyright (c) David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's konami/k054156_k054157_k056832.cpp and .h (BSD-3-Clause). */

#include "k056832.h"
#include "../simd.h"

#include <string.h>

enum { CONTROL = 0x00, TURNS = 0x01, KIND = 0x03, TILES = 0x04, SCROLLS = 0x05, ROWS = 0x08, COLUMNS = 0x0C, SCROLL_Y = 0x10, SCROLL_X = 0x14, SCROLLS_PAGE = 0x18,
	RAM_PAGE = 0x19, ROM_LOW = 0x1A, ROM_HIGH = 0x1B, BANKS = 0x1C, TURNED_X = 0x1D, TURNED_Y = 0x1E };
enum { CONTROL_APART = 0x02, CONTROL_TURN_X = 0x10, CONTROL_TURN_Y = 0x20 };
enum { FIVES_BANK = 0x2800, FIVES_TILE = 40, FIFTH = 4, MORE_ROMS = 2, MORE_FIFTH = 0x08 };  // (five bytes a line, the last of them the fifth bits)
enum { EACH_LINE = 0, EACH_EIGHT = 2, ROM_BANK = 0x2000, WIDTH = 512, HEIGHT = 256, TILE = 64, SCROLL_WORDS = 0x400, SCROLL_LINES = 512, WIDEST = 1024 };

const struct ArcLayout k056832Fours = { .width = 8, .height = 8, .planes = 4, .step = 256, .plane = { 0, 1, 2, 3 }, .x = { 8, 12, 0, 4, 24, 28, 16, 20 },
	.y = { 0, 32, 64, 96, 128, 160, 192, 224 } };

bool k056832Load(struct K056832Wiring* w, const char* tag, const struct ArcLayout* layout) {
	const struct ArcMemory* const rom = arcMemory(tag);
	struct ArcLayout its = *layout;
	if (!rom || rom->size < ROM_BANK) {
		return false;
	}
	its.count = its.count ? its.count : (uint32_t) (rom->size * 8 / its.step);
	w->rom = rom->data, w->size = (uint32_t) rom->size;
	return arcTilesLoad(&w->tiles, rom, &its);
}

bool k056832LoadFives(struct K056832Wiring* w, const char* tag) {
	static const struct ArcLayout fours = { .width = 8, .height = 8, .planes = 4, .step = 8 * FIVES_TILE, .plane = { 0, 1, 2, 3 }, .x = { 0, 4, 8, 12, 16, 20, 24, 28 },
		.y = { 0, 40, 80, 120, 160, 200, 240, 280 } };
	w->fives = true;
	if (!k056832Load(w, tag, &fours)) {
		return false;
	}
	for (size_t line = 0; line < (size_t) w->tiles.count * 8; line++) {
		unsigned const fifths = w->rom[line * (FIFTH + 1) + FIFTH];
		for (unsigned x = 0; x < 8; x++) {
			w->tiles.dots[line * 8 + x] |= (uint8_t) ((fifths >> (7 - x) & 1) << 4);
		}
	}
	return true;
}

void k056832Free(struct K056832Wiring* w) {
	arcTilesFree(&w->tiles);
}

void k056832Power(struct K056832* k) {
	memset(k, 0, sizeof(*k));
	k->registers[TILES] = 0x0F;
}

static uint16_t mixed(uint16_t old, uint16_t data, uint16_t mask) {
	return (uint16_t) ((old & ~mask) | (data & mask));
}

void k056832Write(struct K056832* k, unsigned n, uint16_t data, uint16_t mask) {
	uint16_t* const r = &k->registers[n & (K056832_REGISTERS - 1)];
	*r = mixed(*r, data, mask);
}

void k056832WriteMore(struct K056832* k, unsigned n, uint16_t data, uint16_t mask) {
	uint16_t* const r = &k->more[n & (K056832_MORE - 1)];
	*r = mixed(*r, data, mask);
}

static unsigned pageOf(unsigned r) {
	return (r >> 1 & 12) | (r & 3);
}

uint16_t* k056832Word(struct K056832* k, unsigned n) {
	unsigned const page = k->registers[CONTROL] & CONTROL_APART ? K056832_PAGES : pageOf(k->registers[RAM_PAGE]);
	return &k->ram[page * K056832_PAGE + (n & (K056832_PAGE - 1))];
}

uint32_t k056832RomBank(const struct K056832* k, const struct K056832Wiring* w) {
	uint32_t const low = k->registers[ROM_LOW], high = k->registers[ROM_HIGH];
	return (w->banks ? low >> 8 | high << 4 | (uint32_t) k->bank << 6 : low | high << 16) % (w->size / (w->fives ? FIVES_BANK : ROM_BANK));
}

// Two dots' four lower bits a byte; or, where a bit of the second chip's registers asks for them, two dots' fifth bits a word
static uint16_t fivesRom(const struct K056832* k, const struct K056832Wiring* w, unsigned n) {
	uint32_t const bank = k056832RomBank(k, w) * FIVES_BANK;
	if (k->more[MORE_ROMS] & MORE_FIFTH) {
		unsigned const two = w->rom[(bank + n / 4 * (FIFTH + 1) + FIFTH) % w->size] >> (6 - 2 * (n % 4)) & 3;
		return (uint16_t) ((two & 2) << 11 | (two & 1) << 4);
	}
	uint32_t const at = (bank + n / 2 * (FIFTH + 1) + 2 * (n % 2)) % w->size;
	return (uint16_t) (w->rom[at] << 8 | w->rom[at + 1]);
}

uint16_t k056832Rom(const struct K056832* k, const struct K056832Wiring* w, unsigned n) {
	if (w->fives) {
		return fivesRom(k, w, n);
	}
	uint32_t const at = (k056832RomBank(k, w) * ROM_BANK + 2 * n) % w->size;
	return (uint16_t) (w->rom[at] << 8 | w->rom[at + 1]);
}

unsigned k056832Bank(const struct K056832* k, const struct K056832Wiring* w, unsigned bits) {
	return (k->registers[BANKS] >> (4 * bits) & 15u) | (w->banks ? (unsigned) k->bank << 4 : 0);
}

// --- Drawing ---

static unsigned pageAt(const struct K056832* k, unsigned layer, unsigned row, unsigned column) {
	return (((k->registers[ROWS + layer] >> 3) + row) & 3) << 2 | (((k->registers[COLUMNS + layer] >> 3) + column) & 3);
}

// Which pages are this map's
static void pagesFind(struct K056832Reader* r) {
	const struct K056832* const k = r->chip;
	int8_t owner[K056832_PAGES];
	bool shared = r->wiring->shares;
	memset(owner, -1, sizeof(owner));
	for (unsigned layer = 0; layer < K056832_LAYERS; layer++) {
		unsigned const rows = k->registers[ROWS + layer] & 0x1F, columns = k->registers[COLUMNS + layer] & 0x1F;
		shared = shared || (rows == 3 && columns == 3);  // (one that has all sixteen leaves the others theirs)
		for (unsigned n = 0; n < 16; n++) {
			if (n / 4 <= (rows & 3) && n % 4 <= (columns & 3)) {
				unsigned const page = pageAt(k, layer, n / 4, n % 4);
				owner[page] = r->wiring->firstKeeps && owner[page] >= 0 ? owner[page] : (int8_t) layer;
			}
		}
	}
	for (unsigned page = 0; page < K056832_PAGES; page++) {
		r->has[page] = shared || owner[page] == (int) r->layer;
	}
}

static int number(unsigned word, unsigned bits) {  // with a sign
	unsigned const sign = 1u << (bits - 1);
	return (int) (word & (2 * sign - 1)) - (word & sign ? (int) (2 * sign) : 0);
}

void k056832Begin(struct K056832Reader* r, const struct K056832* k, const struct K056832Wiring* w, const struct KonamiPicture* p, unsigned layer) {
	const uint16_t* const g = k->registers;
	r->chip = k, r->wiring = w, r->layer = layer;
	r->rows = (g[ROWS + layer] & 3u) + 1, r->columns = (g[COLUMNS + layer] & 3u) + 1;
	r->left = p->left, r->width = p->width, r->top = p->top, r->height = p->height;
	r->turnX = g[CONTROL] & CONTROL_TURN_X, r->turnY = g[CONTROL] & CONTROL_TURN_Y;
	r->isLines = !(g[TILES] >> layer & 1), r->scrolls = g[SCROLLS] >> (2 * layer) & 3;
	// (Counted from the other edge, a turned map begins a page further.)
	r->right = (r->turnX ? number(g[TURNED_X], 12) - WIDTH : 0) - w->right[layer];
	r->down = (int16_t) g[SCROLL_Y + layer] + (r->turnY ? number(g[TURNED_Y], 11) - HEIGHT : 0) - w->down[layer];
	r->row[0].key = r->row[1].key = -1;
	r->solid = false;
	pagesFind(r);
}

static unsigned around(int at, unsigned size) {
	int const rest = at % (int) size;
	return (unsigned) (rest < 0 ? rest + (int) size : rest);
}

static int scrollOf(const struct K056832Reader* r, int line, int y) {
	const struct K056832* const k = r->chip;
	if (r->scrolls != EACH_LINE && r->scrolls != EACH_EIGHT) {
		return (int16_t) k->registers[SCROLL_X + r->layer];
	}
	unsigned n = (unsigned) line;
	if (arcMameLike && r->rows == 1) {  // (it counts another way for a map that is one page high,)
		int const down = r->wiring->down[r->layer];
		n = (unsigned) (r->turnY ? HEIGHT - 1 - y - (r->scrolls == EACH_EIGHT ? (r->down + down) & 7 : 0) : line + down);
	} else if (arcMameLike && r->turnY) {  // (and for a turned one as if the picture's middle were always at line 128)
		n = around(HEIGHT - 1 - y + r->down, r->rows * HEIGHT);
	}
	if (r->scrolls == EACH_EIGHT) {
		n = (n & ~7u) + (r->wiring->mirrored && r->turnY ? 0x1EE / 2 : 0);
	}
	unsigned const page = r->wiring->scrollsApart ? K056832_PAGES : pageOf(k->registers[SCROLLS_PAGE]);
	const uint16_t* const words = &k->ram[page * K056832_PAGE + r->layer * SCROLL_WORDS + 2 * (n & (SCROLL_LINES - 1))];
	return (int) (int32_t) ((uint32_t) words[0] << 16 | words[1]);
}

static struct K056832Cell cellTake(const struct K056832Reader* r, const uint16_t* words) {
	static const uint8_t first[4] = { 0x3F, 0x0F, 0x03, 0x00 }, second[4] = { 0x00, 0x30, 0x3C, 0x3F };
	unsigned const kind = r->chip->registers[KIND] >> 6 & 3;
	struct K056832Cell c = { .code = words[1], .word = words[0], .color = (words[0] & first[kind]) | (words[0] >> 2 & second[kind]) };
	c.turns = r->chip->registers[TURNS] >> (2 * r->layer) & words[0] >> (6 - 2 * kind) & 3;
	r->wiring->cell(r->layer, &c);
	return c;
}

static const struct K056832Known* cellAt(struct K056832Reader* r, unsigned page, unsigned line, unsigned column) {
	const struct K056832* const k = r->chip;
	const struct ArcTiles* const tiles = &r->wiring->tiles;
	int32_t const key = (int32_t) (page << 8 | (r->isLines ? line : line / 8));
	struct K056832Row* const row = &r->row[page & 1];
	if (row->key != key) {
		row->key = key, row->known = 0;
	}
	struct K056832Known* const cell = &row->cells[column];
	if (!(row->known >> column & 1)) {
		const uint16_t* const words = &k->ram[page * K056832_PAGE + 2 * (r->isLines ? line : line / 8 * 64 + column)];
		struct K056832Cell const c = cellTake(r, words);
		uint32_t const tile = r->isLines ? (c.code & ~7u) + column / 8 : c.code;
		cell->dots = tiles->dots + (size_t) (tile % tiles->count) * TILE + (r->isLines ? column % 8 * 8 : 0);
		cell->color = (uint16_t) (c.color * 16), cell->kind = c.kind;
		cell->turnX = c.turns & 1 && !r->isLines ? 7 : 0, cell->turnY = c.turns & 2 && !r->isLines ? 7 : 0;
		uint64_t rows[TILE / 8], any = 0;
		size_t const size = r->isLines ? 8 : TILE;
		memcpy(rows, cell->dots, size);
		for (size_t i = 0; i < size / 8; i++) {
			any |= rows[i];
		}
		cell->blank = !any && !r->solid;
		row->known |= (uint64_t) 1 << column;
	}
	return cell;
}

bool k056832Line(struct K056832Reader* r, int y, uint16_t* dots, uint8_t* kinds) {
	bool any = false;
	int const line = (r->turnY ? 2 * r->top + r->height - 1 - y : y) + r->down;
	unsigned const across = r->columns * WIDTH, high = r->rows * HEIGHT, at = around(line, high);
	// (MAME finds a turned map's page as if the picture's middle were always at line 128.)
	unsigned const row = arcMameLike && r->turnY ? around(HEIGHT - 1 - y + r->down, high) / HEIGHT : at / HEIGHT;
	unsigned x = around((r->left + scrollOf(r, line, y) + r->right) & 0xFFFFFF, across);
	uint16_t room[WIDEST + 16];                           // whole tiles, from the left or, if it is turned, from the right
	unsigned const first = x & 7, tiles = (first + (unsigned) r->width + 7) >> 3;
	x &= ~7u;
	if (kinds) {
		memset(kinds, 0, (size_t) r->width);              // (where the map has no page, nothing else writes them)
	}
	for (unsigned i = 0; i < tiles; i++, x = x + 8 == across ? 0 : x + 8) {
		unsigned const page = pageAt(r->chip, r->layer, row, x / WIDTH);
		if (!r->has[page] || (r->isLines && !r->wiring->lines)) {
			dotsStore(room + 8 * i, (Dots) { 0 } + (uint16_t) ARC_CLEAR);
			continue;
		}
		const struct K056832Known* const cell = cellAt(r, page, at % HEIGHT, x % WIDTH / 8);
		if (cell->blank) {
			dotsStore(room + 8 * i, (Dots) { 0 } + (uint16_t) ARC_CLEAR);
		} else {
			any = true;
			Dots const pens = dotsTurned(cell->dots + (r->isLines ? 0 : ((at & 7) ^ cell->turnY) * 8), cell->turnX), dot = pens + cell->color;
			dotsStore(room + 8 * i, r->solid ? dot : dotsPick((Dots) (pens != 0), dot, (Dots) { 0 } + (uint16_t) ARC_CLEAR));
		}
		if (kinds) {
			int const from = 8 * (int) i - (int) first;
			if (from >= 0 && from + 8 <= r->width) {
				uint64_t const eight = cell->kind * UINT64_C(0x0101010101010101);
				memcpy(kinds + (r->turnX ? r->width - from - 8 : from), &eight, sizeof(eight));
				continue;
			}
			int const start = from > 0 ? from : 0, end = from + 8 < r->width ? from + 8 : r->width;
			memset(kinds + (r->turnX ? r->width - end : start), cell->kind, (size_t) (end - start));
		}
	}
	if (!any) {
		return false;
	}
	if (r->turnX) {
		for (int i = 0; i < r->width; i++) {
			dots[i] = room[first + (unsigned) (r->width - 1 - i)];
		}
	} else {
		memcpy(dots, room + first, (size_t) r->width * sizeof(*dots));
	}
	return true;
}

static void draw(const struct K056832* k, const struct K056832Wiring* w, struct KonamiPicture* p, unsigned layer, unsigned kinds, uint8_t mark, bool mixed) {
	uint16_t dots[WIDEST];
	uint8_t kind[WIDEST];
	struct K056832Reader r;
	k056832Begin(&r, k, w, p, layer);
	r.solid = kinds & K056832_SOLID;
	for (int line = p->from; line < p->to; line++) {
		size_t const first = (size_t) line * (size_t) p->width;
		uint16_t* const to = p->dots + first;
		uint8_t* const marks = p->marks + first;
		if (!k056832Line(&r, p->top + line, dots, kind)) {
			continue;
		}
		int x = 0;
		for (; x + 8 <= p->width; x += 8) {
			Dots dot = dotsLoad(dots + x);
			Dots const wanted = ((Dots) { 0 } + (uint16_t) kinds) >> (dotsWide(kind + x) & 15) & 1;
			Dots const seen = (Dots) (dot != ARC_CLEAR) & (Dots) (wanted != 0);
			Dots const now = dotsLoad(to + x);
			if (mixed) {
				uint16_t* const beneath = p->beneath + first + (size_t) x;
				dotsStore(beneath, dotsPick(seen, now, dotsLoad(beneath))), dot |= KONAMI_MIXED;
			}
			dotsStore(to + x, dotsPick(seen, dot, now));
			dotsMark(marks + x, seen & mark);
		}
		for (; x < p->width; x++) {
			if (dots[x] != ARC_CLEAR && kinds >> kind[x] & 1) {
				if (mixed) {
					p->beneath[first + (size_t) x] = to[x], dots[x] |= KONAMI_MIXED;
				}
				to[x] = dots[x], marks[x] |= mark;
			}
		}
	}
}

void k056832Draw(const struct K056832* k, const struct K056832Wiring* w, struct KonamiPicture* p, unsigned layer, unsigned kinds, uint8_t mark) {
	draw(k, w, p, layer, kinds, mark, false);
}

void k056832DrawMixed(const struct K056832* k, const struct K056832Wiring* w, struct KonamiPicture* p, unsigned layer, unsigned kinds, uint8_t mark) {
	draw(k, w, p, layer, kinds, mark, true);
}
