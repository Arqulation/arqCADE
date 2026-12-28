/* Copyright (c) Luca Elia, David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's devices/video/x1_020_dx_101.cpp (BSD-3-Clause). */

#include "x1020.h"

#include "simd.h"
#include "board.h"

#include <string.h>

enum { TILE = 8, TILE_BYTES = 64, LINES = 512, ONE = 0x10000 };
enum { LIST_AT = 0x3000 / 2, ENTRY = 4, GROUP_MOST = 256, WHOLE = 0x07FFFFFF, SIGN = 0x04000000 };
// Registers
enum { ACROSS = 0x10 / 2, ZOOM_ACROSS = 0x14 / 2, DOWN = 0x18 / 2, ZOOM_DOWN = 0x1C / 2, COPIES_TOO = 0x24 / 2, COPIES = 0x26 / 2, DARK = 0x30 / 2 };
// A group's first word
enum { LAST = 0x8000, FIXED = 0x4000, SOLID = 0x2000, ONE_SIZE = 0x1000, SHADES = 0x0800 };
// Its last one; the second isn't the chip's, but marks a group here that has nothing to draw
enum { WINDOWS = 0x8000, NOTHING = 0x4000 };
enum { FIXED_ACROSS = -0x80, FIXED_DOWN = -0x90, FIXED_COLOR = 0x7FF0 };
enum { SPANS = 2048, SPAN_ZERO = SPANS / 2, PLACES = 0x7FF };  // (a place in what is drawn has eleven bits)

struct Span {
	int16_t from, to;              // the screen's dots, up to but not with `to`, that show a column of what is drawn
};
struct Frame {                     // how what is drawn lies on the screen
	int16_t line[LINES];           // which line of it each of the screen's shows
	struct Span spans[SPANS];
	int32_t across, zoom;          // for 1:1 and for what MAME does
	int first, last;               // columns that can be seen
	bool plain;                    // 1:1
};
struct Look {                      // of a group's dots
	uint16_t keep, color;
	uint8_t mask, down, up, solid;
};
static struct Frame moved, still;  // for groups that go with the registers, and for those that don't

void x1020Load(struct X1020Rom* rom, uint8_t* data, size_t size) {
	rom->dots = data;
	rom->count = (uint32_t) (size / TILE_BYTES);
	for (size_t at = 0; at + TILE <= size; at += TILE) {
		uint8_t dots[TILE] = { 0 };
		for (unsigned plane = 0; plane < TILE; plane++) {
			for (unsigned x = 0; x < TILE; x++) {
				dots[x] |= (uint8_t) ((data[at + plane] >> (7 - x) & 1) << plane);
			}
		}
		memcpy(data + at, dots, TILE);
	}
}

void x1020Power(struct X1020* x) {
	memset(x, 0, sizeof(*x));
}

// --- The list ---

// The chip makes a list of its own from the program's, and puts the sprites of all groups one after another at the beginning of the RAM. That it does so
// is MAME's guess: a program that moves sprites in the middle of the picture writes to that place.
static void copy(struct X1020* x) {
	unsigned made = 0;
	for (unsigned i = 0; i < X1020_LIST / 2; i += ENTRY) {
		uint16_t* const to = &x->list[i];
		memcpy(to, &x->ram[LIST_AT + i], ENTRY * sizeof(*to));
		unsigned const from = (to[3] & 0x7FFF) * ENTRY, count = (to[0] & 0xFF) + 1u;
		to[3] = (uint16_t) ((to[3] & WINDOWS) | made / ENTRY);
		if (to[0] & LAST && !from && !(x->ram[LIST_AT + i + 3] & WINDOWS)) {
			to[3] |= NOTHING;  // (a last group that points to the beginning is no group)
		}
		for (unsigned j = 0; j < count && made < LIST_AT; j++, made += ENTRY) {
			for (unsigned k = 0; k < ENTRY; k++) {
				x->ram[made + k] = x->ram[(from + j * ENTRY + k) % (X1020_RAM / 2)];
			}
		}
		if (to[0] & LAST) {
			break;
		}
	}
}

void x1020Write(struct X1020* x, unsigned reg, uint16_t data, uint16_t mask) {
	reg %= X1020_REGS;
	x->regs[reg] = (uint16_t) ((x->regs[reg] & ~mask) | (data & mask));
	if ((reg == COPIES || reg == COPIES_TOO) && data) {
		copy(x);
	}
}

// --- Dots ---

static inline void dot(uint16_t* to, unsigned pen, const struct Look* l) {
	pen = (pen & l->mask) >> l->down;
	if (pen | l->solid) {
		*to = (uint16_t) (((*to & l->keep) + (pen << l->up) + l->color) & (X1020_COLORS - 1));
	}
}

// A line of a tile. x: its first dot's place in what is drawn; only the dots from `from` up to `to` are, by their place too
static void plainLine(uint16_t* line, const uint8_t* dots, int x, bool turned, const struct Frame* f, const struct Look* l, int from, int to, int width) {
	int const at = x - f->across;
	from = from - f->across < 0 ? f->across : from, to = to - f->across > width ? width + f->across : to;
	if (x >= from && x + TILE <= to) {
		_Static_assert(TILE == 8, "a tile's line is eight dots");
		Dots const pens = (dotsTurned(dots, turned) & l->mask) >> l->down;
		uint64_t any[2];
		memcpy(any, &pens, sizeof(any));
		if (l->solid || any[0] | any[1]) {
			Dots const old = dotsLoad(line + at), now = ((old & l->keep) + (pens << l->up) + l->color) & (uint16_t) (X1020_COLORS - 1);
			dotsStore(line + at, l->solid ? now : dotsPick((Dots) (pens != 0), now, old));
		}
		return;
	}
	for (int i = from > x ? from - x : 0; i < TILE && x + i < to; i++) {
		dot(&line[at + i], dots[turned ? TILE - 1 - i : i], l);
	}
}

static void zoomedLine(uint16_t* line, const uint8_t* dots, int x, bool turned, const struct Frame* f, const struct Look* l, int from, int to) {
	for (int i = 0; i < TILE; i++) {
		int const column = x + i;
		if (column >= from && column < to && column >= -SPAN_ZERO && column < SPAN_ZERO) {
			struct Span const s = f->spans[column + SPAN_ZERO];
			for (int at = s.from; at < s.to; at++) {
				dot(&line[at], dots[turned ? TILE - 1 - i : i], l);
			}
		}
	}
}

// MAME puts each tile's edge at a rounded place and counts from there; a tile that is made smaller is gone through from its first dot to its last
static void mameLine(uint16_t* line, const uint8_t* dots, int x, bool turned, const struct Frame* f, const struct Look* l, int width) {
	uint32_t const zoom = (uint32_t) f->zoom, start = (uint32_t) (x - f->across) * zoom;
	int32_t const most = width * ONE;
	if (zoom < ONE) {
		for (unsigned i = 0; i < TILE; i++) {
			int32_t const at = (int32_t) (start + (turned ? TILE - 1 - i : i) * zoom);
			if (at >= 0 && at < most) {
				dot(&line[at >> 16], dots[i], l);
			}
		}
	} else {
		int32_t const end = (int32_t) (start + TILE * zoom);
		uint32_t counted = 0;
		unsigned i = 0;
		for (int32_t at = (int32_t) start; at < end && i < TILE; at += ONE) {
			if (at >= 0 && at < most) {
				dot(&line[at >> 16], dots[turned ? TILE - 1 - i : i], l);
			}
			counted += ONE;
			if (counted >= zoom) {
				counted -= zoom;
				i++;
			}
		}
	}
}

static inline void tileLine(uint16_t* line, const uint8_t* dots, int x, bool turned, const struct Frame* f, const struct Look* l, int from, int to, int width) {
	if (f->plain) {
		plainLine(line, dots, x, turned, f, l, from, to, width);
	} else if (arcMameLike) {
		mameLine(line, dots, x, turned, f, l, width);
	} else {
		zoomedLine(line, dots, x, turned, f, l, from, to);
	}
}

// --- Sprites ---

static inline int signed10(int n) {
	return (n & 0x1FF) - (n & 0x200);
}

static inline const uint8_t* tileOf(const struct X1020Rom* rom, uint32_t code) {
	return rom->dots + (size_t) (code < rom->count ? code : code % rom->count) * TILE_BYTES;
}

struct Group {
	const struct X1020Rom* rom;
	const uint16_t* ram;
	const struct Frame* frame;
	struct Look look;
	int x, y;                      // where it lies
	uint16_t sizes[2];             // for all of its sprites, across and down
	bool oneSize, fixed;
	int from, to, width;           // of the picture
	uint16_t (*picture)[X1020_WIDTH];
};

static void tilesDraw(struct Group* g, const uint16_t* s) {
	unsigned const across = 1u << ((g->oneSize ? g->sizes[0] : s[0]) >> 10 & 3), down = 1u << ((g->oneSize ? g->sizes[1] : s[1]) >> 10 & 3);
	int const x = signed10(s[0] + g->x) + (g->fixed ? FIXED_ACROSS : 0);
	int const y = signed10((s[1] & 0xFF) - (s[1] & 0x100) + g->y + (g->fixed ? FIXED_DOWN : 0));
	bool const turned = s[2] & 0x10, over = s[2] & 8;
	uint32_t const first = (s[3] | (s[2] & 7u) << 16) & ~(across * down - 1);
	if (x > g->frame->last || x + (int) across * TILE <= g->frame->first) {
		return;
	}
	g->look.color = g->look.keep ? 0 : g->fixed ? FIXED_COLOR : (uint16_t) ((s[2] & 0xFFE0) >> 1);
	for (int line = g->from; line < g->to; line++) {
		unsigned const in = (unsigned) (g->frame->line[line] - y) & PLACES;
		if (in < down * TILE) {
			unsigned const row = over ? down * TILE - 1 - in : in;
			for (unsigned i = 0; i < across; i++) {
				unsigned const which = turned ? across - 1 - i : i;
				const uint8_t* const dots = tileOf(g->rom, first + row / TILE * across + which) + row % TILE * TILE;
				tileLine(g->picture[line], dots, x + (int) i * TILE, turned, g->frame, &g->look, x, x + (int) across * TILE, g->width);
			}
		}
	}
}

// Whether a line goes through a window. MAME takes one that ends above the picture for one that goes to its bottom
static bool crosses(int line, int first, unsigned height) {
	if (!arcMameLike) {
		return ((unsigned) (line - first) & PLACES) < height;
	}
	int last = first + (int) height - 1;
	last -= last & 0x200 ? 0x400 : 0;
	return last >= first ? line >= first && line <= last : line >= first || line <= last;
}

static void windowDraw(struct Group* g, const uint16_t* s) {
	enum { SQUARE = 16, LARGE = 0x8000, MAP_WIDTH = 64, MAP_WORDS = 0x1000 };
	int const down = g->fixed ? FIXED_DOWN : 0;
	unsigned const width = (unsigned) (g->oneSize ? g->sizes[0] : s[0]) >> 10, height = ((unsigned) (g->oneSize ? g->sizes[1] : s[1]) >> 10) + 1;
	int const placed = (s[0] & 0x3FF) + (g->fixed ? FIXED_ACROSS : 0) + g->x, left = signed10(placed), right = left + (int) width * SQUARE;
	int const top = signed10(signed10((s[1] & 0x3FF) + down) + g->y), scrolled = (s[3] & 0x1FF) + down;
	int const origin = placed + (s[2] & 0x3FF) + SQUARE;       // the place of the map's first dot
	bool const large = s[2] & LARGE;
	const uint16_t* const map = g->ram + (size_t) (s[2] >> 10 & 31) * MAP_WORDS;
	int const wide = arcMameLike ? TILE : 0;                   // (MAME draws the tiles at the edges whole)
	int from = left - wide > g->frame->first - TILE ? left - wide : g->frame->first - TILE;
	int const to = right - 1 < g->frame->last ? right - 1 : g->frame->last;
	from += arcMameLike ? (origin - from) & 7 : -((from - origin) & 7);
	if (!width || (arcMameLike && (left >= g->width || right <= 0))) {  // (MAME forgets here that the whole may be moved)
		return;
	}
	for (int line = g->from; line < g->to; line++) {
		int const at = g->frame->line[line];
		if (!crosses(at, top, height * SQUARE)) {
			continue;
		}
		unsigned const y = (unsigned) (at - scrolled) & 0x1FF, row = y >> (large ? 4 : 3) & 31;
		const uint16_t* const tiles = map + (row ^ 31) * MAP_WIDTH * 2;  // (the map's lines count upwards)
		for (int x = from; x <= to; x += TILE) {
			unsigned const in = (unsigned) (x - origin) & 0x3FF;
			const uint16_t* const t = &tiles[2 * (in >> (large ? 4 : 3) & (MAP_WIDTH - 1))];
			bool const turned = t[0] & 0x10, over = t[0] & 8;
			uint32_t code = t[1] | (t[0] & 7u) << 16;
			if (large) {
				code = (code & ~3u) | ((in >> 3 & 1) ^ turned) | ((y >> 3 & 1) ^ over) << 1;
			}
			g->look.color = g->look.keep ? 0 : (uint16_t) ((t[0] & 0xFFE0) >> 1);
			tileLine(g->picture[line], tileOf(g->rom, code) + (over ? 7 - y % TILE : y % TILE) * TILE, x, turned, g->frame, &g->look,
				arcMameLike ? x : left, arcMameLike ? x + TILE : right, g->width);
		}
	}
}

// --- The picture ---

static int32_t pair(const uint16_t* r) {
	int32_t const n = (int32_t) (((uint32_t) r[1] << 16 | r[0]) & WHOLE);
	return n & SIGN ? n - WHOLE - 1 : n;
}

static void frameMake(struct Frame* f, int32_t across, int32_t zoomAcross, int32_t down, int32_t zoomDown, int from, int to, int width) {
	f->plain = zoomAcross == ONE;
	f->across = across >> 16;
	f->zoom = (int32_t) (0x100000000 / (zoomAcross < 0 ? -(int64_t) zoomAcross : zoomAcross));
	f->first = f->across, f->last = f->across + width - 1;
	for (int y = from; y < to; y++) {
		// (What is drawn has its lines counted from below. MAME leaves out the picture that is turned over.)
		int64_t const line = arcMameLike && zoomDown >= 0 ? (int64_t) y << 16 : WHOLE - (((int64_t) down + (int64_t) y * zoomDown) & WHOLE);
		int const at = (int) (line >> 16 & PLACES);
		f->line[y] = (int16_t) (at & 0x400 ? at - 0x800 : at);
	}
	if (f->plain) {
		return;
	}
	f->first = arcMameLike ? -X1020_WIDTH : SPAN_ZERO, f->last = arcMameLike ? 2 * X1020_WIDTH : -SPAN_ZERO;
	memset(f->spans, 0, sizeof(f->spans));
	for (int x = 0; x < width && !arcMameLike; x++) {
		int const at = (int) (((int64_t) across + (int64_t) x * zoomAcross) >> 16 & PLACES), column = at & 0x400 ? at - 0x800 : at;
		struct Span* const s = &f->spans[column + SPAN_ZERO];
		s->from = s->to == x && x ? s->from : (int16_t) x;
		s->to = (int16_t) (x + 1);
		f->first = column < f->first ? column : f->first, f->last = column > f->last ? column : f->last;
	}
}

// Which bits of a dot count, and how many of the color's upper ones they take the place of where they shade
static struct Look lookOf(uint16_t group) {
	static const struct {
		uint8_t mask, down, shades;
	} kinds[8] = { { 0xFF, 0, 4 }, { 0x30, 4, 2 }, { 0x07, 0, 3 }, { 0xFF, 0, 0 }, { 0x0F, 0, 3 }, { 0xF0, 4, 4 }, { 0x3F, 0, 5 }, { 0xFF, 0, 8 } };
	unsigned const kind = group >> 8 & 7, shades = group & SHADES && !(group & FIXED) ? kinds[kind].shades : 0;
	return (struct Look) { .mask = kinds[kind].mask, .down = kinds[kind].down, .solid = group & SOLID ? 1 : 0, .up = (uint8_t) (shades ? 15 - shades : 0),
		.keep = (uint16_t) (shades ? (1u << (15 - shades)) - 1 : 0) };
}

void x1020Draw(const struct X1020* x, const struct X1020Rom* rom, int from, int to, int width, uint16_t picture[][X1020_WIDTH]) {
	int32_t const zoomAcross = pair(&x->regs[ZOOM_ACROSS]);
	for (int y = from; y < to; y++) {
		memset(picture[y], 0, (size_t) width * sizeof(picture[y][0]));
	}
	if (x->regs[DARK] & 1 || !zoomAcross || from >= to || to > LINES) {
		return;
	}
	frameMake(&moved, pair(&x->regs[ACROSS]), zoomAcross, pair(&x->regs[DOWN]), pair(&x->regs[ZOOM_DOWN]), from, to, width);
	frameMake(&still, 0, ONE, -1, -ONE, from, to, width);
	for (unsigned i = 0; i < X1020_LIST / 2; i += ENTRY) {
		const uint16_t* const entry = &x->list[i];
		unsigned const first = entry[3] & 0x7FFF;
		bool const fixed = entry[0] & FIXED;
		struct Group g = { .rom = rom, .ram = x->ram, .frame = fixed ? &still : &moved, .look = lookOf(entry[0]), .x = entry[1] & 0x3FF,
			.y = signed10(entry[2]), .sizes = { entry[1], entry[2] }, .oneSize = entry[0] & ONE_SIZE, .fixed = fixed, .from = from, .to = to,
			.width = width, .picture = picture };
		for (unsigned n = 0; first < LIST_AT / ENTRY && n <= (entry[0] & 0xFFu); n++) {
			const uint16_t* const s = &x->ram[(first + n) * ENTRY];
			if (entry[3] & WINDOWS) {
				windowDraw(&g, s);
			} else {
				tilesDraw(&g, s);
			}
		}
		if (entry[0] & LAST) {
			break;
		}
	}
}
