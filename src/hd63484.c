/* Copyright (c) Angelo Salese, Sandro Ronco
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * After MAME's devices/video/hd63484.cpp (BSD-3-Clause). */

#include "hd63484.h"
#include "board.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

enum {  // of its state
	FAILED = 0x80, ENDED = 0x20, ANSWERS_FULL = 0x08, ANSWERS = 0x04, TAKES = 0x03,
	EVERY_ADDRESS = 0xFFFFF,
};
static const double TURN = 6.283185307179586;

static struct Hd63484* p;
static const struct Hd63484Memory* m;
static unsigned bits, across;   // of a dot; and the dots in a word

static uint16_t get(uint32_t at) {
	return at < m->count ? m->words[at] : 0;
}

static void put(uint32_t at, uint16_t data) {
	if (at < m->count) {
		m->words[at] = data;
	}
}

static unsigned reg(const struct Hd63484* c, unsigned n) {
	return (unsigned) (c->registers[n] << 8 | c->registers[n + 1]);
}

static unsigned pitch(const struct Hd63484* c, unsigned part) {
	return reg(c, 0xC2 + 8 * part) & 0xFFF;
}

static unsigned bitsOf(const struct Hd63484* c) {
	unsigned const mode = c->registers[2] & 7;
	return mode <= 4 ? 1u << mode : 1;
}

// --- Dots ---

static uint32_t place(int16_t x, int16_t y, unsigned* shift) {
	int const at = (int16_t) (x + (p->originDot >> (p->registers[2] & 7)));
	int const word = at >= 0 ? at / (int) across : -((-at + (int) across - 1) / (int) across);
	*shift = (unsigned) (at - word * (int) across) * bits;
	return p->origin + (uint32_t) word - (uint32_t) (y * (int) pitch(p, p->originPart));
}

static uint16_t dotGet(int16_t x, int16_t y) {
	unsigned shift;
	uint32_t const at = place(x, y, &shift);
	return (uint16_t) (get(at) >> shift & ((1u << bits) - 1));
}

static void dotSet(int16_t x, int16_t y, uint16_t color) {
	unsigned shift;
	uint32_t const at = place(x, y, &shift);
	unsigned const one = (1u << bits) - 1, old = get(at), was = old >> shift & one, c = color & one;
	unsigned now = was;
	switch (p->command & 7) {
	case 0: now = c; break;
	case 1: now = was | c; break;
	case 2: now = was & c; break;
	case 3: now = was ^ c; break;
	case 4: now = was == (p->compare >> shift & one) ? c : was; break;
	case 5: now = was != (p->compare >> shift & one) ? c : was; break;
	case 6: now = was < (p->colors[0] >> shift & one) ? c : was; break;
	default: now = was > (p->colors[1] >> shift & one) ? c : was; break;
	}
	put(at, (uint16_t) ((old & ~(one << shift)) | now << shift));
}

static uint16_t colorAt(uint16_t word, int x) {  // the dot of a register's word that belongs to this place
	return (uint16_t) (word >> ((unsigned) x & (across - 1)) * bits & ((1u << bits) - 1));
}

static int patternAt(unsigned from, unsigned to, unsigned zoom, int n) {
	int const size = (int) to - (int) from + 1, each = (int) zoom + 1;
	if (!size) {
		return (int) from;
	}
	int const at = (int) from + n % (size * each) / each;
	return at < (int) from ? (int) to + 1 - ((int) from - at) : at;
}

// A dot of the pattern: (px, py) is how far the figure has got
static void patternSet(int16_t x, int16_t y, int16_t px, int16_t py) {
	unsigned const from = p->patternPlace[1], to = p->patternPlace[2];
	int const column = patternAt(from >> 4 & 15, to >> 4 & 15, to & 15, px), row = patternAt(from >> 12, to >> 12, to >> 8 & 15, py);
	bool const set = p->pattern[row & 15] >> (column & 15) & 1;
	unsigned const how = p->command >> 3 & 3;
	if (how == 0 || how == (set ? 1u : 2u)) {  // (3, colors from the pattern memory: nothing is known to use it)
		dotSet(x, y, colorAt(p->colors[set], x));
	}
}

// --- Figures ---

static void lineDraw(int16_t x, int16_t y, int16_t toX, int16_t toY) {  // (its last dot isn't drawn)
	int const wide = abs(toX - x) * 2, high = abs(toY - y) * 2, rightward = (toX > x) - (toX < x), upward = (toY > y) - (toY < y);
	bool const flat = wide > high;
	int const longer = flat ? wide : high, shorter = flat ? high : wide;
	int over = shorter - longer / 2;
	for (int n = 0; n < longer / 2; n++) {
		patternSet(x, y, (int16_t) n, 0);
		if (over >= 0) {
			x = (int16_t) (x + (flat ? 0 : rightward)), y = (int16_t) (y + (flat ? upward : 0));
			over -= longer;
		}
		x = (int16_t) (x + (flat ? rightward : 0)), y = (int16_t) (y + (flat ? 0 : upward));
		over += shorter;
	}
}

static void ellipseDraw(int16_t x, int16_t y, double wide, double high, double from, double to, bool clockwise) {
	double const step = 1.0 / ((wide > high ? wide : high) * 100);
	if (!(step > 0) || !(step < 1)) {
		return;
	}
	unsigned left = (unsigned) (TURN / step) + 2;
	for (double at = from; left && fabs(at - to) >= step * 2; at += clockwise ? -step : step, left--) {
		at = at > TURN ? at - TURN : at < 0 ? at + TURN : at;
		patternSet((int16_t) (x + (int) round(cos(at) * wide)), (int16_t) (y + (int) round(sin(at) * high)), 0, 0);
	}
}

static double angle(double y, double x) {
	double const at = atan2(y, x);
	return at < 0 ? at + TURN : at;
}

static void arcDraw(double a, double b, const uint16_t* places) {  // of an ellipse whose squares are as a to b
	int const fromX = p->command & 0x400 ? p->x : 0, fromY = p->command & 0x400 ? p->y : 0;
	int16_t const x = (int16_t) (places[0] + fromX), y = (int16_t) (places[1] + fromY), toX = (int16_t) (places[2] + fromX), toY = (int16_t) (places[3] + fromY);
	double const dx = p->x - x, dy = p->y - y, size = sqrt(dx * dx / a + dy * dy / b), wide = sqrt(a), high = sqrt(b);
	ellipseDraw(x, y, size * wide, size * high, angle(dy / high, dx / wide), angle((toY - y) / high, (toX - x) / wide), p->command & 0x100);
	p->x = toX, p->y = toY;
}

// Fills from where the drawing is up to the edge's color, or for as long as it is that color. (The chip stops where a part is hidden behind a corner and
// gives its place to the 68000; here as in MAME all of it is filled.)
static bool paints(int16_t x, int16_t y) {
	uint16_t const dot = dotGet(x, y);
	return (dot == colorAt(p->edge, x)) == (bool) (p->command & 0x100) && dot != colorAt(p->colors[0], x) && dot != colorAt(p->colors[1], x);
}

static void paint(void) {
	enum { MOST = 8192, DOTS = 1 << 22 };
	static int16_t todo[MOST][2];
	unsigned count = 1, dots = 0;
	todo[0][0] = p->x, todo[0][1] = p->y;
	while (count && dots < DOTS) {
		int16_t x = todo[--count][0];
		int16_t const y = todo[count][1];
		if (!paints(x, y)) {
			continue;
		}
		while (dots < DOTS && paints((int16_t) (x - 1), y)) {
			x--, dots++;
		}
		bool above = false, below = false;
		for (; dots < DOTS && paints(x, y); x++, dots++) {
			patternSet(x, y, (int16_t) (x - p->x), (int16_t) (y - p->y));
			for (int side = -1; side <= 1; side += 2) {
				bool* const open = side < 0 ? &below : &above;
				bool const now = paints(x, (int16_t) (y + side));
				if (now && !*open && count < MOST) {
					todo[count][0] = x, todo[count++][1] = (int16_t) (y + side);
				}
				*open = now;
			}
		}
	}
}

// --- Rectangles ---

static int sign(int n) {
	return n < 0 ? -1 : 1;
}

static uint16_t combined(uint16_t old, uint16_t data, bool selects) {  // of whole words
	if (!selects) {
		return data;
	}
	unsigned const how = p->command & 3, now = how == 0 ? data : how == 1 ? (unsigned) old | data : how == 2 ? (unsigned) old & data : (unsigned) old ^ data;
	return (uint16_t) ((old & ~p->mask) | (now & p->mask));
}

static void clear(void) {
	int const x = (int16_t) p->parameters[1], y = (int16_t) p->parameters[2], wide = (int) pitch(p, p->pointerPart);
	uint32_t* const pointer = &p->pointer[p->pointerPart];
	for (int row = 0; row <= abs(y); row++) {
		for (int n = 0; n <= abs(x); n++) {
			uint32_t const at = *pointer - (uint32_t) (row * sign(y) * wide) + (uint32_t) (n * sign(x));
			put(at, combined(get(at), p->parameters[0], p->command & 0x400));
		}
	}
	*pointer = (*pointer - (uint32_t) ((y + sign(y)) * wide)) & EVERY_ADDRESS;
}

// Where the source goes along a line and from line to line (bit 3: down first), and the same for where it goes to (bit 2)
struct Ways {
	int along, over, toAlong, toOver, width, height;
	bool turned, toTurned;
};

static struct Ways waysOf(void) {
	unsigned const to = p->command >> 8 & 7;
	bool const turned = p->command & 0x800;
	int const width = (int16_t) p->parameters[turned ? 3 : 2], height = (int16_t) p->parameters[turned ? 2 : 3];
	return (struct Ways) { sign(width), sign(height), to & (to & 4 ? 1 : 2) ? -1 : 1, to & (to & 4 ? 2 : 1) ? -1 : 1, width, height, turned, to & 4 };
}

static void wordsCopy(void) {
	struct Ways const w = waysOf();
	int const wide = (int) pitch(p, p->pointerPart);
	uint32_t const from = (p->parameters[0] & 0xFFu) << 12 | p->parameters[1] >> 4;
	uint32_t* const pointer = &p->pointer[p->pointerPart];
	for (int row = 0; row <= abs(w.height); row++) {
		for (int n = 0; n <= abs(w.width); n++) {
			int const a = n * w.along, b = row * w.over, c = n * w.toAlong, d = row * w.toOver;
			uint32_t const at = *pointer + (uint32_t) (w.toTurned ? d - c * wide : c - d * wide);
			uint16_t const data = get(from + (uint32_t) (w.turned ? b - a * wide : a - b * wide));
			put(at, combined(get(at), data, p->command & 0x1000));
		}
	}
	*pointer = (*pointer + (uint32_t) (w.toTurned ? w.height + w.toOver : -(w.height + w.toOver) * wide)) & EVERY_ADDRESS;
}

static void dotsCopy(void) {
	struct Ways const w = waysOf();
	int const fromX = (int16_t) p->parameters[0] + (p->command & 0x1000 ? p->x : 0), fromY = (int16_t) p->parameters[1] + (p->command & 0x1000 ? p->y : 0);
	for (int row = 0; row <= abs(w.height); row++) {
		for (int n = 0; n <= abs(w.width); n++) {
			int const a = n * w.along, b = row * w.over, c = n * w.toAlong, d = row * w.toOver;
			uint16_t const color = dotGet((int16_t) (fromX + (w.turned ? b : a)), (int16_t) (fromY + (w.turned ? a : b)));
			dotSet((int16_t) (p->x + (w.toTurned ? d : c)), (int16_t) (p->y + (w.toTurned ? c : d)), color);
		}
	}
	*(w.toTurned ? &p->x : &p->y) += (int16_t) (w.height + w.toOver);
}

static void fill(void) {
	bool const relative = p->command & 0x400;
	int const x = (int16_t) (p->parameters[0] - (relative ? 0 : p->x)), y = (int16_t) (p->parameters[1] - (relative ? 0 : p->y));
	for (int row = 0; row <= abs(y); row++) {
		for (int n = 0; n <= abs(x); n++) {
			patternSet((int16_t) (p->x + n * sign(x)), (int16_t) (p->y + row * sign(y)), (int16_t) (n * sign(x)), (int16_t) (row * sign(y)));
		}
	}
	p->y = (int16_t) (p->y + y + sign(y));
}

// The pattern itself, in one of eight directions, upright or (the second eight) slanted
static void patternDraw(void) {
	static const int8_t ways[8][2] = { { 1, 0 }, { 1, 1 }, { 0, 1 }, { -1, 1 }, { -1, 0 }, { -1, -1 }, { 0, -1 }, { 1, -1 } };
	unsigned const way = p->command >> 8 & 7;
	const int8_t* const along = ways[way];
	const int8_t* const over = ways[(way + (p->command & 0x800 ? 1 : 2)) & 7];
	int const width = (p->parameters[0] & 0xFF) + 1, height = (p->parameters[0] >> 8) + 1;
	for (int row = 0; row < height; row++) {
		for (int n = 0; n < width; n++) {
			patternSet((int16_t) (p->x + row * over[0] + n * along[0]), (int16_t) (p->y + row * over[1] + n * along[1]), (int16_t) n, (int16_t) row);
		}
	}
	p->x = (int16_t) (p->x + height * over[0]), p->y = (int16_t) (p->y + height * over[1]);
}

static void polygon(void) {
	bool const relative = p->command & 0x400;
	int16_t x = p->x, y = p->y;
	for (unsigned i = 0; i < p->words; i++) {
		int16_t const toX = (int16_t) (p->parameters[1 + 2 * i] + (relative ? x : 0)), toY = (int16_t) (p->parameters[2 + 2 * i] + (relative ? y : 0));
		lineDraw(x, y, toX, toY);
		x = toX, y = toY;
	}
	if (p->command & 0x2000) {
		lineDraw(x, y, p->x, p->y);  // (closed)
	} else {
		p->x = x, p->y = y;
	}
}

// --- Commands ---

static void answer(uint16_t data) {
	if (p->answered < 8) {
		p->answers[p->answered++] = data;
	}
}

static void ownWrite(unsigned n, uint16_t data) {
	uint32_t* const pointer = &p->pointer[p->pointerPart];
	switch (n) {
	case 0: case 1: p->colors[n] = data; break;
	case 2: p->compare = data; break;
	case 3: p->edge = data; break;
	case 4: p->mask = data; break;
	case 5: case 6: case 7: p->patternPlace[n - 5] = data; break;
	case 8: case 9: case 10: case 11: p->area[n - 8] = data; break;  // (what it is told of an area has no effect here, as in MAME)
	case 12:
		p->pointerPart = (uint8_t) (data >> 14);
		p->pointer[p->pointerPart] = (p->pointer[p->pointerPart] & 0xFFF) | (data & 0xFFu) << 12;
		break;
	case 13: *pointer = (*pointer & 0xFF000) | data >> 4; break;
	default: break;
	}
}

static uint16_t ownRead(unsigned n) {
	uint32_t const pointer = p->pointer[p->pointerPart];
	switch (n) {
	case 0: case 1: return p->colors[n];
	case 2: return p->compare;
	case 3: return p->edge;
	case 4: return p->mask;
	case 5: case 7: return p->patternPlace[n - 5];
	case 6: return p->patternPlace[1] & 0xF0F0;
	case 8: case 9: case 10: case 11: return p->area[n - 8];
	case 12: return (uint16_t) (p->pointerPart << 14 | pointer >> 12);
	case 13: return (uint16_t) (pointer << 4);
	default: return 0;
	}
}

enum { NEVER = 0xFFFF };

// How many parameters this command has: NEVER if it is none
static unsigned wants(uint16_t c) {
	unsigned const list = p->count ? p->parameters[0] & 0xFF : 0;
	switch (c >> 10) {
	case 0x01: return c == 0x0400 ? 2 : NEVER;
	case 0x02: return c & 0x3E0 ? NEVER : 1;
	case 0x03: return c & 0x3E0 ? NEVER : 0;
	case 0x06: return c & 0x3F0 ? NEVER : 1 + list;
	case 0x07: return c & 0x3F0 ? NEVER : 1;
	case 0x09: case 0x0A: return c & 0x3FF ? NEVER : 2;
	case 0x0B: return c & 0x3FC ? NEVER : 2;
	case 0x11: return c & 0x3FF ? NEVER : 0;
	case 0x12: return c & 0x3FF ? NEVER : 1;
	case 0x13: return c & 0x3FC ? NEVER : 1;
	case 0x16: return c & 0x3FF ? NEVER : 3;
	case 0x17: return c & 0x3FC ? NEVER : 3;
	case 0x18: case 0x19: case 0x1A: case 0x1B: case 0x1C: case 0x1D: case 0x1E: case 0x1F: return c & 0xFC ? NEVER : 4;
	case 0x20: case 0x21: return c & 0x3FF ? NEVER : 2;
	case 0x22: case 0x23: case 0x24: case 0x25: case 0x30: case 0x31: return c & 0x300 ? NEVER : 2;
	case 0x26: case 0x27: case 0x28: case 0x29: return c & 0x300 ? NEVER : 1 + 2 * list;
	case 0x2A: return c & 0x200 ? NEVER : 1;
	case 0x2B: return c & 0x200 ? NEVER : 3;
	case 0x2C: case 0x2D: return c & 0x200 ? NEVER : 4;
	case 0x2E: case 0x2F: return c & 0x200 ? NEVER : 6;
	case 0x32: return c & 0x200 ? NEVER : 0;
	case 0x33: return c & 0x300 ? NEVER : 0;
	case 0x34: case 0x35: case 0x36: case 0x37: return 1;
	case 0x38: case 0x39: case 0x3A: case 0x3B: case 0x3C: case 0x3D: case 0x3E: case 0x3F: return 4;
	default: return NEVER;
	}
}

static void execute(void) {
	const uint16_t* const with = p->parameters;
	uint16_t const c = p->command;
	int16_t const toX = (int16_t) (with[0] + (c & 0x400 ? p->x : 0)), toY = (int16_t) (with[1] + (c & 0x400 ? p->y : 0));
	uint32_t* const pointer = &p->pointer[p->pointerPart];
	bits = bitsOf(p), across = 16 / bits;
	switch (c >> 10) {
	case 0x01:  // ORG
		p->originPart = (uint8_t) (with[0] >> 14);
		p->origin = (with[0] & 0xFFu) << 12 | with[1] >> 4, p->originDot = with[1] & 15;
		p->x = p->y = 0;
		break;
	case 0x02: ownWrite(c & 31, with[0]); break;
	case 0x03: answer(ownRead(c & 31)); break;
	case 0x06:
		for (unsigned i = 0; i < (with[0] & 0xFFu); i++) {
			p->pattern[(i + c) & 15] = with[1 + i];
		}
		break;
	case 0x07:
		for (unsigned i = 0; i < with[0] && i < 8; i++) {
			answer(p->pattern[(i + c) & 15]);
		}
		break;
	case 0x11: answer(get(*pointer)); *pointer = (*pointer + 1) & EVERY_ADDRESS; break;
	case 0x12: put(*pointer, with[0]); *pointer = (*pointer + 1) & EVERY_ADDRESS; break;
	case 0x13: put(*pointer, combined(get(*pointer), with[0], true)); break;
	case 0x16: case 0x17: clear(); break;
	case 0x18: case 0x19: case 0x1A: case 0x1B: case 0x1C: case 0x1D: case 0x1E: case 0x1F: wordsCopy(); break;
	case 0x20: case 0x21: p->x = toX, p->y = toY; break;
	case 0x22: case 0x23: lineDraw(p->x, p->y, toX, toY); p->x = toX, p->y = toY; break;
	case 0x24: case 0x25:
		lineDraw(p->x, p->y, toX, p->y);
		lineDraw(toX, p->y, toX, toY);
		lineDraw(toX, toY, p->x, toY);
		lineDraw(p->x, toY, p->x, p->y);
		break;
	case 0x26: case 0x27: case 0x28: case 0x29: p->words = (uint8_t) with[0]; polygon(); break;
	case 0x2A: ellipseDraw(p->x, p->y, with[0] & 0x1FFF, with[0] & 0x1FFF, 0, TURN, c & 0x100); break;
	case 0x2B: {
		double const wide = with[arcMameLike ? 3 : 2];  // (MAME takes the word behind the last)
		ellipseDraw(p->x, p->y, wide, with[0] ? wide * sqrt((double) with[1] / with[0]) : 0, 0, TURN, c & 0x100);
		break;
	}
	case 0x2C: case 0x2D: arcDraw(1, 1, with); break;
	case 0x2E: case 0x2F: arcDraw(with[0], with[1], with + 2); break;
	case 0x30: case 0x31: fill(); break;
	case 0x32: paint(); break;
	case 0x33: patternSet(p->x, p->y, 0, 0); break;
	case 0x34: case 0x35: case 0x36: case 0x37: patternDraw(); break;
	case 0x38: case 0x39: case 0x3A: case 0x3B: case 0x3C: case 0x3D: case 0x3E: case 0x3F: dotsCopy(); break;
	default: break;  // (those that move data without the 68000, which nothing is known to use)
	}
}

static void take(uint16_t data) {
	if (!p->busy) {
		p->command = data, p->count = 0, p->busy = 1;
	} else {
		p->parameters[p->count++ & 511] = data;
	}
	unsigned const all = wants(p->command);
	if (all == NEVER) {
		p->failed = 1, p->busy = 0;
	} else if (p->count >= all) {
		execute();
		p->busy = 0;
	}
}

// --- The 68000's side ---

void hd63484Power(struct Hd63484* chip) {
	memset(chip, 0, sizeof(*chip));
	chip->mask = 0xFFFF;
}

void hd63484Loaded(struct Hd63484* chip) {
	chip->originPart &= 3, chip->pointerPart &= 3, chip->address &= 0xFE;
	chip->answered = chip->answered > 8 ? 8 : chip->answered;
	chip->count &= 511;
}

static void onward(struct Hd63484* chip) {
	if (chip->address & 0x80) {
		chip->address = (uint8_t) (chip->address + 2);
	}
}

uint16_t hd63484Read(struct Hd63484* chip, unsigned n, unsigned line) {
	if (!(n & 1)) {
		return (uint16_t) (0xFF00 | TAKES | (chip->failed ? FAILED : 0) | (chip->busy ? 0 : ENDED) | (chip->answered ? ANSWERS : 0) |
			(chip->answered == 8 && !arcMameLike ? ANSWERS_FULL : 0));
	}
	uint16_t data = 0;
	if (chip->address == 0) {
		if (chip->answered) {
			data = chip->answers[0];
			memmove(chip->answers, chip->answers + 1, sizeof(chip->answers) - sizeof(chip->answers[0]));
			chip->answered--;
		}
	} else {
		data = chip->address == 0x80 ? line & 0xFFF : (uint16_t) reg(chip, chip->address);
	}
	onward(chip);
	return data;
}

void hd63484Write(struct Hd63484* chip, const struct Hd63484Memory* memory, unsigned n, uint16_t data) {
	if (!(n & 1)) {
		chip->address = (uint8_t) (data & 0xFE);
		return;
	}
	p = chip, m = memory;
	chip->registers[chip->address] = (uint8_t) (data >> 8), chip->registers[chip->address + 1] = (uint8_t) data;
	unsigned const part = chip->address >> 3 & 3;
	switch (chip->address) {
	case 0x00: take(data); break;
	case 0x02:
		if (data & 0x8000) {  // it gives up what it does
			chip->busy = chip->failed = chip->answered = 0;
		}
		break;
	case 0xC4: case 0xCC: case 0xD4: case 0xDC: chip->start[part] = (data & 15u) << 16 | (chip->start[part] & 0xFFFF); break;
	case 0xC6: case 0xCE: case 0xD6: case 0xDE: chip->start[part] = data | (chip->start[part] & 0xF0000); break;
	default: break;
	}
	onward(chip);
}

// --- What shows ---

bool hd63484Line(const struct Hd63484* c, const struct Hd63484Memory* memory, unsigned top, unsigned line, unsigned width, uint16_t* to) {
	unsigned const how = reg(c, 4), show = reg(c, 6);
	if (!(how & 0x4000)) {
		return false;
	}
	unsigned const heights[3] = { show & 0x2000 ? reg(c, 0x8C) & 0xFFF : 0, reg(c, 0x8A) & 0xFFF, show & 0x800 ? reg(c, 0x8E) & 0xFFF : 0 };
	static const uint16_t on[3] = { 0x1000, 0x4000, 0x400 };
	unsigned part = 0, from = top;
	while (part < 3 && line >= from + heights[part]) {
		from += heights[part++];
	}
	if (part == 3) {
		return false;
	}
	unsigned const each = bitsOf(c), dots = 16 / each, one = (1u << each) - 1, step = how & 8 ? 2 : 1;
	unsigned const cycle = (dots << (how >> 4 & 7)) / step, hsw = c->registers[0x83] & 31, hds = c->registers[0x84] + 1u;
	unsigned const hws = c->registers[0x92] + 1u, hww = c->registers[0x93] + 1u, vws = (reg(c, 0x94) & 0xFFF) + 1, vww = reg(c, 0x96) & 0xFFF;
	bool const window = (show & 0x200) && line >= vws && line < vws + vww;
	unsigned const left = hsw + hws + (how & 8 && hww & 1 ? step : 0);
	uint32_t at = c->start[part] + (line - from) * pitch(c, part), inside = c->start[3] + (line - vws) * pitch(c, 3) + (how & 8 && (hws ^ hds) & 1);
	for (unsigned x = 0; x < width; x += dots, at++) {
		bool const in = window && x >= left * cycle && x < (left + hww) * cycle;
		uint32_t const word = in ? inside++ : at;
		unsigned data = (in || show & on[part]) && word < memory->count ? memory->words[word] : 0;
		for (unsigned i = 0; i < dots && x + i < width; i++, data >>= each) {
			to[x + i] = (uint16_t) (data & one);
		}
	}
	return true;
}
