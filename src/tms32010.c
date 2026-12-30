/* Copyright (c) Tony La Porta
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's devices/cpu/tms320c1x/tms320c1x.cpp (BSD-3-Clause), and Texas Instruments' TMS32010 user's guide. */

#include "tms32010jit.h"
#include "board.h"

#include <string.h>

#define INTO inline __attribute__((always_inline))

// The status register. The bits that nothing is behind read as ones.
enum { OVERFLOWS = 0x8000, SATURATES = 0x4000, MASKED = 0x2000, POINTER = 0x0100, PAGE = 0x0001, ONES = 0x1EFE };
enum { VECTOR = 2, INTERRUPT_CYCLES = 3, COUNTS = 0x01FF };  // (the auxiliary registers count in their lower nine bits)

static INTO void push(struct Tms32010* p, const struct Tms32010Bus* b, uint16_t x) {
	p->stack[0] = p->stack[1], p->stack[1] = p->stack[2], p->stack[2] = p->stack[3], p->stack[3] = x & b->mask;
}

static INTO uint16_t pull(struct Tms32010* p) {
	uint16_t const x = p->stack[3];
	p->stack[3] = p->stack[2], p->stack[2] = p->stack[1], p->stack[1] = p->stack[0];
	return x;
}

static INTO uint16_t* pointer(struct Tms32010* p) {
	return &p->ar[p->status & POINTER ? 1 : 0];
}

static INTO void counts(struct Tms32010* p, int by) {
	uint16_t* const ar = pointer(p);
	*ar = (uint16_t) ((*ar & ~COUNTS) | ((*ar + by) & COUNTS));
}

// The address that an instruction names: a place in the page, or where an auxiliary register points. This is counted on after that, and the
// other may take its place (unless next is false).
static INTO unsigned address(struct Tms32010* p, unsigned op, unsigned page, bool next) {
	if (!(op & 0x80)) {
		return page << 7 | (op & 0x7F);
	}
	unsigned const at = *pointer(p) & 0xFF;
	if (op & 0x30) {
		counts(p, (op >> 5 & 1) - (op >> 4 & 1));
	}
	if (next && !(op & 8)) {
		p->status = (uint16_t) (op & 1 ? p->status | POINTER : p->status & ~POINTER);
	}
	return at;
}

static INTO uint16_t get(const struct Tms32010* p, const struct Tms32010Bus* b, unsigned at) {
	return at < b->words ? p->ram[at] : 0;
}

static INTO void put(struct Tms32010* p, const struct Tms32010Bus* b, unsigned at, uint16_t data) {
	if (at < b->words) {
		p->ram[at] = data;
	}
}

static INTO uint16_t fetch(struct Tms32010* p, const struct Tms32010Bus* b, unsigned op) {
	return get(p, b, address(p, op, p->status & PAGE, true));
}

static INTO void store(struct Tms32010* p, const struct Tms32010Bus* b, unsigned op, uint16_t data) {
	put(p, b, address(p, op, p->status & PAGE, true), data);
}

static INTO void sum(struct Tms32010* p, uint32_t result, bool over) {
	if (over) {
		p->status |= OVERFLOWS;
		result = !(p->status & SATURATES) ? result : p->acc >> 31 ? 0x80000000 : 0x7FFFFFFF;
	}
	p->acc = result;
}

static INTO void add(struct Tms32010* p, uint32_t x) {
	uint32_t const y = p->acc + x;
	sum(p, y, (~(p->acc ^ x) & (p->acc ^ y)) >> 31);
}

static INTO void subtract(struct Tms32010* p, uint32_t x) {
	uint32_t const y = p->acc - x;
	sum(p, y, ((p->acc ^ x) & (p->acc ^ y)) >> 31);
}

static INTO uint32_t shifted(uint16_t x, unsigned by) {
	return (uint32_t) (int32_t) (int16_t) x << by;
}

// To its upper half. MAME sees an overflow whenever the sum is negative and what was there wasn't, and saturates the upper half alone.
static INTO void addHigh(struct Tms32010* p, uint16_t x) {
	if (!arcMameLike) {
		add(p, (uint32_t) x << 16);
		return;
	}
	uint32_t const y = p->acc + ((uint32_t) x << 16);
	bool const over = (~p->acc & y) >> 31;
	p->status |= over ? OVERFLOWS : 0;
	p->acc = over && p->status & SATURATES ? (p->acc & 0xFFFF) | 0x7FFF0000 : y;
}

// A step of a division
static INTO void divide(struct Tms32010* p, uint16_t x) {
	uint32_t const by = (uint32_t) x << 15, y = p->acc - by;
	if (!arcMameLike && ((p->acc ^ by) & (p->acc ^ y)) >> 31) {  // (MAME's test is never true)
		p->status |= OVERFLOWS;
	}
	p->acc = y >> 31 ? p->acc << 1 : (y << 1) + 1;
}

static INTO uint32_t multiplied(uint16_t x, uint16_t y) {
	uint32_t const z = (uint32_t) ((int16_t) x * (int16_t) y);
	return z == 0x40000000 ? 0xC0000000 : z;  // (the one product that the multiplier has no room for)
}

static INTO unsigned branch(struct Tms32010* p, const struct Tms32010Bus* b, bool takes) {
	p->pc = takes ? b->program[p->pc & b->mask] : p->pc + 1;
	return takes || !arcMameLike ? 2 : 1;  // (it reads both of its words in any case: two cycles. MAME has one where it doesn't branch)
}

static INTO unsigned branches(struct Tms32010* p, const struct Tms32010Bus* b, unsigned op) {
	int32_t const acc = (int32_t) p->acc;
	bool takes;
	switch (op >> 8) {
	case 0xF4:
		takes = *pointer(p) & COUNTS;
		counts(p, -1);
		return branch(p, b, takes);
	case 0xF5:
		takes = p->status & OVERFLOWS;
		p->status &= (uint16_t) ~OVERFLOWS;
		return branch(p, b, takes);
	case 0xF6:
		return branch(p, b, b->bio());
	case 0xF8:
		push(p, b, p->pc + 1);
		return branch(p, b, true);
	case 0xF9:
		return branch(p, b, true);
	case 0xFA:
		return branch(p, b, acc < 0);
	case 0xFB:
		return branch(p, b, acc <= 0);
	case 0xFC:
		return branch(p, b, acc > 0);
	case 0xFD:
		return branch(p, b, acc >= 0);
	case 0xFE:
		return branch(p, b, acc);
	case 0xFF:
		return branch(p, b, !acc);
	default:
		return 1;
	}
}

// Those without an operand
static INTO unsigned plain(struct Tms32010* p, const struct Tms32010Bus* b, unsigned op) {
	switch (op & 0x1F) {
	case 0x01:
		p->status |= MASKED;
		return 1;
	case 0x02:
		p->status &= (uint16_t) ~MASKED;
		p->puts = 1;
		return 1;
	case 0x08:
		if (p->acc >> 31) {
			p->acc = 0 - p->acc;
			p->acc -= p->acc == 0x80000000 && p->status & SATURATES;
		}
		return 1;
	case 0x09:
		p->acc = 0;
		return 1;
	case 0x0A:
		p->status &= (uint16_t) ~SATURATES;
		return 1;
	case 0x0B:
		p->status |= SATURATES;
		return 1;
	case 0x0C:
		push(p, b, p->pc);
		p->pc = (uint16_t) p->acc & b->mask;
		return 2;
	case 0x0D:
		p->pc = pull(p);
		return 2;
	case 0x0E:
		p->acc = p->product;
		return 1;
	case 0x0F:
		add(p, p->product);
		return 1;
	case 0x10:
		subtract(p, p->product);
		return 1;
	case 0x1C:
		push(p, b, (uint16_t) p->acc);
		return 2;
	case 0x1D:
		p->acc = pull(p);
		return 2;
	default:
		return 1;
	}
}

static INTO unsigned moves(struct Tms32010* p, const struct Tms32010Bus* b, unsigned op) {
	unsigned at;
	switch (op >> 8) {
	case 0x60:
		addHigh(p, fetch(p, b, op));
		return 1;
	case 0x61:
		add(p, fetch(p, b, op));
		return 1;
	case 0x62:
		subtract(p, (uint32_t) fetch(p, b, op) << 16);
		return 1;
	case 0x63:
		subtract(p, fetch(p, b, op));
		return 1;
	case 0x64:
		divide(p, fetch(p, b, op));
		return 1;
	case 0x65:
		p->acc = (uint32_t) fetch(p, b, op) << 16;
		return 1;
	case 0x66:
		p->acc = fetch(p, b, op);
		return 1;
	case 0x67:
		store(p, b, op, b->program[p->acc & b->mask]);
		p->stack[0] = p->stack[1];                 // (it uses the stack for its own address)
		return 3;
	case 0x68:
		address(p, op, 0, true);
		return 1;
	case 0x69:
		at = address(p, op, p->status & PAGE, true);
		put(p, b, at + 1, get(p, b, at));
		return 1;
	case 0x6A:
		p->t = fetch(p, b, op);
		return 1;
	case 0x6B:
		at = address(p, op, p->status & PAGE, true);
		p->t = get(p, b, at);
		put(p, b, at + 1, p->t);
		add(p, p->product);
		return 1;
	case 0x6C:
		p->t = fetch(p, b, op);
		add(p, p->product);
		return 1;
	case 0x6D:
		p->product = multiplied(fetch(p, b, op), p->t);
		p->puts = 1;
		return 1;
	case 0x6E:
		p->status = (uint16_t) ((p->status & ~PAGE) | (op & 1));
		return 1;
	case 0x6F:
		at = fetch(p, b, op);
		p->status = (uint16_t) ((p->status & ~PAGE) | (at & 1));
		return 1;
	case 0x70: case 0x71:
		p->ar[op >> 8 & 1] = op & 0xFF;
		return 1;
	case 0x78:
		p->acc ^= fetch(p, b, op);
		return 1;
	case 0x79:
		p->acc &= fetch(p, b, op);
		return 1;
	case 0x7A:
		p->acc |= fetch(p, b, op);
		return 1;
	case 0x7B:
		at = get(p, b, address(p, op, p->status & PAGE, false));
		p->status = (uint16_t) ((p->status & MASKED) | (at & ~MASKED) | ONES);
		return 1;
	case 0x7C:
		at = p->status;
		put(p, b, address(p, op, 1, false), (uint16_t) at);  // (always to the second page)
		return 1;
	case 0x7D:
		at = fetch(p, b, op);
		if (b->table) {
			b->table((uint16_t) (p->acc & b->mask), (uint16_t) at);
		}
		p->stack[0] = p->stack[1];
		return 3;
	case 0x7E:
		p->acc = op & 0xFF;
		return 1;
	case 0x7F:
		return plain(p, b, op);
	default:
		return 1;
	}
}

static INTO unsigned doneBy(struct Tms32010* p, const struct Tms32010Bus* b, unsigned op) {
	unsigned const by = op >> 8 & 15;
	switch (op >> 12) {
	case 0x0:
		add(p, shifted(fetch(p, b, op), by));
		return 1;
	case 0x1:
		subtract(p, shifted(fetch(p, b, op), by));
		return 1;
	case 0x2:
		p->acc = shifted(fetch(p, b, op), by);
		return 1;
	case 0x3:
		if (by < 2) {
			unsigned const at = address(p, op, p->status & PAGE, true);
			put(p, b, at, p->ar[by]);              // (as it is after it has been counted on)
		} else if (by >> 1 == 4) {
			p->ar[by & 1] = fetch(p, b, op);
		}
		return 1;
	case 0x4:
		if (by & 8) {
			uint16_t const data = (uint16_t) fetch(p, b, op);
			if (b->out) {
				b->out(by & 7, data);
			}
		} else {
			store(p, b, op, b->in ? b->in(by) : 0xFFFF);
		}
		return 2;
	case 0x5:
		if (by & 8) {
			store(p, b, op, (uint16_t) (p->acc << (by & 7) >> 16));
		} else if (!by) {
			store(p, b, op, (uint16_t) p->acc);
		}
		return 1;
	case 0x6: case 0x7:
		return moves(p, b, op);
	case 0x8: case 0x9:
		p->product = (uint32_t) ((int16_t) p->t * ((int32_t) ((op & 0x1FFF) ^ 0x1000) - 0x1000));
		p->puts = 1;
		return 1;
	case 0xF:
		return branches(p, b, op);
	default:
		return 1;
	}
}

// One place for each upper byte: what doneBy asks of it is settled when this is compiled
static INTO unsigned step(struct Tms32010* p, const struct Tms32010Bus* b) {
	unsigned const op = b->program[p->pc & b->mask], low = op & 0xFF;
	p->pc = (p->pc + 1) & b->mask;
	p->puts = 0;
#define ONE(n) case (n): return doneBy(p, b, (n) << 8 | low);
#define FOUR(n) ONE(n) ONE((n) + 1) ONE((n) + 2) ONE((n) + 3)
#define SIXTEEN(n) FOUR(n) FOUR((n) + 4) FOUR((n) + 8) FOUR((n) + 12)
#define ALL(n) SIXTEEN(n) SIXTEEN((n) + 16) SIXTEEN((n) + 32) SIXTEEN((n) + 48)
	switch (op >> 8) {
	ALL(0) ALL(64) ALL(128) ALL(192)
	default: return 1;
	}
#undef ONE
#undef FOUR
#undef SIXTEEN
#undef ALL
}

void tms32010Run(struct Tms32010* p, const struct Tms32010Bus* b, int64_t until) {
	if (p->held) {
		p->clock = p->clock > until ? p->clock : until;
		return;
	}
	for (p->stops = 0; p->clock < until && !p->stops;) {
		if (!p->asks && tms32010JitRun(p, b, until)) {
			continue;
		}
		if (p->asks && !p->puts && !(p->status & MASKED)) {
			p->asks = 0;
			p->status |= MASKED;
			push(p, b, p->pc);
			p->pc = VECTOR;
			p->clock += INTERRUPT_CYCLES;
		}
		p->clock += step(p, b);
	}
}

void tms32010Reset(struct Tms32010* p) {
	p->pc = 0, p->acc = 0, p->asks = p->puts = 0;
	p->status = SATURATES | MASKED | ONES;
}

void tms32010Power(struct Tms32010* p) {
	memset(p, 0, sizeof(*p));
	tms32010Reset(p);
	tms32010JitForget();
}

void tms32010Loaded(struct Tms32010* p) {
	p->clock = p->clock < -100000000 || p->clock > 100000000 ? 0 : p->clock;
	tms32010JitForget();
	p->status |= ONES;
	p->asks &= 1, p->puts &= 1, p->held &= 1, p->stops = 0;
}
