/* Copyright (c) Luca Elia, David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's fuuki/fuukitmap.cpp and fuuki/fuukispr.cpp (BSD-3-Clause). */

#include "fuukivideo.h"
#include "../simd.h"

#include <string.h>

enum {
	WIDTH = FUUKI_WIDTH, HEIGHT = FUUKI_HEIGHT, MARGIN = 16, COLUMNS = 64, ROWS = 32,
	DOWN = 0x1F3, TURNED_DOWN = 0x103, RIGHT = 0x3F6,
	LINE = 0x1C / 2, FLAGS = 0x1E / 2,     // registers: the line that asks for an interrupt; bit 0 turns the picture over, bit 6 takes the third map's other picture
	BACK_COLOR = 0x1FFF, SPRITE_COLORS = 0x800, TAKEN = 31,
	DOTS_LINE = 512, REAL_DOTS_LINE = 450, // (28.432 MHz / 4 at the 15.81 kHz that were measured)
};

static uint16_t dots[HEIGHT][MARGIN + WIDTH + MARGIN];  // the picture that is being made, as color numbers
static uint8_t over[HEIGHT][MARGIN + WIDTH + MARGIN];   // which maps have a dot there: 1 the one at the back, 2 the middle one, 4 the one in front
static int drawn;                                       // how many of its lines there are

bool fuukiLoad(struct FuukiWiring* w) {
	static const char* const tags[3][2] = { { "tiles_l0", "tiles_l0" }, { "tiles_l1", "tiles_l1" }, { "tiles_l2", "tiles_bg" } };
	const struct ArcMemory* const sprites = arcMemory("fuukispr");
	for (unsigned n = 0; n < 3; n++) {
		const struct ArcMemory* const m = arcMemory(tags[n][0]) ? arcMemory(tags[n][0]) : arcMemory(tags[n][1]);
		bool const deep = n == 1 || (n == 0 && w->deep);
		uint32_t const size = n == 2 ? 32 : deep ? 256 : 128;
		if (!m || m->size < size) {
			return false;
		}
		w->tiles[n] = m->data, w->count[n] = (uint32_t) (m->size / size);
		for (uint32_t i = 0; deep && i + 4 <= m->size; i += 4) {  // four dots' upper halves, then their lower ones
			uint8_t* const d = m->data + i;
			uint8_t const four[4] = { d[0], d[1], d[2], d[3] };
			d[0] = (uint8_t) ((four[0] & 0xF0) | four[2] >> 4), d[1] = (uint8_t) (four[0] << 4 | (four[2] & 15));
			d[2] = (uint8_t) ((four[1] & 0xF0) | four[3] >> 4), d[3] = (uint8_t) (four[1] << 4 | (four[3] & 15));
		}
	}
	if (!sprites || sprites->size < 128) {
		return false;
	}
	w->sprites = sprites->data, w->spriteCount = (uint32_t) (sprites->size / 128);
	return true;
}

// --- The maps ---

static inline void eightPut(uint16_t* to, uint8_t* mark, int place, Dots seen, Dots dots, uint8_t code) {
	dotsStore(to + place, dotsPick(seen, dots, dotsLoad(to + place)));
	dotsMark(mark + place, seen & code);
}

static void mapLine(const struct FuukiVideo* v, const struct FuukiWiring* w, unsigned n, int line, uint8_t code) {
	bool const turned = v->regs[FLAGS] & 1, deep = n == 1 || (n == 0 && w->deep);
	unsigned const shift = n == 2 ? 3 : 4, side = 1u << shift, last = side - 1;
	const uint16_t* const map = v->map[n == 2 ? 2u + (v->regs[FLAGS] >> 6 & 1u) : n];
	unsigned x = v->regs[2 * n + 1], y = v->regs[2 * n] + (unsigned) (turned ? HEIGHT - 1 - line : line);
	if (n == 2) {
		x += w->textRight;
	} else {
		x += v->regs[7] - (turned ? w->turnedRight : (unsigned) RIGHT), y += v->regs[6] - (unsigned) (turned ? TURNED_DOWN : DOWN);
	}
	const uint16_t* const row = map + (y >> shift & (ROWS - 1)) * COLUMNS * 2;
	uint16_t* const to = dots[line] + MARGIN;
	uint8_t* const mark = over[line] + MARGIN;
	for (int at = -(int) (x & last); at < WIDTH; at += (int) side, x += side) {
		const uint16_t* const cell = row + (x >> shift & (COLUMNS - 1)) * 2;
		uint32_t const tile = cell[0] < w->count[n] ? cell[0] : cell[0] % w->count[n];
		unsigned const turnX = cell[1] & 0x40 ? last : 0, down = (y & last) ^ (cell[1] & 0x80 ? last : 0);
		int const place = turned ? WIDTH - 1 - at : at;
		if (deep) {
			const uint8_t* const from = w->tiles[n] + (tile * side + down) * side;
			unsigned const color = n * 0x400u + (w->deep ? (cell[1] >> 4 & 3) * 256u : (cell[1] & 0x3F) * 16u);
			for (unsigned i = 0; i < side; i += 8) {
				uint64_t eight;
				memcpy(&eight, from + ((i ^ turnX) & ~7u), sizeof(eight));
				if (eight != UINT64_MAX) {
					Dots const pens = dotsBytes(!turnX == turned ? __builtin_bswap64(eight) : eight);
					eightPut(to, mark, turned ? place - (int) i - 7 : place + (int) i, (Dots) (pens != 255), pens + (uint16_t) color, code);
				}
			}
		} else {
			const uint8_t* const from = w->tiles[n] + (tile * side + down) * (side / 2);
			unsigned const color = (n == 2 ? 0xC00u : 0) + (cell[1] & 0x3F) * 16u;
			for (unsigned i = 0; i < side; i += 8) {
				uint32_t const eight = dotsInOrder(from + ((i ^ turnX) & ~7u) / 2);
				if (eight != UINT32_MAX) {
					Dots const pens = dotsOf(eight, !turnX == turned);
					eightPut(to, mark, turned ? place - (int) i - 7 : place + (int) i, (Dots) (pens != 15), pens + (uint16_t) color, code);
				}
			}
		}
	}
}

// Every line before this one that isn't there yet
static void linesTo(const struct FuukiVideo* v, const struct FuukiWiring* w, int end) {
	static const uint8_t orders[6][3] = { { 2, 1, 0 }, { 1, 2, 0 }, { 2, 0, 1 }, { 0, 2, 1 }, { 1, 0, 2 }, { 0, 1, 2 } };  // from the back to the front
	const uint8_t* const order = orders[(v->order & 15) < 6 ? v->order & 15 : 0];
	for (; drawn < end && drawn < HEIGHT; drawn++) {
		for (unsigned i = 0; i < MARGIN + WIDTH + MARGIN; i++) {
			dots[drawn][i] = BACK_COLOR;
		}
		memset(over[drawn], 0, sizeof(over[drawn]));
		for (unsigned i = 0; i < 3; i++) {
			mapLine(v, w, order[i], drawn, (uint8_t) (1u << i));
		}
	}
}

// --- The sprites ---

struct Stretch {          // where the dots of a sprite's column or row of tiles come to lie
	int from, count;
	uint8_t source[17];
};

// shrink: by how many half dots a tile gets smaller. MAME draws each tile by itself, a dot or two too large, under those that were drawn before it.
static void stretch(struct Stretch* s, int from, unsigned tiles, unsigned shrink, bool shrunk, bool turned) {
	unsigned const eighths = 128 - 4 * shrink;  // to a tile
	for (unsigned n = 0; n < tiles; n++, s++) {
		int const first = (int) (n * eighths / 8);
		s->from = from + first;
		s->count = !shrunk ? 16 : arcMameLike ? (int) ((0x2000 * (eighths + 8) + 0x8000) >> 16) : (int) ((n + 1) * eighths / 8) - first;
		unsigned const step = 0x100000u / (unsigned) s->count;
		for (int i = 0; i < s->count; i++) {
			unsigned const back = (unsigned) (s->count - 1 - i);
			if (arcMameLike || !shrunk) {
				s->source[i] = (uint8_t) ((turned ? back : (unsigned) i) * step >> 16);
			} else {
				unsigned const whole = (unsigned) (first + i) * 128 / eighths, place = whole - 16 * n < 16 ? whole - 16 * n : 15;
				s->source[i] = (uint8_t) (turned ? 15 - place : place);
			}
		}
	}
}

static void sprite(const struct FuukiVideo* v, const struct FuukiWiring* w, const uint16_t* s, uint16_t banks) {
	static const uint32_t hidden[4] = { 0, 0xF0, 0xFC, 0xFE };
	bool const turned = v->regs[FLAGS] & 1, turnX = !(s[0] & 0x800) == turned, turnY = !(s[1] & 0x800) == turned;
	unsigned const columns = (s[0] >> 12) + 1u, rows = (s[1] >> 12) + 1u, shrinkX = s[2] >> 12, shrinkY = s[2] >> 8 & 15;
	unsigned const color = SPRITE_COLORS + (s[2] & 0x3F) * 16u;
	uint32_t const behind = hidden[s[2] >> 6 & 3] | 1u << TAKEN;
	uint16_t const hides = (uint16_t) (8 >> (s[2] >> 6 & 3));  // the same: the marks from this one on
	bool const plain = !shrinkX && !shrinkY;
	int x = (int) (s[0] & 0x1FF) - (int) (s[0] & 0x200), y = (int) (s[1] & 0x1FF) - (int) (s[1] & 0x200);
	struct Stretch across[16], down[16];
	if (turned) {
		x = WIDTH - x - (int) columns * 16, y = HEIGHT - y - (int) rows * 16;
	}
	stretch(across, x, columns, shrinkX, shrinkX | shrinkY, turnX);
	stretch(down, y, rows, shrinkY, shrinkX | shrinkY, turnY);
	uint32_t code = s[3];
	for (unsigned row = 0; row < rows; row++) {
		const struct Stretch* const b = &down[turnY ? rows - 1 - row : row];
		for (unsigned column = 0; column < columns; column++, code++) {
			const struct Stretch* const a = &across[turnX ? columns - 1 - column : column];
			if (b->from >= HEIGHT || b->from + b->count <= 0 || a->from >= WIDTH || a->from + a->count <= 0) {
				continue;
			}
			const uint8_t* const tile = w->sprites + (size_t) (((code & 0x3FFF) | (uint32_t) (banks >> (code >> 14 & 3) * 4 & 15) << 14) % w->spriteCount) * 128;
			for (int i = 0; i < b->count; i++) {
				int const line = b->from + i;
				if (line < 0 || line >= HEIGHT) {
					continue;
				}
				const uint8_t* const from = tile + b->source[i] * 8;
				uint16_t* const to = dots[line] + MARGIN + a->from;
				uint8_t* const mark = over[line] + MARGIN + a->from;
				if (plain) {                       // in its own size: eight dots at once
					for (int j = 0; j < 16; j += 8) {
						uint32_t const eight = dotsInOrder(from + (turnX ? 8 - j : j) / 2);
						if (eight != UINT32_MAX) {
							Dots const pens = dotsOf(eight, turnX), seen = (Dots) (pens != 15), there = dotsWide(mark + j);
							dotsStore(to + j, dotsPick(seen & (Dots) (there < hides), pens + (uint16_t) color, dotsLoad(to + j)));
							dotsMark(mark + j, seen & TAKEN);
						}
					}
					continue;
				}
				for (int j = 0; j < a->count; j++) {
					unsigned const dot = a->source[j], pen = from[dot >> 1] >> (dot & 1 ? 0 : 4) & 15;
					if (pen != 15) {  // (a dot behind a map keeps the sprites that come after it out too)
						to[j] = behind >> mark[j] & 1 ? to[j] : (uint16_t) (color + pen);
						mark[j] = TAKEN;
					}
				}
			}
		}
	}
}

void fuukiShow(struct FuukiVideo* v, const struct FuukiWiring* w, const uint16_t* sprites, uint16_t banks) {
	static uint32_t colors[FUUKI_COLORS];
	linesTo(v, w, HEIGHT);
	for (const uint16_t* s = sprites + FUUKI_SPRITES; s != sprites;) {  // the last lies above the others
		s -= 4;
		if (!(s[0] & 0x400)) {
			sprite(v, w, s, banks);
		}
	}
	for (unsigned i = 0; i < FUUKI_COLORS; i++) {
		unsigned const c = v->colors[i], red = c >> 10 & 31, green = c >> 5 & 31, blue = c & 31;
		colors[i] = (uint32_t) (red << 3 | red >> 2) << 16 | (green << 3 | green >> 2) << 8 | (blue << 3 | blue >> 2);
	}
	for (unsigned y = 0; y < HEIGHT; y++) {
		uint32_t* const to = arcPicture + y * WIDTH;
		for (unsigned x = 0; x < WIDTH; x++) {
			to[x] = colors[dots[y][MARGIN + x]];
		}
	}
	drawn = 0;
	v->line -= FUUKI_TICKS;
}

// --- The registers and the interrupts ---

// When the end of a line's dots comes, from the blank's start
static int32_t lineEnd(const struct FuukiWiring* w, unsigned line) {
	int32_t const dots = arcMameLike ? w->narrow ? WIDTH : DOTS_LINE : REAL_DOTS_LINE;
	return (int32_t) ((line + FUUKI_BLANK) % FUUKI_LINES) * FUUKI_TICKS_LINE + WIDTH * FUUKI_TICKS_LINE / dots;
}

void fuukiPower(struct FuukiVideo* v, const struct FuukiWiring* w) {
	memset(v, 0, sizeof(*v));
	v->line = lineEnd(w, 0);
	drawn = 0;
}

unsigned fuukiLevel(const struct FuukiVideo* v) {
	return v->asked >> FUUKI_LINE_LEVEL & 1 ? FUUKI_LINE_LEVEL : v->asked >> FUUKI_BLANK_LEVEL & 1 ? FUUKI_BLANK_LEVEL :
		v->asked >> FUUKI_WITHIN_LEVEL & 1 ? FUUKI_WITHIN_LEVEL : 0;
}

void fuukiLine(struct FuukiVideo* v, const struct FuukiWiring* w) {
	if (arcMameLike) {  // (the only moment at which MAME looks at the registers before the picture's end)
		linesTo(v, w, v->line / FUUKI_TICKS_LINE - FUUKI_BLANK + 1);
	}
	v->line += FUUKI_TICKS;
	v->asked |= 1u << FUUKI_LINE_LEVEL;
}

uint16_t fuukiRead(const struct FuukiVideo* v, uint32_t at) {
	uint32_t const part = at >> 16 & 3;
	return part == 0 && (at & 0xFFFF) < 0x20 ? v->regs[at >> 1 & 15] : part == 1 && (at & 0xFFFF) < 4 ? v->turn[at >> 1 & 1] : part == 2 && !(at & 0xFFFE) ? v->order : 0;
}

bool fuukiWrite(struct FuukiVideo* v, const struct FuukiWiring* w, uint32_t at, uint16_t data, uint16_t mask, uint64_t now) {
	uint32_t const part = at >> 16 & 3, place = at & 0xFFFE;
	uint16_t* const to = part == 0 && place < 0x20 ? &v->regs[place / 2] : part == 1 && place < 4 ? &v->turn[place / 2] : part == 2 && !place ? &v->order : NULL;
	if (!to) {
		return false;
	}
	data = (uint16_t) ((*to & ~mask) | (data & mask));
	if (data == *to) {
		return false;
	}
	if (!arcMameLike && to != &v->regs[LINE]) {
		linesTo(v, w, (int) (now / FUUKI_TICKS_LINE) - FUUKI_BLANK + 1);  // (a line is made with what the registers held at its start)
	}
	*to = data;
	if (to == &v->regs[LINE]) {
		int32_t const end = lineEnd(w, data);
		v->line = end > (int64_t) now ? end : end + FUUKI_TICKS;
		return true;
	}
	return false;
}

void fuukiLoaded(struct FuukiVideo* v) {
	v->line = v->line < 0 ? 0 : v->line < 2 * FUUKI_TICKS ? v->line : 2 * FUUKI_TICKS - 1;
	v->asked &= 1u << FUUKI_LINE_LEVEL | 1u << FUUKI_BLANK_LEVEL | 1u << FUUKI_WITHIN_LEVEL;
	drawn = 0;
}
