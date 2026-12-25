/* Copyright (c) David Haywood, Paul Priest
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's psikyo/psikyosh_v.cpp and psikyosh.h (BSD-3-Clause). */

#include "ps6406.h"
#include "../board.h"

#include <string.h>

enum {
	WIDTH = PS6406_WIDTH, LINES = PS6406_LINES, LAYERS = 4, PASSES = 8,
	BANK = 0x400, SECOND = 0x200,                      // in halfwords: a bank, and its second half
	LIST = 0x3800 / 2, FIRST_MAP = 0x0A, LAST_BANK = 0x1F,
	DOT = 0x400,                                       // a dot of a tile, in the steps of the sizes
	PACKED = 128, RAW = 256,                           // the bytes of a tile of 16 or of 256 colors
	BLENDED_PENS = 0xC0,
};
enum { SPRITES_LEVELS = 0, SPRITES_PLACES = 4, MAPS = 12, FILL = 14, LAYERS_ON = 15 };  // registers, in halfwords
enum { LAYER_ON = 8, LAYER_RAW = 4, LAYER_HIGH = 1 };
enum { OPAQUE = 255 };
enum Way { WHOLE, MIXED, BY_PEN };                     // how dots go over what is there: all alike, or each as its pen says

static uint32_t pens[PS6406_COLORS];                   // this picture's colors
static uint8_t levels[256];                            // how much each pen covers where that goes by pen
static uint16_t marks[LINES][WIDTH];                   // the last sprite at each dot, counted from 1
static const struct Ps6406Rom* tiles;

static inline uint32_t pair(const uint16_t* words) {
	return (uint32_t) words[0] << 16 | words[1];
}

// How much something covers, by a value whose 0 is all
static inline unsigned levelOf(unsigned value) {
	unsigned const six = 0x3F - (value & 0x3F);
	return six << 2 | six >> 4;
}

static inline uint32_t mixed(uint32_t below, uint32_t above, unsigned level) {
	unsigned const rest = 256 - level;
	return (((above & 0xFF00FF) * level + (below & 0xFF00FF) * rest) >> 8 & 0xFF00FF) | (((above & 0xFF00) * level + (below & 0xFF00) * rest) >> 8 & 0xFF00);
}

static inline __attribute__((always_inline)) void put(uint32_t* to, uint8_t pen, uint32_t color, enum Way way, unsigned level) {
	level = way == BY_PEN ? levels[pen] : level;
	*to = way == WHOLE || level == OPAQUE ? color : mixed(*to, color, level);
}

// A line of a tile, a pen to a byte: false if nothing is on it
static bool tileLine(uint32_t tile, unsigned line, bool raw, uint8_t* to) {
	uint32_t const all = tiles->size / (raw ? RAW : PACKED);
	const uint8_t* const from = tiles->data + (size_t) (tile < all ? tile : tile % all) * (raw ? RAW : PACKED) + line * (raw ? 16 : 8);
	uint64_t half[2] = { 0, 0 };
	memcpy(half, from, raw ? 16 : 8);
	if (!(half[0] | half[1])) {
		memset(to, 0, 16);
		return false;
	}
	if (raw) {
		memcpy(to, from, 16);
	} else {
		for (unsigned i = 0; i < 8; i++) {
			to[2 * i] = from[i] >> 4, to[2 * i + 1] = from[i] & 15;
		}
	}
	return true;
}

// --- The layers ---

struct Line {                                          // a layer's, on one line of the picture
	const uint16_t* row;                           // the line of the map
	uint32_t step;
	uint16_t scroll;
	uint8_t line;                                  // of the tiles
	uint8_t level;
	enum Way way;
	bool raw;
};

static inline __attribute__((always_inline)) void layerDots(const struct Line* l, uint32_t* to, enum Way way) {
	unsigned const step = l->step;
	for (unsigned x = 0; x < WIDTH; ) {
		uint8_t dots[16];
		unsigned at = (x * step / DOT - l->scroll) & 0x1FF;
		unsigned const column = at >> 4;
		uint32_t const word = pair(&l->row[2 * column]);
		const uint32_t* const color = &pens[(word >> 24) * 16];
		if (!tileLine(word & 0x7FFFF, l->line, l->raw, dots)) {
			do {
				x++;
			} while (x < WIDTH && ((x * step / DOT - l->scroll) & 0x1FF) >> 4 == column);
			continue;
		}
		do {
			uint8_t const pen = dots[at & 15];
			if (pen) {
				put(&to[x], pen, color[pen], way, l->level);
			}
			x++;
			at = (x * step / DOT - l->scroll) & 0x1FF;
		} while (x < WIDTH && at >> 4 == column);
	}
}

// The same where the tiles have their own size
static inline __attribute__((always_inline)) void plainDots(const struct Line* l, uint32_t* to, enum Way way) {
	for (unsigned x = 0, at = -l->scroll & 0x1FF, n; x < WIDTH; x += n, at = (at + n) & 0x1FF) {
		uint8_t dots[16];
		uint32_t const word = pair(&l->row[2 * (at >> 4)]);
		const uint32_t* const color = &pens[(word >> 24) * 16];
		n = 16 - (at & 15) < WIDTH - x ? 16 - (at & 15) : WIDTH - x;
		if (!tileLine(word & 0x7FFFF, l->line, l->raw, dots)) {
			continue;
		}
		for (unsigned i = 0; i < n; i++) {
			uint8_t const pen = dots[(at & 15) + i];
			if (way == WHOLE) {
				to[x + i] = pen ? color[pen] : to[x + i];
			} else if (pen) {
				put(&to[x + i], pen, color[pen], way, l->level);
			}
		}
	}
}

static inline __attribute__((always_inline)) void layerWay(const struct Line* l, uint32_t* to, enum Way way) {
	if (l->step == DOT) {
		plainDots(l, to, way);
	} else {
		layerDots(l, to, way);
	}
}

static void layerLine(const struct Ps6406* v, unsigned n, unsigned y, uint32_t* to) {
	unsigned const lines = v->regs[MAPS + n / 2] >> (n & 1 ? 0 : 8) & 0xFF, flags = v->regs[LAYERS_ON] >> (12 - 4 * n) & 15;
	const uint16_t* const table = &v->ram[(lines & 0x7F) * BANK + 2 * (lines & 0x80 ? y : 0xFC + n)];
	uint32_t const place = pair(table), look = pair(table + SECOND);
	unsigned const map = look & 0xFF, down = (y - (place >> 16)) & (flags & LAYER_HIGH ? 0x1FF : 0xFF);
	if (map < FIRST_MAP || map > LAST_BANK) {
		return;
	}
	struct Line line = { &v->ram[((map + (down >> 8)) & LAST_BANK) * BANK + (down >> 4 & 15) * 64], 64 * DOT / ((look >> 16 & 0xFF) + 64), place & 0x1FF,
		down & 15, (uint8_t) levelOf(look >> 8), look & 0x8000 ? BY_PEN : MIXED, flags & LAYER_RAW };
	line.way = line.way == MIXED && line.level == OPAQUE ? WHOLE : line.way;
	switch (line.way) {
	case WHOLE: layerWay(&line, to, WHOLE); break;
	case BY_PEN: layerWay(&line, to, BY_PEN); break;
	default:
		if (line.level) {
			layerWay(&line, to, MIXED);
		}
	}
}

// The lines' places among the sprites, for the layers that are there: a bit for each pass that one is in
static uint8_t layerPlaces(const struct Ps6406* v, unsigned n, unsigned lines, uint8_t* places) {
	unsigned const table = v->regs[MAPS + n / 2] >> (n & 1 ? 0 : 8) & 0xFF;
	if (!(v->regs[LAYERS_ON] >> (12 - 4 * n) & LAYER_ON) || (table & 0x7F) > LAST_BANK) {
		return 0;
	}
	uint8_t all = 0;
	for (unsigned y = 0; y < lines; y++) {
		places[y] = v->ram[(table & 0x7F) * BANK + SECOND + 2 * (table & 0x80 ? y : 0xFC + n)] >> 8;
		all |= places[y] < PASSES ? 1 << places[y] : 0;
	}
	return all;
}

// --- The sprites ---

struct Sprite {
	int x, left, right;                            // where it begins, and which of its columns are in the picture
	const uint32_t* color;
	enum Way way;
	uint8_t level;
	uint16_t mark;
};

static inline __attribute__((always_inline)) void spriteDots(const struct Sprite* s, const uint8_t* dots, const uint16_t* columns, uint32_t* to, uint16_t* seen, enum Way way) {
	for (int x = s->left; x < s->right; x++) {
		uint8_t const pen = dots[columns[x - s->left]];
		if (!pen || (s->mark && s->mark < seen[s->x + x])) {
			continue;
		}
		seen[s->x + x] = s->mark ? s->mark : seen[s->x + x];
		put(&to[s->x + x], pen, s->color[pen], way, s->level);
	}
}

// A sprite's part of the picture is made from its tiles side by side, unflipped: from the first dot, or the last, in steps of its size.
static void sprite(const struct Ps6406* v, const uint16_t* words, uint16_t mark, uint32_t* to, int lines) {
	uint32_t const place = pair(words), shape = pair(words + 2), look = pair(words + 4);
	uint32_t const stepX = v->zoom[shape & 0xFF], stepY = v->zoom[shape >> 16 & 0xFF];
	unsigned const wide = (shape >> 8 & 15) + 1, high = (shape >> 24 & 15) + 1, n = look >> 20 & 7;
	if (!stepX || !stepY) {
		return;
	}
	int const width = (int) (((wide * 16 << 20) / stepX + 0x200) >> 10), height = (int) (((high * 16 << 20) / stepY + 0x200) >> 10);
	int const x = (int) ((place & 0x3FF) ^ 0x200) - 0x200, y = (int) ((place >> 16 & 0x3FF) ^ 0x200) - 0x200;
	unsigned const look1 = v->regs[SPRITES_LEVELS + n / 2] >> (n & 1 ? 0 : 8) & 0xFF;
	struct Sprite s = { x, x < 0 ? -x : 0, x + width > WIDTH ? WIDTH - x : width, &pens[(look >> 24) * 16], look1 & 0x80 ? BY_PEN : MIXED, (uint8_t) levelOf(look1), mark };
	s.way = s.way == MIXED && s.level == OPAQUE ? WHOLE : s.way;
	int const top = y < 0 ? -y : 0, bottom = y + height > lines ? lines - y : height;
	if (s.left >= s.right || top >= bottom) {
		return;
	}
	uint16_t columns[WIDTH];
	for (int i = s.left; i < s.right; i++) {
		columns[i - s.left] = (uint16_t) ((uint32_t) (shape & 0x8000 ? width - 1 - i : i) * stepX / DOT);
	}
	uint8_t dots[16 * 16];
	uint32_t had = UINT32_MAX;
	bool any = false;
	for (int i = top; i < bottom; i++) {
		uint32_t const row = (uint32_t) (shape & 0x80000000 ? height - 1 - i : i) * stepY / DOT;
		if (row != had) {
			any = false;
			for (unsigned tile = 0; tile < wide; tile++) {
				any |= tileLine((look & 0x7FFFF) + (row >> 4) * wide + tile, row & 15, look & 0x800000, &dots[16 * tile]);
			}
			had = row;
		}
		if (!any) {
			continue;
		}
		uint32_t* const line = to + (y + i) * WIDTH;
		switch (s.way) {
		case WHOLE: spriteDots(&s, dots, columns, line, marks[y + i], WHOLE); break;
		case BY_PEN: spriteDots(&s, dots, columns, line, marks[y + i], BY_PEN); break;
		default: spriteDots(&s, dots, columns, line, marks[y + i], MIXED); break;
		}
	}
}

// The sprites' list is of numbers of sprites, the last of which has a bit set
void ps6406List(struct Ps6406* v) {
	v->sprites = 0;
	for (unsigned i = 0; i < PS6406_SPRITES; i++) {
		uint16_t const entry = v->ram[LIST + i];
		memcpy(v->sprite[v->sprites++], &v->ram[(entry & 0x3FF) * 8], sizeof(v->sprite[0]));
		if (entry & 0x4000) {
			break;
		}
	}
}

// --- The picture ---

// Below everything: a color for each line. (What the lowest 8 bits do isn't known.)
static void fill(const struct Ps6406* v, uint32_t* to, unsigned lines) {
	unsigned const bank = v->regs[FILL] >> 8;
	for (unsigned y = 0; y < lines; y++) {
		uint32_t const color = bank > LAST_BANK ? 0 : pair(&v->ram[bank * BANK + 2 * y]) >> 8;
		for (unsigned x = 0; x < WIDTH; x++) {
			to[y * WIDTH + x] = color;
		}
	}
}

// Another color for each line, which covers what is there by so much, or altogether
static void cover(const struct Ps6406* v, uint32_t* to, unsigned lines) {
	unsigned const bank = v->regs[FILL] >> 8;
	for (unsigned y = 0; y < lines && bank <= LAST_BANK; y++) {
		uint32_t const word = pair(&v->ram[bank * BANK + SECOND + 2 * y]);
		for (unsigned x = 0; x < WIDTH && word & 0xFF; x++) {
			uint32_t* const dot = &to[y * WIDTH + x];
			*dot = word & 0x80 ? word >> 8 : mixed(*dot, word >> 8, (word & 0x7F) << 1);
		}
	}
}

// Sprites, layers and the second line colors each have a place from 0 to 7, from the back to the front. At the same place the layers are before
// the sprites. Among the sprites the one that is later in the list is in front, also where a layer is between the two.
void ps6406Draw(const struct Ps6406* v, const struct Ps6406Rom* rom, uint32_t* to, unsigned lines) {
	static uint8_t places[LAYERS][LINES];
	tiles = rom;
	for (unsigned i = 0; i < PS6406_COLORS; i++) {
		pens[i] = pair(&v->color[2 * i]) >> 8;
	}
	for (unsigned i = 0; i < 256; i++) {
		levels[i] = i < BLENDED_PENS ? OPAQUE : (uint8_t) levelOf(i - BLENDED_PENS);
	}
	memset(marks, 0, lines * sizeof(marks[0]));
	uint8_t in[LAYERS];
	for (unsigned n = 0; n < LAYERS; n++) {
		in[n] = layerPlaces(v, n, lines, places[n]);
	}
	fill(v, to, lines);
	for (unsigned pass = 0; pass < PASSES; pass++) {
		for (unsigned i = 0; i < v->sprites; i++) {
			unsigned const which = v->sprite[i][3] >> 12 & 3;
			if ((v->regs[SPRITES_PLACES] >> (12 - 4 * which) & 15) == pass) {
				// (MAME counts from 0, so the first one neither yields to others nor hides them)
				sprite(v, v->sprite[i], (uint16_t) (i + !arcMameLike), to, (int) lines);
			}
		}
		for (unsigned n = 0; n < LAYERS; n++) {
			for (unsigned y = 0; y < lines && in[n] >> pass & 1; y++) {
				if (places[n][y] == pass) {
					layerLine(v, n, y, to + y * WIDTH);
				}
			}
		}
		if ((v->regs[SPRITES_PLACES + 1] & 15) == pass) {
			cover(v, to, lines);
		}
	}
}

void ps6406Loaded(struct Ps6406* v) {
	v->sprites = v->sprites > PS6406_SPRITES ? PS6406_SPRITES : v->sprites;
}
