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
	uint8_t toWay, productWay;
	bool skips, adds;
	bool plain;             // nobody asks for the flags of its sum
	bool sums, multiplies, fetches;  // somebody asks for its sum, its product, and the word that its memory cycle reads
} step[ES5510_STEPS];
enum { NOWHERE, SIMPLY, SPECIALLY };            // how a register is written: not at all, as it is, or by special()
static bool looked;         // `plain` and what follows it are right for the program as it is

static uint8_t wayOf(unsigned n, unsigned kind) {
	return !(kind & REG) || (n >= 0xC0 && n < ES5510_IN - 1) || n >= MINUS_ONE ? NOWHERE : n < 0xC0 ? SIMPLY : SPECIALLY;
}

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
	step[n].toWay = wayOf(step[n].to, step[n].toKind), step[n].productWay = wayOf(step[n].product, step[n].productKind);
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

static bool reads(const struct Step* s, unsigned from, unsigned to) {  // any register from.. to
	unsigned const all = to - from;
	return s->a - from <= all || s->b - from <= all || s->c - from <= all || s->d - from <= all;
}

// Without jumps it can be told beforehand what is replaced before anything reads it. The last few instructions leave all of theirs, for the next sample and the host.
static void look(void) {
	unsigned end = 0;
	while (end < ES5510_STEPS - 1 && step[end].op != END) {
		end++;
	}
	for (unsigned n = 0; n < ES5510_STEPS; n++) {
		struct Step* const s = &step[n];
		s->plain = !asked(n);
		s->sums = !s->plain || s->toWay != NOWHERE || s->toKind & DELAY;
		s->multiplies = s->fetches = true;
		if (n + 2 < end) {
			const struct Step *const one = s + 1, *const two = s + 2;
			// The product is there in the next instruction, and the one after that has another if the next one makes it and doesn't add it to this
			s->multiplies = s->productWay != NOWHERE || s->productKind & DELAY || one->skips || one->adds || reads(one, SUM_LOW, SUM_HIGH)
				|| (s->toKind & REG && s->to - (unsigned) SUM_LOW <= 1);
			// The word is there two instructions on, and until another cycle that reads is over
			s->fetches = one->kind == WRITE || reads(two, MEMORY_WORD, MEMORY_WORD);
		}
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
		return (int32_t) ((uint32_t) b << 15) & MOST;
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
	case LS15: return (int32_t) ((uint32_t) b << 15) & MOST;
	case DIFF: return (MOST - b) & WORD;
	case ASR: return b >> 1 | (b & MINUS);
	}
	return 0;
}

// What waits from one instruction to the next is kept in here and put back at the end: in the chip's own state every write to a register would have it read again
static void run(struct Es5510* e) {
	int32_t* const r = e->r;
	int32_t a = e->a, b = e->b, c = e->c, d = e->d, memoryStep = e->memoryStep, memoryMask = e->memoryMask;
	int64_t sum = e->sum;
	uint32_t lastAt = e->ram[0].address, beforeAt = e->ram[1].address;
	uint8_t lastKind = e->ram[0].kind, beforeKind = e->ram[1].kind;
	uint8_t op = e->op, to = e->to, toKind = e->toKind, toWay = wayOf(e->to, e->toKind);
	uint8_t product = e->product, productKind = e->productKind, productWay = wayOf(e->product, e->productKind);
	unsigned flags = e->flags, mask = e->mask, memoryShift = e->memoryShift, productShift = e->productShift;
	bool lastFetches = true, beforeFetches = true, wanted = true, sums = true;  // (what the last sample left is all needed)
	bool plain = false, adds = e->adds, multiplies = e->multiplies, writes = e->writes, updates = e->updates, overflow = e->overflow;
	if (!looked) {
		look();
	}
#define SPECIAL(n, v) \
	e->sum = sum, e->overflow = overflow, e->flags = (uint8_t) flags, special(e, n, v), sum = e->sum, overflow = e->overflow, flags = e->flags, mask = e->mask, \
		memoryStep = e->memoryStep, memoryMask = e->memoryMask, memoryShift = e->memoryShift, productShift = e->productShift
	for (unsigned n = 0; n < ES5510_STEPS; n++) {
		const struct Step* const s = &step[n];
		// The memory cycle of two instructions ago gives its word, and this one's starts
		if (beforeKind != WRITE && beforeFetches) {
			r[MEMORY_WORD] = beforeKind == NOTHING ? 0 : (uint16_t) e->memory[beforeAt % ES5510_WORDS] << 8;
		}
		beforeKind = lastKind, beforeAt = lastAt, beforeFetches = lastFetches, lastFetches = s->fetches;
		if (!s->fetches && s->kind == READ) {
			lastKind = READ;
		} else if (__builtin_expect(s->from == FROM_DELAY, 1)) {
			int32_t const length = r[LENGTH] + memoryStep;
			int32_t at = r[n] + r[BASE];
			if (at >= length) {
				at -= length;
				at = at >= length ? at % length : at;
			}
			lastKind = s->kind, lastAt = (uint32_t) (at & memoryMask) >> memoryShift;
		} else if (s->from == FROM_IO) {
			lastKind = s->kind == WRITE ? DUMP : NOTHING, lastAt = 0;
		} else {
			lastKind = s->kind, lastAt = (uint32_t) ((r[n] + r[s->from == FROM_A ? BASE_A : BASE_B]) & memoryMask) >> memoryShift;
		}
		bool const skipped = s->skips && ((flags & mask & FLAGS) != 0) != ((mask & NOT) != 0);

		// The last one's product is kept, and this one's operands read
		if (multiplies && wanted) {
			int64_t const made = (int64_t) extend(c) * extend(d) * (1 << productShift);
			sum = adds ? (int64_t) ((uint64_t) made + (uint64_t) sum) : made;
			overflow = sum < -(INT64_C(1) << 47) || sum >= INT64_C(1) << 47;
			bool const minus = sum < 0;
			int32_t const high = overflow ? (minus ? MINUS : MOST) : (int32_t) (sum >> 24 & WORD);
			r[SUM_LOW] = overflow ? (minus ? 0 : WORD) : (int32_t) (sum & WORD), r[SUM_HIGH] = high;
			if (productWay == SIMPLY) {
				r[product] = high;
			} else if (productWay == SPECIALLY) {
				SPECIAL(product, high);
			}
			if (productKind & DELAY) {
				putOut(e, high);
			}
		}
		product = s->product, productKind = s->productKind, productWay = s->productWay, adds = s->adds, multiplies = !skipped, wanted = s->multiplies;
		c = r[s->c], d = r[s->d];

		// The same with the sums
		if (writes && sums) {
			unsigned after = flags;
			int32_t const v = plain ? operatePlain(op, a, b) : operate(op, a, b, &after);
			if (op != CMP) {
				if (toWay == SIMPLY) {
					r[to] = v & WORD;
				} else if (toWay == SPECIALLY) {
					SPECIAL(to, v & WORD);
				}
				if (toKind & DELAY) {
					putOut(e, v);
				}
			}
			if (updates && !plain) {
				flags = after & FLAGS;
				r[FLAGS_AT] = (int32_t) (flags << 16);
			}
		}
		plain = s->plain, op = s->op, to = s->to, toKind = s->toKind, toWay = s->toWay, sums = s->sums;
		writes = !skipped || s->op == CMP, updates = !s->skips || s->op == CMP;
		if (s->op != END) {
			a = r[s->a], b = r[s->b];
		}

		// The last one's memory cycle, if it writes
		if (beforeKind == WRITE) {
			e->memory[beforeAt % ES5510_WORDS] = e->out[0];
		}
		if (beforeKind == WRITE || beforeKind == DUMP) {
			e->out[0] = e->out[1];
			e->outs -= e->outs > 0;
		}
		if (s->op == END) {
			int32_t const base = r[BASE] - memoryStep;
			r[BASE] = base < 0 ? r[LENGTH] : base;
			break;
		}
	}
#undef SPECIAL
	e->a = a, e->b = b, e->c = c, e->d = d, e->sum = sum, e->overflow = overflow, e->flags = (uint8_t) flags;
	e->op = op, e->to = to, e->toKind = toKind, e->writes = writes, e->updates = updates;
	e->product = product, e->productKind = productKind, e->adds = adds, e->multiplies = multiplies;
	e->ram[0].kind = lastKind, e->ram[0].address = lastAt, e->ram[1].kind = beforeKind, e->ram[1].address = beforeAt;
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
