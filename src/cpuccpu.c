/* Copyright (c) Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's devices/cpu/ccpu/ccpu.cpp (BSD-3-Clause). */

#include "cpuccpu.h"

#include <string.h>

enum { WORD = 0xFFF, SIGN = 0x800, CARRY = 0x1000, MOST_MISSED = 3, LINES = 16 };

static void reset(struct ArcCcpu* c) {
	int64_t const clock = c->clock;
	uint8_t const outside = c->outside;
	memset(c, 0, sizeof(*c));
	c->clock = clock, c->outside = outside, c->value = 1;
}

void arcCcpuPower(struct ArcCcpu* c) {
	memset(c, 0, sizeof(*c));
	reset(c);
}

void arcCcpuPicture(struct ArcCcpu* c) {
	c->waits = 0;
	if (++c->missed >= MOST_MISSED) {
		reset(c);
	}
}

static int whole(uint16_t word) {        // with its sign
	return (int) ((word & WORD) ^ SIGN) - SIGN;
}

static uint16_t halved(uint16_t word) {  // the same
	return (uint16_t) (word >> 1 | (word & SIGN));
}

static uint16_t* accumulator(struct ArcCcpu* c) {
	return c->second ? &c->b : &c->a;
}

static void store(struct ArcCcpu* c, unsigned result, uint16_t value) {
	uint16_t* const to = accumulator(c);
	c->a0 = c->a, c->compared = *to, c->value = value & WORD, c->nc = (uint16_t) ~result;
	*to = result & WORD;
}

static void add(struct ArcCcpu* c, uint16_t value) {
	store(c, *accumulator(c) + (unsigned) value, value);
}

static void subtract(struct ArcCcpu* c, uint16_t value) {
	store(c, *accumulator(c) + ((unsigned) value ^ WORD) + 1, value);
}

static void multiply(struct ArcCcpu* c, uint16_t by) {  // a step of it
	unsigned result;
	c->a0 = c->a, c->value = by & WORD;
	if (!c->second) {
		bool const odd = c->a & 1;
		c->compared = odd ? c->b : c->a;
		result = c->a + (unsigned) by;
		c->a = (uint16_t) (c->a >> 1 | (c->b << 11 & SIGN));
		c->b = halved(c->b);
		if (odd) {
			result = c->b + (unsigned) by;
			c->b = result & WORD;
		}
	} else {
		c->compared = c->b;
		c->b = halved(c->b);
		result = c->b + (unsigned) by;
		c->b = c->a & 1 ? result & WORD : c->b;
	}
	c->nc = (uint16_t) ~result;
}

static void shift(struct ArcCcpu* c, uint8_t op) {
	uint16_t const value = (uint16_t) ((op & 15) << 8 | (op & 0xF0) | (op & 15));
	unsigned const carry = (*accumulator(c) + (unsigned) value) & CARRY;
	uint16_t const a = c->a, b = c->b, own = *accumulator(c);
	unsigned result = 0;
	switch (op & 15) {
	case 0xB: result = (c->second ? halved(b) : a >> 1) | carry; break;
	case 0xC: result = (own << 1 & WORD) | carry; break;
	case 0xD: result = halved(own); break;
	case 0xE:                            // both as one word
		result = (c->second ? halved(b) : a >> 1 | (b << 11 & SIGN)) | carry;
		c->b = c->second ? b : halved(b);
		break;
	case 0xF:
		result = (own << 1 & WORD) | carry;
		c->b = c->second ? b : b << 1 & WORD;
		break;
	}
	store(c, result, value);
}

static bool met(const struct ArcCcpu* c, unsigned op) {
	switch (op & 7) {
	case 1: return c->outside;
	case 2: return false;                // (the beam is never late)
	case 3: return c->value < c->compared;
	case 4: return c->value == c->compared;
	case 5: return c->nc >> 12 & 1;
	case 6: return c->a0 & 1;
	default: return false;
	}
}

void arcCcpuRun(struct ArcCcpu* c, const struct ArcCcpuBus* b, int64_t until) {
	while (c->clock < until && !c->waits) {
		c->sign[0] = c->sign[1], c->sign[1] = c->sign[2];
		uint8_t const op = *b->opcodes(c->pc);
		c->pc++;
		unsigned const low = op & 15;
		bool other = false;              // it is the other accumulator's turn next, where A is used
		unsigned cycles = 1;
		uint16_t* const ram = b->ram;
		unsigned const near = (c->p << 4 | low) & 0xFF;
		switch (op >> 4) {
		case 0x0: store(c, low << 8, (uint16_t) (low << 8)); break;
		case 0x1: {
			uint8_t const bit = b->in(c->second ? 16 + (low & 7) : low) & 1;
			store(c, bit, bit);
			break;
		}
		case 0x2: case 0x3: {
			uint8_t const value = low ? (uint8_t) low : *b->opcodes(c->pc);
			c->pc = low ? c->pc : (uint16_t) (c->pc + 1);
			cycles = low ? 1 : 3;
			if (op & 0x10) {
				subtract(c, value);
			} else {
				add(c, value);
			}
			break;
		}
		case 0x4: {
			uint8_t const more = *b->opcodes(c->pc);
			c->pc++;
			c->j = (uint16_t) (low | (more & 0xF0) | (more & 15) << 8);
			cycles = 3;
			break;
		}
		case 0x5:
			other = op < 0x58;
			if (op == 0x50) {
				c->pc = (uint16_t) (c->p << 12 | c->j);
				cycles = 4;
				break;
			}
			if (low == 1 || low == 9) {
				c->outside = b->outside ? b->outside() : c->sign[0] >> 11 & 1;
			}
			cycles = 2;
			if (op == 0x58 || met(c, op)) {
				c->pc = (uint16_t) (((c->pc - 1) & 0xF000) | c->j);
				cycles = 4;
			}
			break;
		case 0x6: case 0x7: case 0xA:
			c->i = (uint16_t) near, cycles = 3;
			if (op < 0x70) {
				add(c, ram[near]);
			} else if (op < 0x80) {
				subtract(c, ram[near]);
			} else {
				store(c, ram[near], ram[near]);
			}
			break;
		case 0x8: c->p = (uint16_t) low; break;
		case 0x9:
			if (!c->second) {
				b->out(low & 7, !(c->a & 1));
			}
			break;
		case 0xB: {
			unsigned const result = *accumulator(c) + ((unsigned) ram[near] ^ WORD) + 1;
			c->i = (uint16_t) near, cycles = 3;
			c->a0 = c->a, c->compared = *accumulator(c), c->value = ram[near] & WORD, c->nc = (uint16_t) ~result;
			break;
		}
		case 0xC: c->i = ram[near] & 0xFF, cycles = 3; break;
		case 0xD: c->i = (uint16_t) near, ram[near] = *accumulator(c), cycles = 3; break;
		default: {
			unsigned const at = c->i & 0xFF;
			switch (op) {
			case 0xE0: {
				int const toX = ((int16_t) (whole(c->a) - c->x) >> c->t) + c->x, toY = ((int16_t) (whole(c->b) - c->y) >> c->t) + c->y;
				b->line(c->x, c->y, toX, toY, c->t);
				c->a = (uint16_t) c->x & WORD, c->b = (uint16_t) c->y & WORD;
				break;
			}
			case 0xF0: c->x = (int16_t) whole(c->a), c->y = (int16_t) whole(c->b); break;
			case 0xE1: c->j = ram[at], cycles = 3; break;
			case 0xF1: c->i = ram[at] & 0xFF, cycles = 3; break;
			case 0xE2: case 0xF2: {
				uint8_t const data = *b->opcodes((uint16_t) (((c->pc - 1) & 0xF000) + *accumulator(c)));
				store(c, data, data);
				c->pc++, cycles = 7;
				break;
			}
			case 0xE3: case 0xF3: multiply(c, ram[at]), cycles = 2; break;
			case 0xE4: case 0xF4:        // as far to the left as both go
				for (c->t = 0; (!(c->a & 0xA00) || (c->a & 0xA00) == 0xA00) && (!(c->b & 0xA00) || (c->b & 0xA00) == 0xA00) && c->t < LINES; c->t++) {
					c->a = c->a << 1 & WORD, c->b = c->b << 1 & WORD;
					cycles++;
				}
				break;
			case 0xE5: case 0xF5:        // (some programs have it twice, and it waits only once)
				c->waits = 1;
				c->pc = (uint16_t) (c->pc + (*b->opcodes(c->pc) == op));
				break;
			case 0xE6: case 0xF6: ram[at] = *accumulator(c), cycles = 2; break;
			case 0xF7: c->missed = 0;    // fall through
			case 0xE7: add(c, ram[at]), cycles = 2; break;
			case 0xE8: case 0xF8: subtract(c, ram[at]), cycles = 3; break;
			case 0xE9: case 0xF9: store(c, *accumulator(c) & ram[at], ram[at]), cycles = 2; break;
			case 0xEA: case 0xFA: store(c, ram[at], ram[at]), cycles = 2; break;
			default: shift(c, op); break;
			}
		}
		}
		c->sign[2] = *accumulator(c);
		c->second = other && !c->second;
		c->clock += cycles;
	}
	c->clock = c->clock < until ? until : c->clock;
}

void arcCcpuFrame(struct ArcCcpu* c, int64_t cycles) {
	c->clock -= cycles;
}

void arcCcpuLoaded(struct ArcCcpu* c) {
	c->clock = c->clock < 0 || c->clock > 1000 ? 0 : c->clock;
	c->a &= WORD, c->b &= WORD, c->i &= WORD, c->j &= WORD, c->p &= 15, c->second &= 1;
	c->t = c->t > LINES ? 0 : c->t;
}
