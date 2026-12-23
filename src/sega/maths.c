/* Copyright (c) Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's sega/segaic16_m.cpp (BSD-3-Clause). */

#include "maths.h"

static void put(uint16_t* at, uint16_t data, uint16_t mask) {
	*at = (uint16_t) ((*at & ~mask) | (data & mask));
}

uint16_t s5248Read(const struct S5248* c, unsigned n) {
	uint32_t const product = (uint32_t) ((int32_t) (int16_t) c->reg[0] * (int16_t) c->reg[1]);
	return n & 2 ? (uint16_t) (n & 1 ? product : product >> 16) : c->reg[n & 1];
}

void s5248Write(struct S5248* c, unsigned n, uint16_t data, uint16_t mask) {
	put(&c->reg[n & 1], data, mask);
}

enum { TOO_LARGE = 0x8000, BY_NOTHING = 0x4000 };

static void divide(struct S5249* c, bool whole) {
	uint32_t const high = (uint32_t) c->reg[0] << 16 | c->reg[1];
	c->reg[6] = c->reg[2] ? 0 : BY_NOTHING;
	if (whole) {  // without signs, a quotient of 32 bits
		uint32_t const quotient = c->reg[2] ? high / c->reg[2] : high;
		c->reg[4] = (uint16_t) (quotient >> 16), c->reg[5] = (uint16_t) quotient;
		return;
	}
	int64_t const dividend = (int32_t) high, divisor = (int16_t) c->reg[2];
	int64_t quotient = divisor ? dividend / divisor : dividend;
	if (quotient < -32768 || quotient > 32767) {
		quotient = quotient < 0 ? -32768 : 32767;
		c->reg[6] |= TOO_LARGE;
	}
	c->reg[4] = (uint16_t) quotient, c->reg[5] = (uint16_t) (dividend - quotient * divisor);
}

uint16_t s5249Read(const struct S5249* c, unsigned n) {
	n &= 7;
	return n == 3 || n == 7 ? 0xFFFF : c->reg[n];
}

void s5249Write(struct S5249* c, unsigned n, uint16_t data, uint16_t mask) {
	if ((n & 3) != 3) {
		put(&c->reg[n & 3], data, mask);
	}
	if (n & 8) {
		divide(c, n & 4);
	}
}

static void compare(struct S5250* c, bool noted) {
	int16_t const a = (int16_t) c->reg[0], b = (int16_t) c->reg[1], value = (int16_t) c->reg[2];
	int16_t const least = a < b ? a : b, most = a < b ? b : a;
	c->reg[7] = (uint16_t) (value < least ? least : value > most ? most : value);
	c->reg[3] = value < least ? 0x8000 : value > most ? 0x4000 : 0;
	if (noted) {
		c->reg[4] |= (uint16_t) ((c->bit < 16 && !c->reg[3]) << (c->bit & 15));
		c->bit += c->bit < 16;
	}
}

uint16_t s5250Read(struct S5250* c, unsigned n) {
	switch (n & 15) {
	case 0: case 1: case 2: case 3: case 4: case 7:
		return c->reg[n & 15];
	case 5: case 6:
		return c->reg[(n & 15) - 4];
	case 9: case 13:
		c->irq = 0;
		return 0xFFFF;
	default:
		return 0xFFFF;
	}
}

bool s5250Write(struct S5250* c, unsigned n, uint16_t data, uint16_t mask) {
	switch (n & 15) {
	case 0: case 1: case 2:
		put(&c->reg[n & 15], data, mask);
		compare(c, (n & 15) == 2);
		break;
	case 4:
		c->reg[4] = 0, c->bit = 0;
		break;
	case 6:
		put(&c->reg[2], data, mask);
		compare(c, false);
		break;
	case 8: case 12:
		put(&c->reg[8], data, mask);
		break;
	case 9: case 13:
		c->irq = 0;
		break;
	case 10: case 14:
		put(&c->reg[10], data, mask);
		break;
	case 11: case 15:
		c->reg[11] = data & 0xFF;
		return true;
	default:
		break;
	}
	return false;
}

void s5250Clock(struct S5250* c, bool line) {
	bool const rises = line && !c->clock;
	c->clock = line;
	if (rises) {
		bool const last = c->counter == 0xFFF;  // (it asks whether or not it counts)
		c->counter = (uint16_t) (c->counter + (c->reg[10] & 1));
		if (last) {
			c->irq = 1;
			c->counter = c->reg[8] & 0xFFF;
		}
	}
}
