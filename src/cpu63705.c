/* Copyright (c) Aaron Giles, Vas Crabb, Olivier Galibert
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's cpu/m6805/hd6305.cpp, m6805.cpp and 6805ops.hxx (BSD-3-Clause). */

#include "cpu63705.h"

#include <string.h>

enum { C = 1, Z = 2, N = 4, I = 8, H = 16 };
enum { STACK_LOW = 0x100, STACK_HIGH = 0x17F, RAM = 0x40, RAM_SIZE = 0x180 };
enum { VECTOR_RESET = 0x1FFE, VECTOR_NMI = 0x1FFC, VECTOR_SWI = 0x1FFA, SERVES = 11 };

static const uint8_t cycles[256] = {
	5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5,
	5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5,
	3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3,
	5, 4, 4, 5, 5, 4, 5, 5, 5, 5, 5, 4, 5, 4, 4, 5,
	2, 4, 11, 2, 2, 4, 2, 2, 2, 2, 2, 4, 2, 2, 4, 2,
	2, 4, 4, 2, 2, 4, 2, 2, 2, 2, 2, 4, 2, 2, 4, 2,
	6, 4, 4, 6, 6, 4, 6, 6, 6, 6, 6, 4, 6, 5, 4, 6,
	5, 4, 4, 5, 5, 4, 5, 5, 5, 5, 5, 4, 5, 4, 4, 5,
	9, 6, 4, 11, 4, 4, 4, 4, 4, 4, 4, 4, 4, 2, 4, 4,
	4, 4, 4, 4, 4, 4, 4, 2, 1, 1, 2, 2, 2, 1, 4, 2,
	2, 2, 2, 2, 2, 2, 2, 4, 2, 2, 2, 2, 4, 6, 2, 4,
	3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 2, 6, 3, 3,
	4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 3, 7, 4, 4,
	5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 4, 7, 5, 5,
	4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 3, 6, 4, 4,
	3, 3, 3, 3, 3, 3, 3, 4, 3, 3, 3, 3, 2, 6, 3, 4,
};  // (what isn't an instruction is given 4)

// --- Its memory ---

static uint8_t read(const struct Arc63705* p, const struct Arc63705Bus* b, uint16_t at) {
	unsigned const in = at - (unsigned) RAM;
	if (in < RAM_SIZE) {
		return p->ram[in];
	}
	const uint8_t* const page = b->read[at >> 8];
	return page ? page[at & 0xFF] : b->readOther(at);
}
static void write(struct Arc63705* p, const struct Arc63705Bus* b, uint16_t at, uint8_t data) {
	unsigned const in = at - (unsigned) RAM;
	if (in < RAM_SIZE) {
		p->ram[in] = data;
	} else {
		b->writeOther(at, data);
	}
}
static uint8_t next(struct Arc63705* p, const struct Arc63705Bus* b) {
	return read(p, b, p->pc++);
}
static uint16_t word(const struct Arc63705* p, const struct Arc63705Bus* b, uint16_t at) {
	return (uint16_t) (read(p, b, at) << 8 | read(p, b, (uint16_t) (at + 1)));
}
static void push(struct Arc63705* p, const struct Arc63705Bus* b, uint8_t data) {
	write(p, b, p->sp, data);
	p->sp = p->sp == STACK_LOW ? STACK_HIGH : p->sp - 1;
}
static uint8_t pull(struct Arc63705* p, const struct Arc63705Bus* b) {
	p->sp = p->sp == STACK_HIGH ? STACK_LOW : p->sp + 1;
	return read(p, b, p->sp);
}
static void pushPc(struct Arc63705* p, const struct Arc63705Bus* b) {
	push(p, b, (uint8_t) p->pc);
	push(p, b, (uint8_t) (p->pc >> 8));
}
static void pullPc(struct Arc63705* p, const struct Arc63705Bus* b) {
	unsigned const high = pull(p, b);
	p->pc = (uint16_t) (high << 8 | pull(p, b));
}
static void leaves(struct Arc63705* p, const struct Arc63705Bus* b, uint16_t vector) {  // for an interrupt's routine
	pushPc(p, b);
	push(p, b, p->x), push(p, b, p->a), push(p, b, p->cc);
	p->cc |= I;
	p->pc = word(p, b, vector);
}

// --- Its instructions ---

static uint8_t signs(struct Arc63705* p, unsigned value) {
	p->cc = (uint8_t) ((p->cc & ~(N | Z)) | (value & 0x80 ? N : 0) | (value & 0xFF ? 0 : Z));
	return (uint8_t) value;
}
static void carry(struct Arc63705* p, bool set) {
	p->cc = (uint8_t) ((p->cc & ~C) | (set ? C : 0));
}
static uint8_t subtract(struct Arc63705* p, unsigned from, unsigned what) {
	unsigned const is = from - what;
	carry(p, is & 0x100);
	return signs(p, is);
}
static void add(struct Arc63705* p, unsigned what, unsigned more) {
	unsigned const is = p->a + what + more;
	p->cc = (uint8_t) ((p->cc & ~H) | ((p->a ^ what ^ is) & 0x10 ? H : 0));
	carry(p, is & 0x100);
	p->a = signs(p, is);
}

static uint8_t change(struct Arc63705* p, unsigned what, uint8_t is) {  // the instructions that change a register or a byte of memory
	unsigned const old = p->cc & C;
	switch (what) {
	case 0x0: return subtract(p, 0, is);                                // NEG
	case 0x3: carry(p, true); return signs(p, (uint8_t) ~is);           // COM
	case 0x4: carry(p, is & 1); return signs(p, is >> 1);               // LSR
	case 0x6: carry(p, is & 1); return signs(p, is >> 1 | old << 7);    // ROR
	case 0x7: carry(p, is & 1); return signs(p, is >> 1 | (is & 0x80)); // ASR
	case 0x8: carry(p, is & 0x80); return signs(p, (uint8_t) (is << 1));  // LSL
	case 0x9: carry(p, is & 0x80); return signs(p, (uint8_t) (is << 1 | old));  // ROL
	case 0xA: return signs(p, (uint8_t) (is - 1));                      // DEC
	case 0xC: return signs(p, (uint8_t) (is + 1));                      // INC
	case 0xD: return signs(p, is);                                      // TST
	case 0xF: return signs(p, 0);                                       // CLR
	default: return is;
	}
}
static bool isChange(unsigned what) {
	return !(0x4826 >> what & 1);                                       // (1, 2, 5, B and E aren't instructions)
}

static bool branches(const struct Arc63705* p, unsigned which) {
	bool is;
	switch (which >> 1) {
	case 0: is = true; break;
	case 1: is = !(p->cc & (C | Z)); break;
	case 2: is = !(p->cc & C); break;
	case 3: is = !(p->cc & Z); break;
	case 4: is = !(p->cc & H); break;
	case 5: is = !(p->cc & N); break;
	case 6: is = !(p->cc & I); break;
	default: is = false; break;                                         // (its first pin, which nothing holds)
	}
	return is != (which & 1);
}

static void one(struct Arc63705* p, const struct Arc63705Bus* b, unsigned op) {
	uint16_t at;
	switch (op >> 4) {
	case 0x0: {                                                         // BRSET, BRCLR
		unsigned const is = read(p, b, next(p, b)) >> (op >> 1 & 7) & 1;
		int8_t const by = (int8_t) next(p, b);
		carry(p, is);
		p->pc = (uint16_t) (p->pc + (is != (op & 1) ? by : 0));
		return;
	}
	case 0x1: {                                                         // BSET, BCLR
		uint8_t const to = next(p, b), is = read(p, b, to), bit = (uint8_t) (1u << (op >> 1 & 7));
		write(p, b, to, op & 1 ? is & (uint8_t) ~bit : is | bit);
		return;
	}
	case 0x2: {
		int8_t const by = (int8_t) next(p, b);
		p->pc = (uint16_t) (p->pc + (branches(p, op & 15) ? by : 0));
		return;
	}
	case 0x3: case 0x6: case 0x7:
		if (isChange(op & 15)) {
			at = op >> 4 == 7 ? p->x : (uint16_t) (next(p, b) + (op >> 4 == 6 ? p->x : 0));
			uint8_t const is = (op & 15) == 0xF ? 0 : read(p, b, at), to = change(p, op & 15, is);
			if ((op & 15) != 0xD) {
				write(p, b, at, to);
			}
		}
		return;
	case 0x4: p->a = isChange(op & 15) ? change(p, op & 15, p->a) : p->a; return;
	case 0x5: p->x = isChange(op & 15) ? change(p, op & 15, p->x) : p->x; return;
	case 0x8:
		if (op == 0x80) {                                               // RTI
			p->cc = pull(p, b), p->a = pull(p, b), p->x = pull(p, b);
			pullPc(p, b);
		} else if (op == 0x81) {                                        // RTS
			pullPc(p, b);
		} else if (op == 0x83) {                                        // SWI
			leaves(p, b, VECTOR_SWI);
		}
		return;
	case 0x9:
		switch (op & 15) {
		case 0x7: p->x = p->a; break;
		case 0x8: case 0x9: carry(p, op & 1); break;
		case 0xA: p->cc &= (uint8_t) ~I; break;
		case 0xB: p->cc |= I; break;
		case 0xC: p->sp = STACK_HIGH; break;
		case 0xF: p->a = p->x; break;
		default: break;
		}
		return;
	case 0xA: at = 0; break;
	case 0xB: at = next(p, b); break;
	case 0xC: case 0xD:
		at = word(p, b, p->pc), p->pc += 2;
		at = (uint16_t) (at + (op >> 4 == 0xD ? p->x : 0));
		break;
	case 0xE: at = (uint16_t) (next(p, b) + p->x); break;
	default: at = p->x; break;
	}
	bool const isValue = op >> 4 == 0xA;
	unsigned value = 0;
	if (!(0xB080 >> (op & 15) & 1)) {                                   // (7, C, D and F read nothing)
		value = isValue ? next(p, b) : read(p, b, at);
	}
	switch (op & 15) {
	case 0x0: p->a = subtract(p, p->a, value); break;
	case 0x1: subtract(p, p->a, value); break;
	case 0x2: p->a = subtract(p, p->a, value + (p->cc & C)); break;
	case 0x3: subtract(p, p->x, value); break;
	case 0x4: p->a = signs(p, p->a & value); break;
	case 0x5: signs(p, p->a & value); break;
	case 0x6: p->a = signs(p, value); break;
	case 0x7:
		if (!isValue) {
			write(p, b, at, signs(p, p->a));
		}
		break;
	case 0x8: p->a = signs(p, p->a ^ value); break;
	case 0x9: add(p, value, p->cc & C); break;
	case 0xA: p->a = signs(p, p->a | value); break;
	case 0xB: add(p, value, 0); break;
	case 0xC: p->pc = isValue ? p->pc : at; break;
	case 0xD: {
		int8_t const by = isValue ? (int8_t) next(p, b) : 0;            // (BSR)
		pushPc(p, b);
		p->pc = isValue ? (uint16_t) (p->pc + by) : at;
		break;
	}
	case 0xE: p->x = signs(p, value); break;
	default:
		if (!isValue) {
			write(p, b, at, signs(p, p->x));
		}
		break;
	}
}

// --- From outside ---

void arc63705Reset(struct Arc63705* p, const struct Arc63705Bus* b) {
	p->a = p->x = 0, p->cc = I;
	p->sp = STACK_HIGH;
	p->asks = 0;
	p->pc = word(p, b, VECTOR_RESET);
}

void arc63705Power(struct Arc63705* p, const struct Arc63705Bus* b) {
	memset(p, 0, sizeof(*p));
	arc63705Reset(p, b);
}

static void serve(struct Arc63705* p, const struct Arc63705Bus* b) {
	static const uint16_t vectors[ARC_63705_NMI] = { 0x1FF8, 0x1FEC, 0x1FEA, 0x1FF6, 0x1FF4, 0x1FF2, 0x1FF0, 0x1FEE };
	if (p->asks >> ARC_63705_NMI & 1) {
		p->asks &= (uint16_t) ~(1u << ARC_63705_NMI);
		leaves(p, b, VECTOR_NMI);
		p->clock += SERVES;
	} else if (!(p->cc & I)) {
		unsigned which = 0;
		while (!(p->asks >> which & 1)) {
			which++;
		}
		p->asks &= (uint16_t) ~(1u << which);
		leaves(p, b, vectors[which]);
		p->clock += SERVES;
	}
}

void arc63705Run(struct Arc63705* p, const struct Arc63705Bus* b, int64_t until) {
	if (p->held) {
		p->clock = p->clock < until ? until : p->clock;
		return;
	}
	while (p->clock < until) {
		if (p->asks) {
			serve(p, b);
		}
		unsigned const op = next(p, b);
		one(p, b, op);
		p->clock += cycles[op];
	}
}

void arc63705Loaded(struct Arc63705* p) {
	p->clock = p->clock < 0 || p->clock > 1000000 ? 0 : p->clock;
	p->sp = p->sp < STACK_LOW || p->sp > STACK_HIGH ? STACK_HIGH : p->sp;
	p->asks &= (2u << ARC_63705_NMI) - 1;
	p->held = p->held != 0;
	memset(p->spare, 0, sizeof(p->spare));
}
