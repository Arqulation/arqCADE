/* Copyright (c) David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's igs/igs023_video.cpp (BSD-3-Clause). */

#include "igs023.h"

#include <string.h>

enum {
	BACK_TILE = 32, BACK_BYTES = 640, BACK_COLORS = 0x400, BACK_CLEAR = 31, TEXT_COLORS = 0x800, TEXT_CLEAR = 15, NOTHING = 0x3FF,
	WORDS_MOST = 63, DOTS_MOST = WORDS_MOST * 16, NONE = 0xFFFF, UNDER = 0x8000, WORDS = 5,
};

// --- Sprites ---

struct Sprite {
	int x, y;
	unsigned words, lines;       // its size in the ROM: 16 dots to a word
	uint32_t from;               // its first mask
	uint16_t looks;              // its color, and UNDER
	bool turnX, turnY;
	bool growX, growY;           // what its sizes' bits do to a dot or a line: double it, or leave it out
	uint32_t zoomX, zoomY;
};

struct Reader {                  // how far the colors have been read
	uint32_t at;
	unsigned part;
};

static uint16_t layer[IGS023_HIGH][IGS023_WIDE];

static inline unsigned wordAt(const uint8_t* rom, uint32_t size, uint32_t at) {
	at = at * 2 & (size - 1);
	return rom[at] | (unsigned) rom[at + 1] << 8;
}

static inline unsigned nextDot(struct Reader* r, const struct Igs023Of* of) {
	unsigned const dot = wordAt(of->colors, of->colorsSize, r->at) >> r->part * 5 & 31;
	r->part++;
	if (r->part == 3) {
		r->at++, r->part = 0;
	}
	return dot;
}

static inline void pass(struct Reader* r, unsigned dots) {
	r->part += dots;
	r->at += r->part / 3, r->part %= 3;
}

static inline unsigned ones(unsigned v) {
	return (unsigned) __builtin_popcount(v);
}

struct Columns {                 // where each of a sprite's dots across is drawn, and how often: not at all, once, or twice side by side
	int16_t to[DOTS_MOST];
	uint8_t times[DOTS_MOST];
};

// One line of a sprite in its own size
static void plainLine(struct Reader* r, const struct Igs023Of* of, const struct Sprite* s, uint32_t mask, uint16_t* out) {
	int const step = s->turnX ? -1 : 1;
	int x = s->turnX ? s->x + (int) s->words * 16 - 1 : s->x;
	for (unsigned w = 0; w < s->words; w++, mask++, x += 16 * step) {
		unsigned solid = ~wordAt(of->masks, of->masksSize, mask) & 0xFFFF;
		int const low = step > 0 ? x : x - 15;
		if (low <= -16 || low >= IGS023_WIDE) {
			pass(r, ones(solid));
			continue;
		}
		for (; solid; solid &= solid - 1) {
			int const at = x + step * __builtin_ctz(solid);
			unsigned const dot = nextDot(r, of);
			if (at >= 0 && at < IGS023_WIDE) {
				out[at] = (uint16_t) (s->looks | dot);
			}
		}
	}
}

static void zoomedLine(struct Reader* r, const struct Igs023Of* of, const struct Sprite* s, uint32_t mask, uint16_t* out, const struct Columns* c) {
	int const step = s->turnX ? -1 : 1;
	for (unsigned w = 0; w < s->words; w++, mask++) {
		for (unsigned solid = ~wordAt(of->masks, of->masksSize, mask) & 0xFFFF; solid; solid &= solid - 1) {
			unsigned const i = w * 16 + (unsigned) __builtin_ctz(solid), dot = nextDot(r, of);
			int at = c->to[i];
			for (unsigned n = 0; n < c->times[i]; n++, at += step) {
				if (at >= 0 && at < IGS023_WIDE) {
					out[at] = (uint16_t) (s->looks | dot);
				}
			}
		}
	}
}

static void passLine(struct Reader* r, const struct Igs023Of* of, const struct Sprite* s, uint32_t mask) {
	unsigned dots = 0;
	for (unsigned w = 0; w < s->words; w++) {
		dots += ones(~wordAt(of->masks, of->masksSize, mask + w) & 0xFFFF);
	}
	pass(r, dots);
}

static unsigned times(uint32_t zoom, bool grows, unsigned i) {
	return zoom >> (i & 31) & 1 ? (grows ? 2 : 0) : 1;
}

static void spriteDraw(const struct Sprite* s, const struct Igs023Of* of, bool used[IGS023_HIGH]) {
	bool const zoomed = s->zoomX || s->zoomY;
	uint32_t mask = s->from;
	struct Reader r = { (wordAt(of->masks, of->masksSize, mask + 1) << 16 | wordAt(of->masks, of->masksSize, mask)) >> 2, 0 };
	static struct Columns columns;
	mask += 2;
	if (zoomed) {
		int wide = 0;
		for (unsigned i = 0; i < s->words * 16; i++) {
			columns.times[i] = (uint8_t) times(s->zoomX, s->growX, i);
			columns.to[i] = (int16_t) wide;
			wide += columns.times[i];
		}
		for (unsigned i = 0; i < s->words * 16; i++) {
			columns.to[i] = (int16_t) (s->turnX ? s->x + wide - 1 - columns.to[i] : s->x + columns.to[i]);
		}
	}
	int high = 0;
	for (unsigned i = 0; i < s->lines; i++) {
		high += (int) (zoomed ? times(s->zoomY, s->growY, i) : 1);
	}
	int const step = s->turnY ? -1 : 1;
	int y = s->turnY ? s->y + high - 1 : s->y;
	for (unsigned l = 0; l < s->lines; l++, mask += s->words) {
		unsigned const n = zoomed ? times(s->zoomY, s->growY, l) : 1;
		if (step > 0 ? y >= IGS023_HIGH : y < 0) {
			return;  // (nothing of it is seen any more)
		}
		struct Reader const start = r;
		bool read = false;
		for (unsigned i = 0; i < n; i++, y += step) {
			if (y >= 0 && y < IGS023_HIGH) {
				r = start, read = true;
				used[y] = true;
				if (zoomed) {
					zoomedLine(&r, of, s, mask, layer[y], &columns);
				} else {
					plainLine(&r, of, s, mask, layer[y]);
				}
			}
		}
		if (!read) {
			passLine(&r, of, s, mask);
		}
	}
}

// What the table has for one of 16 sizes. When a sprite grows they count the other way; and MAME's authors saw some games need the last one as a 1.
static uint32_t sizeOf(const uint16_t* zoom, uint16_t word) {
	unsigned size = word >> 11 & 15;
	size = word & 0x8000 ? 16 - size : size;
	return size == 16 ? 0 : size == 15 ? 1 : (uint32_t) zoom[size * 2] << 16 | zoom[size * 2 + 1];
}

static void spritesDraw(const struct Igs023* v, const struct Igs023Of* of, bool used[IGS023_HIGH]) {
	for (unsigned i = 0; i < v->drawnCount; i++) {
		const uint16_t* const e = v->drawn + i * WORDS;
		struct Sprite s = { .x = ((e[0] & 0x7FF) ^ 0x400) - 0x400, .y = ((e[1] & 0x3FF) ^ 0x200) - 0x200, .words = e[4] >> 9 & 63, .lines = e[4] & 0x1FF };
		s.from = (e[2] & 0x7Fu) << 16 | e[3];
		s.looks = (uint16_t) ((e[2] & 0x1F00) >> 3 | (e[2] & 0x80 ? UNDER : 0));
		s.turnX = e[2] & 0x2000, s.turnY = e[2] & 0x4000;
		s.growX = e[0] & 0x8000, s.growY = e[1] & 0x8000;
		s.zoomX = sizeOf(v->drawnZoom, e[0]), s.zoomY = sizeOf(v->drawnZoom, e[1]);
		if (!(v->control & IGS023_NO_FRONT && !(s.looks & UNDER))) {
			spriteDraw(&s, of, used);
		}
	}
}

void igs023Blank(struct Igs023* v, const uint16_t* ram) {
	static const uint16_t kept[WORDS] = { 0xFFFF, 0xFBFF, 0x7FFF, 0xFFFF, 0xFFFF };
	if (!(v->control & IGS023_SPRITES)) {
		return;
	}
	v->drawnCount = 0;
	for (unsigned i = 0; i < IGS023_LIST; i++, ram += WORDS) {
		uint16_t* const e = v->sprites + i * 8;
		for (unsigned w = 0; w < WORDS; w++) {
			e[w] = ram[w] & kept[w];
		}
		if (!(e[4] & 0x7FFF)) {  // (the list's end)
			break;
		}
		memcpy(v->drawn + v->drawnCount++ * WORDS, e, WORDS * sizeof(e[0]));
	}
	memcpy(v->drawnZoom, v->zoom, sizeof(v->zoom));
}

// --- The two maps ---

static void backLine(const struct Igs023* v, const struct Igs023Of* of, unsigned y, uint16_t* out) {
	unsigned const line = (y + v->backY) & 0x1FF, tiles = of->tilesSize / BACK_BYTES;
	unsigned const across = (v->backX + v->rows[y]) & 0x7FF;
	const uint16_t* const row = v->back + (line >> 5) * 128;
	unsigned column = across >> 5;
	for (int x = -(int) (across & 31); x < IGS023_WIDE; x += BACK_TILE, column = (column + 1) & 63) {
		uint16_t const looks = row[column * 2 + 1];
		const uint8_t* p = of->tiles + row[column * 2] % tiles * BACK_BYTES + (looks & 0x80 ? 31 - (line & 31) : line & 31) * 20;
		unsigned const first = BACK_COLORS + ((looks & 0x3Eu) << 4);
		uint16_t dots[BACK_TILE];
		for (unsigned i = 0; i < BACK_TILE; i += 8, p += 5) {  // eight dots in five bytes, from the lowest bits on
			uint64_t const all = p[0] | (uint32_t) p[1] << 8 | (uint32_t) p[2] << 16 | (uint64_t) p[3] << 24 | (uint64_t) p[4] << 32;
			for (unsigned k = 0; k < 8; k++) {
				unsigned const dot = (unsigned) (all >> 5 * k) & 31;
				dots[looks & 0x40 ? 31 - i - k : i + k] = dot == BACK_CLEAR ? NONE : (uint16_t) (first + dot);
			}
		}
		unsigned const from = x < 0 ? (unsigned) -x : 0, to = x + BACK_TILE > IGS023_WIDE ? (unsigned) (IGS023_WIDE - x) : BACK_TILE;
		memcpy(out + x + (int) from, dots + from, (to - from) * sizeof(dots[0]));
	}
}

static void textLine(const struct Igs023* v, const struct Igs023Of* of, unsigned y, uint16_t* out) {
	unsigned const line = (y + v->textY) & 0xFF, tiles = of->tilesSize / 32;
	const uint16_t* const row = v->text + (line >> 3) * 128;
	unsigned column = v->textX >> 3 & 63;
	for (int x = -(int) (v->textX & 7); x < IGS023_WIDE; x += 8, column = (column + 1) & 63) {
		uint16_t const looks = row[column * 2 + 1];
		const uint8_t* const p = of->tiles + row[column * 2] % tiles * 32 + (looks & 0x80 ? 7 - (line & 7) : line & 7) * 4;
		uint32_t dots = p[0] | (uint32_t) p[1] << 8 | (uint32_t) p[2] << 16 | (uint32_t) p[3] << 24;
		if (dots == 0xFFFFFFFF) {
			continue;
		}
		unsigned const first = TEXT_COLORS + ((looks & 0x3Eu) << 3);
		for (int i = 0; i < 8; i++, dots >>= 4) {
			int const at = looks & 0x40 ? x + 7 - i : x + i;
			if ((dots & 15) != TEXT_CLEAR && at >= 0 && at < IGS023_WIDE) {
				out[at] = (uint16_t) (first + (dots & 15));
			}
		}
	}
}

void igs023Draw(const struct Igs023* v, const struct Igs023Of* of, uint32_t* picture) {
	static uint32_t colors[0xA00];
	bool used[IGS023_HIGH] = { false };
	for (unsigned i = 0; i < 0xA00; i++) {  // (red, green and blue, five bits each)
		uint32_t const c = v->colors[i], r = c >> 10 & 31, g = c >> 5 & 31, b = c & 31;
		colors[i] = (r << 3 | r >> 2) << 16 | (g << 3 | g >> 2) << 8 | (b << 3 | b >> 2);
	}
	memset(layer, 0xFF, sizeof(layer));
	spritesDraw(v, of, used);
	for (unsigned y = 0; y < IGS023_HIGH; y++) {
		uint16_t dots[IGS023_WIDE];
		if (v->control & IGS023_NO_BACK) {
			memset(dots, 0xFF, sizeof(dots));
		} else {
			backLine(v, of, y, dots);
		}
		for (unsigned x = 0; x < IGS023_WIDE; x++) {
			unsigned const s = used[y] ? layer[y][x] : NONE;
			bool const clear = dots[x] == NONE;
			dots[x] = s != NONE && (clear || !(s & UNDER)) ? s & 0x3FF : clear ? NOTHING : dots[x];
		}
		if (!(v->control & IGS023_NO_TEXT)) {
			textLine(v, of, y, dots);
		}
		for (unsigned x = 0; x < IGS023_WIDE; x++) {
			picture[y * IGS023_WIDE + x] = colors[dots[x]];
		}
	}
}

// --- Its registers ---

static uint16_t* registerAt(struct Igs023* v, unsigned address) {
	switch (address) {
	case 0x2000: return &v->backY;
	case 0x3000: return &v->backX;
	case 0x4000: return &v->scale;  // (how large the background is, which MAME doesn't follow either)
	case 0x5000: return &v->textY;
	case 0x6000: return &v->textX;
	case 0xE000: return &v->control;
	default: return address >= 0x1000 && address < 0x1040 ? &v->zoom[(address - 0x1000) / 2] : NULL;
	}
}

uint16_t igs023Read(const struct Igs023* v, unsigned address, unsigned line) {
	if (address == 0x7000) {
		return (uint16_t) line;
	}
	const uint16_t* const at = address < 0x2000 ? NULL : registerAt((struct Igs023*) v, address);
	return at ? *at : 0;
}

void igs023Write(struct Igs023* v, unsigned address, uint16_t data, uint16_t mask) {
	uint16_t* const at = registerAt(v, address);
	if (at) {
		*at = (uint16_t) ((*at & ~mask) | (data & mask));
	}
}

void igs023Loaded(struct Igs023* v) {
	v->drawnCount = v->drawnCount > IGS023_LIST ? 0 : v->drawnCount;
}
