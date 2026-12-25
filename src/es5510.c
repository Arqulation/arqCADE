/* Copyright (c) Christian Brunschen
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 * After MAME 0.289's devices/cpu/es5510/es5510.cpp (BSD-3-Clause); see LICENSES/BSD-3-Clause-MAME.txt. */

// The chip works on several instructions at once, and programs count on it. An instruction starts its memory cycle, which ends
// two instructions later; reads its product's operands, and then its sum's; and both results are kept in the next instruction, the
// product before that one reads anything and the sum after it has read its product's operands.
//
// Not as in MAME: a register of 16 bits, or the word from memory, is 24 bits to a sum as the others are, so that a carry out of
// it, and a zero, are what the sums of 24 bits say.

#include "es5510.h"

#include <string.h>

enum { WORD = 0xFFFFFF, MINUS = 0x800000, MOST = 0x7FFFFF };
enum { NEGATIVE = 0x80, CARRY = 0x40, OVER = 0x20, LESS = 0x10, ZERO = 8, NOT = 4, FLAGS = 0xF8 };
enum { ADD, SUB, ADDU, SUBU, CMP, AND, OR, XOR, ABS, MOV, ASL2, ASL8, LS15, DIFF, ASR, END };
enum { REG = 1, DELAY = 2 };                    // where a result goes
enum { READ, WRITE, DUMP, NOTHING };            // a memory cycle; the last, one with the I/O space that nothing is in
enum { FROM_DELAY, FROM_A, FROM_B, FROM_IO };   // and what its address counts from
enum {
	OUT_RIGHT = 240, OUT_LEFT, SUM_LOW, SUM_HIGH, MEMORY_WORD, LENGTH, BASE_A, BASE_B, BASE, SIGNAL, FLAGS_AT, MASK_AT,
	MINUS_ONE, LEAST, MAXIMUM, NIL
};

static struct Step {
	uint8_t a, b, c, d;     // the registers its operands are read from
	uint8_t to, toKind, product, productKind;
	uint8_t op, kind, from;
	bool skips, adds;
	bool plain;             // nobody asks for the flags of its sum
} step[ES5510_STEPS];
static bool looked;         // `plain` is right for the program as it is

static void decode(const struct Es5510* e, unsigned n) {
	static const uint8_t kinds[16] = {  // the sum's source and where it goes, and the product's, two bits each
#define KINDS(from, to, source, product) ((from) | (to) << 2 | (source) << 4 | (product) << 6)
		KINDS(1, 1, 1, 1), KINDS(1, 1, 1, 2), KINDS(1, 1, 1, 3), KINDS(1, 1, 2, 1), KINDS(1, 1, 2, 3), KINDS(1, 2, 1, 1), KINDS(1, 2, 2, 1), KINDS(1, 3, 1, 1),
		KINDS(1, 3, 2, 1), KINDS(2, 1, 1, 1), KINDS(2, 1, 1, 2), KINDS(2, 1, 1, 3), KINDS(2, 1, 2, 1), KINDS(2, 1, 2, 3), KINDS(2, 3, 1, 1), KINDS(2, 3, 2, 1),
#undef KINDS
	};
	static const uint8_t cycles[8][2] = {
		{ READ, FROM_DELAY }, { WRITE, FROM_DELAY }, { READ, FROM_A }, { WRITE, FROM_A }, { READ, FROM_B }, { DUMP, FROM_DELAY }, { READ, FROM_IO }, { WRITE, FROM_IO },
	};
	uint64_t const word = e->program[n];
	looked = false;
	uint8_t const kind = kinds[word >> 8 & 15], a = (uint8_t) (word >> 16), b = (uint8_t) (word >> 24), c = (uint8_t) (word >> 32), op = word >> 12 & 15;
	bool const delayed = (kind & 3) == DELAY, single = op >= ABS;
	step[n] = (struct Step) {
		.a = delayed && !single ? MEMORY_WORD : a, .b = delayed && single ? MEMORY_WORD : b, .c = (kind >> 4 & 3) == DELAY ? MEMORY_WORD : c,
		.d = (uint8_t) (word >> 40), .to = a, .toKind = kind >> 2 & 3, .product = c, .productKind = kind >> 6,
		.op = op, .kind = cycles[word >> 3 & 7][0], .from = cycles[word >> 3 & 7][1], .skips = word >> 7 & 1, .adds = word >> 6 & 1,
	};
}

// Whether something may ask for the flags of step n's sum, which is there from the middle of the next step on, before all of them are set anew
static bool asked(unsigned n) {
	if (step[n].skips && step[n].op != CMP) {
		return false;                           // (it doesn't set them)
	}
	for (unsigned k = n + 1; k + 1 < ES5510_STEPS; k++) {
		const struct Step *const s = &step[k], *const after = &step[k + 1];
		if (s->op == END || s->a == FLAGS_AT || s->b == FLAGS_AT || after->skips || after->c == FLAGS_AT || after->d == FLAGS_AT) {
			return true;
		}
		if (s->op == MOV || (s->skips && s->op != CMP)) {
			continue;
		}
		return !(s->op <= CMP || s->op == DIFF);  // (the others leave some as they were)
	}
	return true;
}

static void look(void) {
	for (unsigned n = 0; n < ES5510_STEPS; n++) {
		step[n].plain = !asked(n);
	}
	looked = true;
}

// --- Its registers ---

static inline int32_t extend(int32_t v) {  // 24 bits to 32
	return (int32_t) ((uint32_t) v << 8) >> 8;
}

static void showSum(struct Es5510* e) {
	bool const minus = e->sum < 0;
	e->r[SUM_LOW] = e->overflow ? (minus ? 0 : WORD) : (int32_t) (e->sum & WORD);
	e->r[SUM_HIGH] = e->overflow ? (minus ? MINUS : MOST) : (int32_t) (e->sum >> 24 & WORD);
}

static int64_t extended48(uint64_t v) {
	return (int64_t) (v << 16) >> 16;
}

static void special(struct Es5510* e, unsigned n, int32_t v) {
	switch (n) {
	case SUM_LOW:
		e->sum = extended48(((uint64_t) e->sum & UINT64_C(0xFFFFFF000000)) | (uint32_t) v);
		showSum(e);
		break;
	case SUM_HIGH:
		e->sum = extended48(((uint64_t) e->sum & WORD) | (uint64_t) (uint32_t) v << 24);
		e->overflow = false;
		showSum(e);
		break;
	case MEMORY_WORD:  // (read, it is the word from memory; written, the memory's size, by its lowest ones)
		e->memoryShift = 0;
		while (v >> e->memoryShift & 1) {
			e->memoryShift++;
		}
		e->memoryStep = 1 << e->memoryShift;
		e->memoryMask = WORD & ~(e->memoryStep - 1);
		e->r[BASE] &= e->memoryMask;
		break;
	case LENGTH: case BASE_A: case BASE_B: case BASE:
		e->r[n] = v;
		break;
	case SIGNAL:
		e->r[n] = v;
		e->productShift = v & 0x400000 ? 1 : 2;
		break;
	case FLAGS_AT:
		e->flags = v >> 16 & FLAGS;
		e->r[n] = e->flags << 16;
		break;
	case MASK_AT:
		e->mask = v >> 16 & (FLAGS | NOT);
		e->r[n] = e->mask << 16;
		break;
	default:
		if (n >= ES5510_IN - 1 && n <= OUT_LEFT) {
			e->r[n] = v & 0xFFFF00;
		}
		break;
	}
}

static inline void put(struct Es5510* e, unsigned n, int32_t v) {
	v &= WORD;
	if (__builtin_expect(n < 0xC0, 1)) {
		e->r[n] = v;
	} else {
		special(e, n, v);
	}
}

static inline void putOut(struct Es5510* e, int32_t v) {  // its upper 16 bits wait for a memory cycle that writes
	int16_t const word = (int16_t) (v >> 8);
	if (e->outs >= 2) {
		e->out[0] = e->out[1], e->out[1] = word;
	} else {
		e->out[e->outs++] = word;
	}
}

void es5510Power(struct Es5510* e) {
	memset(e, 0, sizeof(*e));
	e->memoryShift = 24, e->memoryStep = 0x1000000, e->productShift = 2;
	e->r[MINUS_ONE] = WORD, e->r[LEAST] = MINUS, e->r[MAXIMUM] = MOST;
	for (unsigned n = 0; n < ES5510_STEPS; n++) {
		decode(e, n);
	}
}

void es5510Halt(struct Es5510* e, bool halted) {
	e->halted = halted;
}

// --- The host's side ---

uint8_t es5510Read(const struct Es5510* e, unsigned n) {
	switch (n) {
	case 0x00: case 0x01: case 0x02:
		return (uint8_t) (e->latch >> 8 * (2 - n));
	case 0x03: case 0x04: case 0x05: case 0x06: case 0x07: case 0x08:
		return (uint8_t) (e->programLatch >> 8 * (8 - n));
	case 0x09: case 0x0A:
		return (uint8_t) (e->inLatch >> 8 * (0x0B - n));
	case 0x0C: case 0x0D:
		return (uint8_t) (e->outLatch >> 8 * (0x0E - n));
	case 0x0E:
		return 0xFF;
	case 0x0F: case 0x10: case 0x11:
		return (uint8_t) (e->addressLatch >> 8 * (0x11 - n));
	case 0x16:
		return 0x27;
	}
	return 0;
}

static void latch(uint32_t* to, unsigned n, uint8_t data) {  // n: 0 for the upper byte of three
	unsigned const shift = 8 * (2 - n);
	*to = (*to & ~(UINT32_C(0xFF) << shift)) | (uint32_t) data << shift;
}

void es5510Write(struct Es5510* e, unsigned n, uint8_t data) {
	switch (n) {
	case 0x00: case 0x01: case 0x02:
		latch(&e->latch, n, data);
		break;
	case 0x03: case 0x04: case 0x05: case 0x06: case 0x07: case 0x08:
		e->programLatch = (e->programLatch & ~(UINT64_C(0xFF) << 8 * (8 - n))) | (uint64_t) data << 8 * (8 - n);
		break;
	case 0x0C: case 0x0D: case 0x0E:
		latch(&e->outLatch, n - 0x0C, data);
		break;
	case 0x0F:
		latch(&e->addressLatch, 0, data);
		if (e->readsMemory) {
			e->inLatch = (uint32_t) (uint16_t) e->memory[e->addressLatch % ES5510_WORDS] << 8;
		} else {
			e->memory[e->addressLatch % ES5510_WORDS] = (int16_t) (e->outLatch >> 8);
		}
		break;
	case 0x10: case 0x11:
		latch(&e->addressLatch, n - 0x0F, data);
		break;
	case 0x12:
		if (data & 2) {
			memset(e->memory, 0, sizeof(e->memory));
		}
		break;
	case 0x14:
		e->readsMemory = data >> 7;
		break;
	case 0x80:
		if (data < ES5510_STEPS) {
			e->programLatch = e->program[data];
		}
		e->latch = (uint32_t) e->r[data];
		break;
	case 0xA0:
		put(e, data, (int32_t) e->latch);
		break;
	case 0xC0: case 0xE0:
		if (data < ES5510_STEPS) {
			e->program[data] = e->programLatch & UINT64_C(0xFFFFFFFFFFFF);
			decode(e, data);
		}
		if (n == 0xE0) {
			put(e, data, (int32_t) e->latch);
		}
		break;
	}
}

// --- Its program ---

static inline int32_t negated(int32_t v) {
	return -v & WORD;
}

static inline unsigned flagIf(unsigned flag, bool set) {
	return set ? flag : 0;
}

static inline int32_t added(int32_t a, int32_t b, unsigned* flags) {
	int32_t const sum = a + b, to = sum & WORD;
	bool const minus = to & MINUS, over = ~(a ^ b) & (a ^ to) & MINUS;
	*flags = (*flags & NOT) | flagIf(CARRY, sum > WORD) | flagIf(NEGATIVE, minus) | flagIf(ZERO, !to) | flagIf(OVER, over) | flagIf(LESS, over != minus);
	return to;
}

static inline int32_t limited(int32_t a, int32_t to, unsigned* flags) {
	if (!(*flags & OVER)) {
		return to;
	}
	*flags = (*flags & ~(unsigned) (NEGATIVE | ZERO)) | flagIf(NEGATIVE, a & MINUS);
	return a & MINUS ? MINUS : MOST;
}

static inline int32_t shifted(int32_t v, unsigned by, unsigned* flags) {
	int64_t const sum = (int64_t) extend(v) * (1 << by);
	bool const over = sum > MOST || sum < -MINUS;
	int32_t const to = over ? (v & MINUS ? MINUS : MOST) : (int32_t) (sum & WORD);
	*flags = (*flags & (LESS | NOT)) | flagIf(CARRY, v >> (24 - by) & 1) | flagIf(OVER, over) | flagIf(NEGATIVE, to & MINUS) | flagIf(ZERO, !to);
	return to;
}

static inline int32_t operate(unsigned op, int32_t a, int32_t b, unsigned* flags) {
	switch (op) {
	case ADD:
		return limited(a, added(a, b, flags), flags);
	case SUB:
		return limited(a, added(a, negated(b), flags), flags);
	case ADDU:
		return added(a, b, flags);
	case SUBU:
		return added(a, negated(b), flags);
	case CMP:
		added(a, negated(b), flags);
		return a;
	case AND: case OR: case XOR:
		a = op == AND ? a & b : op == OR ? a | b : a ^ b;
		*flags = (*flags & ~(unsigned) (NEGATIVE | ZERO)) | flagIf(NEGATIVE, a & MINUS) | flagIf(ZERO, !a);
		return a;
	case ABS:
		a = b & MINUS ? b ^ WORD : b;
		*flags = (*flags & (OVER | LESS | NOT)) | flagIf(CARRY, b & MINUS) | flagIf(ZERO, !a);
		return a;
	case MOV:
		return b;
	case ASL2:
		return shifted(b, 2, flags);
	case ASL8:
		return shifted(b, 8, flags);
	case LS15:
		*flags = (*flags & ~(unsigned) (NEGATIVE | CARRY)) | flagIf(CARRY, b & MINUS);
		return b << 15 & MOST;
	case DIFF:
		return added(MOST, negated(b), flags);
	case ASR:
		*flags = (*flags & ~(unsigned) (NEGATIVE | CARRY)) | flagIf(NEGATIVE, b & MINUS) | flagIf(CARRY, b & 1);
		return b >> 1 | (b & MINUS);
	}
	return 0;
}

static inline int32_t most(int64_t v) {
	return (int32_t) (v > MOST ? MOST : v < -MINUS ? -MINUS : v) & WORD;
}

// The same without the flags
static inline int32_t operatePlain(unsigned op, int32_t a, int32_t b) {
	switch (op) {
	case ADD: return most((int64_t) extend(a) + extend(b));
	case SUB: return most((int64_t) extend(a) + extend(negated(b)));
	case ADDU: return (a + b) & WORD;
	case SUBU: return (a - b) & WORD;
	case CMP: return a;
	case AND: return a & b;
	case OR: return a | b;
	case XOR: return a ^ b;
	case ABS: return b & MINUS ? b ^ WORD : b;
	case MOV: return b;
	case ASL2: return most((int64_t) extend(b) * 4);
	case ASL8: return most((int64_t) extend(b) * 256);
	case LS15: return b << 15 & MOST;
	case DIFF: return (MOST - b) & WORD;
	case ASR: return b >> 1 | (b & MINUS);
	}
	return 0;
}

static inline uint32_t addressOf(const struct Es5510* e, const struct Step* s, int32_t offset) {
	int32_t at = offset;
	if (__builtin_expect(s->from == FROM_DELAY, 1)) {
		int32_t const length = e->r[LENGTH] + e->memoryStep;
		at += e->r[BASE];
		if (at >= length) {
			at -= length;
			at = at >= length ? at % length : at;
		}
	} else {
		at += e->r[s->from == FROM_A ? BASE_A : BASE_B];
	}
	return (uint32_t) (at & e->memoryMask) >> e->memoryShift;
}

static void run(struct Es5510* e) {
	int32_t* const r = e->r;
	struct Es5510Ram last = e->ram[0], before = e->ram[1];
	bool plain = false;
	if (!looked) {
		look();
	}
	for (unsigned n = 0; n < ES5510_STEPS; n++) {
		const struct Step* const s = &step[n];
		// The memory cycle of two instructions ago gives its word, and this one's starts
		struct Es5510Ram const ends = before;
		before = last;
		if (ends.kind != WRITE) {
			r[MEMORY_WORD] = ends.kind == NOTHING ? 0 : (uint16_t) e->memory[ends.address % ES5510_WORDS] << 8;
		}
		last.kind = s->from == FROM_IO ? (s->kind == WRITE ? DUMP : NOTHING) : s->kind;
		last.address = s->from == FROM_IO ? 0 : addressOf(e, s, r[n]);
		bool const skipped = s->skips && ((e->flags & e->mask & FLAGS) != 0) != ((e->mask & NOT) != 0);

		// The last one's product is kept, and this one's operands read
		if (e->multiplies) {
			int64_t const product = (int64_t) extend(e->c) * extend(e->d) * (1 << e->productShift);
			e->sum = e->adds ? (int64_t) ((uint64_t) product + (uint64_t) e->sum) : product;
			e->overflow = e->sum < -(INT64_C(1) << 47) || e->sum >= INT64_C(1) << 47;
			showSum(e);
			int32_t const to = r[SUM_HIGH];
			if (e->productKind & REG) {
				put(e, e->product, to);
			}
			if (e->productKind & DELAY) {
				putOut(e, to);
			}
		}
		e->product = s->product, e->productKind = s->productKind, e->adds = s->adds, e->multiplies = !skipped;
		e->c = r[s->c], e->d = r[s->d];

		// The same with the sums
		if (e->writes) {
			unsigned flags = e->flags;
			int32_t const to = plain ? operatePlain(e->op, e->a, e->b) : operate(e->op, e->a, e->b, &flags);
			if (e->op != CMP) {
				if (e->toKind & REG) {
					put(e, e->to, to);
				}
				if (e->toKind & DELAY) {
					putOut(e, to);
				}
			}
			if (e->updates && !plain) {
				e->flags = flags & FLAGS;
				r[FLAGS_AT] = e->flags << 16;
			}
		}
		plain = s->plain, e->op = s->op, e->to = s->to, e->toKind = s->toKind;
		e->writes = !skipped || s->op == CMP, e->updates = !s->skips || s->op == CMP;
		if (s->op != END) {
			e->a = r[s->a], e->b = r[s->b];
		}

		// The last one's memory cycle, if it writes
		if (before.kind == WRITE) {
			e->memory[before.address % ES5510_WORDS] = e->out[0];
		}
		if (before.kind == WRITE || before.kind == DUMP) {
			e->out[0] = e->out[1];
			e->outs -= e->outs > 0;
		}
		if (s->op == END) {
			int32_t const base = r[BASE] - e->memoryStep;
			r[BASE] = base < 0 ? r[LENGTH] : base;
			break;
		}
	}
	e->ram[0] = last, e->ram[1] = before;
}

void es5510Sample(struct Es5510* e, const int16_t in[6], int16_t out[2]) {
	for (unsigned i = 0; i < 6; i++) {
		e->r[ES5510_IN + (i & 6) - (i & 1)] = (uint16_t) in[i] << 8;
	}
	if (!e->halted) {
		run(e);
	}
	out[0] = (int16_t) (e->r[OUT_LEFT] >> 8), out[1] = (int16_t) (e->r[OUT_RIGHT] >> 8);
}

void es5510Loaded(struct Es5510* e) {
	for (unsigned n = 0; n < 256; n++) {
		e->r[n] = n >= 0xC0 && n < ES5510_IN - 1 ? 0 : e->r[n] & WORD;
	}
	e->r[MINUS_ONE] = WORD, e->r[LEAST] = MINUS, e->r[MAXIMUM] = MOST, e->r[NIL] = 0;
	for (unsigned n = 0; n < ES5510_STEPS; n++) {
		decode(e, n);
	}
	e->memoryShift = e->memoryShift > 24 ? 24 : e->memoryShift;
	e->memoryStep = 1 << e->memoryShift;
	e->memoryMask = WORD & ~(e->memoryStep - 1);
	e->productShift = e->productShift == 1 ? 1 : 2;
	e->overflow &= 1, e->outs = e->outs > 2 ? 2 : e->outs;
	e->flags &= FLAGS, e->mask &= FLAGS | NOT;
	e->latch &= WORD, e->outLatch &= WORD, e->inLatch &= WORD, e->addressLatch &= WORD;
	e->a &= WORD, e->b &= WORD, e->c &= WORD, e->d &= WORD, e->op &= 15;
	for (unsigned i = 0; i < 2; i++) {
		e->ram[i].kind &= 3;
	}
}
