/* Copyright (c) Nathan Woods
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's devices/cpu/m6809/konami.cpp and konami.lst (BSD-3-Clause). */

#include "cpukonami.h"

#include <string.h>

enum { E = M6809_E, F = M6809_F, H = M6809_H, I = M6809_I, N = M6809_N, Z = M6809_Z, V = M6809_V, C = M6809_C };
enum { NZ = N | Z, NZV = N | Z | V, NZVC = N | Z | V | C };
enum { VECTOR_FIRQ = 0xFFF6, VECTOR_IRQ = 0xFFF8, VECTOR_NMI = 0xFFFC, VECTOR_RESET = 0xFFFE };
enum { PUSH_PC = 0x80, PUSH_OTHER = 0x40, PUSH_Y = 0x20, PUSH_X = 0x10, PUSH_DP = 0x08, PUSH_B = 0x04, PUSH_A = 0x02, PUSH_CC = 0x01 };

struct Core {
	const struct ArcKonamiBus* bus;
	struct M6809* r;
	unsigned cycles;
};

static const struct Core* running;  // while a run is on

static uint8_t get(struct Core* c, uint16_t at) {
	const uint8_t* const page = c->bus->memory.read[at >> 8];
	c->cycles++;
	return page ? page[at & 0xFF] : c->bus->memory.readOther ? c->bus->memory.readOther(at) : 0xFF;
}

static void put(struct Core* c, uint16_t at, uint8_t data) {
	uint8_t* const page = c->bus->memory.write[at >> 8];
	c->cycles++;
	if (page) {
		page[at & 0xFF] = data;
	} else if (c->bus->memory.writeOther) {
		c->bus->memory.writeOther(at, data);
	}
}

static uint16_t getWord(struct Core* c, uint16_t at) {
	unsigned const high = get(c, at);
	return (uint16_t) (high << 8 | get(c, (uint16_t) (at + 1)));
}

static void putWord(struct Core* c, uint16_t at, uint16_t data) {
	put(c, at, (uint8_t) (data >> 8));
	put(c, (uint16_t) (at + 1), (uint8_t) data);
}

static uint8_t next(struct Core* c) {
	return get(c, c->r->pc++);
}

static uint16_t nextWord(struct Core* c) {
	unsigned const high = next(c);
	return (uint16_t) (high << 8 | next(c));
}

static uint16_t accumulators(const struct M6809* r) {
	return (uint16_t) (r->a << 8 | r->b);
}

static void setAccumulators(struct M6809* r, uint16_t data) {
	r->a = (uint8_t) (data >> 8), r->b = (uint8_t) data;
}

// The flags of a result of 8 or 16 bits and a carry above them, made from a and b
static uint8_t flags8(struct M6809* r, uint8_t which, uint32_t a, uint32_t b, uint32_t result) {
	uint8_t set = 0;
	set |= (a ^ b ^ result) & 0x10 ? H : 0;
	set |= result & 0x80 ? N : 0;
	set |= result & 0xFF ? 0 : Z;
	set |= (a ^ b ^ result ^ result >> 1) & 0x80 ? V : 0;
	set |= result & 0x100 ? C : 0;
	r->cc = (uint8_t) ((r->cc & ~which) | (set & which));
	return (uint8_t) result;
}

static uint16_t flags16(struct M6809* r, uint8_t which, uint32_t a, uint32_t b, uint32_t result) {
	uint8_t set = 0;
	set |= result & 0x8000 ? N : 0;
	set |= result & 0xFFFF ? 0 : Z;
	set |= (a ^ b ^ result ^ result >> 1) & 0x8000 ? V : 0;
	set |= result & 0x10000 ? C : 0;
	r->cc = (uint8_t) ((r->cc & ~which) | (set & which));
	return (uint16_t) result;
}

static void carry(struct M6809* r, bool set) {
	r->cc = (uint8_t) (set ? r->cc | C : r->cc & ~C);
}

// --- Addresses ---

static uint16_t* pointer(struct M6809* r, uint8_t postbyte) {
	switch (postbyte >> 4 & 7) {
	case 2: return &r->x;
	case 3: return &r->y;
	case 5: return &r->u;
	case 6: return &r->s;
	case 7: return &r->pc;
	default: return NULL;
	}
}

static uint16_t indexed(struct Core* c) {
	struct M6809* const r = c->r;
	uint8_t const postbyte = next(c), kind = postbyte & 0xF7;
	uint16_t* const base = pointer(r, postbyte);
	uint16_t at = 0;
	if (kind == 0x07) {
		at = nextWord(c), c->cycles += 1;
	} else if (kind == 0xC4) {
		at = (uint16_t) (r->dp << 8 | next(c)), c->cycles += 1;
	} else if (base && kind < 0x80) {
		uint16_t const from = *base;  // (the program counter's, before the offset is read)
		switch (kind & 7) {
		case 0: at = from, *base = (uint16_t) (from + 1), c->cycles += 2; break;
		case 1: at = from, *base = (uint16_t) (from + 2), c->cycles += 3; break;
		case 2: at = *base = (uint16_t) (from - 1), c->cycles += 2; break;
		case 3: at = *base = (uint16_t) (from - 2), c->cycles += 3; break;
		case 4: at = (uint16_t) (from + (int8_t) next(c)), c->cycles += 2; break;
		case 5: at = (uint16_t) (from + nextWord(c)), c->cycles += 2; break;
		case 6: at = from, c->cycles += 1; break;
		default: break;
		}
	} else if (base) {
		switch (kind & 7) {
		case 0: at = (uint16_t) (*base + (int8_t) r->a), c->cycles += 2; break;
		case 1: at = (uint16_t) (*base + (int8_t) r->b), c->cycles += 2; break;
		case 7: at = (uint16_t) (*base + accumulators(r)), c->cycles += 2; break;
		default: break;
		}
	}
	if (postbyte & 0x08) {
		at = getWord(c, at), c->cycles += 1;
	}
	return at;
}

// --- Stacks ---

static void pushByte(struct Core* c, uint16_t* stack, uint8_t data) {
	put(c, --*stack, data);
}

static void pushWord(struct Core* c, uint16_t* stack, uint16_t data) {
	pushByte(c, stack, (uint8_t) data);
	pushByte(c, stack, (uint8_t) (data >> 8));
}

static uint16_t pullWord(struct Core* c, uint16_t* stack) {
	uint16_t const at = *stack;
	*stack = (uint16_t) (at + 2);
	return getWord(c, at);
}

static void push(struct Core* c, uint16_t* stack, uint8_t which) {
	struct M6809* const r = c->r;
	if (which & PUSH_PC) {
		pushWord(c, stack, r->pc);
	}
	if (which & PUSH_OTHER) {
		pushWord(c, stack, stack == &r->s ? r->u : r->s);
	}
	if (which & PUSH_Y) {
		pushWord(c, stack, r->y);
	}
	if (which & PUSH_X) {
		pushWord(c, stack, r->x);
	}
	if (which & PUSH_DP) {
		pushByte(c, stack, r->dp);
	}
	if (which & PUSH_B) {
		pushByte(c, stack, r->b);
	}
	if (which & PUSH_A) {
		pushByte(c, stack, r->a);
	}
	if (which & PUSH_CC) {
		pushByte(c, stack, r->cc);
	}
}

static void pull(struct Core* c, uint16_t* stack, uint8_t which) {
	struct M6809* const r = c->r;
	if (which & PUSH_CC) {
		r->cc = get(c, (*stack)++);
	}
	if (which & PUSH_A) {
		r->a = get(c, (*stack)++);
	}
	if (which & PUSH_B) {
		r->b = get(c, (*stack)++);
	}
	if (which & PUSH_DP) {
		r->dp = get(c, (*stack)++);
	}
	if (which & PUSH_X) {
		r->x = pullWord(c, stack);
	}
	if (which & PUSH_Y) {
		r->y = pullWord(c, stack);
	}
	if (which & PUSH_OTHER) {
		uint16_t const data = pullWord(c, stack);
		*(stack == &r->s ? &r->u : &r->s) = data;
	}
	if (which & PUSH_PC) {
		r->pc = pullWord(c, stack);
	}
	c->cycles += 1;
}

static void interrupt(struct Core* c, unsigned which) {
	struct M6809* const r = c->r;
	c->cycles += 3;
	r->cc = (uint8_t) (which == ARC_6809_FIRQ ? r->cc & ~E : r->cc | E);
	push(c, &r->s, which == ARC_6809_FIRQ ? PUSH_PC | PUSH_CC : 0xFF);
	r->cc |= which == ARC_6809_IRQ ? I : I | F;
	r->pc = getWord(c, which == ARC_6809_NMI ? VECTOR_NMI : which == ARC_6809_FIRQ ? VECTOR_FIRQ : VECTOR_IRQ);
	c->cycles += 2;
	if (which == ARC_6809_NMI) {
		r->nmi = false;
	}
}

// --- Instructions ---

static bool condition(uint8_t cc, unsigned which) {
	bool const less = (cc & N ? 1 : 0) != (cc & V ? 1 : 0);
	switch (which & 7) {
	case 0: return true;
	case 1: return !(cc & (C | Z));
	case 2: return !(cc & C);
	case 3: return !(cc & Z);
	case 4: return !(cc & V);
	case 5: return !(cc & N);
	case 6: return !less;
	default: return !less && !(cc & Z);
	}
}

static void branch(struct Core* c, bool taken) {
	int8_t const offset = (int8_t) next(c);
	c->cycles += 1;
	c->r->pc = (uint16_t) (c->r->pc + (taken ? offset : 0));
}

static void longBranch(struct Core* c, bool taken) {
	uint16_t const offset = nextWord(c);
	c->cycles += 1;
	c->r->pc = (uint16_t) (c->r->pc + (taken ? offset : 0));
}

static void call(struct Core* c, uint16_t to) {
	pushWord(c, &c->r->s, c->r->pc);
	c->r->pc = to;
}

enum { LD, ADD, ADC, SUB, SBC, AND, BIT, EOR, OR, CMP };
static void byteWith(struct Core* c, unsigned what, uint8_t* to, uint8_t data) {
	struct M6809* const r = c->r;
	uint8_t const a = *to;
	unsigned const with = r->cc & C ? 1 : 0;
	switch (what) {
	case LD: *to = flags8(r, NZV, 0, data, data); break;
	case ADD: *to = flags8(r, H | NZVC, a, data, (uint32_t) a + data); break;
	case ADC: *to = flags8(r, H | NZVC, a, data, (uint32_t) a + data + with); break;
	case SUB: *to = flags8(r, NZVC, a, data, (uint32_t) a - data); break;
	case SBC: *to = flags8(r, NZVC, a, data, (uint32_t) a - data - with); break;
	case AND: *to = flags8(r, NZV, 0, a & data, a & data); break;
	case BIT: flags8(r, NZV, 0, a & data, a & data); break;
	case EOR: *to = flags8(r, NZV, 0, a ^ data, a ^ data); break;
	case OR: *to = flags8(r, NZV, 0, a | data, a | data); break;
	default: flags8(r, NZVC, a, data, (uint32_t) a - data); break;
	}
}

enum { CLR, COM, NEG, INC, DEC, TST = 5, LSR, ROR, ASR, ASL, ROL };
static uint8_t changeByte(struct M6809* r, unsigned what, uint8_t a) {
	unsigned const with = r->cc & C ? 1 : 0;
	switch (what) {
	case CLR: return flags8(r, NZVC, 0, 0, 0);
	case COM: carry(r, true); return flags8(r, NZV, 0, (uint8_t) ~a, (uint8_t) ~a);
	case NEG: return flags8(r, NZVC, 0, a, 0u - a);
	case INC: return flags8(r, NZV, a, 1, a + 1u);
	case DEC: return flags8(r, NZV, a, 1, a - 1u);
	case TST: return flags8(r, NZV, 0, a, a);
	case LSR: carry(r, a & 1); return flags8(r, NZ, 0, 0, a >> 1);
	case ROR: carry(r, a & 1); return flags8(r, NZ, 0, 0, with << 7 | a >> 1);
	case ASR: carry(r, a & 1); return flags8(r, NZ, 0, 0, (a & 0x80u) | a >> 1);
	case ASL: return flags8(r, NZVC, a, a, (uint32_t) a << 1);
	default: carry(r, a & 0x80); return flags8(r, NZV, a, a, (uint32_t) a << 1 | with);
	}
}

static uint16_t changeWord(struct M6809* r, unsigned what, uint16_t a) {
	unsigned const with = r->cc & C ? 1 : 0;
	switch (what) {
	case CLR: return flags16(r, NZVC, 0, 0, 0);
	case NEG: return flags16(r, NZVC, 0, a, 0u - a);
	case INC: return flags16(r, NZVC, a, 1, a + 1u);
	case DEC: return flags16(r, NZVC, a, 1, a - 1u);
	case TST: return flags16(r, NZV, 0, a, a);
	case LSR: carry(r, a & 1); return flags16(r, NZ, 0, 0, a >> 1);
	case ROR: carry(r, a & 1); return flags16(r, NZ, 0, 0, with << 15 | a >> 1);
	case ASR: carry(r, a & 1); return flags16(r, NZ, 0, 0, (a & 0x8000u) | a >> 1);
	case ASL: return flags16(r, NZVC, a, a, (uint32_t) a << 1);
	default: {
		uint16_t const turned = (uint16_t) (a << 1 | with);
		carry(r, a & 0x8000);
		return flags16(r, NZV, 0, turned, turned);
	}
	}
}

// In threes: on A, on B and in memory
static void changeBytes(struct Core* c, unsigned what, unsigned where) {
	struct M6809* const r = c->r;
	if (where < 2) {
		uint8_t* const to = where ? &r->b : &r->a;
		uint8_t const data = changeByte(r, what, *to);
		*to = what == TST ? *to : data;
	} else {
		uint16_t const at = indexed(c);
		uint8_t const data = changeByte(r, what, get(c, at));
		c->cycles += what == CLR || what == INC || what == DEC || what == TST;
		if (what != TST) {
			put(c, at, data);
		}
	}
}

static void changeWords(struct Core* c, unsigned what, bool memory) {
	struct M6809* const r = c->r;
	if (!memory) {
		uint16_t const data = changeWord(r, what, accumulators(r));
		if (what != TST) {
			setAccumulators(r, data);
		}
	} else {
		uint16_t const at = indexed(c);
		uint16_t const data = changeWord(r, what, what == CLR ? 0 : getWord(c, at));
		if (what == TST) {
			c->cycles += 1;
		} else {
			putWord(c, at, data);
		}
	}
}

// D by a count in the instruction, or memory by the one in A
static void shiftBy(struct Core* c, unsigned what, bool memory) {
	struct M6809* const r = c->r;
	if (memory) {
		uint16_t const at = indexed(c);
		uint16_t data = getWord(c, at);
		for (unsigned left = r->a & 15; left > 0; left--) {
			data = changeWord(r, what, data), c->cycles += 1;
		}
		putWord(c, at, data);
	} else {
		uint16_t data;
		unsigned left = next(c) & 15;
		data = accumulators(r);
		for (; left > 0; left--) {
			data = changeWord(r, what, data), c->cycles += 1;
		}
		setAccumulators(r, data);
	}
}

static uint16_t exchanged(const struct M6809* r, unsigned which) {
	switch (which & 7) {
	case 0: return (uint16_t) (0x1000 | r->a);
	case 1: return accumulators(r);
	case 2: return r->x;
	case 3: return r->y;
	case 5: return r->u;
	case 6: return r->s;
	case 7: return r->pc;
	default: return 0;
	}
}

static void setExchanged(struct M6809* r, unsigned which, uint16_t data) {
	switch (which & 7) {
	case 0: r->a = (uint8_t) data; break;
	case 1: r->b = (uint8_t) data; break;
	case 2: r->x = data; break;
	case 3: r->y = data; break;
	case 5: r->u = data; break;
	case 6: r->s = data; break;
	case 7: r->pc = data; break;
	default: break;
	}
}

static void exchange(struct Core* c) {
	struct M6809* const r = c->r;
	uint8_t const which = next(c);
	uint16_t const data = exchanged(r, which);
	if (!(which & 0x80)) {
		setExchanged(r, which, exchanged(r, which >> 4));
		c->cycles += 1;
	}
	setExchanged(r, which >> 4, data);
	c->cycles += 2;
}

static void decimal(struct M6809* r) {
	unsigned const low = r->a & 0x0F, high = r->a & 0xF0;
	unsigned add = 0;
	add |= low > 0x09 || (r->cc & H) ? 0x06 : 0;
	add |= (high > 0x80 && low > 0x09) || high > 0x90 || (r->cc & C) ? 0x60 : 0;
	unsigned const sum = r->a + add;
	r->cc &= (uint8_t) ~V;
	if (sum & 0x100) {
		r->cc |= C;
	}
	r->a = flags8(r, NZ, 0, 0, sum & 0xFF);
}

static void multiplyWords(struct M6809* r) {
	uint32_t const product = (uint32_t) r->x * r->y;
	r->x = (uint16_t) (product >> 16), r->y = (uint16_t) product;
	r->cc = (uint8_t) ((r->cc & ~(Z | C)) | (product ? 0 : Z) | (product & 0x8000 ? C : 0));
}

static void divideWord(struct M6809* r) {
	uint16_t const quotient = r->b ? r->x / r->b : 0;  // (nobody knows what a division by zero gives)
	r->b = r->b ? (uint8_t) (r->x % r->b) : 0;
	r->x = quotient;
	r->cc = (uint8_t) ((r->cc & ~(Z | C)) | (quotient ? 0 : Z) | (quotient & 0x80 ? C : 0));
}

static uint16_t* wordOf(struct M6809* r, unsigned which) {
	return which == 1 ? &r->x : which == 2 ? &r->y : which == 3 ? &r->u : &r->s;
}

static void loadWord(struct Core* c, unsigned which, uint16_t data) {
	struct M6809* const r = c->r;
	if (which == 0) {
		setAccumulators(r, data);
	} else {
		*wordOf(r, which) = data;
		r->nmiArmed |= which == 4;
	}
	flags16(r, NZV, 0, data, data);
}

static void move(struct Core* c) {
	struct M6809* const r = c->r;
	uint8_t const data = get(c, r->y++);
	put(c, r->x++, data);
	r->u--;
}

static void step(struct Core* c) {
	struct M6809* const r = c->r;
	uint8_t const op = next(c);
	if (op >= 0x10 && op <= 0x37) {  // a byte in A or B with one from the program or from memory
		uint8_t* const to = op & 1 ? &r->b : &r->a;
		uint8_t const data = op & 2 ? get(c, indexed(c)) : next(c);
		byteWith(c, (op - 0x10u) >> 2, to, data);
		return;
	}
	if (op >= 0x40 && op <= 0x57) {  // a word likewise
		unsigned const which = (op - 0x40u) >> 1;
		uint16_t const data = op & 1 ? getWord(c, indexed(c)) : nextWord(c);
		if (which < 5) {
			loadWord(c, which, data);
			return;
		}
		uint16_t const a = which == 5 || which >= 10 ? accumulators(r) : *wordOf(r, which - 5);
		if (which < 10) {
			flags16(r, NZVC, a, data, (uint32_t) a - data);
		} else {
			setAccumulators(r, flags16(r, NZVC, a, data, which == 10 ? (uint32_t) a + data : (uint32_t) a - data));
		}
		return;
	}
	if (op >= 0x58 && op <= 0x5C) {
		uint16_t const at = indexed(c);
		uint16_t const data = op == 0x58 ? accumulators(r) : *wordOf(r, op - 0x58u);
		putWord(c, at, data);
		flags16(r, NZV, 0, data, data);
		return;
	}
	if (op >= 0x60 && op <= 0x7F) {
		bool const taken = condition(r->cc, op) != (op >= 0x70);
		if (op & 8) {
			longBranch(c, taken);
		} else {
			branch(c, taken);
		}
		return;
	}
	switch (op) {
	case 0x08: r->x = indexed(c), r->cc = (uint8_t) (r->x ? r->cc & ~Z : r->cc | Z), c->cycles += 1; break;
	case 0x09: r->y = indexed(c), r->cc = (uint8_t) (r->y ? r->cc & ~Z : r->cc | Z), c->cycles += 1; break;
	case 0x0A: r->u = indexed(c), c->cycles += 1; break;
	case 0x0B: r->s = indexed(c), r->nmiArmed = true, c->cycles += 1; break;
	case 0x0C: { uint8_t const which = next(c); c->cycles += 2; push(c, &r->s, which); break; }
	case 0x0D: { uint8_t const which = next(c); c->cycles += 2; push(c, &r->u, which); break; }
	case 0x0E: { uint8_t const which = next(c); c->cycles += 1; pull(c, &r->s, which); break; }
	case 0x0F: { uint8_t const which = next(c); c->cycles += 1; pull(c, &r->u, which); break; }

	case 0x38: c->bus->lines(next(c)); break;
	case 0x39: c->bus->lines(get(c, indexed(c))); break;
	case 0x3A: put(c, indexed(c), r->a); flags8(r, NZV, 0, r->a, r->a); break;
	case 0x3B: put(c, indexed(c), r->b); flags8(r, NZV, 0, r->b, r->b); break;
	case 0x3C: r->cc &= next(c); break;
	case 0x3D: r->cc |= next(c); break;
	case 0x3E: case 0x3F: exchange(c); break;

	case 0x80: case 0x81: case 0x82: changeBytes(c, CLR, op - 0x80u); break;
	case 0x83: case 0x84: case 0x85: changeBytes(c, COM, op - 0x83u); break;
	case 0x86: case 0x87: case 0x88: changeBytes(c, NEG, op - 0x86u); break;
	case 0x89: case 0x8A: case 0x8B: changeBytes(c, INC, op - 0x89u); break;
	case 0x8C: case 0x8D: case 0x8E: changeBytes(c, DEC, op - 0x8Cu); break;
	case 0x8F: pull(c, &r->s, PUSH_PC); break;
	case 0x90: case 0x91: case 0x92: changeBytes(c, TST, op - 0x90u); break;
	case 0x93: case 0x94: case 0x95: changeBytes(c, LSR, op - 0x93u); break;
	case 0x96: case 0x97: case 0x98: changeBytes(c, ROR, op - 0x96u); break;
	case 0x99: case 0x9A: case 0x9B: changeBytes(c, ASR, op - 0x99u); break;
	case 0x9C: case 0x9D: case 0x9E: changeBytes(c, ASL, op - 0x9Cu); break;
	case 0x9F:
		c->cycles += 1;
		r->cc = get(c, r->s++);
		pull(c, &r->s, r->cc & E ? 0xFF & ~PUSH_CC : PUSH_PC);
		break;
	case 0xA0: case 0xA1: case 0xA2: changeBytes(c, ROL, op - 0xA0u); break;
	case 0xA3: changeWords(c, LSR, true); break;
	case 0xA4: changeWords(c, ROR, true); break;
	case 0xA5: changeWords(c, ASR, true); break;
	case 0xA6: changeWords(c, ASL, true); break;
	case 0xA7: changeWords(c, ROL, true); break;
	case 0xA8: r->pc = indexed(c); break;
	case 0xA9: { uint16_t const to = indexed(c); c->cycles += 2; call(c, to); break; }
	case 0xAA: { int8_t const offset = (int8_t) next(c); c->cycles += 2; call(c, (uint16_t) (r->pc + offset)); break; }
	case 0xAB: { uint16_t const offset = nextWord(c); c->cycles += 2; call(c, (uint16_t) (r->pc + offset)); break; }
	case 0xAC: r->b = flags8(r, NZV, r->b, 1, r->b - 1u), c->cycles += 1, branch(c, !(r->cc & Z)); break;
	case 0xAD: r->x = flags16(r, NZV, r->x, 1, r->x - 1u), c->cycles += 1, branch(c, !(r->cc & Z)); break;
	case 0xAE: break;

	case 0xB0: r->x = (uint16_t) (r->x + r->b); break;
	case 0xB1: decimal(r); break;
	case 0xB2: r->a = r->b & 0x80 ? 0xFF : 0, flags16(r, NZ, 0, 0, accumulators(r)); break;
	case 0xB3:
		setAccumulators(r, flags16(r, Z, 0, 0, (uint32_t) r->a * r->b));
		carry(r, r->b & 0x80), c->cycles += 9;
		break;
	case 0xB4: multiplyWords(r), c->cycles += 21; break;
	case 0xB5: divideWord(r), c->cycles += 10; break;
	case 0xB6:
		while (r->u != 0) {
			move(c);
		}
		break;
	case 0xB7: move(c); break;
	case 0xB8: case 0xB9: shiftBy(c, LSR, op & 1); break;
	case 0xBA: case 0xBB: shiftBy(c, ROR, op & 1); break;
	case 0xBC: case 0xBD: shiftBy(c, ASR, op & 1); break;
	case 0xBE: case 0xBF: shiftBy(c, ASL, op & 1); break;
	case 0xC0: case 0xC1: shiftBy(c, ROL, op & 1); break;
	case 0xC2: case 0xC3: changeWords(c, CLR, op & 1); break;
	case 0xC4: case 0xC5: changeWords(c, NEG, op & 1); break;
	case 0xC6: case 0xC7: changeWords(c, INC, op & 1); break;
	case 0xC8: case 0xC9: changeWords(c, DEC, op & 1); break;
	case 0xCA: case 0xCB: changeWords(c, TST, op & 1); break;
	case 0xCC: r->a = flags8(r, NZVC, 0, r->a, r->a & 0x80 ? 0u - (int8_t) r->a : r->a); break;
	case 0xCD: r->b = flags8(r, NZVC, 0, r->b, r->b & 0x80 ? 0u - (int8_t) r->b : r->b); break;
	case 0xCE: {
		uint16_t const data = accumulators(r);
		setAccumulators(r, flags16(r, NZVC, 0, data, data & 0x8000 ? 0u - (int16_t) data : data));
		break;
	}
	case 0xCF:
		for (; r->u != 0; r->u--) {
			c->cycles += 1;
			put(c, r->x++, r->a);
		}
		break;
	case 0xD0:
		for (; r->u != 0; r->u--) {
			c->cycles += 1;
			put(c, r->x++, r->a);
			put(c, r->x++, r->b);
		}
		break;
	default: break;  // (nobody knows what the others do)
	}
}

void arcKonamiRun(struct Arc6809* p, const struct ArcKonamiBus* b, int64_t until) {
	struct Core c = { b, &p->cpu, 0 };
	running = &c;
	while (p->clock < until && !p->held) {
		unsigned const taken = arc6809Next(p);
		c.cycles = 0;
		if (__builtin_expect(taken != ARC_6809_NONE, 0)) {
			interrupt(&c, taken);
			arc6809Taken(p, taken);
		} else {
			step(&c);
		}
		p->clock += c.cycles;
	}
	running = NULL;
	p->clock = p->clock < until ? until : p->clock;
}

unsigned arcKonamiInto(void) {
	return running ? running->cycles : 0;
}

void arcKonamiReset(struct Arc6809* p, const struct ArcKonamiBus* b) {
	struct Core c = { b, &p->cpu, 0 };
	p->cpu.dp = 0;
	p->cpu.cc |= I | F;
	p->cpu.nmiArmed = p->cpu.nmi = false;
	p->cpu.state = M6809_RUN;
	p->cpu.pc = getWord(&c, VECTOR_RESET);
}

void arcKonamiPower(struct Arc6809* p, const struct ArcKonamiBus* b) {
	memset(p, 0, sizeof(*p));
	arcKonamiReset(p, b);
}
