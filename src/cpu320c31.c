/* Copyright (c) Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's devices/cpu/tms320c3x/tms320c3x.cpp, tms320c3x.h and 320c3x_ops.ipp (BSD-3-Clause). */

#include "cpu320c31.h"

#include <string.h>

enum { AR = 8, DP = 16, IR0, IR1, BK, SP, ST, IE, IF, IOF, RS, RE, RC };
enum { CARRY = 1, OVER = 2, ZERO = 4, NEGATIVE = 8, UNDER = 16, OVER_KEPT = 32, UNDER_KEPT = 64, CLAMPS = 128, REPEATS = 256, ENABLED = 0x2000 };
enum { PLAIN = NEGATIVE | ZERO | OVER | UNDER, NOTHING = -128, LINES = 0x0F, CAUSES = 12 };
enum { MOST = 0x7FFFFFFF };
#define LEAST 0x80000000u

// A number: its mantissa has the sign where the leading one would be
struct Real {
	int32_t man;
	int32_t exp;
};

typedef struct Cpu320c31 C;
typedef const struct Cpu320c31Bus B;
static int64_t runUntil;

// --- Going round ---

// A program that has nothing to do goes through its list of tasks again and again. Once everything is as it was before at the top of such a loop, its
// registers and what it has written since, it goes on like that until the run ends, and whole rounds are skipped. Not part of a state: each run begins anew.
enum { ROUND_WRITES = 8, ROUND_MOST = 1 << 12 };
static struct {
	int64_t clock;
	uint32_t top, r[32];
	int32_t exponent[8];
	uint32_t count, next;                      // how often it has been at the top, and when it is looked at again
	bool isOn;                                 // nothing from outside was read or written since
	uint8_t writes, slow;
	struct { uint32_t* at; uint32_t was; } write[ROUND_WRITES];
} rounds;

static inline void roundWrite(uint32_t* at, uint32_t data) {
	if (!rounds.isOn || *at == data) {
		return;
	}
	for (unsigned i = 0; i < rounds.writes; i++) {
		if (rounds.write[i].at == at) {
			return;
		}
	}
	if (rounds.writes == ROUND_WRITES) {
		rounds.isOn = false;
		return;
	}
	rounds.write[rounds.writes].at = at, rounds.write[rounds.writes++].was = *at;
}

static void roundTop(C* c) {                   // it has jumped back to there
	if (rounds.top != c->pc) {
		rounds.top = c->pc, rounds.count = 0, rounds.next = 2, rounds.isOn = false;
		return;
	}
	rounds.count++;
	if (rounds.isOn && rounds.slow == c->slow && !memcmp(rounds.r, c->r, sizeof(rounds.r)) && !memcmp(rounds.exponent, c->exponent, sizeof(rounds.exponent))) {
		bool same = true;
		for (unsigned i = 0; i < rounds.writes && same; i++) {
			same = *rounds.write[i].at == rounds.write[i].was;
		}
		if (same && runUntil > c->clock) {
			int64_t const turn = c->clock - rounds.clock;
			c->clock += (runUntil - c->clock) / turn * turn;
			rounds.isOn = false, rounds.next = UINT32_MAX;
			return;
		}
	}
	if (rounds.count == rounds.next && rounds.next < ROUND_MOST) {
		rounds.next *= 2, rounds.isOn = true, rounds.writes = 0, rounds.slow = c->slow, rounds.clock = c->clock;
		memcpy(rounds.r, c->r, sizeof(rounds.r)), memcpy(rounds.exponent, c->exponent, sizeof(rounds.exponent));
	}
}

// --- Memory ---

static uint32_t load(C* c, B* b, uint32_t a) {
	a &= 0xFFFFFF;
	const uint32_t* const page = b->read[a >> 16];
	if (page || a - 0x809800 < C31_RAM) {
		return page ? page[a & 0xFFFF] : c->ram[a - 0x809800];
	}
	rounds.isOn = false;
	return b->readOther(a);
}
static void store(C* c, B* b, uint32_t a, uint32_t data) {
	a &= 0xFFFFFF;
	uint32_t* const page = b->write[a >> 16];
	if (page) {
		if (a >= b->lost) {
			roundWrite(&page[a & 0xFFFF], data);
			page[a & 0xFFFF] = data;
		}
		if (a == b->waits) {
			c->clock += 100;
		}
	} else if (a - 0x809800 < C31_RAM) {
		roundWrite(&c->ram[a - 0x809800], data);
		c->ram[a - 0x809800] = data;
	} else {
		rounds.isOn = false;
		b->writeOther(a, data);
	}
}
uint32_t cpu320c31Read(struct Cpu320c31* c, const struct Cpu320c31Bus* b, uint32_t address) {
	return load(c, b, address);
}

// --- Interrupts ---

static void trap(C* c, B* b, unsigned n) {
	store(c, b, ++c->r[SP], c->pc);
	c->r[ST] &= ~(uint32_t) ENABLED;
	c->pc = load(c, b, n);
	c->clock += 4;
}
static void look(C* c, B* b) {
	uint32_t const due = c->r[IF] & c->r[IE] & 0xFFF;
	if (!due || !(c->r[ST] & ENABLED)) {
		return;
	}
	c->idle = 0;
	if (c->delayed) {
		c->pending = 1;
		return;
	}
	for (unsigned i = 0; i < CAUSES; i++) {
		if (due >> i & 1) {
			c->r[IF] &= ~(1u << i);
			trap(c, b, i + 1);
			break;
		}
	}
	c->r[IF] |= c->lines & LINES;
}
static void delayOver(C* c, B* b) {
	c->delayed = 0;
	if (c->pending) {
		c->pending = 0;
		look(c, b);
	}
}
void cpu320c31Line(struct Cpu320c31* c, unsigned line, bool on) {
	c->lines = (uint8_t) (on ? c->lines | 1u << line : c->lines & ~(1u << line));
	c->r[IF] |= (on ? 1u << line : 0) | (c->lines & LINES);
}

static void special(C* c, B* b, unsigned d) {  // a register that does something was written
	if (d == BK) {
		c->ring = c->r[BK];
		for (uint32_t v = c->r[BK] >> 1; v; v >>= 1) {
			c->ring |= v;
		}
	} else if (d == ST || d == IE || d == IF) {
		look(c, b);
	}
}

// --- Addresses: a register and what is added to it, before or behind ---

static uint32_t around(const C* c, uint32_t was, int32_t by) {
	int32_t at = (int32_t) (was & c->ring) + by;
	int32_t const size = (int32_t) c->r[BK];
	at = by >= 0 ? (uint32_t) at >= (uint32_t) size ? at - size : at : at < 0 ? at + size : at;
	return (was & ~c->ring) | ((uint32_t) at & c->ring);
}
static uint32_t address(C* c, unsigned how, uint32_t own, uint32_t* next) {  // next: what the register becomes
	uint32_t const was = c->r[AR + (how & 7)];
	*next = was;
	unsigned const mode = how >> 3 & 31;
	if (mode >= 24) {                          // (the one that turns the bits round isn't in MAME)
		return mode == 24 ? was : 0;
	}
	uint32_t const by = mode < 8 ? own : c->r[mode < 16 ? IR0 : IR1];
	switch (mode & 7) {
	case 0: return was + by;
	case 1: return was - by;
	case 2: return *next = was + by;
	case 3: return *next = was - by;
	case 4: *next = was + by; return was;
	case 5: *next = was - by; return was;
	case 6: *next = around(c, was, (int32_t) by); return was;
	default: {
		int32_t at = (int32_t) (was & c->ring) - (int32_t) by;
		at = at < 0 ? at + (int32_t) c->r[BK] : at;
		*next = (was & ~c->ring) | ((uint32_t) at & c->ring);
		return was;
	}
	}
}
static uint32_t indirect(C* c, unsigned how, uint32_t own) {
	uint32_t next;
	uint32_t const at = address(c, how, own, &next);
	if ((how >> 3 & 31) < 24) {
		c->r[AR + (how & 7)] = next;
	}
	return at;
}
struct Pair {                                  // two at once: the first one's register changes last
	uint32_t first, second;
};
static struct Pair pair(C* c, unsigned first, unsigned second) {
	uint32_t next;
	struct Pair p;
	unsigned const mode = first >> 3 & 31;
	p.first = address(c, first, 1, &next);
	p.second = indirect(c, second, 1);
	if (mode < 24 && (mode & 7) > 1) {
		c->r[AR + (first & 7)] = next;
	}
	return p;
}
static uint32_t direct(const C* c, uint32_t op) {
	return (c->r[DP] & 0xFF) << 16 | (op & 0xFFFF);
}

// --- Flags ---

static void clear(C* c, uint32_t flags) {
	c->r[ST] &= ~flags;
}
static void signs(C* c, uint32_t v) {
	c->r[ST] |= (v >> 28 & NEGATIVE) | (v ? 0 : ZERO);
}
static void overs(C* c, uint32_t flags) {
	c->r[ST] |= flags;
}
static struct Real shown(C* c, struct Real v) {
	c->r[ST] |= ((uint32_t) v.man >> 28 & NEGATIVE) | (v.exp == NOTHING ? ZERO : 0);
	return v;
}
static bool is(const C* c, unsigned condition) {
	uint32_t const s = c->r[ST];
	switch (condition & 31) {
	case 0: return true;
	case 1: return s & CARRY;
	case 2: return s & (CARRY | ZERO);
	case 3: return !(s & (CARRY | ZERO));
	case 4: return !(s & CARRY);
	case 5: return s & ZERO;
	case 6: return !(s & ZERO);
	case 7: return s & NEGATIVE;
	case 8: return s & (NEGATIVE | ZERO);
	case 9: return !(s & (NEGATIVE | ZERO));
	case 10: return !(s & NEGATIVE);
	case 12: return !(s & OVER);
	case 13: return s & OVER;
	case 14: return !(s & UNDER);
	case 15: return s & UNDER;
	case 16: return !(s & OVER_KEPT);
	case 17: return s & OVER_KEPT;
	case 18: return !(s & UNDER_KEPT);
	case 19: return s & UNDER_KEPT;
	case 20: return s & (UNDER | ZERO);
	default: return false;
	}
}

// --- Numbers with an exponent ---

static struct Real unpack(uint32_t v) {
	return (struct Real) { (int32_t) (v << 8), (int32_t) v >> 24 };
}
static struct Real unpackShort(uint32_t op) {
	return (op & 0xFFFF) == 0x8000 ? (struct Real) { 0, NOTHING } : (struct Real) { (int32_t) (op << 20), (int16_t) op >> 12 };
}
static struct Real get(const C* c, unsigned n) {
	return (struct Real) { (int32_t) c->r[n & 7], c->exponent[n & 7] };
}
static void put(C* c, unsigned n, struct Real v) {
	c->r[n & 7] = (uint32_t) v.man, c->exponent[n & 7] = (int8_t) v.exp;
}
static uint32_t pack(const C* c, unsigned n) {
	return (uint32_t) c->exponent[n & 7] << 24 | c->r[n & 7] >> 8;
}

static unsigned same(uint32_t v) {             // how many of its highest bits are alike
	v = v & LEAST ? ~v : v;
	return v ? (unsigned) __builtin_clz(v) : 32;
}
static struct Real fitted(C* c, int64_t man, int32_t exp, bool isDifference) {
	if (exp <= NOTHING) {
		if (!isDifference || man || exp < NOTHING) {
			overs(c, UNDER | UNDER_KEPT);
		}
		man = LEAST, exp = NOTHING;
	} else if (exp > 127) {
		man = man < 0 ? 0 : 0xFFFFFFFF, exp = 127;
		overs(c, OVER | OVER_KEPT);
	}
	return shown(c, (struct Real) { (int32_t) ((uint32_t) man ^ LEAST), exp });
}

static struct Real fromWhole(C* c, uint32_t v) {
	clear(c, PLAIN);
	if (!v) {
		return shown(c, (struct Real) { 0, NOTHING });
	} else if (v == 0xFFFFFFFF) {
		return shown(c, (struct Real) { (int32_t) LEAST, -1 });
	}
	unsigned const n = same(v);
	return shown(c, (struct Real) { (int32_t) (v << n ^ LEAST), 31 - (int32_t) n });
}
static uint32_t toWhole(C* c, struct Real v, bool isSeen) {
	int32_t const shift = 31 - v.exp;
	uint32_t to;
	if (isSeen) {
		clear(c, PLAIN);
	}
	if (shift <= 0) {
		to = v.man >= 0 ? MOST : LEAST;
		if (isSeen) {
			overs(c, OVER | OVER_KEPT);
		}
	} else {
		to = (uint32_t) (v.man >> (shift > 31 ? 31 : shift)) ^ (shift > 31 ? 0 : 1u << (31 - shift));
	}
	if (isSeen) {
		signs(c, to);
	}
	return to;
}

static struct Real negative(C* c, struct Real v) {
	clear(c, PLAIN);
	if (v.exp == NOTHING) {
		v.man = 0;
	} else if (v.man & MOST) {
		v.man = (int32_t) -(uint32_t) v.man;
	} else {
		v.exp = (int8_t) (v.man ? v.exp + 1 : v.exp - 1), v.man = (int32_t) ((uint32_t) v.man ^ LEAST);
	}
	return shown(c, v);
}
static struct Real positive(C* c, struct Real v) {
	clear(c, PLAIN);
	if (v.exp == NOTHING) {
		v.man = 0;
	} else if (v.man < 0) {
		if ((uint32_t) v.man != LEAST) {
			v.man = -v.man;
		} else if (v.exp == 127) {
			overs(c, OVER | OVER_KEPT);
			v.man = MOST;
		} else {
			v.exp++, v.man = 0;
		}
	}
	return shown(c, v);
}

static struct Real sum(C* c, struct Real a, struct Real b, bool isDifference) {
	clear(c, PLAIN);
	if (b.exp == NOTHING) {
		return !isDifference && a.exp == NOTHING ? shown(c, b) : shown(c, a);
	} else if (!isDifference && a.exp == NOTHING) {
		return shown(c, b);
	}
	int64_t one = (int64_t) a.man ^ LEAST, two = (int64_t) b.man ^ LEAST;
	int32_t const by = a.exp - b.exp;
	int32_t exp = by > 0 ? a.exp : b.exp;
	if (by >= 32) {
		return shown(c, a);
	} else if (by <= -32) {
		return isDifference ? negative(c, b) : shown(c, b);
	}
	one >>= by < 0 ? -by : 0, two >>= by > 0 ? by : 0;
	int64_t man = isDifference ? one - two : one + two;
	if (!man || exp == NOTHING) {
		exp = NOTHING, man = LEAST;
	} else if (man >= 0x100000000ll || man < -0x100000000ll) {
		man >>= 1, exp++;
	} else if (man < 0x80000000ll && man >= -0x80000000ll) {
		unsigned const n = same((uint32_t) man);
		man = (int64_t) ((uint64_t) man << n), exp -= (int32_t) n;
	}
	return fitted(c, man, exp, isDifference);
}
static struct Real product(C* c, struct Real a, struct Real b) {
	clear(c, PLAIN);
	if (a.exp == NOTHING || b.exp == NOTHING) {
		return shown(c, (struct Real) { 0, NOTHING });
	}
	int64_t man = (int64_t) ((a.man >> 8) ^ 0x800000) * ((b.man >> 8) ^ 0x800000) >> 15;
	int32_t exp = a.exp + b.exp;
	if (!man) {
		exp = NOTHING, man = LEAST;
	} else if (man >= 0x100000000ll || man < -0x100000000ll) {
		man >>= 1, exp++;
		if (man >= 0x100000000ll) {
			man >>= 1, exp++;
		}
	}
	return fitted(c, man, exp, false);
}
static struct Real normal(C* c, struct Real v) {
	clear(c, PLAIN);
	if (v.exp == NOTHING || !v.man) {
		if (v.man) {
			overs(c, UNDER | UNDER_KEPT);
		}
		return shown(c, (struct Real) { 0, NOTHING });
	}
	unsigned const n = same((uint32_t) v.man);
	v.man = n < 32 ? (int32_t) ((uint32_t) v.man << n) : 0, v.exp -= (int32_t) n;
	if (v.exp <= NOTHING) {
		v = (struct Real) { 0, NOTHING };
		overs(c, UNDER | UNDER_KEPT);
	}
	return shown(c, v);
}
static struct Real rounded(C* c, struct Real v) {
	clear(c, NEGATIVE | OVER | UNDER);
	if (v.man >= 0x7FFFFF80 && v.exp >= 127) {
		v.man = 0x7FFFFF00;
		overs(c, OVER | OVER_KEPT);
		return v;
	}
	if (v.man < 0x7FFFFF80) {
		v.man = (int32_t) (((uint32_t) v.man + 0x80) & 0xFFFFFF00);
	} else {
		v.man = (int32_t) (((uint32_t) v.man + 0x80) & 0x7FFFFF00), v.exp++;
	}
	c->r[ST] |= ((uint32_t) v.man >> 28 & NEGATIVE) | (v.exp == NOTHING ? UNDER | UNDER_KEPT : 0);
	return v;
}

// --- Whole numbers ---

enum Whole { ABS, ADD, ADD_CARRY, AND, AND_NOT, SHIFT, COMPARE, LOAD, SHIFT_PLAIN, TIMES, MINUS, MINUS_CARRY, NOT, OR, SUB, SUB_CARRY, SUB_IF, TEST, XOR };

static int32_t short24(uint32_t v) {
	return (int32_t) (v << 8) >> 8;
}
static void done(C* c, B* b, unsigned d, uint32_t v) {  // without flags
	c->r[d] = v;
	if (d >= BK) {
		special(c, b, d);
	}
}
static void logical(C* c, B* b, unsigned d, uint32_t v) {
	c->r[d] = v;
	if (d < 8) {
		clear(c, PLAIN);
		signs(c, v);
	} else if (d >= BK) {
		special(c, b, d);
	}
}
// v: what comes out; carry, over: whether it does; negative: what it is clamped to
static void arithmetic(C* c, B* b, unsigned d, uint32_t v, bool carry, bool over, bool negative) {
	c->r[d] = over && c->r[ST] & CLAMPS ? negative ? LEAST : MOST : v;
	if (d < 8) {
		clear(c, PLAIN | CARRY);
		c->r[ST] |= (carry ? CARRY : 0) | (over ? OVER | OVER_KEPT : 0);
		signs(c, v);
	} else if (d >= BK) {
		special(c, b, d);
	}
}
static void shifted(C* c, B* b, unsigned d, uint32_t v, uint32_t count, bool isSigned) {
	int32_t const n = (int32_t) (count << 25) >> 25;
	int64_t const wide = isSigned ? (int64_t) (int32_t) v : (int64_t) v;
	uint32_t const to = n < 0 ? (uint32_t) (wide >> (n < -32 ? 32 : -n)) : n < 32 ? v << n : 0;
	bool carry = false;
	if (n < 0) {
		carry = (isSigned || n >= -32) && (wide >> (n < -32 ? 32 : -n - 1) & 1);
	} else if (n > 0 && n <= 32) {
		carry = v << (n - 1) >> 31;
	}
	c->r[d] = to;
	if (d < 8) {
		clear(c, PLAIN | CARRY);
		signs(c, to);
		c->r[ST] |= carry;
	} else if (d >= BK) {
		special(c, b, d);
	}
}

static inline void whole(C* c, B* b, enum Whole what, unsigned d, uint32_t one, uint32_t two) {
	uint32_t const carry = c->r[ST] & CARRY;
	uint32_t v;
	switch (what) {
	case ABS:
		v = (int32_t) two < 0 ? -two : two;
		c->r[d] = v == LEAST && c->r[ST] & CLAMPS ? MOST : v;
		if (d < 8) {
			clear(c, PLAIN);
			signs(c, v);
			overs(c, v == LEAST ? OVER | OVER_KEPT : 0);
		} else if (d >= BK) {
			special(c, b, d);
		}
		break;
	case ADD:
		v = one + two;
		arithmetic(c, b, d, v, one > v, ((one ^ v) & (two ^ v)) >> 31, one >> 31);
		break;
	case ADD_CARRY:
		v = one + two + carry;
		arithmetic(c, b, d, v, (uint64_t) one + two + carry > 0xFFFFFFFF, ((one ^ v) & (two ^ v)) >> 31, one >> 31);
		break;
	case SUB:
		v = one - two;
		arithmetic(c, b, d, v, two > one, ((one ^ two) & (one ^ v)) >> 31, one >> 31);
		break;
	case SUB_CARRY:                           
		v = one - two - carry;
		arithmetic(c, b, d, v, (int64_t) one - two - carry < 0, ((one ^ two) & (one ^ v)) >> 31, one >> 31);
		break;
	case MINUS:
		v = -two;
		arithmetic(c, b, d, v, two > 0, (two & v) >> 31, two >> 31);
		break;
	case MINUS_CARRY:
		v = -two - carry;
		arithmetic(c, b, d, v, two || carry, (two & v) >> 31, two >> 31);
		break;
	case COMPARE:
		v = one - two;
		clear(c, PLAIN | CARRY);
		c->r[ST] |= (two > one ? CARRY : 0) | (((one ^ two) & (one ^ v)) >> 31 ? OVER | OVER_KEPT : 0);
		signs(c, v);
		break;
	case TIMES: {
		int64_t const all = (int64_t) short24(one) * short24(two);
		bool const over = all != (int32_t) all;
		c->r[d] = over && c->r[ST] & CLAMPS ? all < 0 ? LEAST : MOST : (uint32_t) all;
		if (d < 8) {
			clear(c, PLAIN);
			signs(c, (uint32_t) all);
			overs(c, over ? OVER | OVER_KEPT : 0);
		} else if (d >= BK) {
			special(c, b, d);
		}
		break;
	}
	case SUB_IF: done(c, b, d, one >= two ? (one - two) << 1 | 1 : one << 1); break;
	case SHIFT: shifted(c, b, d, one, two, true); break;
	case SHIFT_PLAIN: shifted(c, b, d, one, two, false); break;
	case AND: logical(c, b, d, one & two); break;
	case AND_NOT: logical(c, b, d, one & ~two); break;
	case OR: logical(c, b, d, one | two); break;
	case XOR: logical(c, b, d, one ^ two); break;
	case NOT: logical(c, b, d, ~two); break;
	case LOAD: logical(c, b, d, two); break;
	case TEST:
		clear(c, PLAIN);
		signs(c, one & two);
		break;
	}
}

// --- Instructions ---

static void rotated(C* c, B* b, unsigned d, uint32_t v, bool carry) {
	c->r[d] = v;
	if (d < 8) {
		clear(c, PLAIN | CARRY);
		signs(c, v);
		c->r[ST] |= carry;
	} else if (d >= BK) {
		special(c, b, d);
	}
}

static uint32_t operand(C* c, B* b, uint32_t op, bool isSigned) {  // by the two bits that say where it is
	switch (op >> 21 & 3) {
	case 0: return c->r[op & 31];
	case 1: return load(c, b, direct(c, op));
	case 2: return load(c, b, indirect(c, op >> 8, op & 0xFF));
	default: return isSigned ? (uint32_t) (int32_t) (int16_t) op : op & 0xFFFF;
	}
}
static struct Real realOperand(C* c, B* b, uint32_t op) {
	switch (op >> 21 & 3) {
	case 0: return get(c, op);
	case 1: return unpack(load(c, b, direct(c, op)));
	case 2: return unpack(load(c, b, indirect(c, op >> 8, op & 0xFF)));
	default: return unpackShort(op);
	}
}

static void general(C* c, B* b, uint32_t op) {
	static uint8_t const wholes[0x36] = {
		[0x01] = ABS, [0x02] = ADD_CARRY, [0x04] = ADD, [0x05] = AND, [0x06] = AND_NOT, [0x07] = SHIFT, [0x09] = COMPARE, [0x10] = LOAD, [0x13] = SHIFT_PLAIN,
		[0x15] = TIMES, [0x16] = MINUS_CARRY, [0x18] = MINUS, [0x1B] = NOT, [0x20] = OR, [0x2D] = SUB_CARRY, [0x2E] = SUB_IF, [0x30] = SUB, [0x34] = TEST,
		[0x35] = XOR,
	};
	unsigned const what = op >> 23 & 63, d = op >> 16 & 31, mode = op >> 21 & 3;
	switch (what) {
	case 0x05: case 0x06: case 0x1B: case 0x20: case 0x34: case 0x35: {
		uint32_t const two = operand(c, b, op, false);
		whole(c, b, (enum Whole) wholes[what], d, c->r[d], two);
		break;
	}
	case 0x01: case 0x02: case 0x04: case 0x07: case 0x09: case 0x10: case 0x13: case 0x15: case 0x16: case 0x18: case 0x2D: case 0x2E: case 0x30: {
		uint32_t const two = operand(c, b, op, true);
		whole(c, b, (enum Whole) wholes[what], d, c->r[d], two);
		break;
	}
	case 0x31: case 0x33: {                    // the other way round
		uint32_t const one = operand(c, b, op, true);
		whole(c, b, what == 0x31 ? SUB_CARRY : SUB, d, one, c->r[d]);
		break;
	}
	case 0x00: put(c, d, positive(c, realOperand(c, b, op))); break;
	case 0x03: {
		struct Real const two = realOperand(c, b, op);
		put(c, d, sum(c, get(c, d), two, false));
		break;
	}
	case 0x08: {
		struct Real const two = realOperand(c, b, op);
		sum(c, get(c, d), two, true);
		break;
	}
	case 0x0A: {
		struct Real const v = realOperand(c, b, op);
		c->r[d] = toWhole(c, v, d < 8);
		break;
	}
	case 0x0B: put(c, d, fromWhole(c, operand(c, b, op, true))); break;
	case 0x0C:
		c->idle = 1;
		c->r[ST] |= ENABLED;
		look(c, b);
		break;
	case 0x0D: {
		struct Real const v = realOperand(c, b, op);
		c->exponent[d & 7] = (int8_t) v.exp;
		c->r[d & 7] = v.exp == NOTHING ? 0 : c->r[d & 7];
		break;
	}
	case 0x0E: {
		struct Real const v = realOperand(c, b, op);
		clear(c, PLAIN);
		put(c, d, shown(c, v));
		break;
	}
	case 0x12: c->r[d & 7] = mode == 3 ? (uint32_t) unpackShort(op).man : mode ? operand(c, b, op, false) : c->r[op & 7]; break;
	case 0x14: {
		struct Real const two = realOperand(c, b, op);
		put(c, d, product(c, get(c, d), two));
		break;
	}
	case 0x17: put(c, d, negative(c, realOperand(c, b, op))); break;
	case 0x19:
		if (mode == 2) {
			load(c, b, indirect(c, op >> 8, op & 0xFF));
		}
		break;
	case 0x1A: put(c, d, normal(c, realOperand(c, b, op))); break;
	case 0x1C:
		if (mode == 1) {
			logical(c, b, d, load(c, b, c->r[SP]--));
		}
		break;
	case 0x1D:
		if (mode == 1) {
			struct Real const v = unpack(load(c, b, c->r[SP]--));
			clear(c, PLAIN);
			put(c, d, shown(c, v));
		}
		break;
	case 0x1E:
		if (mode == 1) {
			uint32_t const at = ++c->r[SP];
			store(c, b, at, c->r[d]);
		}
		break;
	case 0x1F:
		if (mode == 1) {
			store(c, b, ++c->r[SP], pack(c, d));
		}
		break;
	case 0x21: c->slow = op & 1; break;
	case 0x22: put(c, d, rounded(c, realOperand(c, b, op))); break;
	case 0x23: case 0x24: case 0x25: case 0x26:
		if (mode == 3) {
			uint32_t const v = c->r[d], in = what & 1 ? what == 0x23 ? v >> 31 : v & 1 : c->r[ST] & CARRY;
			rotated(c, b, d, what < 0x25 ? v << 1 | in : v >> 1 | in << 31, what < 0x25 ? v >> 31 : v & 1);
		}
		break;
	case 0x27:
		c->r[RC] = operand(c, b, op, false);
		c->r[RS] = c->r[RE] = c->pc;
		c->r[ST] |= REPEATS;
		c->clock += 3;
		c->delayed = 1;
		break;
	case 0x28: case 0x2A:
		if (mode == 1 || mode == 2) {
			uint32_t const at = mode == 1 ? direct(c, op) : indirect(c, op >> 8, op & 0xFF);
			store(c, b, at, what == 0x28 ? pack(c, d) : c->r[d]);
		}
		break;
	case 0x2F: case 0x32: {
		struct Real const two = realOperand(c, b, op);
		put(c, d, what == 0x2F ? sum(c, get(c, d), two, true) : sum(c, two, get(c, d), true));
		break;
	}
	case 0x36:
		if (mode == 1 || mode == 2) {
			load(c, b, mode == 1 ? direct(c, op) : indirect(c, op >> 8, op & 0xFF));
		}
		break;
	default: break;
	}
}

static void three(C* c, B* b, uint32_t op) {
	static uint8_t const wholes[17] = { ADD_CARRY, 0, ADD, AND, AND_NOT, SHIFT, 0, COMPARE, SHIFT_PLAIN, 0, TIMES, OR, SUB_CARRY, 0, SUB, TEST, XOR };
	unsigned const what = op >> 23 & 63, d = op >> 16 & 31, mode = op >> 21 & 3;
	struct Pair at = { 0, 0 };
	if (mode == 3) {
		at = pair(c, op >> 8 & 0xFF, op & 0xFF);
	} else if (mode) {
		at.first = at.second = indirect(c, mode == 1 ? op >> 8 : op, 1);
	}
	if (what == 1 || what == 6 || what == 9 || what == 13) {
		struct Real const one = mode & 1 ? unpack(load(c, b, at.first)) : get(c, op >> 8), two = mode & 2 ? unpack(load(c, b, at.second)) : get(c, op);
		struct Real const v = what == 9 ? product(c, one, two) : sum(c, one, two, what != 1);
		if (what != 6) {
			put(c, d, v);
		}
	} else if (what < 17) {
		uint32_t const one = mode & 1 ? load(c, b, at.first) : c->r[op >> 8 & 31], two = mode & 2 ? load(c, b, at.second) : c->r[op & 31];
		whole(c, b, (enum Whole) wholes[what], d, one, two);
	}
}

static void conditional(C* c, B* b, uint32_t op) {
	unsigned const mode = op >> 21 & 3, d = op >> 16 & 31;
	uint32_t const at = mode == 2 ? indirect(c, op >> 8, op & 0xFF) : direct(c, op);
	if (!is(c, op >> 23)) {
		return;
	}
	if (op & 1u << 28) {
		done(c, b, d, mode == 0 ? c->r[op & 31] : mode == 3 ? (uint32_t) (int32_t) (int16_t) op : load(c, b, at));
	} else {
		put(c, d, mode == 0 ? get(c, op) : mode == 3 ? unpackShort(op) : unpack(load(c, b, at)));
	}
}

static void one(C* c, B* b);
static void delayed(C* c, B* b, bool goes, uint32_t to) {  // three more instructions come before it goes there
	c->delayed = 1;
	one(c, b);
	one(c, b);
	one(c, b);
	c->pc = goes ? to : c->pc;
	delayOver(c, b);
}
static void jump(C* c, B* b, uint32_t op) {
	unsigned const what = op >> 23 & 63;
	bool const waits = op >> 21 & 1;
	uint32_t const from = c->pc;
	if (what < 0x0C) {
		switch (what >> 1) {
		case 0:
			c->pc = op & 0xFFFFFF, c->clock += 3;
			if (c->pc < from && !c->delayed) {
				roundTop(c);
			}
			break;
		case 1: delayed(c, b, true, op & 0xFFFFFF); break;
		case 2:
			store(c, b, ++c->r[SP], from);
			c->pc = op & 0xFFFFFF, c->clock += 3;
			break;
		case 4:
			c->r[RS] = from, c->r[RE] = op & 0xFFFFFF;
			c->r[ST] |= REPEATS;
			c->clock += 3;
			break;
		default: break;
		}
		return;
	}
	bool goes = is(c, op >> 16);
	uint32_t const near = from + (uint32_t) (int32_t) (int16_t) op;
	switch (what) {
	case 0x10: case 0x14:
	case 0x18: case 0x19: case 0x1A: case 0x1B: case 0x1C: case 0x1D: case 0x1E: case 0x1F: {
		if (what >= 0x18) {                    // it counts a register down, of which 24 bits matter
			uint32_t* const n = &c->r[AR + (op >> 22 & 7)];
			*n = (*n & 0xFF000000) | ((*n - 1) & 0xFFFFFF);
			goes = goes && !(*n & 0x800000);
		}
		bool const isNear = what & 4;
		if (waits) {
			delayed(c, b, goes, isNear ? near + 2 : c->r[op & 31]);
		} else if (goes) {
			c->pc = isNear ? near : c->r[op & 31], c->clock += 3;
			if (c->pc < from && !c->delayed) {
				roundTop(c);
			}
		}
		break;
	}
	case 0x20: case 0x24:
		if (goes) {
			store(c, b, ++c->r[SP], from);
			c->pc = what == 0x24 ? near : c->r[op & 31], c->clock += 3;
		}
		break;
	case 0x28:
		if (goes) {
			trap(c, b, op & 63);
		}
		break;
	case 0x30: case 0x31:
		if (goes) {
			c->pc = load(c, b, c->r[SP]--), c->clock += 3;
			if (what == 0x30) {
				c->r[ST] |= ENABLED;
				look(c, b);
			}
		}
		break;
	default: break;
	}
}

static uint32_t clamped(const C* c, int64_t v) {
	return c->r[ST] & CLAMPS && v != (int32_t) v ? v < 0 ? LEAST : MOST : (uint32_t) v;
}
static void both(C* c, B* b, uint32_t op) {    // a product and a sum or a difference
	unsigned const form = op >> 24 & 3, what = op >> 26 & 3, first = op >> 19 & 7, second = op >> 16 & 7;
	struct Pair const at = pair(c, op >> 8 & 0xFF, op & 0xFF);
	uint32_t const three = load(c, b, at.first), four = load(c, b, at.second);
	unsigned const to = op >> 23 & 1, other = (op >> 22 & 1) | 2;
	if (what < 2) {
		struct Real const x = unpack(three), y = unpack(four), s = get(c, first), t = get(c, second);
		struct Real const all = form == 0 ? product(c, x, y) : form == 2 ? product(c, s, t) : product(c, x, s);
		struct Real const v = form == 0 ? sum(c, s, t, what) : form == 1 ? sum(c, y, t, what) : form == 2 ? sum(c, x, y, what) : sum(c, t, y, what);
		put(c, other, v);
		put(c, to, all);
	} else {
		uint32_t const s = c->r[first], t = c->r[second];
		int64_t const all = (int64_t) short24(form == 2 ? s : three) * short24(form == 0 ? four : form == 2 ? t : s);
		uint32_t const p = form == 0 ? s : form == 1 ? four : form == 2 ? three : t, q = form == 0 || form == 1 ? t : four;
		clear(c, PLAIN);
		c->r[to] = clamped(c, all);
		c->r[other] = clamped(c, what == 2 ? (int64_t) (int32_t) p + (int32_t) q : (int64_t) (int32_t) p - (int32_t) q);
	}
}

static void parallel(C* c, B* b, uint32_t op) {  // something and a store, or two loads or stores
	unsigned const what = op >> 25 & 31, d = op >> 22 & 7, from = op >> 19 & 7, third = op >> 16 & 7;
	if (what < 4) {
		struct Pair const at = pair(c, op >> 8 & 0xFF, op & 0xFF);
		switch (what) {
		case 0:
			store(c, b, at.first, pack(c, third));
			store(c, b, at.second, pack(c, d));
			break;
		case 1:
			store(c, b, at.first, c->r[third]);
			store(c, b, at.second, c->r[d]);
			break;
		case 2:
			put(c, from, unpack(load(c, b, at.first)));
			put(c, d, unpack(load(c, b, at.second)));
			break;
		default:
			c->r[from] = load(c, b, at.first);
			c->r[d] = load(c, b, at.second);
			break;
		}
		return;
	} else if (what > 0x17) {
		return;
	}
	struct Pair const at = pair(c, op & 0xFF, op >> 8 & 0xFF);
	uint32_t const two = load(c, b, at.first), kept = what == 0x04 || what == 0x06 || what == 0x0B || what == 0x0C || what == 0x0F || what == 0x11 || what == 0x15
		? pack(c, third) : c->r[third];
	switch (what) {
	case 0x04: put(c, d, positive(c, unpack(two))); break;
	case 0x05: whole(c, b, ABS, d, 0, two); break;
	case 0x06: put(c, d, sum(c, get(c, from), unpack(two), false)); break;
	case 0x07: whole(c, b, ADD, d, c->r[from], two); break;
	case 0x08: whole(c, b, AND, d, c->r[from], two); break;
	case 0x09: whole(c, b, SHIFT, d, two, c->r[from]); break;
	case 0x0A:
		c->exponent[d] = (int32_t) two >> 24;
		c->r[d] = toWhole(c, unpack(two), true);
		break;
	case 0x0B: put(c, d, fromWhole(c, two)); break;
	case 0x0C: put(c, d, unpack(two)); break;
	case 0x0D: c->r[d] = two; break;
	case 0x0E: whole(c, b, SHIFT_PLAIN, d, two, c->r[from]); break;
	case 0x0F: put(c, d, product(c, get(c, from), unpack(two))); break;
	case 0x10: whole(c, b, TIMES, d, c->r[from], two); break;
	case 0x11: put(c, d, negative(c, unpack(two))); break;
	case 0x12: whole(c, b, MINUS, d, 0, two); break;
	case 0x13: whole(c, b, NOT, d, 0, two); break;
	case 0x14: whole(c, b, OR, d, c->r[from], two); break;
	case 0x15: put(c, d, sum(c, unpack(two), get(c, from), true)); break;
	case 0x16: whole(c, b, SUB, d, two, c->r[from]); break;
	default: whole(c, b, XOR, d, c->r[from], two); break;
	}
	store(c, b, at.second, kept);
}

static void one(C* c, B* b) {
	uint32_t const op = load(c, b, c->pc++);
	c->clock += c->slow ? 16 : 1;
	switch (op >> 29) {
	case 0: general(c, b, op); break;
	case 1: three(c, b, op); break;
	case 2: conditional(c, b, op); break;
	case 3: jump(c, b, op); break;
	case 4: both(c, b, op); break;
	case 6: parallel(c, b, op); break;
	default: break;
	}
}

// --- Outside ---

void cpu320c31Stop(struct Cpu320c31* c) {
	runUntil = c->clock < runUntil ? c->clock : runUntil;
}

void cpu320c31Run(struct Cpu320c31* c, const struct Cpu320c31Bus* b, int64_t until) {
	if (c->clock >= until) {
		return;
	}
	runUntil = until;
	rounds.top = UINT32_MAX, rounds.isOn = false;
	look(c, b);
	while (c->clock < runUntil) {
		if (c->idle) {
			c->clock = runUntil;
			break;
		}
		if (c->r[ST] & REPEATS && c->pc == c->r[RE] + 1) {
			if ((int32_t) --c->r[RC] >= 0) {
				c->pc = c->r[RS];
				one(c, b);
			} else {
				c->r[ST] &= ~(uint32_t) REPEATS;
				if (c->delayed) {
					delayOver(c, b);
				}
			}
			continue;
		}
		one(c, b);
	}
}

void cpu320c31Reset(struct Cpu320c31* c, const struct Cpu320c31Bus* b) {
	c->pc = load(c, b, 0);
	c->r[IE] = c->r[ST] = c->r[IOF] = 0;
	c->r[IF] = c->lines & LINES;
	c->delayed = c->pending = c->idle = c->slow = 0;
}

void cpu320c31Loaded(struct Cpu320c31* c) {
	c->lines &= LINES;
	c->delayed &= 1, c->pending &= 1, c->idle &= 1, c->slow &= 1, c->held &= 1;
	for (unsigned i = 0; i < 8; i++) {
		c->exponent[i] = (int8_t) c->exponent[i];
	}
}
