/* Copyright (c) hap
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's alpha/alpha8201.cpp and cpu/hmcs40/hmcs40.cpp (BSD-3-Clause). */

#include "alpha8201.h"

#include <string.h>

enum { PC_MASK = 0x7FF, WORDS = ALPHA8201_ROM / 2, LOW = 0x3F, STACK = 4, NIBBLE = 15 };

static uint8_t turned(unsigned bits) {      // the four bits of a number in an instruction are the wrong way round
	return (uint8_t) ((bits & 1) << 3 | (bits & 2) << 1 | (bits >> 1 & 2) | (bits >> 3 & 1));
}

// --- What it is wired to: R0 and R1 are the RAM's data, R2 and R3 its address, D0 and D1 the address' upper bits, D2 reads and D3 writes ---

enum { NO_READ = 4, WRITE = 8 };

static void sharedWrite(struct Alpha8201* c) {
	if (c->bus && (c->pins & (NO_READ | WRITE)) == (NO_READ | WRITE)) {
		c->shared[c->address] = (uint8_t) (c->ports[0] << 4 | c->ports[1]);
	}
}

static void wiresSet(struct Alpha8201* c) {
	c->address = (uint16_t) ((c->pins & 3) << 8 | c->ports[2] << 4 | c->ports[3]);
	sharedWrite(c);
}

static uint8_t portRead(const struct Alpha8201* c, unsigned n) {
	unsigned const data = c->bus && !(c->pins & NO_READ) ? c->shared[c->address] : 0;
	unsigned const in = n > 1 ? NIBBLE : n ? data & 15 : data >> 4;
	return (uint8_t) (in & c->ports[n]);
}

static void portWrite(struct Alpha8201* c, unsigned n, uint8_t data) {
	if (n < 6) {
		c->ports[n] = data;
		if (n < 4) {
			wiresSet(c);
		}
	}
}

static void pinSet(struct Alpha8201* c, unsigned n, bool on) {
	c->pins = (uint16_t) ((c->pins & ~(1u << n)) | (unsigned) on << n);
	wiresSet(c);
}

// --- The timer and the interrupts ---

static void count(struct Alpha8201* c) {
	c->count = (c->count + 1) & NIBBLE;
	if (!c->count && !c->timerSeen) {
		c->timerAsked = c->timerSeen = 1;
	}
}

static void cycle(struct Alpha8201* c) {
	c->clock++;
	c->part = (c->part + 1) & 0x3F;
	if (!c->part && !c->counting) {
		count(c);
	}
}

static void push(struct Alpha8201* c) {
	memmove(c->stack + 1, c->stack, (STACK - 1) * sizeof(c->stack[0]));
	c->stack[0] = c->pc;
}

static void pop(struct Alpha8201* c) {
	c->pc = c->stack[0] & PC_MASK;
	memmove(c->stack, c->stack + 1, (STACK - 1) * sizeof(c->stack[0]));
}

static void interrupt(struct Alpha8201* c) {
	enum { TIMER_VECTOR = 0x3F, LINE_VECTOR = 0x7F };
	push(c);
	c->allowed = 0;
	c->pc = c->asked ? LINE_VECTOR : TIMER_VECTOR;
	if (c->asked) {
		c->asked = 0;
	} else {
		c->timerAsked = 0;
	}
	cycle(c);
}

// --- The instructions ---

static uint8_t* cell(struct Alpha8201* c) {
	unsigned const at = (unsigned) c->x << 4 | c->y;
	return c->ram + (at & 0x80 ? at & 0xCF : at);
}

static void exchange(struct Alpha8201* c, unsigned which) {
	if (which & 1) {
		uint8_t const x = c->x;
		c->x = c->otherX, c->otherX = x;
	}
	if (which & 2) {
		uint8_t const y = c->y;
		c->y = c->otherY, c->otherY = y;
	}
}

static void up(struct Alpha8201* c, uint8_t* r) {
	*r = (*r + 1) & NIBBLE;
	c->status = *r != 0;
}

static void down(struct Alpha8201* c, uint8_t* r) {
	*r = (*r - 1) & NIBBLE;
	c->status = *r != NIBBLE;
}

static void sum(struct Alpha8201* c, uint8_t* r, unsigned value) {     // its status is the fifth bit
	*r = (uint8_t) (value & NIBBLE), c->status = value >> 4 & 1;
}

static unsigned tableAt(const struct Alpha8201* c) {
	return c->a | (unsigned) c->b << 4 | (unsigned) c->carry << 8 | (c->op & 7u) << 9 | (c->pc & ~(unsigned) LOW);
}

static unsigned word(const uint8_t* rom, unsigned at) {
	return (rom[2 * (at % WORDS)] | (unsigned) rom[2 * (at % WORDS) + 1] << 8) & 0x3FF;
}

static void pattern(struct Alpha8201* c, const uint8_t* rom) {
	cycle(c);
	unsigned const data = word(rom, tableAt(c));
	if (data & 0x100) {
		c->a = turned(data & 15), c->b = data >> 4 & 15;
	}
	if (data & 0x200) {
		portWrite(c, 2, turned(data >> 4 & 15));
		portWrite(c, 3, turned(data & 15));
	}
}

static void single(struct Alpha8201* c) {   // the instructions without a number in them
	uint8_t* const m = cell(c);
	switch (c->op) {
	case 0x024: c->status = c->b <= *m; break;
	case 0x030: sum(c, &c->a, c->a + *m + c->carry), c->carry = c->status; break;
	case 0x034: sum(c, &c->a, c->a + *m); break;
	case 0x03C: c->count = c->a, c->part = 0; break;
	case 0x040: c->x = c->a; break;
	case 0x045:
		if (!c->carry || c->a > 9) {
			c->a = (c->a + 10) & NIBBLE, c->carry = 0;
		}
		break;
	case 0x046:
		if (c->carry || c->a > 9) {
			c->a = (c->a + 6) & NIBBLE, c->carry = 1;
		}
		break;
	case 0x04C: c->carry = 0; break;
	case 0x04F: c->carry = 1; break;
	case 0x050: c->y = c->a; break;
	case 0x054: up(c, &c->y); break;
	case 0x058: sum(c, &c->y, c->y + c->a); break;
	case 0x060: c->b = c->a; break;
	case 0x064: up(c, &c->b); break;
	case 0x090: pinSet(c, c->y, true); break;
	case 0x094: c->status = c->pins >> c->y & 1; break;
	case 0x0A0: c->seen[1] = 1; break;
	case 0x0A1: c->counting = 1; break;
	case 0x0A2: c->seen[0] = 1; break;
	case 0x0A4: c->allowed = 1; break;
	case 0x0A5: c->timerSeen = 1; break;
	case 0x110: case 0x111: *m = c->a, up(c, &c->y), exchange(c, c->op & 1); break;
	case 0x114: case 0x115: *m = c->a, down(c, &c->y), exchange(c, c->op & 1); break;
	case 0x118: c->a = c->y; break;
	case 0x120: c->a |= c->b; break;
	case 0x124: c->status = c->a != *m; break;
	case 0x1A0: c->status = c->seen[1]; break;
	case 0x1A1: c->status = c->lines[1]; break;
	case 0x1A2: c->status = c->seen[0]; break;
	case 0x1A3: c->status = c->lines[0]; break;
	case 0x1A5: c->status = c->timerSeen; break;
	case 0x224: {
		uint8_t const low = c->a & 1;
		c->a = (uint8_t) (c->a >> 1 | c->carry << 3), c->carry = low;
		break;
	}
	case 0x225: {
		unsigned const all = (unsigned) c->a << 1 | c->carry;
		c->a = all & NIBBLE, c->carry = all >> 4 & 1;
		break;
	}
	case 0x230: sum(c, &c->a, *m + 16u - c->a - (c->carry ^ 1)), c->carry = c->status; break;
	case 0x234: c->status = c->a <= *m; break;
	case 0x23C: c->a = c->count; break;
	case 0x240: c->a = c->otherX; break;
	case 0x244: c->a = (uint8_t) -c->a & NIBBLE; break;
	case 0x24F: c->status = c->carry; break;
	case 0x250: c->a = c->otherY; break;
	case 0x254: down(c, &c->y); break;
	case 0x258: sum(c, &c->y, c->y + 16u - c->a); break;
	case 0x260: c->a = c->b; break;
	case 0x267: down(c, &c->b); break;
	case 0x290: pinSet(c, c->y, false); break;
	case 0x2A0: c->seen[1] = 0; break;
	case 0x2A1: c->counting = 0; break;
	case 0x2A2: c->seen[0] = 0; break;
	case 0x2A4: c->allowed = 0; break;
	case 0x2A5: c->timerSeen = 0; break;
	case 0x320: c->b ^= NIBBLE; break;
	case 0x324: c->status = c->b != *m; break;
	case 0x3A4: c->allowed = 1, pop(c); break;
	case 0x3A7: pop(c); break;
	default: break;
	}
}

static void small(struct Alpha8201* c, const uint8_t* rom) {  // those with a number of two or three bits
	uint8_t* const m = cell(c);
	unsigned const n = c->op & 7, bit = c->op & 3;
	switch (c->op & 0x3FC) {
	case 0x0C0: case 0x0C4: c->a = portRead(c, n); break;
	case 0x0E0: case 0x0E4: c->b = portRead(c, n); break;
	case 0x2C0: case 0x2C4: portWrite(c, n, c->a); break;
	case 0x2E0: case 0x2E4: portWrite(c, n, c->b); break;
	case 0x360: case 0x364: c->pc = tableAt(c) & PC_MASK; break;
	case 0x368: case 0x36C: pattern(c, rom); break;
	case 0x000: exchange(c, bit); break;
	case 0x004: *m |= (uint8_t) (1 << bit); break;
	case 0x008: c->a = *m, exchange(c, bit); break;
	case 0x020: c->b = *m, exchange(c, bit); break;
	case 0x0D0: pinSet(c, bit, true); break;
	case 0x200: c->status = *m >> bit & 1; break;
	case 0x204: *m &= (uint8_t) ~(1 << bit); break;
	case 0x208: case 0x220: {
		uint8_t *const r = c->op & 0x20 ? &c->b : &c->a, old = *r;
		*r = *m, *m = old;
		exchange(c, bit);
		break;
	}
	case 0x2D0: pinSet(c, bit, false); break;
	default: single(c); break;
	}
}

static void step(struct Alpha8201* c, const uint8_t* rom) {
	enum { UPPER = 0x340, UPPER_MASK = 0x7E0, NOT_TAKEN = 0x400 };
	if ((c->before & UPPER_MASK) == UPPER) {  // the upper part of an address counts one instruction later
		c->pc = (uint16_t) (((unsigned) c->upper << 6 | (c->pc & LOW)) & PC_MASK);
	}
	c->before = c->op;
	if (c->allowed && (c->asked || c->timerAsked) && !c->blocked) {
		interrupt(c);
	}
	c->blocked = 0;
	c->op = (uint16_t) word(rom, c->pc);
	unsigned const low = c->pc & LOW, bit = low == LOW >> 1 ? 1 : low == LOW ? 0 : ((low << 1 ^ low) & 0x20) == 0;
	c->pc = (uint16_t) ((c->pc & ~(unsigned) LOW) | ((low << 1 | bit) & LOW));    // the lower part counts as a shift register does
	cycle(c);
	uint8_t const number = turned(c->op & 15);
	switch (c->op & 0x3F0) {
	case 0x1C0: case 0x1D0: case 0x1E0: case 0x1F0:
		if (c->status) {
			c->pc = (uint16_t) ((c->pc & ~(unsigned) LOW) | (c->op & LOW));
		}
		c->status = 1;
		break;
	case 0x3C0: case 0x3D0: case 0x3E0: case 0x3F0:
		if (c->status) {
			c->blocked = 1;
			push(c);
			c->pc = c->op & LOW;
		}
		c->status = 1;
		break;
	case 0x340: case 0x350:
		if (c->status) {
			c->blocked = 1, c->upper = c->op & 0x1F;
		} else {
			c->op |= NOT_TAKEN;
		}
		break;
	case 0x010: *cell(c) = number, up(c, &c->y); break;
	case 0x070: c->a = number; break;
	case 0x080: sum(c, &c->a, c->a + number); break;
	case 0x0F0: {
		uint8_t *const m = c->ram + (0xC0 | (c->op & 15)), old = c->a;
		c->a = *m, *m = old;
		break;
	}
	case 0x140: c->x = number; break;
	case 0x150: c->y = number; break;
	case 0x160: c->b = number; break;
	case 0x170: c->count = number, c->part = 0; break;
	case 0x210: c->status = number != *cell(c); break;
	case 0x270: c->status = c->a <= number; break;
	case 0x280: c->status = c->y != number; break;
	default: small(c, rom); break;
	}
}

// --- Its outside ---

void alpha8201Power(struct Alpha8201* c) {
	memset(c, 0, sizeof(*c));
	c->pc = PC_MASK, c->status = 1;
	c->seen[0] = c->seen[1] = c->timerSeen = 1;
	c->pins = 0xFFFF;
	memset(c->ports, NIBBLE, 6);
	wiresSet(c);
}

void alpha8201Run(struct Alpha8201* c, const uint8_t* rom, int64_t until) {
	while (c->clock < until) {
		step(c, rom);
	}
}

void alpha8201Go(struct Alpha8201* c, bool on) {
	if (on && !c->lines[0] && !c->seen[0]) {
		c->asked = c->seen[0] = 1;
	}
	c->lines[0] = on;
}

void alpha8201Bus(struct Alpha8201* c, bool its) {
	c->bus = its;
	sharedWrite(c);
}

void alpha8201Loaded(struct Alpha8201* c) {  // a state from elsewhere may hold anything
	c->pc &= PC_MASK, c->address &= ALPHA8201_SHARED - 1, c->upper &= 0x1F;
	c->a &= NIBBLE, c->b &= NIBBLE, c->x &= NIBBLE, c->y &= NIBBLE, c->otherX &= NIBBLE, c->otherY &= NIBBLE;
	c->status &= 1, c->carry &= 1, c->count &= NIBBLE, c->part &= 0x3F;
	for (unsigned i = 0; i < 8; i++) {
		c->ports[i] &= NIBBLE;
	}
	for (unsigned i = 0; i < sizeof(c->ram); i++) {
		c->ram[i] &= NIBBLE;
	}
}
