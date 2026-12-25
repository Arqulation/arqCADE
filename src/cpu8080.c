/* Copyright (c) Juergen Buchmueller, Roberto Fresca, Grull Osgo
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After Intel's manuals of the 8080 and 8085 microcomputer systems; the instructions that they leave out after MAME's cpu/i8085/i8085.cpp
 * (BSD-3-Clause). */

#include "cpu8080.h"

#include <stddef.h>
#include <string.h>

enum { B, C, D, E, H, L, F, A };  // as an instruction numbers them, but that its 6 is the memory that HL points to
enum { MEMORY = 6 };
enum { CARRY = 1, OVERFLOWS = 2, PARITY = 4, HALF = 0x10, WRAPS = 0x20, ZERO = 0x40, SIGN = 0x80 };  // the 8080 has neither the second nor the fifth
enum { NO_TRAP = 2 };

static inline uint8_t load(const struct Arc8080Bus* b, uint16_t at) {
	const uint8_t* const page = b->read[at >> 8];
	return page ? page[at & 0xFF] : b->readOther ? b->readOther(at) : 0xFF;
}

static inline void store(const struct Arc8080Bus* b, uint16_t at, uint8_t data) {
	uint8_t* const page = b->write[at >> 8];
	if (page) {
		page[at & 0xFF] = data;
	} else if (b->writeOther) {
		b->writeOther(at, data);
	}
}

static inline uint8_t opcode(struct Arc8080* p, const struct Arc8080Bus* b) {
	uint16_t const at = p->pc++;
	const uint8_t* const page = b->fetch[at >> 8];
	return page ? page[at & 0xFF] : load(b, at);
}

static inline uint8_t next(struct Arc8080* p, const struct Arc8080Bus* b) {
	return load(b, p->pc++);
}

static uint16_t next2(struct Arc8080* p, const struct Arc8080Bus* b) {
	uint8_t const low = next(p, b);
	return (uint16_t) (low | next(p, b) << 8);
}

static inline uint16_t pair(const struct Arc8080* p, unsigned n) {  // BC, DE, HL, SP
	return n == 3 ? p->sp : (uint16_t) (p->r[2 * n] << 8 | p->r[2 * n + 1]);
}

static inline void pairSet(struct Arc8080* p, unsigned n, uint16_t to) {
	if (n == 3) {
		p->sp = to;
	} else {
		p->r[2 * n] = (uint8_t) (to >> 8), p->r[2 * n + 1] = (uint8_t) to;
	}
}

static uint16_t loadPair(const struct Arc8080Bus* b, uint16_t at) {
	uint8_t const low = load(b, at);
	return (uint16_t) (low | load(b, (uint16_t) (at + 1)) << 8);
}

static void storePair(const struct Arc8080Bus* b, uint16_t at, uint16_t data) {
	store(b, at, (uint8_t) data);
	store(b, (uint16_t) (at + 1), (uint8_t) (data >> 8));
}

static void push(struct Arc8080* p, const struct Arc8080Bus* b, uint16_t data) {
	store(b, --p->sp, (uint8_t) (data >> 8));
	store(b, --p->sp, (uint8_t) data);
}

static uint16_t pop(struct Arc8080* p, const struct Arc8080Bus* b) {
	uint16_t const data = loadPair(b, p->sp);
	p->sp += 2;
	return data;
}

// --- Flags ---

static inline unsigned looks(uint8_t v) {
	return (v & SIGN) | (v ? 0 : ZERO) | (__builtin_parity(v) ? 0 : PARITY);
}

// How two numbers with signs compare can be told by the 8085's fifth flag, even where their difference has overflowed.
static inline unsigned overflow(unsigned over, uint8_t result) {
	return (over ? OVERFLOWS : 0) | (!over != !(result & SIGN) ? WRAPS : 0);
}

static uint8_t sum(struct Arc8080* p, uint8_t a, uint8_t v, unsigned carry) {
	unsigned const all = a + v + carry;
	uint8_t const to = (uint8_t) all;
	p->r[F] = (uint8_t) (looks(to) | all >> 8 | ((a ^ v ^ all) & HALF) | overflow((a ^ all) & (v ^ all) & SIGN, to));
	return to;
}

static uint8_t difference(struct Arc8080* p, uint8_t a, uint8_t v, unsigned borrow) {
	uint8_t const to = sum(p, a, (uint8_t) ~v, !borrow);
	p->r[F] ^= CARRY;
	return to;
}

static void logic(struct Arc8080* p, uint8_t to, unsigned half) {
	p->r[A] = to, p->r[F] = (uint8_t) (looks(to) | half);
}

static void calculate(struct Arc8080* p, const struct Arc8080Bus* b, unsigned how, uint8_t v) {
	uint8_t const a = p->r[A];
	unsigned const carry = p->r[F] & CARRY;
	switch (how) {
	case 0: p->r[A] = sum(p, a, v, 0); break;
	case 1: p->r[A] = sum(p, a, v, carry); break;
	case 2: p->r[A] = difference(p, a, v, 0); break;
	case 3: p->r[A] = difference(p, a, v, carry); break;
	case 4: logic(p, a & v, b->is8085 || (a | v) & 8 ? HALF : 0); break;
	case 5: logic(p, a ^ v, 0); break;
	case 6: logic(p, a | v, 0); break;
	default: difference(p, a, v, 0); break;
	}
}

static uint8_t increase(struct Arc8080* p, uint8_t v) {
	unsigned const carry = p->r[F] & CARRY;
	uint8_t const to = sum(p, v, 1, 0);
	p->r[F] = (uint8_t) ((p->r[F] & ~CARRY) | carry);
	return to;
}

static uint8_t decrease(struct Arc8080* p, uint8_t v) {
	unsigned const carry = p->r[F] & CARRY;
	uint8_t const to = difference(p, v, 1, 0);
	p->r[F] = (uint8_t) ((p->r[F] & ~CARRY) | carry);
	return to;
}

static void adjust(struct Arc8080* p) {  // DAA
	uint8_t const a = p->r[A];
	unsigned const carry = (p->r[F] & CARRY) || a > 0x99;
	uint8_t const to = (uint8_t) (a + ((p->r[F] & HALF) || (a & 15) > 9 ? 6 : 0) + (carry ? 0x60 : 0));
	p->r[F] = (uint8_t) ((p->r[F] & (OVERFLOWS | WRAPS)) | looks(to) | carry | ((a ^ to) & HALF));
	p->r[A] = to;
}

static void rotate(struct Arc8080* p, unsigned how) {  // RLC, RRC, RAL, RAR
	uint8_t const a = p->r[A];
	unsigned const carry = p->r[F] & CARRY, out = how & 1 ? a & 1 : a >> 7, in = how & 2 ? carry : out;
	p->r[A] = (uint8_t) (how & 1 ? a >> 1 | in << 7 : a << 1 | in);
	p->r[F] = (uint8_t) ((p->r[F] & ~CARRY) | out);
}

// --- The 8085's own ---

void arc8085Lines(struct Arc8080* p, uint8_t lines) {
	uint8_t const risen = lines & ~p->lines & (ARC_8085_RST75 | ARC_8085_TRAP);
	p->waits = (uint8_t) ((p->waits | risen) & (lines | ~ARC_8085_TRAP));  // (TRAP has to stay until it is taken)
	p->lines = lines;
}

static uint8_t masksRead(struct Arc8080* p, const struct Arc8080Bus* b) {  // RIM
	unsigned const enabled = p->before != NO_TRAP ? p->before : p->enabled;
	p->before = NO_TRAP;
	return (uint8_t) (p->masks | enabled << 3 | (p->lines & (ARC_8085_RST55 | ARC_8085_RST65)) << 4 | (p->waits & ARC_8085_RST75) << 4
		| (b->serial && b->serial() ? 0x80 : 0));
}

static void masksWrite(struct Arc8080* p) {  // SIM
	uint8_t const a = p->r[A];
	p->masks = a & 8 ? a & 7 : p->masks;
	p->waits &= a & 0x10 ? ~ARC_8085_RST75 : 0xFF;
	p->serial = a & 0x40 ? a >> 7 : p->serial;
}

static void subtractPairs(struct Arc8080* p) {  // DSUB
	uint8_t const low = difference(p, p->r[L], p->r[C], 0), high = difference(p, p->r[H], p->r[B], p->r[F] & CARRY);
	p->r[L] = low, p->r[H] = high;
	p->r[F] = (uint8_t) ((p->r[F] & ~ZERO) | (low | high ? 0 : ZERO));
}

// The instructions that are 0, 8, 10 and so on to 38 in hex: on an 8080 they do nothing. Gives the states they take.
static unsigned others(struct Arc8080* p, const struct Arc8080Bus* b, unsigned which) {
	uint16_t const hl = pair(p, 2), de = pair(p, 1);
	if (!b->is8085) {
		return 4;
	}
	switch (which) {
	case 1:
		subtractPairs(p);
		return 10;
	case 2:  // ARHL
		p->r[F] = (uint8_t) ((p->r[F] & ~CARRY) | (hl & 1));
		pairSet(p, 2, (hl & 0x8000) | hl >> 1);
		return 7;
	case 3:  // RDEL
		pairSet(p, 1, (uint16_t) (de << 1 | (p->r[F] & CARRY)));
		p->r[F] = (uint8_t) ((p->r[F] & ~(CARRY | OVERFLOWS)) | de >> 15 | ((de ^ de << 1) & 0x8000 ? OVERFLOWS : 0));
		return 10;
	case 4:
		p->r[A] = masksRead(p, b);
		return 4;
	case 5:  // LDHI
		pairSet(p, 1, (uint16_t) (hl + next(p, b)));
		return 10;
	case 6:
		masksWrite(p);
		return 4;
	case 7:  // LDSI
		pairSet(p, 1, (uint16_t) (p->sp + next(p, b)));
		return 10;
	default:
		return 4;
	}
}

// --- Jumps ---

static bool holds(const struct Arc8080* p, unsigned condition) {
	static const uint8_t flags[4] = { ZERO, CARRY, PARITY, SIGN };
	return !(p->r[F] & flags[condition >> 1]) == !(condition & 1);
}

static void jump(struct Arc8080* p, const struct Arc8080Bus* b, bool taken) {
	p->clock += !b->is8085 || taken ? 10 : 7;
	if (taken) {
		p->pc = next2(p, b);
	} else {
		p->pc += 2;
	}
}

static void call(struct Arc8080* p, const struct Arc8080Bus* b, bool taken) {
	p->clock += taken ? (b->is8085 ? 18 : 17) : b->is8085 ? 9 : 11;
	if (taken) {
		uint16_t const to = next2(p, b);
		push(p, b, p->pc);
		p->pc = to;
	} else {
		p->pc += 2;
	}
}

static void restart(struct Arc8080* p, const struct Arc8080Bus* b, uint16_t to) {
	p->clock += b->is8085 ? 12 : 11;
	push(p, b, p->pc);
	p->pc = to;
}

// --- Instructions, by their two highest bits, the three after them (y) and the lowest three (z) ---

static void loads(struct Arc8080* p, const struct Arc8080Bus* b, unsigned y, unsigned z) {
	bool const late = b->is8085;
	unsigned const n = y >> 1;
	switch (z) {
	case 0:
		p->clock += others(p, b, y);
		break;
	case 1:
		p->clock += 10;
		if (y & 1) {  // DAD
			unsigned const all = pair(p, 2) + (unsigned) pair(p, n);
			p->r[F] = (uint8_t) ((p->r[F] & ~CARRY) | all >> 16);
			pairSet(p, 2, (uint16_t) all);
		} else {
			pairSet(p, n, next2(p, b));
		}
		break;
	case 2:
		if (y < 4) {
			p->clock += 7;
			if (y & 1) {
				p->r[A] = load(b, pair(p, n));
			} else {
				store(b, pair(p, n), p->r[A]);
			}
		} else {
			uint16_t const at = next2(p, b);
			p->clock += y < 6 ? 16 : 13;
			switch (y) {
			case 4: storePair(b, at, pair(p, 2)); break;
			case 5: pairSet(p, 2, loadPair(b, at)); break;
			case 6: store(b, at, p->r[A]); break;
			default: p->r[A] = load(b, at); break;
			}
		}
		break;
	case 3: {
		uint16_t const to = (uint16_t) (pair(p, n) + (y & 1 ? -1 : 1));
		p->clock += late ? 6 : 5;
		pairSet(p, n, to);
		if (late) {
			p->r[F] = (uint8_t) ((p->r[F] & ~WRAPS) | (to == (y & 1 ? 0xFFFF : 0) ? WRAPS : 0));
		}
		break;
	}
	case 4: case 5:
		if (y == MEMORY) {
			p->clock += 10;
			uint8_t const v = load(b, pair(p, 2));
			store(b, pair(p, 2), z == 4 ? increase(p, v) : decrease(p, v));
		} else {
			p->clock += late ? 4 : 5;
			p->r[y] = z == 4 ? increase(p, p->r[y]) : decrease(p, p->r[y]);
		}
		break;
	case 6: {
		uint8_t const v = next(p, b);
		p->clock += y == MEMORY ? 10 : 7;
		if (y == MEMORY) {
			store(b, pair(p, 2), v);
		} else {
			p->r[y] = v;
		}
		break;
	}
	default:
		p->clock += 4;
		switch (y) {
		case 0: case 1: case 2: case 3: rotate(p, y); break;
		case 4: adjust(p); break;
		case 5: p->r[A] = (uint8_t) ~p->r[A]; break;
		case 6: p->r[F] |= CARRY; break;
		default: p->r[F] ^= CARRY; break;
		}
		break;
	}
}

static void moves(struct Arc8080* p, const struct Arc8080Bus* b, unsigned y, unsigned z) {
	if (y == MEMORY && z == MEMORY) {
		p->clock += b->is8085 ? 5 : 7;
		p->halted = 1;
	} else if (y == MEMORY) {
		p->clock += 7;
		store(b, pair(p, 2), p->r[z]);
	} else if (z == MEMORY) {
		p->clock += 7;
		p->r[y] = load(b, pair(p, 2));
	} else {
		p->clock += b->is8085 ? 4 : 5;
		p->r[y] = p->r[z];
	}
}

static void returns(struct Arc8080* p, const struct Arc8080Bus* b, unsigned y) {  // and the others that end in 1 or 9
	bool const late = b->is8085;
	switch (y) {
	case 1: case 3:
		p->clock += 10;
		if (y == 3 && late) {  // SHLX
			storePair(b, pair(p, 1), pair(p, 2));
		} else {
			p->pc = pop(p, b);
		}
		break;
	case 5:
		p->clock += late ? 6 : 5;
		p->pc = pair(p, 2);
		break;
	case 7:
		p->clock += late ? 6 : 5;
		p->sp = pair(p, 2);
		break;
	default: {
		p->clock += 10;
		uint16_t const data = pop(p, b);
		if (y == 6) {
			p->r[A] = (uint8_t) (data >> 8), p->r[F] = (uint8_t) data;
		} else {
			pairSet(p, y >> 1, data);
		}
		break;
	}
	}
}

static void jumps(struct Arc8080* p, const struct Arc8080Bus* b, unsigned y) {  // and the others that end in 3 or B
	switch (y) {
	case 0:
		jump(p, b, true);
		break;
	case 1:  // RSTV
		if (!b->is8085) {
			jump(p, b, true);
		} else if (p->r[F] & OVERFLOWS) {
			restart(p, b, 0x40);
		} else {
			p->clock += 6;
		}
		break;
	case 2: {
		uint8_t const port = next(p, b);
		p->clock += 10;
		if (b->out) {
			b->out(port, p->r[A]);
		}
		break;
	}
	case 3: {
		uint8_t const port = next(p, b);
		p->clock += 10;
		p->r[A] = b->in ? b->in(port) : 0xFF;
		break;
	}
	case 4: {  // XTHL
		p->clock += b->is8085 ? 16 : 18;
		uint16_t const data = pop(p, b);
		push(p, b, pair(p, 2));
		pairSet(p, 2, data);
		break;
	}
	case 5: {  // XCHG
		uint16_t const de = pair(p, 1);
		p->clock += 4;
		pairSet(p, 1, pair(p, 2));
		pairSet(p, 2, de);
		break;
	}
	default:
		p->clock += 4;
		p->enabled = y & 1, p->settling = y & 1, p->everEnabled |= y & 1;
		break;
	}
}

static void pushes(struct Arc8080* p, const struct Arc8080Bus* b, unsigned y) {  // and the others that end in 5 or D
	bool const late = b->is8085;
	if (!(y & 1)) {
		p->clock += late ? 12 : 11;
		p->r[F] = (uint8_t) ((p->r[F] & (late ? 0xF7 : 0xD5)) | (late ? 0 : OVERFLOWS));
		push(p, b, y == 6 ? (uint16_t) (p->r[A] << 8 | p->r[F]) : pair(p, y >> 1));
	} else if (y == 1 || !late) {
		call(p, b, true);
	} else if (y == 5) {  // LHLX
		p->clock += 10;
		pairSet(p, 2, loadPair(b, pair(p, 1)));
	} else {              // JNX5, JX5
		jump(p, b, !(p->r[F] & WRAPS) == (y == 3));
	}
}

static void one(struct Arc8080* p, const struct Arc8080Bus* b, uint8_t op) {
	unsigned const y = op >> 3 & 7, z = op & 7;
	switch (op >> 6) {
	case 0:
		loads(p, b, y, z);
		break;
	case 1:
		moves(p, b, y, z);
		break;
	case 2:
		p->clock += z == MEMORY ? 7 : 4;
		calculate(p, b, y, z == MEMORY ? load(b, pair(p, 2)) : p->r[z]);
		break;
	default:
		switch (z) {
		case 0: {
			bool const back = holds(p, y);
			p->clock += (b->is8085 ? 6 : 5) + (back ? 6 : 0);
			p->pc = back ? pop(p, b) : p->pc;
			break;
		}
		case 1: returns(p, b, y); break;
		case 2: jump(p, b, holds(p, y)); break;
		case 3: jumps(p, b, y); break;
		case 4: call(p, b, holds(p, y)); break;
		case 5: pushes(p, b, y); break;
		case 6:
			p->clock += 7;
			calculate(p, b, y, next(p, b));
			break;
		default: restart(p, b, op & 0x38); break;
		}
		break;
	}
}

// --- Running ---

static void taken(struct Arc8080* p, const struct Arc8080Bus* b, unsigned number) {  // one of the 8085's four: RST 4.5, 5.5, 6.5 or 7.5
	p->enabled = p->halted = 0;
	restart(p, b, (uint16_t) (0x24 + 8 * number));
}

static bool interrupted(struct Arc8080* p, const struct Arc8080Bus* b) {
	if (p->waits & ARC_8085_TRAP) {
		p->waits &= ~ARC_8085_TRAP, p->before = p->enabled;
		taken(p, b, 0);
		return true;
	}
	if (!p->enabled) {
		return false;
	}
	unsigned const asks = ((p->waits & ARC_8085_RST75) | (p->lines & (ARC_8085_RST55 | ARC_8085_RST65))) & ~(unsigned) p->masks;
	if (asks) {
		unsigned const number = asks & ARC_8085_RST75 ? 3 : asks & ARC_8085_RST65 ? 2 : 1;
		p->waits &= number == 3 ? ~ARC_8085_RST75 : 0xFF;
		taken(p, b, number);
		return true;
	}
	if (p->irq) {
		p->enabled = p->halted = 0;
		if (b->acknowledge) {
			b->acknowledge();                 // (which may set the vector)
		}
		one(p, b, p->vector);
		return true;
	}
	return false;
}

void arc8080Run(struct Arc8080* p, const struct Arc8080Bus* b, int64_t until) {
	while (p->clock < until) {
		if (p->clock >= p->event) {
			b->event(p->clock);
		}
		if (!p->held && !p->settling && interrupted(p, b)) {
			continue;
		}
		p->settling = 0;
		if (p->held || p->halted) {
			p->clock = p->event < until ? (p->event > p->clock ? p->event : p->clock + 1) : until;
			continue;
		}
		one(p, b, opcode(p, b));
	}
}

void arc8080Map(struct Arc8080Bus* b, uint16_t start, uint16_t end, const void* read, void* write) {
	for (unsigned page = start >> 8; page <= end >> 8; page++) {
		size_t const at = (page - (start >> 8)) << 8;
		b->read[page] = read ? (const uint8_t*) read + at : NULL;
		b->write[page] = write ? (uint8_t*) write + at : NULL;
	}
}

void arc8080Reset(struct Arc8080* p) {
	p->pc = 0;
	p->enabled = p->settling = p->halted = 0;
	p->waits = 0, p->masks = 7, p->before = NO_TRAP, p->serial = 0;
}

void arc8080Power(struct Arc8080* p) {
	memset(p, 0, sizeof(*p));
	p->event = INT64_MAX;
	p->vector = 0xFF;
	arc8080Reset(p);
}

void arc8080Frame(struct Arc8080* p, int64_t states) {
	p->clock -= states;
	p->event -= p->event == INT64_MAX ? 0 : states;
}

void arc8080Loaded(struct Arc8080* p) {
	p->vector |= 0xC7;
	p->irq = p->irq != 0, p->held = p->held != 0, p->halted = p->halted != 0;
	p->enabled &= 1, p->settling &= 1, p->lines &= 15, p->waits &= ARC_8085_RST75 | ARC_8085_TRAP, p->masks &= 7, p->serial &= 1, p->everEnabled &= 1;
	p->before = p->before > NO_TRAP ? NO_TRAP : p->before;
	p->clock = p->clock < 0 || p->clock > 1000000 ? 0 : p->clock;
}
