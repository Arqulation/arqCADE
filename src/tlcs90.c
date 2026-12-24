/* Copyright (c) Luca Elia
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's cpu/tlcs90/tlcs90.cpp (BSD-3-Clause). */

#include "tlcs90.h"
#include "board.h"

#include <string.h>

enum { B, C, D, E, H, L, A, F };                                        // in r and other
enum { BC, DE, HL, AF, IX, IY, SP };
enum { CARRY = 0x01, MINUS = 0x02, PARITY = 0x04, EXTRA = 0x08, HALF = 0x10, ENABLED = 0x20, ZERO = 0x40, SIGN = 0x80 };
enum { ADD, ADC, SUB, SBC, AND, XOR, OR, CP };
enum { P1 = 0x01, P01CR = 0x02, IRFL = 0x02, IRFH = 0x03, P2 = 0x04, P2CR = 0x05, P3 = 0x06, P4 = 0x08, P4CR = 0x09, P5 = 0x0A, SMMOD = 0x0B, P6 = 0x0C,
	P7 = 0x0D, P67CR = 0x0E, P8 = 0x10, P8CR = 0x11, TREG = 0x14, TCLK = 0x18, TMOD = 0x1A, TRUN = 0x1B, TREG4 = 0x20, T4MOD = 0x24, INTEL = 0x26,
	INTEH = 0x27, BX = 0x2C, BY = 0x2D };                               // the registers, from FFC0
enum { SWI, WATCHDOG = 2, TIMER_0 = 4, TIMER_4 = 8, TIMER_5 = 10, RECEIVED = 12, SENT, INTERRUPTS };  // besides those of the pins
enum { TAKEN = 40, ONCE_HALTED = 8, PRESCALER = 2048 };                 // clocks

static struct Tlcs90* p;
static const struct Tlcs90Bus* bus;

void tlcs90Map(struct Tlcs90Bus* b, uint16_t start, uint16_t end, const uint8_t* read, uint8_t* write) {
	for (unsigned page = start >> 8; page <= end >> 8; page++) {
		b->read[page] = read ? read + ((page << 8) - start) : NULL, b->write[page] = write ? write + ((page << 8) - start) : NULL;
	}
}

int64_t tlcs90Now(void) {
	return p->clock;
}

// --- The timers ---

static bool runs(unsigned n) {
	uint8_t const both = (uint8_t) (0x20 | 1 << n);
	return (p->reg[TRUN] & both) == both;
}

// Whether two of the first four count as one of 16 bits. (MAME looks for the second pair's in the wrong place.)
static bool joined(unsigned n) {
	return n < 4 && (p->reg[TMOD] >> (n < 2 ? 2 : arcMameLike ? 4 : 6) & 3) == 1;
}

// The clocks from one count to the next; 0 for a timer that has something else to count
static int64_t eachOf(unsigned n) {
	static const int16_t clocks[4] = { 0, 8, 128, PRESCALER };
	return clocks[n < 4 ? p->reg[TCLK] >> (2 * n) & 3 : p->reg[T4MOD] & 3];
}

static uint16_t wordOf(unsigned n) {
	return (uint16_t) (p->reg[n] | p->reg[n + 1] << 8);
}

// When a timer next comes to what it is compared with, after a time that it has been looked at
static int64_t matchOf(unsigned n, int64_t seen) {
	int64_t const each = eachOf(n);
	if (!runs(n) || !each || (n & 1 && joined(n))) {
		return INT64_MAX;
	}
	uint32_t const most = n == 4 || joined(n) ? 0xFFFF : 0xFF;
	int64_t const count = (seen - p->start[n]) / each;
	uint32_t left = (uint32_t) ((n == 4 ? wordOf(TREG4) : joined(n) ? wordOf(TREG + n) : p->reg[TREG + n]) - count) & most;
	left = left ? left : most + 1;
	if (n == 4) {
		uint32_t second = (uint32_t) (wordOf(TREG4 + 2) - count) & most;
		second = second ? second : most + 1, left = second < left ? second : left;
	}
	return p->start[n] + (count + left) * each;
}

static void nextSet(void) {
	p->next = INT64_MAX;
	for (unsigned n = 0; n < 5; n++) {
		p->next = p->at[n] < p->next ? p->at[n] : p->next;
	}
}

static void timersSet(void) {
	for (unsigned n = 0; n < 5; n++) {
		p->at[n] = matchOf(n, p->clock);
	}
	nextSet();
}

static void ask(unsigned interrupt) {
	p->asks |= (uint16_t) (1 << interrupt);
}

static void matched(unsigned n) {
	int64_t const now = p->at[n];
	if (n == 4) {
		int64_t const each = eachOf(4);
		p->start[4] += now - p->start[4] >= each << 16 ? each << 16 : 0;
		uint16_t const count = (uint16_t) ((now - p->start[4]) / each);
		if (count == wordOf(TREG4)) {
			ask(TIMER_4);
		}
		if (count == wordOf(TREG4 + 2)) {
			ask(TIMER_5);
			p->start[4] = p->reg[T4MOD] & 4 ? now : p->start[4];
		}
	} else {
		p->start[n] = now;
		if (joined(n)) {
			ask(TIMER_0 + n + 1);
		} else if (!(n & 1) && !eachOf(n + 1) && runs(n + 1) && ++p->count[n + 1] == p->reg[TREG + n + 1]) {
			p->count[n + 1] = 0;
			ask(TIMER_0 + n + 1);
		}
		ask(TIMER_0 + n);
	}
	p->at[n] = matchOf(n, now);
}

static void timersRun(void) {
	for (unsigned n = 0; n < 5; n++) {
		while (p->at[n] <= p->clock) {
			matched(n);
		}
	}
	nextSet();
}

static void timersStart(uint8_t data) {
	uint8_t const changed = p->reg[TRUN] ^ data;
	if (changed & data & 0x20) {
		p->prescaler = p->clock;
	}
	p->reg[TRUN] = data;
	for (unsigned n = 0; n < 5; n++) {
		if (changed & (0x20 | 1 << n)) {
			// (Each of MAME's timers starts with a prescaler of its own.)
			int64_t const each = eachOf(n), since = p->clock - p->prescaler;
			p->start[n] = p->clock - (arcMameLike || !each ? 0 : since % each);
			if (n < 4) {
				p->count[n] = 0;
			}
		}
	}
	timersSet();
}

// --- Memory ---

static uint8_t pins(unsigned port) {
	return bus->in ? bus->in(port) : 0xFF;
}

static void drive(unsigned port, uint8_t data, uint8_t outputs) {
	if (outputs && bus->out) {
		bus->out(port, data & outputs);
	}
}

// MAME has a port's outputs read as something else than what was written to them, and the registers that it has no use for as 0.
static uint8_t registerRead(unsigned n) {
	const uint8_t* const reg = p->reg;
	bool const mame = arcMameLike;
	uint8_t const six = reg[P67CR] & 15, seven = reg[P67CR] >> 4;
	switch (n) {
	case P1: return reg[P01CR] & 4 ? 0 : reg[P01CR] & 2 ? mame ? 0 : reg[P1] : pins(1);
	case P2: return reg[P01CR] & 4 ? 0 : mame ? pins(2) : (uint8_t) ((reg[P2] & reg[P2CR]) | (pins(2) & ~reg[P2CR]));
	case P3: return (uint8_t) ((reg[P3] & 0x6C) | (pins(3) & 0x93));
	case P4: return reg[P4] & 0x0F;
	case P5: return pins(5) & 0x3F;
	case P6: return mame ? pins(6) & 0x0F : (uint8_t) ((reg[P6] & six) | (pins(6) & 0x0F & ~six));
	case P7: return mame ? pins(7) & 0x0F : (uint8_t) ((reg[P7] & seven) | (pins(7) & 0x0F & ~seven));
	case P8: return (uint8_t) ((reg[P8] & 8) | (pins(8) & 7));
	case SMMOD: return reg[SMMOD] | 0x88;
	case TCLK: case TMOD: case TRUN: case T4MOD: return reg[n];
	case BX: case BY: return reg[n] | 0xF0;
	case IRFL:
		return mame ? 0 : (uint8_t) ((p->asks >> TLCS90_INT0 & 1) << 6 | (p->asks >> TIMER_0 & 1) << 5 | (p->asks >> (TIMER_0 + 1) & 1) << 4);
	case IRFH: {
		uint8_t out = 0;
		for (unsigned i = TIMER_0 + 2; i < INTERRUPTS; i++) {
			out = (uint8_t) (out << 1 | (p->asks >> i & 1));
		}
		return mame ? 0 : out;
	}
	default: return mame ? 0 : reg[n];
	}
}

static void allowedSet(void) {
	uint8_t const low = p->reg[INTEL], high = p->reg[INTEH];
	p->allowed = 1 << SWI | 1 << TLCS90_NMI | 1 << WATCHDOG;
	p->allowed |= (uint16_t) ((high >> 2 & 1) << TLCS90_INT0 | (high >> 1 & 1) << TIMER_0 | (high & 1) << (TIMER_0 + 1));
	for (unsigned i = 0; i < 8; i++) {
		p->allowed |= (uint16_t) ((low >> (7 - i) & 1) << (TIMER_0 + 2 + i));
	}
}

static void registerWrite(unsigned n, uint8_t data) {
	uint8_t* const reg = p->reg;
	if (n == TRUN) {
		timersStart(data);
		return;
	}
	if (n != IRFH) {
		reg[n] = data;
	}
	switch (n) {
	case P1: drive(1, data, (reg[P01CR] & 6) == 2 ? 0xFF : 0); break;
	case IRFH: p->asks &= data >= 2 && data < INTERRUPTS + 2 ? (uint16_t) ~(1 << (data - 2)) : 0xFFFF; break;
	case P2: drive(2, data, reg[P01CR] & 4 ? 0 : reg[P2CR]); break;
	case P3: drive(3, data, 0x6C); break;
	case P4: drive(4, data, ~reg[P4CR] & 0x0F); break;
	case P6: drive(6, data, reg[P67CR] & 0x0F); break;
	case P7: drive(7, data, reg[P67CR] >> 4); break;
	case P8: drive(8, data, ~reg[P8CR] & 8); break;
	case TREG: case TREG + 1: case TREG + 2: case TREG + 3: case TCLK: case TMOD: case TREG4: case TREG4 + 1: case TREG4 + 2: case TREG4 + 3: case T4MOD:
		timersSet();
		break;
	case INTEL: case INTEH: allowedSet(); break;
	default: break;
	}
}

static uint8_t get(uint32_t at) {
	if (at < 0x10000) {
		if (at >= TLCS90_RAM && at < TLCS90_REGISTERS_END) {
			return at < TLCS90_REGISTERS ? p->ram[at - TLCS90_RAM] : registerRead(at - TLCS90_REGISTERS);
		}
		if (bus->read[at >> 8]) {
			return bus->read[at >> 8][at & 0xFF];
		}
	}
	return bus->readOther(at);
}

static void put(uint32_t at, uint8_t data) {
	if (at >= TLCS90_RAM && at < TLCS90_REGISTERS) {
		p->ram[at - TLCS90_RAM] = data;
	} else if (at >= TLCS90_REGISTERS && at < TLCS90_REGISTERS_END) {
		registerWrite(at - TLCS90_REGISTERS, data);
	} else if (at < 0x10000 && bus->write[at >> 8]) {
		bus->write[at >> 8][at & 0xFF] = data;
	} else {
		bus->writeOther(at, data);
	}
}

static uint32_t after(uint32_t at) {  // (a bank goes round)
	return (at & 0xF0000) | ((at + 1) & 0xFFFF);
}

static uint16_t getWord(uint32_t at) {
	uint8_t const low = get(at);
	return (uint16_t) (low | get(after(at)) << 8);
}

static void putWord(uint32_t at, uint16_t data) {
	put(at, (uint8_t) data);
	put(after(at), (uint8_t) (data >> 8));
}

static uint8_t fetch(void) {
	return get(p->pc++);
}

static uint16_t fetchWord(void) {
	uint8_t const low = fetch();
	return (uint16_t) (low | fetch() << 8);
}

// --- Registers ---

static uint16_t pair(unsigned n) {
	switch (n) {
	case IX: return p->ix;
	case IY: return p->iy;
	case SP: return p->sp;
	default: return (uint16_t) (p->r[(2 * n) & 6] << 8 | p->r[(2 * n + 1) & 7]);
	}
}

static void pairSet(unsigned n, uint16_t data) {
	switch (n) {
	case IX: p->ix = data; break;
	case IY: p->iy = data; break;
	case SP: p->sp = data; break;
	default: p->r[(2 * n) & 6] = (uint8_t) (data >> 8), p->r[(2 * n + 1) & 7] = (uint8_t) data; break;
	}
}

static uint32_t bankOf(unsigned n) {
	return n == IX ? (p->reg[BX] & 15u) << 16 : n == IY ? (p->reg[BY] & 15u) << 16 : 0;
}

static void push(uint16_t data) {
	p->sp -= 2;
	putWord(p->sp, data);
}

static uint16_t pop(void) {
	uint16_t const data = getWord(p->sp);
	p->sp += 2;
	return data;
}

static void flags(uint8_t kept, unsigned others) {
	p->r[F] = (uint8_t) ((p->r[F] & kept) | others);
}

static bool holds(unsigned condition) {
	uint8_t const f = p->r[F];
	bool const less = !(f & SIGN) != !(f & PARITY);
	bool now = false;
	switch (condition & 7) {
	case 1: now = less; break;
	case 2: now = less || f & ZERO; break;
	case 3: now = f & (CARRY | ZERO); break;
	case 4: now = f & PARITY; break;
	case 5: now = f & SIGN; break;
	case 6: now = f & ZERO; break;
	case 7: now = f & CARRY; break;
	default: break;
	}
	return now != (condition >> 3 & 1);
}

// --- Arithmetic ---

static uint8_t signOf(uint8_t x) {
	return x ? x & SIGN : ZERO;
}

static uint8_t parityOf(uint8_t x) {
	uint8_t const folded = (uint8_t) (x ^ x >> 4);
	return (uint8_t) (signOf(x) | (0x9669 >> (folded & 15) & 1 ? PARITY : 0));
}

static uint8_t sum(unsigned kind, uint8_t a, uint8_t b) {
	unsigned const carry = (kind == ADC || kind == SBC) && p->r[F] & CARRY;
	unsigned x;
	switch (kind) {
	case ADD: case ADC:
		x = a + b + carry;
		flags(ENABLED, signOf((uint8_t) x) | (x & 0x100 ? CARRY | EXTRA : 0) | ((a ^ x ^ b) & HALF) | ((b ^ a ^ 0x80) & (b ^ x) & 0x80 ? PARITY : 0));
		return (uint8_t) x;
	case SUB: case SBC: case CP:
		x = a - b - carry;
		flags(ENABLED, signOf((uint8_t) x) | MINUS | (x & 0x100 ? CARRY | EXTRA : 0) | ((a ^ x ^ b) & HALF) | ((b ^ a) & (a ^ x) & 0x80 ? PARITY : 0));
		return kind == CP ? a : (uint8_t) x;
	case AND: x = a & b; flags(ENABLED, parityOf((uint8_t) x) | HALF); return (uint8_t) x;
	case XOR: x = a ^ b; break;
	default: x = a | b; break;
	}
	flags(ENABLED, parityOf((uint8_t) x));
	return (uint8_t) x;
}

static uint8_t wordSign(uint32_t x) {
	return (uint8_t) ((x & 0xFFFF ? 0 : ZERO) | (x & 0x8000 ? SIGN : 0));
}

// `plain`: a register added to another, which leaves most flags alone
static uint16_t wordSum(unsigned kind, uint16_t a, uint16_t b, bool plain) {
	unsigned const carry = (kind == ADC || kind == SBC) && p->r[F] & CARRY;
	uint32_t x;
	switch (kind) {
	case ADD: case ADC: {
		x = (uint32_t) a + b + carry;
		unsigned const carries = (x & 0x10000 ? CARRY | EXTRA : 0) | ((a ^ x ^ b) & 0x1000 ? HALF : 0);
		if (plain && kind == ADD) {
			flags(SIGN | ZERO | ENABLED | PARITY, carries);
		} else {
			flags(ENABLED, carries | wordSign(x) | ((b ^ a ^ 0x8000) & (b ^ x) & 0x8000 ? PARITY : 0));
		}
		return (uint16_t) x;
	}
	case SUB: case SBC: case CP:
		x = (uint32_t) a - b - carry;
		flags(ENABLED, wordSign(x) | MINUS | (x & 0x10000 ? CARRY | EXTRA : 0) | ((a ^ x ^ b) & 0x1000 ? HALF : 0) | ((b ^ a) & (a ^ x) & 0x8000 ? PARITY : 0));
		return kind == CP ? a : (uint16_t) x;
	case AND: x = a & b; flags(ENABLED, wordSign(x) | HALF); return (uint16_t) x;
	case XOR: x = a ^ b; break;
	default: x = a | b; break;
	}
	flags(ENABLED, wordSign(x));
	return (uint16_t) x;
}

static uint8_t more(uint8_t a) {
	uint8_t const x = (uint8_t) (a + 1);
	flags(ENABLED | CARRY, signOf(x) | (x == 0x80 ? PARITY : 0) | (x & 15 ? 0 : HALF) | (x ? 0 : EXTRA));
	return x;
}

static uint8_t less(uint8_t a) {
	uint8_t const x = (uint8_t) (a - 1);
	flags(ENABLED | CARRY, signOf(x) | MINUS | (x == 0x7F ? PARITY : 0) | ((x & 15) == 15 ? HALF : 0) | (x ? 0 : EXTRA));
	return x;
}

static uint16_t wordMore(uint16_t a) {  // in memory
	uint16_t const x = (uint16_t) (a + 1);
	flags(ENABLED | CARRY, wordSign(x) | (x ? 0 : EXTRA) | (x == 0x8000 ? PARITY : 0) | ((a ^ x ^ 1) & 0x1000 ? HALF : 0));
	return x;
}

static uint16_t wordLess(uint16_t a) {
	uint16_t const x = (uint16_t) (a - 1);
	flags(ENABLED | CARRY, wordSign(x) | MINUS | (x ? 0 : EXTRA) | (a == 0x8000 ? PARITY : 0) | ((a ^ x ^ 1) & 0x1000 ? HALF : 0));
	return x;
}

static uint8_t turn(unsigned kind, uint8_t a, bool plain) {  // `plain`: register A, with most flags left alone
	uint8_t const carry = p->r[F] & CARRY;
	bool const out = kind & 1 ? a & 1 : a & 0x80;
	uint8_t x = (uint8_t) (kind & 1 ? a >> 1 : a << 1);
	switch (kind) {
	case 0: x |= a >> 7; break;
	case 1: x |= (uint8_t) (a << 7); break;
	case 2: x |= carry; break;
	case 3: x |= (uint8_t) (carry << 7); break;
	case 5: x |= a & 0x80; break;
	default: break;                        // to the left twice, and to the right with a 0
	}
	flags(plain ? SIGN | ZERO | ENABLED | PARITY : ENABLED, (plain ? 0 : parityOf(x)) | (out ? CARRY | EXTRA : 0));
	return x;
}

static void multiply(uint8_t by) {
	pairSet(HL, (uint16_t) (p->r[L] * by));
}

static void divide(uint8_t by) {
	uint16_t const from = pair(HL);
	unsigned const x = by ? from / by : 0x100;
	flags((uint8_t) ~PARITY, x > 0xFF ? PARITY : 0);
	pairSet(HL, by ? (uint16_t) (from % by << 8 | (x & 0xFF)) : (uint16_t) (from << 8 | ((from >> 8) ^ 0xFF)));
}

static void adjust(void) {
	uint8_t const f = p->r[F], a = p->r[A], low = a & 15, high = a >> 4;
	uint8_t by;
	if (f & CARRY) {
		by = low <= 9 && !(f & HALF) ? 0x60 : 0x66;
	} else if (low >= 10) {
		by = high <= 8 ? 0x06 : 0x66;
	} else {
		by = (uint8_t) ((high >= 10 ? 0x60 : 0) | (f & HALF ? 0x06 : 0));
	}
	uint8_t const x = p->r[A] = (uint8_t) (f & MINUS ? a - by : a + by);
	bool const carry = f & CARRY || (low <= 9 ? high >= 10 : high >= 9), half = f & MINUS ? f & HALF && low <= 5 : low >= 10;
	flags(ENABLED | MINUS, parityOf(arcMameLike ? 6 : x) | (carry ? CARRY | EXTRA : 0) | (half ? HALF : 0));  // (MAME takes a constant by mistake)
}

static void looked(uint8_t bit) {
	flags(ENABLED | CARRY, HALF | (bit ? bit & SIGN : ZERO | PARITY));
}

// --- Instructions: each function gives the states it took ---

static uint32_t direct(void) {
	return 0xFF00u | fetch();
}

static void jump(bool taken, uint16_t to) {
	p->pc = taken ? to : p->pc;
}

static void call(bool taken, uint16_t to) {
	if (taken) {
		push(p->pc);
		p->pc = to;
	}
}

static int timed(bool taken, int yes, int no) {
	p->longer = (uint8_t) no;
	return taken ? yes : no;
}

// DJNZ takes less when it doesn't jump. (MAME gives it what the last conditional instruction would have taken, had its condition not held.)
static int untimed(bool taken) {
	return taken ? 10 : arcMameLike ? p->longer : 6;
}

// One of what LDI, LDIR, LDD, LDDR, CPI, CPIR, CPD and CPDR do
static int block(unsigned kind) {
	int const by = kind & 2 ? -1 : 1;
	uint16_t const from = pair(HL), left = (uint16_t) (pair(BC) - 1);
	uint8_t const data = get(from), a = p->r[A];
	bool found = false;
	if (kind < 4) {
		put(pair(DE), data);
		pairSet(DE, (uint16_t) (pair(DE) + by));
		flags(SIGN | ZERO | ENABLED | EXTRA | CARRY, left ? PARITY : 0);
	} else {
		uint8_t const x = (uint8_t) (a - data);
		flags(ENABLED | CARRY, signOf(x) | ((a ^ data ^ x) & HALF) | MINUS | (left ? PARITY : 0));
		found = !x && !arcMameLike;        // (MAME's CPIR doesn't stop there)
	}
	pairSet(HL, (uint16_t) (from + by)), pairSet(BC, left);
	p->longer = 14;
	if (kind & 1) {
		bool const again = left && !found;
		p->pc -= again ? 2 : 0;
		return again ? 18 : 14;
	}
	return arcMameLike ? 18 : 14;
}

// What is at an address is loaded or changed
static int withSource(uint32_t at, int extra) {
	uint8_t const op = fetch(), n = op & 7;
	switch (op >> 3) {
	case 0x02:
		if (n < 2) {
			uint8_t const data = get(at), a = p->r[A];
			put(at, (uint8_t) (n ? data >> 4 | a << 4 : data << 4 | (a & 15)));
			p->r[A] = (uint8_t) ((a & 0xF0) | (n ? data & 15 : data >> 4));
			flags(ENABLED | CARRY, parityOf(p->r[A]));
			return 12 + extra;
		} else if (n < 4) {
			(n == 2 ? multiply : divide)(get(at));
			return 18 + extra;
		} else if (n < 7) {
			pairSet(n, wordSum(ADD, pair(n), getWord(at), false));
			return 8 + extra;
		}
		break;
	case 0x03: {
		uint8_t const data = get(at);
		looked(data & 1 << n);
		put(at, (uint8_t) (data | 1 << n));
		return 12 + extra;
	}
	case 0x05: if (n < 7) { p->r[n] = get(at); } return 6 + extra;
	case 0x09: pairSet(n, getWord(at)); return 8 + extra;
	case 0x0A: {
		uint16_t const data = getWord(at);
		putWord(at, pair(n));
		pairSet(n, data);
		return 14 + extra;
	}
	case 0x0C: p->r[A] = sum(n, p->r[A], get(at)); return 6 + extra;
	case 0x0E: pairSet(HL, wordSum(n, pair(HL), getWord(at), false)); return 8 + extra;
	case 0x10: if (n == 7) { put(at, more(get(at))); return 8 + extra; } break;
	case 0x11: if (n == 7) { put(at, less(get(at))); return 8 + extra; } break;
	case 0x12: if (n == 7) { putWord(at, wordMore(getWord(at))); return 12 + extra; } break;
	case 0x13: if (n == 7) { putWord(at, wordLess(getWord(at))); return 12 + extra; } break;
	case 0x14: put(at, turn(n, get(at), false)); return 8 + extra;
	case 0x15: looked(get(at) & 1 << n); return 6 + extra;
	case 0x16: put(at, (uint8_t) (get(at) & ~(1 << n))); return 10 + extra;
	case 0x17: put(at, (uint8_t) (get(at) | 1 << n)); return 10 + extra;
	default: break;
	}
	return 2;
}

// An address is written to, or gone to
static int withTarget(uint32_t at, int extra) {
	uint8_t const op = fetch(), n = op & 7;
	switch (op >> 3) {
	case 0x04: if (n < 7) { put(at, p->r[n]); } return 6 + extra;
	case 0x06: if (n == 7) { put(at, fetch()); return 8 + extra; } break;
	case 0x07:
		if (n == 7) {
			putWord(at, fetchWord());
			return 12 + extra;
		}
		pairSet(n, (uint16_t) at);
		return 6 + extra;
	case 0x08: putWord(at, pair(n)); return 8 + extra;
	case 0x0D: {
		uint8_t const x = sum(n, get(at), fetch());
		if (n != CP) {
			put(at, x);
		}
		return (n == CP ? 8 : 10) + extra;
	}
	case 0x18: case 0x19: {
		bool const taken = holds(op & 15);
		jump(taken, (uint16_t) at);
		return timed(taken, 8 + extra, 6 + extra);
	}
	case 0x1A: case 0x1B: {
		bool const taken = holds(op & 15);
		call(taken, (uint16_t) at);
		return timed(taken, 14 + extra, 6 + extra);
	}
	default: break;
	}
	return 2;
}

static int withRegister(unsigned g) {
	uint8_t const op = fetch(), n = op & 7;
	uint8_t* const r = &p->r[g];
	switch (op >> 3) {
	case 0x02:
		if (n == 2 || n == 3) {
			(n == 2 ? multiply : divide)(*r);
			return 18;
		} else if (n > 3 && n < 7) {
			pairSet(n, wordSum(ADD, pair(n), pair(g), true));
			return 8;
		}
		break;
	case 0x03: looked(*r & 1 << n); *r |= (uint8_t) (1 << n); return 8;
	case 0x06: if (n < 7) { p->r[n] = *r; } return 4;
	case 0x07: pairSet(n, pair(g)); return 6;
	case 0x0B: return g == A ? block(n) : 2;
	case 0x0C: p->r[A] = sum(n, p->r[A], *r); return 4;
	case 0x0D: *r = sum(n, *r, fetch()); return 6;
	case 0x0E: pairSet(HL, wordSum(n, pair(HL), pair(g), true)); return 8;
	case 0x14: *r = turn(n, *r, g == A); return 4;
	case 0x15: looked(*r & 1 << n); return 4;
	case 0x16: *r &= (uint8_t) ~(1 << n); return 4;
	case 0x17: *r |= (uint8_t) (1 << n); return 4;
	case 0x1A: case 0x1B:
		if (g == A) {
			bool const taken = holds(op & 15);
			p->pc = taken ? pop() : p->pc;
			return timed(taken, 14, 6);
		}
		break;
	default: break;
	}
	return 2;
}

static void swap(uint8_t* a, uint8_t* b, unsigned n) {
	for (unsigned i = 0; i < n; i++) {
		uint8_t const x = a[i];
		a[i] = b[i], b[i] = x;
	}
}

static void taken(unsigned interrupt) {
	if (interrupt != TLCS90_INT0 || p->reg[P8CR] & 1) {
		p->asks &= (uint16_t) ~(1 << interrupt);
	}
	p->halted = 0;
	push(p->pc);
	push(pair(AF));
	p->r[F] &= (uint8_t) ~ENABLED;
	p->pc = (uint16_t) (0x10 + interrupt * 8);
	p->clock += TAKEN;
}

// 00 to 1F
static int first(uint8_t op) {
	uint8_t* const r = p->r;
	switch (op) {
	case 0x00: return 2;
	case 0x01: p->halted = 1; return 4;
	case 0x02: p->enables = 0; r[F] &= (uint8_t) ~ENABLED; return 2;
	case 0x03: p->enables = r[F] & ENABLED ? 0 : 2; return 2;  // with the end of the next instruction
	case 0x07: case 0x0F: {
		uint32_t const at = direct();
		bool const does = r[F] & EXTRA;
		if (does) {
			put(at, op == 0x07 ? more(get(at)) : less(get(at)));
		}
		return timed(does, 10, 6);
	}
	case 0x08: swap(&r[D], &r[H], 2); return 2;
	case 0x09: {
		uint8_t const f = r[F];
		swap(&r[A], &p->other[A], 2);
		r[F] = (uint8_t) ((r[F] & ~ENABLED) | (f & ENABLED));
		return 2;
	}
	case 0x0A: swap(r, p->other, 6); return 2;
	case 0x0B: adjust(); return 4;
	case 0x0C: flags(SIGN | ZERO | ENABLED | PARITY, 0); return 2;
	case 0x0D: flags(SIGN | ZERO | ENABLED | PARITY, EXTRA | CARRY); return 2;
	case 0x0E: flags(SIGN | ZERO | ENABLED | PARITY, r[F] & CARRY ? HALF : EXTRA | CARRY); return 2;
	case 0x10: r[A] = (uint8_t) ~r[A]; r[F] |= HALF | MINUS; return 2;
	case 0x11: r[A] = sum(SUB, 0, r[A]); return 2;
	case 0x12: multiply(fetch()); return 16;
	case 0x13: divide(fetch()); return 16;
	case 0x14: case 0x15: case 0x16: pairSet(op & 7, wordSum(ADD, pair(op & 7), fetchWord(), false)); return 6;
	case 0x17: { uint16_t const by = fetchWord(); pairSet(HL, (uint16_t) (p->pc + by - 1)); return 8; }
	case 0x18: {
		int8_t const by = (int8_t) fetch();
		bool const again = --r[B];
		jump(again, (uint16_t) (p->pc + by));
		return untimed(again);
	}
	case 0x19: {
		int8_t const by = (int8_t) fetch();
		uint16_t const left = (uint16_t) (pair(BC) - 1);
		pairSet(BC, left);
		jump(left, (uint16_t) (p->pc + by));
		return untimed(left);
	}
	case 0x1A: jump(true, fetchWord()); return timed(true, 8, 8);
	case 0x1B: { uint16_t const by = fetchWord(); jump(true, (uint16_t) (p->pc + by - 1)); return timed(true, 10, 10); }
	case 0x1C: call(true, fetchWord()); return timed(true, 14, 14);
	case 0x1D: { uint16_t const by = fetchWord(); call(true, (uint16_t) (p->pc + by - 1)); return 16; }
	case 0x1E: p->pc = pop(); return timed(true, 10, 10);
	case 0x1F: pairSet(AF, pop()); p->pc = pop(); return 14;
	default: return 2;
	}
}

static int step(void) {
	uint8_t const op = fetch(), n = op & 7;
	uint8_t* const r = p->r;
	bool const memory = n == 7;
	switch (op >> 3) {
	case 0x00: case 0x01: case 0x02: case 0x03: return first(op);
	case 0x04: r[A] = memory ? get(direct()) : r[n]; return memory ? 8 : 2;
	case 0x05: if (memory) { put(direct(), r[A]); return 8; } r[n] = r[A]; return 2;
	case 0x06: if (memory) { uint32_t const at = direct(); put(at, fetch()); return 10; } r[n] = fetch(); return 4;
	case 0x07: if (memory) { uint32_t const at = direct(); putWord(at, fetchWord()); return 14; } pairSet(n, fetchWord()); return 6;
	case 0x08: pairSet(HL, memory ? getWord(direct()) : pair(n)); return memory ? 10 : 4;
	case 0x09: if (memory) { putWord(direct(), pair(HL)); return 10; } pairSet(n, pair(HL)); return 4;
	case 0x0A: push(pair(n == SP ? AF : n)); return 8;
	case 0x0B: pairSet(n == SP ? AF : n, pop()); return 10;
	case 0x0C: r[A] = sum(n, r[A], get(direct())); return 8;
	case 0x0D: r[A] = sum(n, r[A], fetch()); return 4;
	case 0x0E: pairSet(HL, wordSum(n, pair(HL), getWord(direct()), false)); return 10;
	case 0x0F: pairSet(HL, wordSum(n, pair(HL), fetchWord(), false)); return 6;
	case 0x10: if (memory) { uint32_t const at = direct(); put(at, more(get(at))); return 10; } r[n] = more(r[n]); return 2;
	case 0x11: if (memory) { uint32_t const at = direct(); put(at, less(get(at))); return 10; } r[n] = less(r[n]); return 2;
	case 0x12: case 0x13: {
		bool const up = op < 0x98;
		if (memory) {
			uint32_t const at = direct();
			putWord(at, up ? wordMore(getWord(at)) : wordLess(getWord(at)));
			return 14;
		}
		uint16_t const x = (uint16_t) (pair(n) + (up ? 1 : -1));
		pairSet(n, x);
		flags((uint8_t) ~EXTRA, x ? 0 : EXTRA);
		return 4;
	}
	case 0x14: r[A] = turn(n, r[A], true); return 2;
	case 0x15: looked(get(direct()) & 1 << n); return 8;
	case 0x16: case 0x17: {
		uint32_t const at = direct();
		uint8_t const data = get(at);
		put(at, (uint8_t) (op < 0xB8 ? data & ~(1 << n) : data | 1 << n));
		return 12;
	}
	case 0x18: case 0x19: {
		int8_t const by = (int8_t) fetch();
		bool const does = holds(op & 15);
		jump(does, (uint16_t) (p->pc + by));
		return timed(does, 8, 4);
	}
	case 0x1C: case 0x1D: {
		int const extra = n == 3 ? 4 : memory ? 2 : 0;
		uint32_t const at = n == 3 ? fetchWord() : memory ? direct() : bankOf(n) | pair(n);
		return op < 0xE8 ? withSource(at, extra) : withTarget(at, extra);
	}
	case 0x1E: {
		unsigned const base = IX + (op & 3);
		bool const added = (op & 3) == 3;  // HL and A
		int const extra = added ? 8 : 4;
		uint32_t const at = added ? (uint16_t) (pair(HL) + (int8_t) r[A]) : bankOf(base) | (uint16_t) (pair(base) + (int8_t) fetch());
		return op < 0xF4 ? withSource(at, extra) : withTarget(at, extra);
	}
	case 0x1F:
		if (memory) {
			taken(SWI);
			return 20;
		}
		return withRegister(n);
	default: return 2;
	}
}

// --- Running ---

static void interrupt(void) {
	// (MAME has the NMI wait for an EI like all others.)
	unsigned const now = p->asks & (p->r[F] & ENABLED ? p->allowed : arcMameLike ? 0u : 1u << TLCS90_NMI);
	for (unsigned n = 0; now && n < INTERRUPTS; n++) {
		if (now >> n & 1) {
			taken(n);
			return;
		}
	}
}

void tlcs90Run(struct Tlcs90* which, const struct Tlcs90Bus* with, int64_t until) {
	struct Tlcs90* const outer = p;
	const struct Tlcs90Bus* const outerBus = bus;
	p = which, bus = with;
	while (p->clock < until) {
		if (p->clock >= p->next) {
			timersRun();
		}
		if (p->clock >= p->event) {
			bus->event(p->clock);
		}
		if (p->asks) {
			interrupt();
		}
		if (p->halted) {
			int64_t to = p->next < p->event ? p->next : p->event;
			to = to < until ? to : until;
			p->clock += to > p->clock ? (to - p->clock + ONCE_HALTED - 1) / ONCE_HALTED * ONCE_HALTED : ONCE_HALTED;
			continue;
		}
		int const states = step();
		p->clock += states * 2;
		if (p->enables && !--p->enables) {
			p->r[F] |= ENABLED;
		}
	}
	p = outer, bus = outerBus;
}

void tlcs90Set(struct Tlcs90* which, enum Tlcs90Line line, bool on) {
	uint8_t const bit = (uint8_t) (line == TLCS90_NMI ? 1 : line == TLCS90_INT0 ? 2 : line == TLCS90_INT1 ? 4 : 8);
	if (!(which->lines & bit) == !on) {
		return;
	}
	which->lines ^= bit;
	if (on) {
		which->asks |= (uint16_t) (1 << line);
	} else if (line == TLCS90_INT0 && !(which->reg[P8CR] & 1)) {
		which->asks &= (uint16_t) ~(1 << line);
	}
}

void tlcs90Reset(struct Tlcs90* which) {
	which->pc = 0, which->r[F] &= (uint8_t) ~ENABLED;
	which->asks = 0, which->allowed = 1 << SWI | 1 << TLCS90_NMI | 1 << WATCHDOG;
	which->halted = which->enables = 0;
	memset(which->reg, 0, sizeof(which->reg));
	memset(which->count, 0, sizeof(which->count));
	for (unsigned n = 0; n < 5; n++) {
		which->at[n] = INT64_MAX;
	}
	which->next = INT64_MAX;
}

void tlcs90Power(struct Tlcs90* which) {
	memset(which, 0, sizeof(*which));
	which->event = INT64_MAX;
	tlcs90Reset(which);
}

void tlcs90Frame(struct Tlcs90* which, int64_t clocks) {
	which->clock -= clocks;
	which->event -= which->event == INT64_MAX ? 0 : clocks;
	which->next -= which->next == INT64_MAX ? 0 : clocks;
	for (unsigned n = 0; n < 5; n++) {
		bool const stands = which->at[n] == INT64_MAX;
		which->at[n] -= stands ? 0 : clocks;
		which->start[n] = stands ? 0 : which->start[n] - clocks;
	}
	which->prescaler = (which->prescaler - clocks) % PRESCALER;
}

void tlcs90Loaded(struct Tlcs90* which) {
	enum { LONGEST = PRESCALER << 17 };
	struct Tlcs90* const outer = p;
	p = which;
	p->clock = p->clock < -LONGEST || p->clock > LONGEST ? 0 : p->clock;
	p->prescaler %= PRESCALER, p->prescaler = p->prescaler > p->clock ? p->clock : p->prescaler;
	for (unsigned n = 0; n < 5; n++) {
		p->start[n] = p->start[n] > p->clock + PRESCALER || p->start[n] < -LONGEST ? p->clock : p->start[n];
		p->at[n] = p->at[n] < p->clock - PRESCALER ? matchOf(n, p->clock) : p->at[n];
	}
	nextSet();
	p->halted &= 1, p->enables = p->enables > 2 ? 0 : p->enables, p->lines &= 15;
	p = outer;
}
