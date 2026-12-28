/* Copyright (c) Bryan McPhail, Phil Stroffolino
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's devices/cpu/arm/arm.cpp (BSD-3-Clause). */

#include "cpuarm2.h"

#include <stddef.h>
#include <string.h>

enum { USER, FAST, INTERRUPT, SUPERVISOR };
#define FLAG_N (1u << 31)
#define FLAG_Z (1u << 30)
#define FLAG_C (1u << 29)
#define FLAG_V (1u << 28)
#define FLAG_I (1u << 27)
#define FLAG_F (1u << 26)
#define CONDITIONS (FLAG_N | FLAG_Z | FLAG_C | FLAG_V)
#define MODE 3u
#define ADDRESS 0x03FFFFFCu
enum { SETS = 1 << 20, LOADS = 1 << 20, BACK = 1 << 21, BYTE = 1 << 22, OTHERS = 1 << 22, UP = 1 << 23, BEFORE = 1 << 24, WITH_PC = 1 << 15, SHORT_LOOP = 40 };

static struct ArcArm2* running;
static const struct ArcArm2Bus* bus;
static int64_t stop;                 // where the run ends
static uint32_t changes;             // how often something was written, or a board's function was asked

static inline uint32_t load32(const uint8_t* from) {
	uint32_t v;
	memcpy(&v, from, 4);
#if __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
	v = __builtin_bswap32(v);
#endif
	return v;
}

static inline void store32(uint8_t* to, uint32_t v) {
#if __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
	v = __builtin_bswap32(v);
#endif
	memcpy(to, &v, 4);
}

static inline uint32_t turned(uint32_t v, unsigned by) {
	return v >> (by & 31) | v << (-by & 31);
}

static uint32_t otherRead(uint32_t address, uint32_t mask) {
	changes++;
	return bus->readOther ? bus->readOther(address, mask) : 0xFFFFFFFF;
}

static void otherWrite(uint32_t address, uint32_t data, uint32_t mask) {
	if (bus->writeOther) {
		bus->writeOther(address, data, mask);
	}
}

static inline uint32_t read32(uint32_t address) {
	uint32_t const at = address & ADDRESS;
	const uint8_t* const page = at < ARC_ARM2_TOP ? bus->read[at / ARC_ARM2_PAGE] : NULL;
	return turned(page ? load32(page + at % ARC_ARM2_PAGE) : otherRead(at, 0xFFFFFFFF), (address & 3) * 8);
}

static inline uint32_t read8(uint32_t address) {
	uint32_t const at = address & (ADDRESS | 3), shift = (at & 3) * 8;
	const uint8_t* const page = at < ARC_ARM2_TOP ? bus->read[at / ARC_ARM2_PAGE] : NULL;
	return page ? page[at % ARC_ARM2_PAGE] : otherRead(at & ~3u, 0xFFu << shift) >> shift & 0xFF;
}

static inline void write32(uint32_t address, uint32_t data) {
	uint32_t const at = address & ADDRESS;
	uint8_t* const page = at < ARC_ARM2_TOP ? bus->write[at / ARC_ARM2_PAGE] : NULL;
	changes++;
	if (page) {
		store32(page + at % ARC_ARM2_PAGE, data);
	} else {
		otherWrite(at, data, 0xFFFFFFFF);
	}
}

static inline void write8(uint32_t address, uint8_t data) {
	uint32_t const at = address & (ADDRESS | 3), shift = (at & 3) * 8;
	uint8_t* const page = at < ARC_ARM2_TOP ? bus->write[at / ARC_ARM2_PAGE] : NULL;
	changes++;
	if (page) {
		page[at % ARC_ARM2_PAGE] = data;
	} else {
		otherWrite(at & ~3u, (uint32_t) data << shift, 0xFFu << shift);
	}
}

// --- Modes ---

static void modeSet(struct ArcArm2* p, unsigned mode) {
	unsigned const old = p->flags & MODE;
	if (old == mode) {
		return;
	}
	for (unsigned i = 0; i < 7; i++) {      // registers 8 to 12 are only the fast interrupt's own
		unsigned const keep = i < 5 && old != FAST ? USER : old, take = i < 5 && mode != FAST ? USER : mode;
		p->bank[keep][i] = p->r[8 + i];
		p->r[8 + i] = p->bank[take][i];
	}
	p->flags = (p->flags & ~MODE) | mode;
}

static void enter(struct ArcArm2* p, unsigned mode, uint32_t vector, uint32_t masks) {
	uint32_t const from = p->pc | p->flags;
	modeSet(p, mode);
	p->r[14] = from;
	p->flags |= masks;
	p->pc = vector;
}

// --- The 156's coprocessor ---

static uint32_t fromTens(uint32_t v) {
	uint32_t out = 0;
	for (uint32_t i = 0, by = 1; i < 32; i += 4, by *= 10) {
		out += (v >> i & 15) * by;
	}
	return out;
}

static uint32_t toTens(uint32_t v) {
	uint32_t out = 0;
	for (unsigned i = 0; i < 32; i += 4, v /= 10) {
		out |= v % 10 << i;
	}
	return out;
}

static void coprocessor(struct ArcArm2* p, uint32_t op) {
	enum { REGISTER = 1 << 4, TO_ARM = 1 << 20 };
	uint32_t* const c = p->coprocessor;
	unsigned const mine = op >> 12 & 15, its = op >> 16 & 15;
	uint32_t const self = mine == 15 ? p->pc | p->flags : p->r[mine];
	if (!(op & REGISTER)) {                 // divide
		c[3] = c[1] ? c[0] / c[1] : 0xFFFFFFFF, c[4] = c[1] ? c[0] % c[1] : 0xFFFFFFFF;
	} else if (op & TO_ARM) {
		if (mine != 15) {
			p->r[mine] = c[its];
		}
	} else {
		c[its] = self;
		if (its == 2) {
			uint32_t const a = fromTens(c[0]), b = fromTens(c[1]);
			c[5] = self == 0 ? toTens(a + b) : self == 1 ? toTens(a * b) : self == 3 ? toTens(a - b) : c[5];
		}
	}
}

// --- Instructions ---

static uint32_t registerOf(const struct ArcArm2* p, unsigned n, uint32_t ahead) {
	return n == 15 ? (p->pc | p->flags) + ahead : p->r[n];
}

// A shifted register, and the bit that was shifted out last as 0 or not
static inline uint32_t shifted(struct ArcArm2* p, uint32_t op, uint32_t* carry) {
	uint32_t const v = registerOf(p, op & 15, 8);
	unsigned by = op >> 7 & 31;
	if (!(op & 0xFF0)) {
		*carry = p->flags & FLAG_C;
		return v;
	} else if (op & 0x10) {
		p->clock++;
		by = registerOf(p, op >> 8 & 15, 0) & 0xFF;
		if (!by) {
			*carry = p->flags & FLAG_C;
			return v;
		}
	} else if (!by) {
		if ((op >> 5 & 3) == 3) {           // through the carry, by one
			*carry = v & 1;
			return v >> 1 | (p->flags & FLAG_C) << 2;
		}
		by = 32;
	}
	switch (op >> 5 & 3) {
	case 0:
		*carry = by < 32 ? v & 1u << (32 - by) : by == 32 ? v & 1 : 0;
		return by < 32 ? v << by : 0;
	case 1:
		*carry = by < 32 ? v & 1u << (by - 1) : by == 32 ? v >> 31 : 0;
		return by < 32 ? v >> by : 0;
	case 2:
		by = by > 32 ? 32 : by;
		*carry = v & 1u << (by - 1);
		return by < 32 ? (uint32_t) ((int32_t) v >> by) : (uint32_t) ((int32_t) v >> 31);
	default:
		*carry = v & 1u << ((by - 1) & 31);
		return turned(v, by);
	}
}

static inline uint32_t signZero(uint32_t v) {
	return (v & FLAG_N) | (v ? 0 : FLAG_Z);
}

static inline uint32_t addFlags(uint32_t a, uint32_t b, uint32_t sum) {
	uint32_t const carries = (a & b) | ((a | b) & ~sum), over = (a ^ sum) & (b ^ sum);
	return signZero(sum) | (carries >> 31 ? FLAG_C : 0) | (over >> 31 ? FLAG_V : 0);
}

// Whether something may have changed that lets an interrupt through
static bool compute(struct ArcArm2* p, uint32_t op) {
	enum { CONSTANT = 1 << 25 };
	unsigned const kind = op >> 21 & 15, to = op >> 12 & 15, from = op >> 16 & 15;
	uint32_t carry, b;
	p->clock++;
	if (op & CONSTANT) {
		unsigned const by = op >> 7 & 30;
		b = turned(op & 0xFF, by);
		carry = by ? b & FLAG_N : p->flags & FLAG_C;
	} else {
		b = shifted(p, op, &carry);
	}
	uint32_t const a = from == 15 ? (p->pc + 8) & ADDRESS : p->r[from], in = p->flags >> 29 & 1;
	uint32_t out, set;
	p->pc = (p->pc + 4) & ADDRESS;
	switch (kind) {
	case 0x0: case 0x8: out = a & b; break;
	case 0x1: case 0x9: out = a ^ b; break;
	case 0x2: case 0xA: out = a - b; break;
	case 0x3: out = b - a; break;
	case 0x4: case 0xB: out = a + b; break;
	case 0x5: out = a + b + in; break;
	case 0x6: out = a - b - !in; break;
	case 0x7: out = b - a - !in; break;
	case 0xC: out = a | b; break;
	case 0xD: out = b; break;
	case 0xE: out = a & ~b; break;
	default: out = ~b; break;
	}
	if (op & SETS) {
		switch (kind) {
		case 0x2: case 0x6: case 0xA: set = addFlags(a, ~b, out); break;
		case 0x3: case 0x7: set = addFlags(b, ~a, out); break;
		case 0x4: case 0x5: case 0xB: set = addFlags(a, b, out); break;
		default: set = signZero(out) | (carry ? FLAG_C : 0) | (p->flags & FLAG_V); break;
		}
		p->flags = (p->flags & ~CONDITIONS) | set;
	}
	bool const compares = kind >= 8 && kind < 12;
	if (to != 15) {
		if (!compares) {
			p->r[to] = out;
		}
		return false;
	} else if (compares && !(op & SETS)) {
		return false;
	}
	p->clock += 2;
	if (!compares) {
		p->pc = out & ADDRESS;
	}
	if (op & SETS) {                        // the flags come with it, and in any mode but a user's the masks and the mode
		if (p->flags & MODE) {
			uint32_t const flags = out & ~ADDRESS;
			modeSet(p, flags & MODE);
			p->flags = flags;
			return true;
		}
		p->flags = (p->flags & ~CONDITIONS) | (out & CONDITIONS);
	}
	return false;
}

static void multiply(struct ArcArm2* p, uint32_t op) {
	enum { ADDS = 1 << 21 };
	uint32_t const out = registerOf(p, op & 15, 0) * registerOf(p, op >> 8 & 15, 0) + (op & ADDS ? registerOf(p, op >> 12 & 15, 0) : 0);
	unsigned const to = op >> 16 & 15;
	p->clock += 2;
	if (to != 15) {
		p->r[to] = out;
	}
	if (op & SETS) {
		p->flags = (p->flags & ~(FLAG_N | FLAG_Z)) | signZero(out);
	}
}

static void single(struct ArcArm2* p, uint32_t op) {
	enum { BY_REGISTER = 1 << 25 };
	uint32_t carry;
	unsigned const with = op >> 12 & 15, from = op >> 16 & 15;
	uint32_t const by = op & BY_REGISTER ? shifted(p, op, &carry) : op & 0xFFF, base = from == 15 ? p->pc + 8 : p->r[from], moved = op & UP ? base + by : base - by;
	uint32_t const at = op & BEFORE ? moved : base;
	if (op & LOADS) {
		p->clock += 3;
		uint32_t const v = op & BYTE ? read8(at) : read32(at);
		if (from != 15 && (!(op & BEFORE) || (op & BACK))) {
			p->r[from] = moved;             // (what was loaded takes its place if that is the same register)
		}
		if (with != 15) {
			p->r[with] = v;
		} else if (!(op & BYTE)) {          // to an address that isn't a longword's: the instruction after it. One game does that.
			p->clock += 2;
			p->pc = v & ADDRESS;
			p->pc -= v & 3 ? 0 : 4;
		}
	} else {
		p->clock += 2;
		if (op & BYTE) {
			write8(at, (uint8_t) registerOf(p, with, 0));
		} else {
			write32(at, registerOf(p, with, 8));
		}
		if (from != 15 && ((op & BEFORE) ? (op & BACK) != 0 : with != from)) {
			p->r[from] = moved;
		}
	}
}

static bool block(struct ArcArm2* p, uint32_t op) {
	unsigned const from = op >> 16 & 15, count = (unsigned) __builtin_popcount(op & 0xFFFF), mode = p->flags & MODE;
	uint32_t const base = registerOf(p, from, 0), after = op & UP ? base + count * 4 : base - count * 4;
	uint32_t at = op & UP ? base + (op & BEFORE ? 4 : 0) : after + (op & BEFORE ? 0 : 4);  // the lowest register is always at the lowest address
	bool const users = (op & OTHERS) && (!(op & LOADS) || !(op & WITH_PC));
	if (users) {
		modeSet(p, USER);
	}
	if (op & LOADS) {
		for (unsigned n = 0; n < 15; n++) {
			if (op >> n & 1) {
				p->r[n] = read32(at);
				at += 4;
			}
		}
		p->clock += count + 2;
		if (users) {
			modeSet(p, mode);
		}
		if ((op & BACK) && from != 15 && !(op >> from & 1)) {
			p->r[from] = after;
		}
		if (op & WITH_PC) {
			uint32_t const v = read32(at);
			p->clock += 2;
			p->pc = (v & ADDRESS) - 4;
			if (op & OTHERS) {
				modeSet(p, v & MODE);
				p->flags = v & ~ADDRESS;
			}
			return true;
		}
	} else {
		for (unsigned n = 0; n < 16; n++) {
			if (op >> n & 1) {
				write32(at, registerOf(p, n, 12));
				at += 4;
			}
		}
		p->clock += count + 1;
		if (users) {
			modeSet(p, mode);
		}
		if ((op & BACK) && from != 15) {
			p->r[from] = after;
		}
	}
	return false;
}

static inline bool passes(uint32_t flags, unsigned condition) {
	bool const n = flags >> 31, z = flags >> 30 & 1, c = flags >> 29 & 1, v = flags >> 28 & 1;
	bool yes;
	switch (condition >> 1) {
	case 0: yes = z; break;
	case 1: yes = c; break;
	case 2: yes = n; break;
	case 3: yes = v; break;
	case 4: yes = c && !z; break;
	case 5: yes = n == v; break;
	case 6: yes = !z && n == v; break;
	default: yes = true; break;
	}
	return yes != (condition & 1);
}

// --- Running ---

struct Loop {              // the last short way back that was taken, with the state it was taken in
	uint32_t pc, changes, flags, r[15];
	int64_t clock;
};

// Whether register n does no more in a loop than count its rounds, by so much each: one instruction adds that, and no other has to do with it
static bool onlyCounts(uint32_t from, uint32_t end, unsigned n, uint32_t by) {
	enum { SUB = 2, ADD = 4, TST = 8, CMN = 11, MOV = 13, MVN = 15 };
	unsigned counts = 0;
	for (uint32_t at = from; at < end; at += 4) {
		const uint8_t* const page = at < ARC_ARM2_TOP ? bus->read[at / ARC_ARM2_PAGE] : NULL;
		if (!page) {
			return false;
		}
		uint32_t const op = load32(page + at % ARC_ARM2_PAGE);
		unsigned const what = op >> 21 & 15, one = op >> 16 & 15, to = op >> 12 & 15;
		bool const has = op >> 25 & 1;       // a number in a calculation, a register in an access
		if (to == 15 || (op >> 26 & 3) > 1) {
			return false;
		} else if (op >> 26 & 1) {
			if (!(op >> 20 & 1) || one == n || to == n || (has && (op & 15) == n)) {
				return false;
			}
			continue;
		}
		if (!has && ((op & 0x90) == 0x90 || (op & 15) == n || (op & 0x10 && (op >> 8 & 15) == n))) {
			return false;
		}
		bool const only = what >= TST && what <= CMN;
		if (!only && to == n) {
			uint32_t const number = op & 0xFF;
			unsigned const turn = op >> 7 & 30;
			uint32_t const value = turn ? number >> turn | number << (32 - turn) : number;
			if (op >> 28 != 14 || op >> 20 & 1 || !has || one != n || !(what == ADD ? by == value : what == SUB && by == 0 - value)) {
				return false;
			}
			counts++;
		} else if (one == n && what != MOV && what != MVN) {
			return false;
		}
	}
	return counts == 1;
}

// Nothing was written, no function asked, and all registers are as they were the last time: it goes on like that until something else happens. One of them
// may count the rounds.
static inline void loopLook(struct Loop* l, struct ArcArm2* p, uint32_t to) {
	if (l->pc == p->pc && l->changes == changes) {
		unsigned n = 0, others = l->flags == p->flags ? 0 : 2;
		for (unsigned i = 0; i < 15 && others < 2; i++) {
			if (l->r[i] != p->r[i]) {
				n = i, others++;
			}
		}
		uint32_t const by = p->r[n] - l->r[n];
		if (stop > p->clock && (!others || (others == 1 && onlyCounts(to, p->pc, n, by)))) {
			int64_t const length = p->clock - l->clock, rounds = (stop - p->clock) / length;
			p->clock += rounds * length;
			p->r[n] += (uint32_t) rounds * by;
		}
		if (others) {
			l->flags = p->flags;
			memcpy(l->r, p->r, sizeof(l->r));
		}
	} else {
		l->pc = p->pc, l->changes = changes, l->flags = ~p->flags;
	}
	l->clock = p->clock;
}

void arcArm2Run(struct ArcArm2* p, const struct ArcArm2Bus* b, int64_t until) {
	if (p->held) {
		p->clock = p->clock < until ? until : p->clock;
		return;
	}
	struct Loop loop = { .pc = 1 };
	bool look = true;
	running = p, bus = b, stop = until;
	while (p->clock < stop) {
		if (look) {
			look = false;
			if (p->fiq && !(p->flags & FLAG_F)) {
				p->pc = (p->pc + 4) & ADDRESS;
				enter(p, FAST, 0x1C, FLAG_I | FLAG_F);
				if (b->acknowledge) {
					b->acknowledge();
				}
			} else if (p->irq && !(p->flags & FLAG_I)) {
				p->pc = (p->pc + 4) & ADDRESS;
				enter(p, INTERRUPT, 0x18, FLAG_I);
				if (b->acknowledge) {
					b->acknowledge();
				}
			}
			loop.pc = 1;
		}
		uint32_t const pc = p->pc, before = changes;
		const uint8_t* const page = pc < ARC_ARM2_TOP ? b->read[pc / ARC_ARM2_PAGE] : NULL;
		uint32_t const op = page ? load32(page + pc % ARC_ARM2_PAGE) : otherRead(pc, 0xFFFFFFFF);
		if (op >> 28 != 14 && !passes(p->flags, op >> 28)) {
			p->clock++;
			p->pc = (pc + 4) & ADDRESS;
			continue;
		}
		switch (op >> 24 & 15) {
		case 0:
			if ((op & 0xC000F0) == 0x90) {
				multiply(p, op);
				break;
			}
			// falls through
		case 1: case 2: case 3:
			look = compute(p, op);
			continue;
		case 4: case 5: case 6: case 7:
			single(p, op);
			look = before != changes;
			break;
		case 8: case 9:
			look = block(p, op) || before != changes;
			break;
		case 11:
			p->r[14] = ((pc + 4) & ADDRESS) | p->flags;
			// falls through
		case 10: {
			uint32_t const to = (pc + 8 + ((uint32_t) ((int32_t) (op << 8) >> 6))) & ADDRESS;
			p->clock += 3;
			if (to <= pc && pc - to <= SHORT_LOOP) {
				loopLook(&loop, p, to);
			}
			p->pc = to;
			continue;
		}
		case 14:
			coprocessor(p, op);
			p->clock++;
			break;
		case 15:
			p->pc = (pc + 4) & ADDRESS;
			enter(p, SUPERVISOR, 0x08, FLAG_I);
			p->clock += 3;
			continue;
		default:
			p->clock++;
			break;
		}
		p->pc = (p->pc + 4) & ADDRESS;
	}
	running = NULL;
}

int64_t arcArm2Now(void) {
	return running ? running->clock : 0;
}

uint32_t arcArm2Pc(void) {
	return running ? running->pc : 0;
}

void arcArm2Stop(void) {
	stop = 0;
}

void arcArm2Wait(int64_t cycles) {
	running->clock += cycles;
}

void arcArm2Map(struct ArcArm2Bus* b, uint32_t start, uint32_t end, const void* read, void* write) {
	for (uint32_t page = start / ARC_ARM2_PAGE; page <= end / ARC_ARM2_PAGE && page < ARC_ARM2_PAGES; page++) {
		uint32_t const at = page * ARC_ARM2_PAGE - start;
		b->read[page] = read ? (const uint8_t*) read + at : NULL;
		b->write[page] = write ? (uint8_t*) write + at : NULL;
	}
}

void arcArm2Reset(struct ArcArm2* p) {
	int64_t const clock = p->clock;
	uint8_t const held = p->held;
	memset(p, 0, sizeof(*p));
	p->clock = clock, p->held = held;
	p->flags = FLAG_I | FLAG_F | SUPERVISOR;
}

void arcArm2Power(struct ArcArm2* p) {
	memset(p, 0, sizeof(*p));
	arcArm2Reset(p);
}

void arcArm2Frame(struct ArcArm2* p, int64_t cycles) {
	p->clock -= cycles;
}

void arcArm2Loaded(struct ArcArm2* p) {
	p->pc &= ADDRESS, p->flags &= ~ADDRESS;
	p->clock = p->clock < 0 || p->clock > 1 << 24 ? 0 : p->clock;
}
