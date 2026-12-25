/* Copyright (c) R. Belmont, Olivier Galibert
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's cpu/m6502/m3745x.cpp, m740.cpp, om740.lst, dm740.lst and m6502.cpp (BSD-3-Clause). */

#include "cpu37450.h"

#include <string.h>

enum { C = 0x01, Z = 0x02, I = 0x04, D = 0x08, B = 0x10, T = 0x20, V = 0x40, N = 0x80 };
enum { PORTS = 0xD6, LEVEL = 0xE2, CONTROL = 0xE3, INTERRUPTS = 0xFC };  // its registers, on page 0
enum { CONVERTED = 0x20, READY = 8, CONVERTS = 50 };
enum { RESETS = 0xFF };                                                   // as `vector`: a reset comes next

// --- Its interrupts ---

static bool asks(const struct Arc37450* p) {
	return (p->asks[0] & p->lets[0] & 0x1C) || (p->asks[1] & p->lets[1] & 0x38);
}
static void look(struct Arc37450* p) {  // which is served: the later one keeps its vector when none asks any more
	unsigned const first = p->asks[0] & p->lets[0], second = p->asks[1] & p->lets[1];
	if (first & 0x1C) {
		p->vector = first & 4 ? 2 : first & 8 ? 3 : 4;
	} else if (second & 0x38) {
		p->vector = second & 8 ? 11 : second & 0x10 ? 12 : 13;
	}
}
static void seen(struct Arc37450* p) {
	p->taken = asks(p) && !(p->masked & I);
}
static void converts(struct Arc37450* p) {  // up to now
	if (p->converted >= 0 && p->clock >= p->converted) {
		bool const isPast = p->clock > p->converted;
		p->converted = -1;
		p->converter |= READY;
		p->asks[1] |= CONVERTED;
		look(p);
		if (isPast) {
			seen(p);
		}
	}
}

// --- Its memory: each access is a cycle ---

static uint8_t registerRead(struct Arc37450* p, const struct Arc37450Bus* b, unsigned at) {
	converts(p);
	switch (at) {
	case PORTS: case PORTS + 2: case PORTS + 4: case PORTS + 6: {
		unsigned const n = (at - PORTS) >> 1;
		return (uint8_t) ((b->in(n + 3) & ~p->driven[n]) | (p->latch[n] & p->driven[n]));
	}
	case PORTS + 1: return p->driven[0];
	case PORTS + 3: return 0xFF;
	case PORTS + 5: return p->driven[2];
	case PORTS + 7: return p->driven[3];
	case LEVEL:
		p->asks[1] &= (uint8_t) ~CONVERTED;
		look(p);
		return b->level(p->converter & 7);
	case CONTROL: return p->converter;
	case INTERRUPTS: case INTERRUPTS + 1: return p->asks[at - INTERRUPTS];
	case INTERRUPTS + 2: case INTERRUPTS + 3: return p->lets[at - INTERRUPTS - 2];
	default: return 0;
	}
}
static void registerWrite(struct Arc37450* p, const struct Arc37450Bus* b, unsigned at, uint8_t data) {
	converts(p);
	switch (at) {
	case PORTS: case PORTS + 2: case PORTS + 4: case PORTS + 6: {
		unsigned const n = (at - PORTS) >> 1;
		p->latch[n] = data;
		b->out(n + 3, data & p->driven[n]);
		break;
	}
	case PORTS + 1: case PORTS + 5: case PORTS + 7: {
		unsigned const n = (at - PORTS) >> 1;
		p->driven[n] = data;
		b->out(n + 3, data & p->latch[n]);
		break;
	}
	case CONTROL:
		p->converter = data;
		p->converted = data & READY ? p->converted : p->clock + CONVERTS;
		break;
	case INTERRUPTS: case INTERRUPTS + 1:
		p->asks[at - INTERRUPTS] = data;
		look(p);
		break;
	case INTERRUPTS + 2: case INTERRUPTS + 3:
		p->lets[at - INTERRUPTS - 2] = data;
		look(p);
		break;
	default:
		break;
	}
}
static uint8_t get(struct Arc37450* p, const struct Arc37450Bus* b, unsigned at) {
	uint8_t is;
	at &= 0xFFFF;
	if (at >= 0x200) {
		const uint8_t* const page = b->read[at >> 8];
		is = page ? page[at & 0xFF] : b->readOther((uint16_t) at);
	} else {
		is = at < 0xC0 || at >= 0x100 ? p->ram[at] : registerRead(p, b, at);
	}
	p->clock++;
	return is;
}
static void put(struct Arc37450* p, const struct Arc37450Bus* b, unsigned at, uint8_t data) {
	at &= 0xFFFF;
	if (at >= 0x200) {
		b->writeOther((uint16_t) at, data);
	} else if (at < 0xC0 || at >= 0x100) {
		p->ram[at] = data;
	} else {
		registerWrite(p, b, at, data);
	}
	p->clock++;
}
static uint8_t next(struct Arc37450* p, const struct Arc37450Bus* b) {
	return get(p, b, p->pc++);
}
static void push(struct Arc37450* p, const struct Arc37450Bus* b, uint8_t data) {
	put(p, b, 0x100u | p->s--, data);
}
static uint8_t pull(struct Arc37450* p, const struct Arc37450Bus* b) {
	return get(p, b, 0x100u | ++p->s);
}
static unsigned pointer(struct Arc37450* p, const struct Arc37450Bus* b, unsigned at) {  // on page 0
	unsigned const low = get(p, b, at & 0xFF);
	return low | (unsigned) get(p, b, (at + 1) & 0xFF) << 8;
}

// --- Its arithmetic ---

static uint8_t signs(struct Arc37450* p, unsigned is) {
	p->flags = (uint8_t) ((p->flags & ~(N | Z)) | (is & N) | (is & 0xFF ? 0 : Z));
	return (uint8_t) is;
}
static uint8_t add(struct Arc37450* p, uint8_t to, uint8_t what) {
	unsigned const more = p->flags & C;
	unsigned const sum = (unsigned) to + what + more;
	unsigned flags = p->flags & (unsigned) ~(N | V | Z | C);
	flags |= sum & 0xFF ? 0 : Z;
	if (!(p->flags & D)) {
		flags |= (sum & N) | (~(to ^ what) & (to ^ sum) & 0x80 ? V : 0) | (sum >> 8 ? C : 0);
		p->flags = (uint8_t) flags;
		return (uint8_t) sum;
	}
	unsigned low = (to & 15u) + (what & 15u) + more;
	low += low > 9 ? 6 : 0;
	unsigned high = (to >> 4) + (what >> 4) + (low > 15);
	flags |= (sum & 0xFF) && high & 8 ? N : 0;
	flags |= ~(to ^ what) & (to ^ high << 4) & 0x80 ? V : 0;
	high += high > 9 ? 6 : 0;
	flags |= high > 15 ? C : 0;
	p->flags = (uint8_t) flags;
	return (uint8_t) (high << 4 | (low & 15));
}
static uint8_t subtract(struct Arc37450* p, uint8_t from, uint8_t what) {
	unsigned const less = p->flags & C ? 0 : 1;
	unsigned const is = ((unsigned) from - what - less) & 0xFFFF;
	unsigned flags = p->flags & (unsigned) ~(N | V | Z | C);
	flags |= (is & 0xFF ? is & N : Z) | ((from ^ what) & (from ^ is) & 0x80 ? V : 0) | (is & 0xFF00 ? 0 : C);
	bool const isDecimal = p->flags & D;
	p->flags = (uint8_t) flags;
	if (!isDecimal) {
		return (uint8_t) is;
	}
	int low = (from & 15) - (what & 15) - (int) less;
	int high = (from >> 4) - (what >> 4) - (low < 0);
	low -= low < 0 ? 6 : 0;
	high -= high < 0 ? 6 : 0;
	return (uint8_t) ((unsigned) high << 4 | ((unsigned) low & 15));
}
static void compare(struct Arc37450* p, uint8_t is, uint8_t what) {
	p->flags = (uint8_t) ((p->flags & ~C) | (is >= what ? C : 0));
	signs(p, (uint8_t) (is - what));
}
static uint8_t change(struct Arc37450* p, unsigned op, uint8_t is) {  // by the upper three bits of an instruction
	unsigned const old = p->flags & C;
	unsigned out;
	switch (op >> 5) {
	case 0: out = is >> 7, is = (uint8_t) (is << 1); break;            // ASL
	case 1: out = is >> 7, is = (uint8_t) (is << 1 | old); break;      // ROL
	case 2: out = is & 1, is >>= 1; break;                             // LSR
	case 3: out = is & 1, is = (uint8_t) (is >> 1 | old << 7); break;  // ROR
	case 6: return signs(p, (uint8_t) (is - 1));
	default: return signs(p, (uint8_t) (is + 1));
	}
	p->flags = (uint8_t) ((p->flags & ~C) | out);
	return signs(p, is);
}

// --- Its addresses ---

static unsigned indexed(struct Arc37450* p, const struct Arc37450Bus* b, uint8_t by) {  // from a word
	unsigned at = next(p, b);
	at |= (unsigned) next(p, b) << 8;
	get(p, b, (at & 0xFF00) | ((at + by) & 0xFF));
	return (at + by) & 0xFFFF;
}
static unsigned absolute(struct Arc37450* p, const struct Arc37450Bus* b) {
	unsigned const low = next(p, b);
	return low | (unsigned) next(p, b) << 8;
}
static unsigned zeroIndexed(struct Arc37450* p, const struct Arc37450Bus* b, uint8_t by) {
	unsigned const at = get(p, b, p->pc);
	get(p, b, p->pc++ & 0xFF);
	return (at + by) & 0xFF;
}
static unsigned address(struct Arc37450* p, const struct Arc37450Bus* b, unsigned op) {  // of the arithmetic and STA, except for a value
	switch (op >> 2 & 7) {
	case 0: return pointer(p, b, zeroIndexed(p, b, p->x));
	case 1: return next(p, b);
	case 3: return absolute(p, b);
	case 4: {
		unsigned const at = pointer(p, b, next(p, b));
		get(p, b, (at & 0xFF00) | ((at + p->y) & 0xFF));
		return (at + p->y) & 0xFFFF;
	}
	case 5: return zeroIndexed(p, b, p->x);
	case 6: return indexed(p, b, p->y);
	default: return indexed(p, b, p->x);
	}
}

// --- Its instructions: all but the last cycle, in which it takes the next one in ---

static void branch(struct Arc37450* p, const struct Arc37450Bus* b, bool is) {
	int8_t const by = (int8_t) get(p, b, p->pc);
	if (is) {
		get(p, b, (p->pc & 0xFF00) | ((p->pc + 1) & 0xFF));
		p->pc++;
		get(p, b, (p->pc & 0xFF00) | ((p->pc + by) & 0xFF));
		p->pc = (uint16_t) (p->pc + by);
	} else {
		p->pc++;
	}
}
static void arithmetic(struct Arc37450* p, const struct Arc37450Bus* b, unsigned op) {
	unsigned const which = op >> 5;
	if (which == 4) {                                                  // STA; 89 does nothing with its value
		if (op == 0x89) {
			next(p, b);
			return;
		}
		unsigned const at = address(p, b, op);
		get(p, b, at);
		put(p, b, at, p->a);
		return;
	}
	uint8_t const what = (op >> 2 & 7) == 2 ? next(p, b) : get(p, b, address(p, b, op));
	uint8_t to = p->a;
	if (p->onMemory) {
		if (which == 6) {
			compare(p, get(p, b, p->x), what);
			return;
		}
		to = which == 5 ? 0 : get(p, b, p->x);
		get(p, b, p->x);
	}
	switch (which) {
	case 0: to = signs(p, to | what); break;
	case 1: to = signs(p, to & what); break;
	case 2: to = signs(p, to ^ what); break;
	case 3: to = add(p, to, what); break;
	case 5: to = signs(p, what); break;
	case 6: compare(p, to, what); return;
	default: to = subtract(p, to, what); break;
	}
	if (p->onMemory) {
		put(p, b, p->x, to);
	} else {
		p->a = to;
	}
}
static void bits(struct Arc37450* p, const struct Arc37450Bus* b, unsigned op) {  // xxxxxx11: SEB, CLB, BBS, BBC
	unsigned const bit = 1u << (op >> 5);
	bool const isMemory = op & 4, isClear = op & 0x10;
	if (op & 8) {
		if (isMemory) {
			unsigned const at = next(p, b);
			uint8_t const is = get(p, b, at);
			get(p, b, at);
			put(p, b, at, (uint8_t) (isClear ? is & ~bit : is | bit));
		} else {
			get(p, b, p->pc);
			p->a = (uint8_t) (isClear ? p->a & ~bit : p->a | bit);
		}
		return;
	}
	uint8_t is = p->a;
	if (isMemory) {
		is = get(p, b, next(p, b));
	} else {
		get(p, b, p->pc);
	}
	get(p, b, p->pc);
	branch(p, b, !(is & bit) == isClear);
}
static void memoryChange(struct Arc37450* p, const struct Arc37450Bus* b, unsigned op, unsigned at) {
	uint8_t const is = get(p, b, at);
	get(p, b, at);
	put(p, b, at, change(p, op, is));
}
static void store(struct Arc37450* p, const struct Arc37450Bus* b, unsigned at, uint8_t is) {
	get(p, b, at);
	put(p, b, at, is);
}
static void calls(struct Arc37450* p, const struct Arc37450Bus* b) {
	get(p, b, 0x100u | p->s);
	push(p, b, (uint8_t) (p->pc >> 8));
	push(p, b, (uint8_t) p->pc);
}
static void breaks(struct Arc37450* p, const struct Arc37450Bus* b, bool isInterrupt) {
	get(p, b, p->pc);
	p->pc += !isInterrupt;
	push(p, b, (uint8_t) (p->pc >> 8));
	push(p, b, (uint8_t) p->pc);
	push(p, b, isInterrupt ? p->flags & (uint8_t) ~B : p->flags);
	unsigned const at = 0xFFFC - 2u * p->vector;
	unsigned const low = get(p, b, at);
	p->pc = (uint16_t) (low | (unsigned) get(p, b, at + 1) << 8);
	p->flags |= I;
}

static uint8_t one(struct Arc37450* p, const struct Arc37450Bus* b, unsigned op) {  // returns the flags with which it looks for an interrupt
	if ((op & 3) == 1) {
		arithmetic(p, b, op);
		return p->flags;
	}
	if ((op & 3) == 3) {
		bits(p, b, op);
		return p->flags;
	}
	unsigned at;
	uint8_t old;
	switch (op) {
	// Changes of a byte
	case 0x06: case 0x26: case 0x46: case 0x66: case 0xC6: case 0xE6: memoryChange(p, b, op, next(p, b)); break;
	case 0x16: case 0x36: case 0x56: case 0x76: case 0xD6: case 0xF6: memoryChange(p, b, op, zeroIndexed(p, b, p->x)); break;
	case 0x0E: case 0x2E: case 0x4E: case 0x6E: case 0xCE: case 0xEE: memoryChange(p, b, op, absolute(p, b)); break;
	case 0x1E: case 0x3E: case 0x5E: case 0x7E: case 0xDE: case 0xFE: memoryChange(p, b, op, indexed(p, b, p->x)); break;
	case 0x0A: case 0x2A: case 0x4A: case 0x6A: get(p, b, p->pc), p->a = change(p, op, p->a); break;
	case 0x1A: get(p, b, p->pc), p->a = signs(p, (uint8_t) (p->a - 1)); break;
	case 0x3A: get(p, b, p->pc), p->a = signs(p, (uint8_t) (p->a + 1)); break;
	case 0x44:                                                         // COM
		at = next(p, b), old = get(p, b, at), get(p, b, at);
		put(p, b, at, signs(p, (uint8_t) ~old));
		break;
	case 0x82:                                                         // RRF
		at = next(p, b), old = get(p, b, at);
		for (unsigned i = 0; i < 4; i++) {
			get(p, b, at);
		}
		put(p, b, at, (uint8_t) (old << 4 | old >> 4));
		break;
	case 0x64: signs(p, get(p, b, next(p, b))); break;                 // TST
	case 0x3C: old = next(p, b), at = next(p, b), put(p, b, at, old); break;  // LDM
	case 0x24: case 0x2C:                                              // BIT
		old = get(p, b, op & 8 ? absolute(p, b) : next(p, b));
		p->flags = (uint8_t) ((p->flags & ~(N | V | Z)) | (old & (N | V)) | (old & p->a ? 0 : Z));
		break;

	// X and Y
	case 0x84: store(p, b, next(p, b), p->y); break;
	case 0x94: store(p, b, zeroIndexed(p, b, p->x), p->y); break;
	case 0x8C: store(p, b, absolute(p, b), p->y); break;
	case 0x86: store(p, b, next(p, b), p->x); break;
	case 0x96: store(p, b, zeroIndexed(p, b, p->y), p->x); break;
	case 0x8E: store(p, b, absolute(p, b), p->x); break;
	case 0xA0: p->y = signs(p, next(p, b)); break;
	case 0xA4: p->y = signs(p, get(p, b, next(p, b))); break;
	case 0xB4: p->y = signs(p, get(p, b, zeroIndexed(p, b, p->x))); break;
	case 0xAC: p->y = signs(p, get(p, b, absolute(p, b))); break;
	case 0xBC: p->y = signs(p, get(p, b, indexed(p, b, p->x))); break;
	case 0xA2: p->x = signs(p, next(p, b)); break;
	case 0xA6: p->x = signs(p, get(p, b, next(p, b))); break;
	case 0xB6: p->x = signs(p, get(p, b, zeroIndexed(p, b, p->y))); break;
	case 0xAE: p->x = signs(p, get(p, b, absolute(p, b))); break;
	case 0xBE: p->x = signs(p, get(p, b, indexed(p, b, p->y))); break;
	case 0xC0: compare(p, p->y, next(p, b)); break;
	case 0xC4: compare(p, p->y, get(p, b, next(p, b))); break;
	case 0xCC: compare(p, p->y, get(p, b, absolute(p, b))); break;
	case 0xE0: compare(p, p->x, next(p, b)); break;
	case 0xE4: compare(p, p->x, get(p, b, next(p, b))); break;
	case 0xEC: compare(p, p->x, get(p, b, absolute(p, b))); break;
	case 0x88: get(p, b, p->pc), p->y = signs(p, (uint8_t) (p->y - 1)); break;
	case 0xC8: get(p, b, p->pc), p->y = signs(p, (uint8_t) (p->y + 1)); break;
	case 0xCA: get(p, b, p->pc), p->x = signs(p, (uint8_t) (p->x - 1)); break;
	case 0xE8: get(p, b, p->pc), p->x = signs(p, (uint8_t) (p->x + 1)); break;
	case 0x8A: get(p, b, p->pc), p->a = signs(p, p->x); break;
	case 0x98: get(p, b, p->pc), p->a = signs(p, p->y); break;
	case 0x9A: get(p, b, p->pc), p->s = p->x; break;
	case 0xA8: get(p, b, p->pc), p->y = signs(p, p->a); break;
	case 0xAA: get(p, b, p->pc), p->x = signs(p, p->a); break;
	case 0xBA: get(p, b, p->pc), p->x = signs(p, p->s); break;

	// Its way through the program
	case 0x10: branch(p, b, !(p->flags & N)); break;
	case 0x30: branch(p, b, p->flags & N); break;
	case 0x50: branch(p, b, !(p->flags & V)); break;
	case 0x70: branch(p, b, p->flags & V); break;
	case 0x80: branch(p, b, true); break;
	case 0x90: branch(p, b, !(p->flags & C)); break;
	case 0xB0: branch(p, b, p->flags & C); break;
	case 0xD0: branch(p, b, !(p->flags & Z)); break;
	case 0xF0: branch(p, b, p->flags & Z); break;
	case 0x4C: at = absolute(p, b), p->pc = (uint16_t) at; break;
	case 0x6C:
		at = absolute(p, b), old = get(p, b, at);
		p->pc = (uint16_t) (old | (unsigned) get(p, b, (at & 0xFF00) | ((at + 1) & 0xFF)) << 8);
		break;
	case 0xB2: at = get(p, b, p->pc), p->pc = (uint16_t) pointer(p, b, at); break;
	case 0x20:
		at = next(p, b), calls(p, b);
		p->pc = (uint16_t) (at | (unsigned) get(p, b, p->pc) << 8);
		break;
	case 0x22: at = get(p, b, p->pc), calls(p, b), p->pc = (uint16_t) (0xFF00 | at); break;
	case 0x02: at = get(p, b, p->pc), calls(p, b), p->pc = (uint16_t) pointer(p, b, at); break;
	case 0x60:
		get(p, b, p->pc), get(p, b, 0x100u | p->s);
		old = pull(p, b), p->pc = (uint16_t) (old | (unsigned) pull(p, b) << 8);
		get(p, b, p->pc++);
		break;
	case 0x40:
		get(p, b, p->pc), get(p, b, 0x100u | p->s);
		p->flags = pull(p, b) | B, p->onMemory = (p->flags & T) != 0;
		old = pull(p, b), p->pc = (uint16_t) (old | (unsigned) pull(p, b) << 8);
		break;
	case 0x00: breaks(p, b, false); break;
	case 0x42: case 0xC2: get(p, b, p->pc), p->waits = 1; break;       // STP, WIT

	// The stack and the flags
	case 0x08: get(p, b, p->pc), push(p, b, p->flags); break;
	case 0x48: get(p, b, p->pc), push(p, b, p->a); break;
	case 0x68: get(p, b, p->pc), get(p, b, 0x100u | p->s), p->a = signs(p, pull(p, b)); break;
	case 0x28:
		get(p, b, p->pc), get(p, b, 0x100u | p->s);
		old = p->flags, p->flags = pull(p, b) | B, p->onMemory = (p->flags & T) != 0;
		return old;
	case 0x58: get(p, b, p->pc), old = p->flags, p->flags &= (uint8_t) ~I; return old;
	case 0x78: get(p, b, p->pc), old = p->flags, p->flags |= I; return old;
	case 0x18: get(p, b, p->pc), p->flags &= (uint8_t) ~C; break;
	case 0x38: get(p, b, p->pc), p->flags |= C; break;
	case 0xB8: get(p, b, p->pc), p->flags &= (uint8_t) ~V; break;
	case 0xD8: get(p, b, p->pc), p->flags &= (uint8_t) ~D; break;
	case 0xF8: get(p, b, p->pc), p->flags |= D; break;
	case 0x12: get(p, b, p->pc), p->flags &= (uint8_t) ~T, p->onMemory = 0; break;
	case 0x32: get(p, b, p->pc), p->flags |= T, p->onMemory = 1; break;

	// Nothing, by the length of what it isn't
	case 0x04: case 0x54: case 0x74: case 0xD4: case 0xF4: case 0x14: case 0x34:
		at = next(p, b), get(p, b, at);
		if (op & 0x10) {
			get(p, b, (at + p->x) & 0xFF);
		}
		break;
	case 0x0C: get(p, b, absolute(p, b)); break;
	case 0x1C: case 0x5C: case 0x7C: case 0xDC: case 0xFC: case 0x9C: case 0x9E: indexed(p, b, p->x); break;
	case 0xE2: next(p, b); break;
	default: get(p, b, p->pc); break;
	}
	return p->flags;
}

// --- From outside ---

void arc37450Reset(struct Arc37450* p) {
	p->pc = 0, p->s = 0xFF;
	p->flags |= I, p->onMemory = 0;
	p->taken = 1, p->vector = RESETS, p->waits = 0;
	p->converted = -1, p->converter = 0;
	memset(p->asks, 0, sizeof(p->asks));
	memset(p->lets, 0, sizeof(p->lets));
	memset(p->latch, 0, sizeof(p->latch));
	memset(p->driven, 0, sizeof(p->driven));
}

void arc37450Power(struct Arc37450* p) {
	memset(p, 0, sizeof(*p));
	p->x = 0x80, p->flags = B | T | I | Z;
	arc37450Reset(p);
}

void arc37450Pin(struct Arc37450* p, uint8_t which, bool isLow, int64_t now) {
	p->asks[0] = (uint8_t) (isLow ? p->asks[0] | which : p->asks[0] & ~which);
	look(p);
	if (p->clock > now && p->vector != RESETS) {  // it looks for one in its last cycle, which is over if this comes at its end
		seen(p);
	}
}

void arc37450Run(struct Arc37450* p, const struct Arc37450Bus* b, int64_t until) {
	if (p->held) {
		p->clock = p->clock < until ? until : p->clock;
		return;
	}
	while (p->clock < until) {
		converts(p);
		if (p->waits) {
			if (!asks(p)) {
				bool const isSoon = p->converted >= 0 && p->converted < until;
				p->clock = isSoon ? p->converted : until;
				continue;
			}
			p->waits = 0;
			p->masked = p->flags;
		} else if (!p->taken) {
			unsigned const op = get(p, b, p->pc++);
			p->clock--;                                    // (it came with the last cycle of the one before)
			p->masked = one(p, b, op);
			if (p->waits) {
				continue;
			}
		} else if (p->vector == RESETS) {
			p->vector = 0, p->s = 0xFC;
			p->clock += 3;
			unsigned const low = get(p, b, 0xFFFE);
			p->pc = (uint16_t) (low | (unsigned) get(p, b, 0xFFFF) << 8);
			p->masked = p->flags;
		} else {
			breaks(p, b, true);
			p->masked = p->flags;
		}
		p->clock++;                                        // now it takes the next one in and looks for an interrupt
		seen(p);
	}
}

void arc37450Loaded(struct Arc37450* p) {
	p->clock = p->clock < 0 || p->clock > 1000000 ? 0 : p->clock;
	p->converted = p->converted < -1 || p->converted > 1000000 ? -1 : p->converted;
	p->onMemory = p->onMemory != 0, p->taken = p->taken != 0, p->waits = p->waits != 0, p->held = p->held != 0;
	p->vector = p->vector == RESETS || p->vector < 14 ? p->vector : 0;
	memset(p->spare, 0, sizeof(p->spare));
}
