/* Copyright (c) Luca Elia, David Haywood, Stephane Humbert
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's kaneko/kaneko_hit.cpp (BSD-3-Clause). */

#include "calc.h"

#include <stdlib.h>
#include <string.h>

enum { X, Y, Z };

void calcPower(struct Calc* c) {
	memset(c, 0, sizeof(*c));
	c->random = 0x9D14ABD7;
}

// (How the chip makes them isn't known. These are the numbers that MAME gives.)
uint16_t calcRandom(struct Calc* c) {
	c->random = c->random * 1664525u + 1013904223u;
	return (uint16_t) (c->random >> 16);
}

// Which of two is further, as four bits: 8 the second, 4 neither, 2 the first, and 1 if they are apart
static uint16_t order(int a, int b, bool apart) {
	return (uint16_t) ((a > b ? 2 : a == b ? 4 : 8) | apart);
}

static uint16_t touch(const struct Calc* c) {
	bool both = true;
	for (unsigned i = 0; i < 2; i++) {
		int16_t const a = (int16_t) (c->place[0][i] - (c->place[1][i] + c->size[1][i])), b = (int16_t) (c->place[0][i] + c->size[0][i] - c->place[1][i]);
		both = both && a < 0 && b >= 0;
	}
	return both;
}

// How far two boxes are into each other, less than 0 if they don't touch
static int16_t overlap(const struct Calc* c, unsigned way) {
	int const a = c->place[0][way], b = c->place[1][way], wide = c->size[0][way], high = c->size[1][way];
	if (b >= a && b < a + wide) {
		return (int16_t) (wide - (b - a));
	} else if (a >= b && a < b + high) {
		return (int16_t) (high - (a - b));
	}
	return (int16_t) ((wide + high) / 2 - abs(a + wide / 2 - (b + high / 2)));
}

static uint16_t toyboxRead(struct Calc* c, unsigned word) {
	int16_t const x = overlap(c, X), y = overlap(c, Y);
	switch (word) {
	case 0x00: return (uint16_t) x;
	case 0x01: return (uint16_t) y;
	case 0x02:
		return (uint16_t) (order(c->place[0][Y], c->place[1][Y], y < 0) << 12 | order(c->place[0][X], c->place[1][X], x < 0) << 8 | 0x40 |
			(x >= 0 && y >= 0 ? 15 : x >= 0 ? 4 : y >= 0 ? 2 : 0));
	case 0x0A: return calcRandom(c);
	case 0x10: return c->place[0][X];
	case 0x11: return c->size[0][X];
	case 0x12: return c->place[0][Y];
	case 0x13: return c->size[0][Y];
	case 0x16: return c->place[1][X];
	case 0x17: return c->size[1][X];
	case 0x18: return c->place[1][Y];
	case 0x19: return c->size[1][Y];
	default: return 0;
	}
}

struct Box {
	int from, wide;
};
static struct Box boxOf(const struct Calc* c, unsigned which, unsigned way) {
	int const place = c->place[which][way], size = c->size[which][way];
	switch (c->mode >> (8 * which + 2 * way) & 3) {
	case 0: return (struct Box) { place, size };
	case 1: return (struct Box) { place - size / 2, size };
	case 2: return (struct Box) { place - size, size };
	default: return (struct Box) { place - size, 2 * size };
	}
}

static int shared(struct Box a, struct Box b) {
	if (b.from >= a.from && b.from + b.wide <= a.from + a.wide) {
		return b.wide;
	} else if (a.from >= b.from && a.from + a.wide <= b.from + b.wide) {
		return a.wide;
	}
	return b.from < a.from ? b.from + b.wide - a.from : a.from + a.wide - b.from;
}

static uint16_t calc3Read(struct Calc* c, unsigned word) {
	// (its registers are at every second word)
	int depth[3];
	uint16_t orders[3];
	for (unsigned way = X; way <= Z; way++) {
		struct Box const a = boxOf(c, 0, way), b = boxOf(c, 1, way);
		depth[way] = shared(a, b), orders[way] = order(a.from, b.from, depth[way] < 0);
	}
	if (word >= 0x10 && word < 0x1C) {
		static const uint8_t ways[6] = { X, X, Y, Y, Z, Z };
		unsigned const at = (word - 0x10) % 6, which = (word - 0x10) / 6;
		return at & 1 ? c->size[which][ways[at]] : c->place[which][ways[at]];
	}
	switch (word) {
	case 0x00: case 0x04: return (uint16_t) depth[X];
	case 0x01: case 0x05: return (uint16_t) depth[Y];
	case 0x06: return (uint16_t) depth[Z];
	case 0x02: case 0x07: {
		bool const x = depth[X] >= 0, y = depth[Y] >= 0, z = depth[Z] >= 0;
		return (uint16_t) (orders[Y] << 12 | orders[X] << 8 | orders[Z] << 4 | (x && y && z) << 3 | (x && z) << 2 | (y && z) << 1 | (x && y));
	}
	case 0x0A: return calcRandom(c);
	case 0x20: case 0x21: case 0x22:
		return (uint16_t) abs(c->place[1][word & 3] - c->place[0][word & 3]);
	default: return 0;
	}
}

static void calc3Write(struct Calc* c, unsigned word, uint16_t data) {
	switch (word) {
	case 0x00: case 0x0A: c->place[0][X] = data; break;
	case 0x01: case 0x0B: c->size[0][X] = data; break;
	case 0x02: case 0x0C: c->place[0][Y] = data; break;
	case 0x03: case 0x0D: c->size[0][Y] = data; break;
	case 0x04: case 0x16: c->place[1][X] = data; break;
	case 0x05: case 0x17: c->size[1][X] = data; break;
	case 0x06: case 0x18: c->place[1][Y] = data; break;
	case 0x07: case 0x19: c->size[1][Y] = data; break;
	case 0x0E: case 0x14: c->place[0][Z] = data; break;
	case 0x0F: case 0x15: c->size[0][Z] = data; break;
	case 0x08: case 0x1A: c->place[1][Z] = data; break;
	case 0x09: case 0x1B: c->size[1][Z] = data; break;
	case 0x1C: c->mode = data; break;
	default: break;
	}
}

uint16_t calcRead(struct Calc* c, enum CalcKind kind, unsigned word) {
	if (kind == TOYBOX) {
		return toyboxRead(c, word);
	} else if (kind == CALC3) {
		return calc3Read(c, word);
	}
	uint32_t const product = (uint32_t) c->factor[0] * c->factor[1];
	switch (word) {
	case 0x02:
		return (uint16_t) (order(c->place[0][Y], c->place[1][Y], false) << 12 | order(c->place[0][X], c->place[1][X], false) << 8 | touch(c));
	case 0x08: return (uint16_t) (product >> 16);
	case 0x09: return (uint16_t) product;
	case 0x0A: return calcRandom(c);
	default: return 0;
	}
}

void calcWrite(struct Calc* c, enum CalcKind kind, unsigned word, uint16_t data) {
	if (kind == CALC3) {
		calc3Write(c, word, data);
		return;
	}
	unsigned const first = kind == TOYBOX ? 0x10 : 0;
	if (word >= first && word < first + 4) {
		*(word & 1 ? &c->size[0][word >> 1 & 1] : &c->place[0][word >> 1 & 1]) = data;
	} else if (kind == TOYBOX && word >= 0x16 && word < 0x1A) {
		*(word & 1 ? &c->size[1][(word - 0x16) >> 1] : &c->place[1][(word - 0x16) >> 1]) = data;
	} else if (kind == CALC1 && word >= 4 && word < 8) {
		*(word & 1 ? &c->size[1][word >> 1 & 1] : &c->place[1][word >> 1 & 1]) = data;
	} else if (kind == CALC1 && (word == 8 || word == 9)) {
		c->factor[word & 1] = data;
	}
}
