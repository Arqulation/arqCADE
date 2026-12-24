/* Copyright (c) Aaron Giles, Vas Crabb
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's cpu/m6805/m6805.cpp, m68705.cpp and 6805ops.hxx (BSD-3-Clause), and Motorola's M6805 HMOS family user's manual. */

#include "cpu6805.h"

#include <string.h>

enum { C = 1, Z = 2, N = 4, I = 8, H = 16 };
enum { PIN = 1, TIMER = 2 };
enum { STACK_LOW = 0x60, STACK_HIGH = 0x7F, RAM = 0x10, ROM = 0x80 };
enum { VECTOR_TIMER = 8, VECTOR_PIN = 6, VECTOR_SWI = 4, VECTOR_RESET = 2 };  // down from the end of its addresses
enum { ASKS = 0x80, MASKED = 0x40, SOURCE = 0x30, CLEARS = 0x08 };  // the timer's control
enum { OPTION_FIXED = 0x40 };  // the options in its EPROM: the timer's set-up is theirs, not the program's
enum { SOURCE_CLOCK, SOURCE_GATED, SOURCE_NONE, SOURCE_PIN };

static const uint8_t cycles[256] = {
	10, 10, 10, 10, 10, 10, 10, 10, 10, 10, 10, 10, 10, 10, 10, 10,
	7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7,
	4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4,
	6, 4, 4, 6, 6, 4, 6, 6, 6, 6, 6, 4, 6, 6, 4, 6,
	4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4,
	4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4,
	7, 4, 4, 7, 7, 4, 7, 7, 7, 7, 7, 4, 7, 7, 4, 7,
	6, 4, 4, 6, 6, 4, 6, 6, 6, 6, 6, 4, 6, 6, 4, 6,
	9, 6, 4, 11, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4,
	4, 4, 4, 4, 4, 4, 4, 2, 2, 2, 2, 2, 2, 2, 4, 2,
	2, 2, 2, 2, 2, 2, 2, 4, 2, 2, 2, 2, 4, 8, 2, 4,
	4, 4, 4, 4, 4, 4, 4, 5, 4, 4, 4, 4, 3, 7, 4, 5,
	5, 5, 5, 5, 5, 5, 5, 6, 5, 5, 5, 5, 4, 8, 5, 6,
	6, 6, 6, 6, 6, 6, 6, 7, 6, 6, 6, 6, 5, 9, 6, 7,
	5, 5, 5, 5, 5, 5, 5, 6, 5, 5, 5, 5, 4, 8, 5, 6,
	4, 4, 4, 4, 4, 4, 4, 5, 4, 4, 4, 4, 3, 7, 4, 5,
};  // (what isn't an instruction is given 4)

static unsigned top(const struct Arc6805Bus* b) {
	return b->wide ? 0x1000 : 0x800;
}

static uint8_t options(const struct Arc6805Bus* b) {
	return b->program[b->wide ? 0xF38 : 0x784];
}

static uint8_t portMask(const struct Arc6805Bus* b, unsigned port) {
	return port == 2 && !b->wide ? 0x0F : 0xFF;  // (the small ones' port C has four pins)
}

// --- The timer ---

static unsigned source(const struct Arc6805* p, const struct Arc6805Bus* b) {
	return ((options(b) & OPTION_FIXED ? options(b) : p->control) & SOURCE) >> 4;
}

static void count(struct Arc6805* p, const struct Arc6805Bus* b, unsigned n) {
	unsigned const from = source(p, b), shift = (options(b) & OPTION_FIXED ? options(b) : p->control) & 7;
	if (from == SOURCE_NONE || from == SOURCE_PIN) {  // (nothing moves its pin on the boards here)
		return;
	}
	unsigned const sum = (p->divided & ((1u << shift) - 1)) + n, down = sum >> shift;
	bool const over = (p->timer ? p->timer : 256u) <= down;
	p->divided = sum & 0x7F;
	p->timer = (uint8_t) (p->timer - down);
	if (over) {
		p->control |= ASKS;
		p->waits |= p->control & MASKED ? 0 : TIMER;
	}
}

// --- Its memory ---

static void drive(const struct Arc6805* p, const struct Arc6805Bus* b, unsigned port) {
	if (b->out) {
		uint8_t const mask = portMask(b, port), driven = p->direction[port] & mask;
		// Port A only pulls down; its 1s are resistors.
		b->out(port, port == 0 ? p->latch[0] | (uint8_t) ~driven : p->latch[port], port == 0 ? driven & (uint8_t) ~p->latch[0] : driven);
	}
}

static uint8_t read(struct Arc6805* p, const struct Arc6805Bus* b, unsigned at) {
	at &= top(b) - 1;
	if (at >= ROM) {
		return at > (b->wide ? 0xF38u : 0x784u) && at < top(b) - 8 ? 0xFF : b->program[at];  // (the rest is Motorola's own)
	} else if (at >= RAM) {
		return p->ram[at - RAM];
	}
	switch (at) {
	case 0: case 1: case 2: {
		uint8_t const mask = portMask(b, at), driven = p->direction[at];
		return (uint8_t) ~mask | (((p->latch[at] & driven) | ((b->in ? b->in(at) : 0xFF) & (uint8_t) ~driven)) & mask);
	}
	case 3:
		return b->wide && b->in ? b->in(3) : 0xFF;
	case 8:
		return p->timer;
	case 9:
		return options(b) & OPTION_FIXED ? p->control | CLEARS : p->control & (uint8_t) ~CLEARS;
	default:
		return 0xFF;
	}
}

static void write(struct Arc6805* p, const struct Arc6805Bus* b, unsigned at, uint8_t data) {
	at &= top(b) - 1;
	if (at >= RAM && at < ROM) {
		p->ram[at - RAM] = data;
		return;
	}
	switch (at) {
	case 0: case 1: case 2: {
		uint8_t const change = (p->latch[at] ^ data) & portMask(b, at);
		p->latch[at] = data | (uint8_t) ~portMask(b, at);
		if (change & p->direction[at]) {
			drive(p, b, at);
		}
		break;
	}
	case 4: case 5: case 6:
		data &= portMask(b, at - 4);
		if (p->direction[at - 4] != data) {
			p->direction[at - 4] = data;
			drive(p, b, at - 4);
		}
		break;
	case 8:
		p->timer = data;
		break;
	case 9:
		p->divided = data & CLEARS ? 0 : p->divided;
		p->control = (p->control & data & ASKS) | (data & (uint8_t) ~(ASKS | CLEARS)) | (options(b) & OPTION_FIXED ? 0x10 : 0);
		p->waits = (uint8_t) ((p->waits & PIN) | ((p->control & (ASKS | MASKED)) == ASKS ? TIMER : 0));
		break;
	default:
		break;
	}
}

static uint8_t next(struct Arc6805* p, const struct Arc6805Bus* b) {
	return read(p, b, p->pc++);
}

static void push(struct Arc6805* p, uint8_t data) {
	p->ram[p->sp - RAM] = data;
	p->sp = p->sp == STACK_LOW ? STACK_HIGH : p->sp - 1;
}

static uint8_t pull(struct Arc6805* p) {
	p->sp = p->sp == STACK_HIGH ? STACK_LOW : p->sp + 1;
	return p->ram[p->sp - RAM];
}

static void pushPc(struct Arc6805* p) {
	push(p, (uint8_t) p->pc);
	push(p, (uint8_t) (p->pc >> 8));
}

static void pullPc(struct Arc6805* p) {
	p->pc = (uint16_t) (pull(p) << 8);
	p->pc |= pull(p);
}

static void vector(struct Arc6805* p, const struct Arc6805Bus* b, unsigned n) {
	p->pc = (uint16_t) (b->program[top(b) - n] << 8 | b->program[top(b) - n + 1]);
}

static void serve(struct Arc6805* p, const struct Arc6805Bus* b, unsigned n) {
	pushPc(p);
	push(p, p->x), push(p, p->a), push(p, p->cc | 0xE0);
	p->cc |= I;
	vector(p, b, n);
}

// --- Its instructions ---

static void flags(struct Arc6805* p, uint8_t r) {
	p->cc = (uint8_t) ((p->cc & ~(N | Z)) | (r & 0x80 ? N : 0) | (r ? 0 : Z));
}

static void carry(struct Arc6805* p, unsigned c) {
	p->cc = (uint8_t) ((p->cc & ~C) | (c ? C : 0));
}

static uint8_t subtract(struct Arc6805* p, unsigned from, unsigned what) {
	unsigned const r = from - what;
	flags(p, (uint8_t) r);
	carry(p, r & 0x100);
	return (uint8_t) r;
}

static void add(struct Arc6805* p, unsigned what, unsigned one) {
	unsigned const r = p->a + what + one;
	p->cc = (uint8_t) ((p->cc & ~H) | ((p->a ^ what ^ r) & 0x10 ? H : 0));
	flags(p, (uint8_t) r);
	carry(p, r & 0x100);
	p->a = (uint8_t) r;
}

// Rows 3 to 7: one value in, one out. False when nothing is written back
static bool change(struct Arc6805* p, unsigned op, uint8_t* value) {
	uint8_t const v = *value;
	unsigned const old = p->cc & C;
	uint8_t r;
	switch (op & 15) {
	case 0x0:
		*value = subtract(p, 0, v);
		return true;
	case 0x3:
		r = (uint8_t) ~v, carry(p, 1);
		break;
	case 0x4:
		r = v >> 1, carry(p, v & 1);
		break;
	case 0x6:
		r = (uint8_t) (v >> 1 | old << 7), carry(p, v & 1);
		break;
	case 0x7:
		r = (v >> 1) | (v & 0x80), carry(p, v & 1);
		break;
	case 0x8:
		r = (uint8_t) (v << 1), carry(p, v & 0x80);
		break;
	case 0x9:
		r = (uint8_t) (v << 1 | old), carry(p, v & 0x80);
		break;
	case 0xA:
		r = v - 1;
		break;
	case 0xC:
		r = v + 1;
		break;
	case 0xD:
		flags(p, v);
		return false;
	case 0xF:
		r = 0;
		break;
	default:  // (not an instruction)
		return false;
	}
	flags(p, r);
	*value = r;
	return true;
}

static bool taken(const struct Arc6805* p, unsigned op) {
	bool yes;
	switch (op >> 1 & 7) {
	case 0:
		yes = true;
		break;
	case 1:
		yes = !(p->cc & (C | Z));
		break;
	case 2:
		yes = !(p->cc & C);
		break;
	case 3:
		yes = !(p->cc & Z);
		break;
	case 4:
		yes = !(p->cc & H);
		break;
	case 5:
		yes = !(p->cc & N);
		break;
	case 6:
		yes = !(p->cc & I);
		break;
	default:
		yes = p->line;
		break;
	}
	return yes != (op & 1);
}

static void one(struct Arc6805* p, const struct Arc6805Bus* b, unsigned op) {
	unsigned at = 0;
	switch (op >> 4) {
	case 0x0: {  // BRSET, BRCLR
		uint8_t const v = read(p, b, next(p, b));
		int8_t const by = (int8_t) next(p, b);
		bool const set = v >> (op >> 1 & 7) & 1;
		carry(p, set);
		p->pc = (uint16_t) (p->pc + (set != (op & 1) ? by : 0));
		return;
	}
	case 0x1: {  // BSET, BCLR
		at = next(p, b);
		uint8_t const v = read(p, b, at), bit = (uint8_t) (1u << (op >> 1 & 7));
		write(p, b, at, op & 1 ? v & (uint8_t) ~bit : v | bit);
		return;
	}
	case 0x2: {
		int8_t const by = (int8_t) next(p, b);
		p->pc = (uint16_t) (p->pc + (taken(p, op) ? by : 0));
		return;
	}
	case 0x4:
		change(p, op, &p->a);
		return;
	case 0x5:
		change(p, op, &p->x);
		return;
	case 0x3: case 0x6: case 0x7: {
		at = op >> 4 == 3 ? next(p, b) : op >> 4 == 6 ? p->x + next(p, b) : p->x;
		uint8_t v = (op & 15) == 0xF ? 0 : read(p, b, at);
		if (change(p, op, &v)) {
			write(p, b, at, v);
		}
		return;
	}
	case 0x8:
		if (op == 0x80) {  // RTI
			p->cc = pull(p) & 0x1F, p->a = pull(p), p->x = pull(p);
			pullPc(p);
		} else if (op == 0x81) {
			pullPc(p);
		} else if (op == 0x83) {
			serve(p, b, VECTOR_SWI);
		}
		return;
	case 0x9:
		switch (op & 15) {
		case 0x7:
			p->x = p->a;
			break;
		case 0x8: case 0x9:
			carry(p, op & 1);
			break;
		case 0xA: case 0xB:
			p->cc = (uint8_t) ((p->cc & ~I) | (op & 1 ? I : 0));
			break;
		case 0xC:
			p->sp = STACK_HIGH;
			break;
		case 0xF:
			p->a = p->x;
			break;
		default:
			break;
		}
		return;
	case 0xA:
		at = p->pc++;
		break;
	case 0xB:
		at = next(p, b);
		break;
	case 0xC: case 0xD:
		at = (unsigned) next(p, b) << 8;
		at |= next(p, b);
		at += op >> 4 == 0xD ? p->x : 0;
		break;
	case 0xE:
		at = p->x + next(p, b);
		break;
	default:
		at = p->x;
		break;
	}
	bool const value = op >> 4 == 0xA;
	switch (op & 15) {
	case 0x0:
		p->a = subtract(p, p->a, read(p, b, at));
		break;
	case 0x1:
		subtract(p, p->a, read(p, b, at));
		break;
	case 0x2: {
		unsigned const old = p->cc & C;
		p->a = subtract(p, p->a, read(p, b, at) + old);
		break;
	}
	case 0x3:
		subtract(p, p->x, read(p, b, at));
		break;
	case 0x4:
		flags(p, p->a &= read(p, b, at));
		break;
	case 0x5:
		flags(p, p->a & read(p, b, at));
		break;
	case 0x6:
		flags(p, p->a = read(p, b, at));
		break;
	case 0x7:
		if (!value) {
			flags(p, p->a);
			write(p, b, at, p->a);
		}
		break;
	case 0x8:
		flags(p, p->a ^= read(p, b, at));
		break;
	case 0x9:
		add(p, read(p, b, at), p->cc & C);
		break;
	case 0xA:
		flags(p, p->a |= read(p, b, at));
		break;
	case 0xB:
		add(p, read(p, b, at), 0);
		break;
	case 0xC:
		p->pc = value ? p->pc : (uint16_t) at;
		break;
	case 0xD:
		if (value) {  // BSR
			int8_t const by = (int8_t) read(p, b, at);
			pushPc(p);
			p->pc = (uint16_t) (p->pc + by);
		} else {
			pushPc(p);
			p->pc = (uint16_t) at;
		}
		break;
	case 0xE:
		flags(p, p->x = read(p, b, at));
		break;
	default:
		if (!value) {
			flags(p, p->x);
			write(p, b, at, p->x);
		}
		break;
	}
}

// --- From outside ---

void arc6805Reset(struct Arc6805* p, const struct Arc6805Bus* b) {
	p->sp = STACK_HIGH;
	p->cc |= I;
	p->waits = 0;
	p->divided = 0x7F, p->timer = 0xFF, p->control = 0x7F;
	for (unsigned i = 0; i < 3; i++) {
		if (p->direction[i]) {
			p->direction[i] = 0;
			drive(p, b, i);
		}
	}
	vector(p, b, VECTOR_RESET);
}

void arc6805Power(struct Arc6805* p, const struct Arc6805Bus* b) {
	memset(p, 0, sizeof(*p));
	memset(p->latch, 0xFF, sizeof(p->latch));
	arc6805Reset(p, b);
}

void arc6805Line(struct Arc6805* p, bool low) {
	p->waits |= low && !p->line ? PIN : 0;  // (kept until it is served, whatever the pin does then)
	p->line = low;
}

void arc6805Run(struct Arc6805* p, const struct Arc6805Bus* b, int64_t until) {
	while (p->clock < until) {
		if (p->held) {
			p->clock = until;
			return;
		}
		if (p->waits && !(p->cc & I)) {
			bool const pin = p->waits & PIN;
			p->waits &= pin ? (uint8_t) ~PIN : 0xFF;
			serve(p, b, pin ? VECTOR_PIN : VECTOR_TIMER);
			p->clock += 11;
			count(p, b, 11);
		}
		unsigned const op = next(p, b);
		one(p, b, op);
		p->clock += cycles[op];
		count(p, b, cycles[op]);
	}
}

void arc6805Loaded(struct Arc6805* p) {
	p->clock = p->clock < 0 || p->clock > 100000 ? 0 : p->clock;
	p->sp = p->sp < STACK_LOW || p->sp > STACK_HIGH ? STACK_HIGH : p->sp;
	p->waits &= PIN | TIMER, p->line = p->line != 0, p->held = p->held != 0;
	p->divided &= 0x7F;
}
