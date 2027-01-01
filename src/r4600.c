/* Copyright (c) Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's devices/cpu/mips/mips3.cpp, mips3.h, mips3com.cpp, mips3fe.cpp (BSD-3-Clause). */

#include "r4600.h"

#include <math.h>
#include <string.h>
#undef OVERFLOW  // Apple's math.h has a macro of that name

enum { INDEX, RANDOM, LOW0, LOW1, CONTEXT, PAGE_MASK, WIRED, BAD_ADDRESS = 8, COUNT, HIGH, COMPARE, STATUS, CAUSE, EPC, ID, CONFIG, LINKED, ERROR_EPC = 30 };
enum { SR_IE = 1, SR_EXL = 2, SR_ERL = 4, SR_IRQS = 0xFF00, SR_BEV = 1 << 22, SR_FR = 1 << 26, SR_CU1 = 1 << 29 };
enum { TIMER_ASKS = 0x8000, OUTSIDE = 0x7C00, CONDITION = 1 << 23, PROCESSOR = 0x2020, SETTINGS = 0x000264B0 };
enum Trap { INTERRUPT, CHANGED, TLB_LOAD, TLB_STORE, ADDRESS_LOAD, ADDRESS_STORE, SYSCALL = 8, BREAK, RESERVED, UNUSABLE, OVERFLOW, TRAP };
enum { NEAR = 64, SURE = 4 };                          // a jump back by no more than this may be a loop that waits, and after so many rounds it is looked at

static const int64_t NEVER = INT64_MAX;
static struct R4600* self;
static const struct R4600Bus* bus;
static int64_t now, stopAt, endAt;                     // the time; when the instructions' loop ends, and when the run does
static uint32_t at;                                    // the instruction that runs
static bool inSlot;                                    // and whether a jump before it was taken
static uint32_t codePage;                              // the page of 4 KiB that the program is in, and where
static const uint8_t* code;
static struct {                                        // a loop that may be waiting for an interrupt
	uint32_t at;
	unsigned rounds;
	bool touched;                                      // it did something other than to read memory
	int64_t since;
	uint64_t r[32];
} loop;

int64_t r4600Now(void) {
	return now;
}

void r4600Stop(void) {
	stopAt = endAt = now;
}

void r4600Wait(unsigned cycles) {
	now += cycles;
}

void r4600Map(struct R4600Bus* b, uint32_t start, uint32_t end, const void* fetch, const void* read, void* write) {
	for (uint32_t page = start >> R4600_PAGE; page <= end >> R4600_PAGE; page++) {
		uint32_t const from = (page << R4600_PAGE) - start;
		b->fetch[page] = fetch ? (const uint8_t*) fetch + from : NULL;
		b->read[page] = read ? (const uint8_t*) read + from : NULL;
		b->write[page] = write ? (uint8_t*) write + from : NULL;
	}
}

// --- Exceptions ---

static uint32_t causeNow(const struct R4600* p) {
	return (uint32_t) p->cop0[CAUSE] | (uint32_t) p->lines << 10;
}

static bool asks(const struct R4600* p) {
	uint32_t const status = (uint32_t) p->cop0[STATUS];
	return causeNow(p) & status & SR_IRQS && (status & (SR_IE | SR_EXL | SR_ERL)) == SR_IE;
}

static void enter(struct R4600* p, enum Trap what, uint32_t from, bool slot, uint32_t vector) {
	p->cop0[CAUSE] = (p->cop0[CAUSE] & ~(uint64_t) 0x3000007C) | (uint32_t) what << 2;
	if (!(p->cop0[STATUS] & SR_EXL)) {
		p->cop0[CAUSE] = (p->cop0[CAUSE] & 0x7FFFFFFF) | (slot ? 0x80000000u : 0);
		p->cop0[EPC] = (uint64_t) (int32_t) (slot ? from - 4 : from);
		p->cop0[STATUS] |= SR_EXL;
	}
	p->pc = (p->cop0[STATUS] & SR_BEV ? 0xBFC00200 : 0x80000000) + vector;
	p->next = p->pc + 4;
	loop.touched = true;
}

static void trap(enum Trap what) {                     // at the instruction that runs
	enter(self, what, at, inSlot, 0x180);
}

static void unusable(unsigned unit) {
	trap(UNUSABLE);
	self->cop0[CAUSE] |= (uint64_t) unit << 28;
}

static bool addressTrap(uint32_t address, enum Trap what, bool fills) {
	bool const wasIn = self->cop0[STATUS] & SR_EXL;
	self->cop0[BAD_ADDRESS] = (uint64_t) (int32_t) address;
	if (what <= TLB_STORE) {
		self->cop0[CONTEXT] = (self->cop0[CONTEXT] & ~(uint64_t) 0x7FFFFF) | (address >> 9 & 0x7FFFF0);
		self->cop0[HIGH] = (uint64_t) (int32_t) (address & 0xFFFFE000) | (self->cop0[HIGH] & 0xFF);
	}
	enter(self, what, at, inSlot, fills && !wasIn ? 0 : 0x180);
	return false;
}

// --- Memory ---

static bool isMapped(uint32_t address) {
	return address - 0x80000000u >= 0x40000000u;
}

static int entryOf(const struct R4600* p, uint32_t address) {
	for (int i = 0; i < R4600_TLB; i++) {
		const struct R4600Entry* const e = &p->tlb[i];
		uint32_t const mask = ~(e->mask | 0x1FFF);
		if (((uint32_t) e->high & mask) == (address & mask) && ((e->low[0] & e->low[1] & 1) || ((e->high ^ p->cop0[HIGH]) & 0xFF) == 0)) {
			return i;
		}
	}
	return -1;
}

static bool translate(uint32_t* address, bool writes) {
	int const i = entryOf(self, *address);
	enum Trap const missing = writes ? TLB_STORE : TLB_LOAD;
	if (i < 0) {
		return addressTrap(*address, missing, true);
	}
	const struct R4600Entry* const e = &self->tlb[i];
	uint32_t const half = (e->mask | 0x1FFF) >> 1;     // the offset's bits in each of its two pages
	uint32_t const low = (uint32_t) e->low[*address & (half + 1) ? 1 : 0];
	if (!(low & 2)) {
		return addressTrap(*address, missing, false);
	} else if (writes && !(low & 4)) {
		return addressTrap(*address, CHANGED, false);
	}
	*address = ((low << 6 & ~half) | (*address & half)) & 0x1FFFFFFF;
	return true;
}

static inline bool where(uint32_t* address, unsigned bytes, bool writes) {
	if (*address & (bytes - 1)) {
		return addressTrap(*address, writes ? ADDRESS_STORE : ADDRESS_LOAD, false);
	} else if (isMapped(*address)) {
		return translate(address, writes);
	}
	*address &= 0x1FFFFFFF;
	return true;
}

static uint64_t readFar(uint32_t address, unsigned bytes) {
	loop.touched = true;
	if (bytes == 8) {
		uint32_t const low = bus->readOther(address, 0xFFFFFFFF);
		return low | (uint64_t) bus->readOther(address + 4, 0xFFFFFFFF) << 32;
	}
	unsigned const shift = 8 * (address & 3);
	uint32_t const mask = bytes == 4 ? 0xFFFFFFFF : (1u << 8 * bytes) - 1;
	return bus->readOther(address & ~3u, mask << shift) >> shift & mask;
}

static void writeFar(uint32_t address, uint64_t data, unsigned bytes) {
	if (bytes == 8) {
		bus->writeOther(address, (uint32_t) data, 0xFFFFFFFF);
		bus->writeOther(address + 4, (uint32_t) (data >> 32), 0xFFFFFFFF);
		return;
	}
	unsigned const shift = 8 * (address & 3);
	uint32_t const mask = bytes == 4 ? 0xFFFFFFFF : (1u << 8 * bytes) - 1;
	bus->writeOther(address & ~3u, ((uint32_t) data & mask) << shift, mask << shift);
}

#define LOAD(NAME, TYPE) \
	static inline bool NAME(uint32_t address, TYPE* data) { \
		if (!where(&address, sizeof(TYPE), false)) { \
			return false; \
		} \
		const uint8_t* const page = bus->read[address >> R4600_PAGE]; \
		if (page) { \
			memcpy(data, page + (address & ((1 << R4600_PAGE) - 1)), sizeof(TYPE)); \
		} else { \
			*data = (TYPE) readFar(address, sizeof(TYPE)); \
		} \
		return true; \
	}
#define STORE(NAME, TYPE) \
	static inline void NAME(uint32_t address, TYPE data) { \
		loop.touched = true; \
		if (!where(&address, sizeof(TYPE), true)) { \
			return; \
		} \
		uint8_t* const page = bus->write[address >> R4600_PAGE]; \
		if (page) { \
			memcpy(page + (address & ((1 << R4600_PAGE) - 1)), &data, sizeof(TYPE)); \
		} else { \
			writeFar(address, data, sizeof(TYPE)); \
		} \
	}
LOAD(load8, uint8_t)
LOAD(load16, uint16_t)
LOAD(load32, uint32_t)
LOAD(load64, uint64_t)
STORE(store8, uint8_t)
STORE(store16, uint16_t)
STORE(store32, uint32_t)
STORE(store64, uint64_t)

static void storePart(uint32_t address, uint64_t data, unsigned first, unsigned count) {  // bytes of an aligned word, one by one but at once
	for (unsigned i = first; i < first + count; i++) {
		store8(address + i, (uint8_t) (data >> 8 * i));
	}
}

static bool fetch(uint32_t address, uint32_t* op) {
	if (address >> 12 != codePage) {
		uint32_t to = address & ~0xFFFu;
		codePage = UINT32_MAX;
		if (address & 3) {
			return addressTrap(address, ADDRESS_LOAD, false);
		} else if (!isMapped(to)) {
			to &= 0x1FFFFFFF;
		} else {
			to = address;
			if (!translate(&to, false)) {
				return false;
			}
			to &= ~0xFFFu;
		}
		const uint8_t* const page = bus->fetch[to >> R4600_PAGE];
		if (!page) {                                   // a program where there's nothing to run
			*op = bus->readOther(to | (address & 0xFFC), 0xFFFFFFFF);
			return true;
		}
		code = page + (to & ((1 << R4600_PAGE) - 1));
		codePage = address >> 12;
	} else if (address & 3) {
		return addressTrap(address, ADDRESS_LOAD, false);
	}
	memcpy(op, code + (address & 0xFFC), 4);
	return true;
}

// --- The system's registers ---

static uint32_t count(void) {
	return (uint32_t) ((now - self->counted) >> 1);
}

static void rouse(void) {                              // whether an interrupt is to be taken is looked at after this instruction
	stopAt = now;
}

static uint64_t systemRead(unsigned n) {
	loop.touched = true;
	switch (n) {
	case COUNT:
		now++;
		return count();
	case CAUSE:
		now++;
		return (uint64_t) (int32_t) causeNow(self);
	case RANDOM: {
		unsigned const wired = self->cop0[WIRED] & 63;
		return wired < R4600_TLB ? R4600_TLB - 1 - (uint64_t) (count() % (R4600_TLB - wired)) : R4600_TLB - 1;
	}
	default: return self->cop0[n];
	}
}

static void systemWrite(unsigned n, uint64_t data) {
	loop.touched = true;
	switch (n) {
	case COUNT:
		self->counted = now - 2 * (int64_t) (uint32_t) data;
		self->timer = now + 2 * (int64_t) ((uint32_t) self->cop0[COMPARE] - (uint32_t) data);
		rouse();
		break;
	case COMPARE:
		self->cop0[n] = (uint32_t) data;
		self->cop0[CAUSE] &= ~(uint64_t) TIMER_ASKS;
		self->timer = now + 2 * (int64_t) ((uint32_t) data - count());
		rouse();
		break;
	case CAUSE:
		self->cop0[n] = (self->cop0[n] & ~(uint64_t) 0x300) | (data & 0x300);
		rouse();
		break;
	case STATUS:
		self->cop0[n] = (uint32_t) data;
		rouse();
		break;
	case CONFIG: self->cop0[n] = (self->cop0[n] & ~(uint64_t) 7) | (data & 7); break;
	case ID: case RANDOM: case BAD_ADDRESS: break;
	case HIGH:
		self->cop0[n] = data & 0xFFFFFFFFFFFFE0FF;
		codePage = UINT32_MAX;
		break;
	default: self->cop0[n] = data; break;
	}
}

static void entryWrite(unsigned i) {
	if (i < R4600_TLB) {
		uint64_t const isShared = self->cop0[LOW0] & self->cop0[LOW1] & 1;
		uint32_t const mask = (uint32_t) self->cop0[PAGE_MASK] & 0x01FFE000;
		self->tlb[i] = (struct R4600Entry) { .high = self->cop0[HIGH] & ~(uint64_t) mask, .mask = mask,
			.low = { (self->cop0[LOW0] & ~(uint64_t) 1) | isShared, (self->cop0[LOW1] & ~(uint64_t) 1) | isShared } };
	}
	codePage = UINT32_MAX;
}

static void system_(uint32_t op) {
	struct R4600* const p = self;
	unsigned const rt = op >> 16 & 31, rd = op >> 11 & 31;
	switch (op >> 21 & 31) {
	case 0: p->r[rt] = (uint64_t) (int32_t) systemRead(rd); return;
	case 1: p->r[rt] = systemRead(rd); return;
	case 4: systemWrite(rd, (uint64_t) (int32_t) p->r[rt]); return;
	case 5: systemWrite(rd, p->r[rt]); return;
	default: break;
	}
	if (!(op & 1 << 25)) {
		trap(RESERVED);
		return;
	}
	loop.touched = true;
	switch (op & 63) {
	case 0x01: {                                       // TLBR
		const struct R4600Entry* const e = &p->tlb[(p->cop0[INDEX] & 63) % R4600_TLB];
		p->cop0[HIGH] = e->high, p->cop0[LOW0] = e->low[0], p->cop0[LOW1] = e->low[1], p->cop0[PAGE_MASK] = e->mask;
		codePage = UINT32_MAX;
		break;
	}
	case 0x02: entryWrite(p->cop0[INDEX] & 63); break;
	case 0x06: entryWrite((unsigned) systemRead(RANDOM)); break;
	case 0x08: {                                       // TLBP
		int const i = entryOf(p, (uint32_t) p->cop0[HIGH]);
		p->cop0[INDEX] = i < 0 ? (uint64_t) (int32_t) 0x80000000 : (uint64_t) i;
		break;
	}
	case 0x18:                                         // ERET
		if (p->cop0[STATUS] & SR_ERL) {
			p->pc = (uint32_t) p->cop0[ERROR_EPC], p->cop0[STATUS] &= ~(uint64_t) SR_ERL;
		} else {
			p->pc = (uint32_t) p->cop0[EPC], p->cop0[STATUS] &= ~(uint64_t) SR_EXL;
		}
		p->next = p->pc + 4;
		p->linked = 0;
		rouse();
		break;
	case 0x20:                                         // WAIT
		if (!(causeNow(p) & (uint32_t) p->cop0[STATUS] & SR_IRQS) && now < stopAt) {
			now = stopAt - 1;
		}
		break;
	default: trap(RESERVED); break;
	}
}

// --- Floating point ---

static uint32_t single(unsigned n) {
	return self->cop0[STATUS] & SR_FR || !(n & 1) ? (uint32_t) self->f[n] : (uint32_t) (self->f[n - 1] >> 32);
}
static void singleSet(unsigned n, uint32_t data) {
	if (self->cop0[STATUS] & SR_FR || !(n & 1)) {
		self->f[n] = (self->f[n] & 0xFFFFFFFF00000000) | data;
	} else {
		self->f[n - 1] = (uint32_t) self->f[n - 1] | (uint64_t) data << 32;
	}
}
static uint64_t* doubleOf(unsigned n) {
	return &self->f[self->cop0[STATUS] & SR_FR ? n : n & ~1u];
}
static double numberOf(unsigned n, bool isDouble) {
	if (isDouble) {
		double d;
		memcpy(&d, doubleOf(n), 8);
		return d;
	}
	uint32_t const word = single(n);
	float f;
	memcpy(&f, &word, 4);
	return f;
}
static void numberSet(unsigned n, double value, bool isDouble) {  // (whatever isn't a number is the same one on every machine)
	if (isDouble) {
		uint64_t word = 0x7FF7FFFFFFFFFFFF;
		if (!isnan(value)) {
			memcpy(&word, &value, 8);
		}
		*doubleOf(n) = word;
	} else {
		float const f = (float) value;
		uint32_t word = 0x7FBFFFFF;
		if (!isnan(value)) {
			memcpy(&word, &f, 4);
		}
		singleSet(n, word);
	}
}

static double rounded(double value, unsigned way) {
	switch (way) {
	case 0: return nearbyint(value);
	case 1: return trunc(value);
	case 2: return ceil(value);
	default: return floor(value);
	}
}
static void wholeSet(unsigned n, double value, bool isLong) {
	if (isLong) {
		*doubleOf(n) = value >= -9223372036854775808.0 && value < 9223372036854775808.0 ? (uint64_t) (int64_t) value : INT64_MAX;
	} else {
		singleSet(n, value >= -2147483648.0 && value <= 2147483647.0 ? (uint32_t) (int32_t) value : INT32_MAX);
	}
}

// Products and sums of two singles fit a double well enough that rounding them again gives what rounding once does
static void calculate(uint32_t op, bool isDouble) {
	unsigned const ft = op >> 16 & 31, fs = op >> 11 & 31, fd = op >> 6 & 31, what = op & 63;
	double const a = numberOf(fs, isDouble);
	uint64_t const top = isDouble ? (uint64_t) 1 << 63 : 0x80000000;
	uint64_t const bits = isDouble ? *doubleOf(fs) : single(fs);
	switch (what) {
	case 0x00: numberSet(fd, a + numberOf(ft, isDouble), isDouble); break;
	case 0x01: numberSet(fd, a - numberOf(ft, isDouble), isDouble); break;
	case 0x02: numberSet(fd, a * numberOf(ft, isDouble), isDouble); break;
	case 0x03: numberSet(fd, a / numberOf(ft, isDouble), isDouble); break;
	case 0x04: numberSet(fd, sqrt(a), isDouble); break;
	case 0x05: case 0x06: case 0x07: {                 // ABS, MOV, NEG
		uint64_t const to = what == 5 ? bits & ~top : what == 6 ? bits : bits ^ top;
		if (isDouble) {
			*doubleOf(fd) = to;
		} else {
			singleSet(fd, (uint32_t) to);
		}
		break;
	}
	case 0x08: case 0x09: case 0x0A: case 0x0B: wholeSet(fd, rounded(a, what & 3), true); break;
	case 0x0C: case 0x0D: case 0x0E: case 0x0F: wholeSet(fd, rounded(a, what & 3), false); break;
	case 0x20: numberSet(fd, a, false); break;
	case 0x21: numberSet(fd, a, true); break;
	case 0x24: wholeSet(fd, rounded(a, self->fcr31 & 3), false); break;
	case 0x25: wholeSet(fd, rounded(a, self->fcr31 & 3), true); break;
	default:
		if (what >= 0x30) {
			double const b = numberOf(ft, isDouble);
			bool const unordered = isnan(a) || isnan(b);
			bool const holds = unordered ? what & 1 : (what & 2 && a == b) || (what & 4 && a < b);
			self->fcr31 = (self->fcr31 & ~(uint32_t) CONDITION) | (holds ? CONDITION : 0);
		} else {
			trap(RESERVED);
		}
		break;
	}
}

static void jump(uint32_t to);

static void floating(uint32_t op) {
	struct R4600* const p = self;
	unsigned const rt = op >> 16 & 31, fs = op >> 11 & 31, fd = op >> 6 & 31;
	if (!(p->cop0[STATUS] & SR_CU1)) {
		unusable(1);
		return;
	}
	loop.touched = true;
	switch (op >> 21 & 31) {
	case 0x00: p->r[rt] = (uint64_t) (int32_t) single(fs); break;
	case 0x01: p->r[rt] = *doubleOf(fs); break;
	case 0x02: p->r[rt] = fs == 31 ? (uint64_t) (int32_t) p->fcr31 : fs ? 0 : PROCESSOR; break;
	case 0x04: singleSet(fs, (uint32_t) p->r[rt]); break;
	case 0x05: *doubleOf(fs) = p->r[rt]; break;
	case 0x06: p->fcr31 = fs == 31 ? (uint32_t) p->r[rt] & 0x0183FFFF : p->fcr31; break;
	case 0x08:
		if (!(p->fcr31 & CONDITION) == !(rt & 1)) {
			jump(at + 4 + ((uint32_t) (int16_t) op << 2));
		} else if (rt & 2) {
			p->pc = at + 8, p->next = at + 12;
		}
		break;
	case 0x10: calculate(op, false); break;
	case 0x11: calculate(op, true); break;
	case 0x14: case 0x15: {                            // from whole numbers
		bool const isLong = op >> 21 & 1;
		int64_t const from = isLong ? (int64_t) *doubleOf(fs) : (int32_t) single(fs);
		if ((op & 63) == 0x21) {
			numberSet(fd, (double) from, true);
		} else if ((op & 63) == 0x20) {
			float const f = (float) from;              // (rounded once)
			uint32_t word;
			memcpy(&word, &f, 4);
			singleSet(fd, word);
		} else {
			trap(RESERVED);
		}
		break;
	}
	default: trap(RESERVED); break;
	}
}

// --- Whole numbers ---

static void multiply(uint64_t a, uint64_t b, bool isSigned) {  // 64 bits by 64
	uint64_t const al = (uint32_t) a, ah = a >> 32, bl = (uint32_t) b, bh = b >> 32;
	uint64_t const low = al * bl, mid = ah * bl + (low >> 32), mid2 = al * bh + (uint32_t) mid;
	self->lo = mid2 << 32 | (uint32_t) low;
	self->hi = ah * bh + (mid >> 32) + (mid2 >> 32);
	if (isSigned) {
		self->hi -= ((int64_t) a < 0 ? b : 0) + ((int64_t) b < 0 ? a : 0);
	}
}

// The same few instructions over and over, that only read memory and come back with the same registers: they do so until something from outside comes
static void around(void) {
	if (loop.at != at || loop.touched) {
		loop.at = at, loop.rounds = 0, loop.touched = false;
		return;
	} else if (++loop.rounds < SURE) {
		return;
	}
	if (loop.rounds > SURE && !memcmp(loop.r, self->r, sizeof(loop.r))) {
		int64_t const each = now - loop.since;
		if (each > 0 && now + each < stopAt) {
			now += (stopAt - now - 1) / each * each;
		}
	}
	memcpy(loop.r, self->r, sizeof(loop.r));
	loop.since = now;
}

static inline void jump(uint32_t to) {
	self->next = to;
	if (at - to <= NEAR) {
		around();
	}
}

static inline void branch(uint32_t op, bool taken, bool isLikely) {
	if (taken) {
		jump(at + 4 + ((uint32_t) (int16_t) op << 2));
	} else if (isLikely) {
		self->pc = at + 8, self->next = at + 12;
	}
}

#define RS r[op >> 21 & 31]
#define RT r[op >> 16 & 31]
#define RD r[op >> 11 & 31]
#define BY (op >> 6 & 31)
#define WORD(x) ((uint64_t) (int64_t) (int32_t) (x))

static void special(uint32_t op) {
	uint64_t* const r = self->r;
	switch (op & 63) {
	case 0x00: RD = WORD((uint32_t) RT << BY); break;
	case 0x02: RD = WORD((uint32_t) RT >> BY); break;
	case 0x03: RD = WORD((int32_t) RT >> BY); break;
	case 0x04: RD = WORD((uint32_t) RT << (RS & 31)); break;
	case 0x06: RD = WORD((uint32_t) RT >> (RS & 31)); break;
	case 0x07: RD = WORD((int32_t) RT >> (RS & 31)); break;
	case 0x08: jump((uint32_t) RS); break;
	case 0x09: {
		uint32_t const to = (uint32_t) RS;
		RD = WORD(at + 8);
		jump(to);
		break;
	}
	case 0x0C: trap(SYSCALL); break;
	case 0x0D: trap(BREAK); break;
	case 0x0F: break;
	case 0x10: RD = self->hi; break;
	case 0x11: self->hi = RS; loop.touched = true; break;
	case 0x12: RD = self->lo; break;
	case 0x13: self->lo = RS; loop.touched = true; break;
	case 0x14: RD = RT << (RS & 63); break;
	case 0x16: RD = RT >> (RS & 63); break;
	case 0x17: RD = (uint64_t) ((int64_t) RT >> (RS & 63)); break;
	case 0x18: {
		int64_t const product = (int64_t) (int32_t) RS * (int32_t) RT;
		self->lo = WORD(product), self->hi = WORD(product >> 32);
		now += 2;
		break;
	}
	case 0x19: {
		uint64_t const product = (uint64_t) (uint32_t) RS * (uint32_t) RT;
		self->lo = WORD(product), self->hi = WORD(product >> 32);
		now += 2;
		break;
	}
	case 0x1A: {
		int64_t const a = (int32_t) RS, b = (int32_t) RT;  // (so that nothing overflows)
		if (b) {
			self->lo = WORD(a / b), self->hi = WORD(a % b);
		}
		now += 34;
		break;
	}
	case 0x1B:
		if ((uint32_t) RT) {
			self->lo = WORD((uint32_t) RS / (uint32_t) RT), self->hi = WORD((uint32_t) RS % (uint32_t) RT);
		}
		now += 34;
		break;
	case 0x1C: multiply(RS, RT, true); now += 6; break;
	case 0x1D: multiply(RS, RT, false); now += 6; break;
	case 0x1E:
		if ((int64_t) RT == -1) {
			self->lo = 0 - RS, self->hi = 0;
		} else if (RT) {
			self->lo = (uint64_t) ((int64_t) RS / (int64_t) RT), self->hi = (uint64_t) ((int64_t) RS % (int64_t) RT);
		}
		now += 66;
		break;
	case 0x1F:
		if (RT) {
			uint64_t const a = RS, b = RT;
			self->lo = a / b, self->hi = a % b;
		}
		now += 66;
		break;
	case 0x20: case 0x22: {                            // ADD, SUB
		int64_t const a = (int32_t) RS, b = (int32_t) RT, sum = op & 2 ? a - b : a + b;
		if (sum != (int32_t) sum) {
			trap(OVERFLOW);
		} else {
			RD = (uint64_t) sum;
		}
		break;
	}
	case 0x21: RD = WORD((uint32_t) RS + (uint32_t) RT); break;
	case 0x23: RD = WORD((uint32_t) RS - (uint32_t) RT); break;
	case 0x24: RD = RS & RT; break;
	case 0x25: RD = RS | RT; break;
	case 0x26: RD = RS ^ RT; break;
	case 0x27: RD = ~(RS | RT); break;
	case 0x2A: RD = (int64_t) RS < (int64_t) RT; break;
	case 0x2B: RD = RS < RT; break;
	case 0x2C: case 0x2E: {                            // DADD, DSUB
		uint64_t const a = RS, b = RT, sum = op & 2 ? a - b : a + b;
		if ((op & 2 ? (a ^ b) & (a ^ sum) : ~(a ^ b) & (a ^ sum)) >> 63) {
			trap(OVERFLOW);
		} else {
			RD = sum;
		}
		break;
	}
	case 0x2D: RD = RS + RT; break;
	case 0x2F: RD = RS - RT; break;
	case 0x30: if ((int64_t) RS >= (int64_t) RT) { trap(TRAP); } break;
	case 0x31: if (RS >= RT) { trap(TRAP); } break;
	case 0x32: if ((int64_t) RS < (int64_t) RT) { trap(TRAP); } break;
	case 0x33: if (RS < RT) { trap(TRAP); } break;
	case 0x34: if (RS == RT) { trap(TRAP); } break;
	case 0x36: if (RS != RT) { trap(TRAP); } break;
	case 0x38: RD = RT << BY; break;
	case 0x3A: RD = RT >> BY; break;
	case 0x3B: RD = (uint64_t) ((int64_t) RT >> BY); break;
	case 0x3C: RD = RT << (BY + 32); break;
	case 0x3E: RD = RT >> (BY + 32); break;
	case 0x3F: RD = (uint64_t) ((int64_t) RT >> (BY + 32)); break;
	default: trap(RESERVED); break;
	}
}

static void byZero(uint32_t op) {                      // jumps and traps by a register's sign
	uint64_t* const r = self->r;
	int64_t const value = (int64_t) RS, with = (int16_t) op;
	unsigned const what = op >> 16 & 31;
	if (what & 8 && what < 16) {
		bool const holds = what == 8 ? value >= with : what == 9 ? (uint64_t) value >= (uint64_t) with : what == 10 ? value < with
			: what == 11 ? (uint64_t) value < (uint64_t) with : what == 12 ? value == with : what == 14 && value != with;
		if (holds) {
			trap(TRAP);
		}
	} else if (what & 0x0C) {
		trap(RESERVED);
	} else {
		if (what & 16) {
			r[31] = WORD(at + 8);
		}
		branch(op, (value < 0) != (what & 1), what & 2);
	}
}

static void execute(uint32_t op) {
	uint64_t* const r = self->r;
	int64_t const with = (int16_t) op;
	uint32_t const address = (uint32_t) RS + (uint32_t) with;
	unsigned const rt = op >> 16 & 31;
	switch (op >> 26) {
	case 0x00: special(op); break;
	case 0x01: byZero(op); break;
	case 0x03: r[31] = WORD(at + 8);  // fall through
	case 0x02: jump(((at + 4) & 0xF0000000) | (op << 2 & 0x0FFFFFFC)); break;
	case 0x04: branch(op, RS == RT, false); break;
	case 0x05: branch(op, RS != RT, false); break;
	case 0x06: branch(op, (int64_t) RS <= 0, false); break;
	case 0x07: branch(op, (int64_t) RS > 0, false); break;
	case 0x08: {                                       // ADDI
		int64_t const sum = (int32_t) RS + with;
		if (sum != (int32_t) sum) {
			trap(OVERFLOW);
		} else {
			RT = (uint64_t) sum;
		}
		break;
	}
	case 0x09: RT = WORD((uint32_t) RS + (uint32_t) with); break;
	case 0x0A: RT = (int64_t) RS < with; break;
	case 0x0B: RT = RS < (uint64_t) with; break;
	case 0x0C: RT = RS & (uint16_t) op; break;
	case 0x0D: RT = RS | (uint16_t) op; break;
	case 0x0E: RT = RS ^ (uint16_t) op; break;
	case 0x0F: RT = WORD(op << 16); break;
	case 0x10: system_(op); break;
	case 0x11: floating(op); break;
	case 0x14: branch(op, RS == RT, true); break;
	case 0x15: branch(op, RS != RT, true); break;
	case 0x16: branch(op, (int64_t) RS <= 0, true); break;
	case 0x17: branch(op, (int64_t) RS > 0, true); break;
	case 0x18: {                                       // DADDI
		uint64_t const a = RS, sum = a + (uint64_t) with;
		if ((~(a ^ (uint64_t) with) & (a ^ sum)) >> 63) {
			trap(OVERFLOW);
		} else {
			RT = sum;
		}
		break;
	}
	case 0x19: RT = RS + (uint64_t) with; break;
	case 0x1A: {                                       // LDL
		uint64_t data;
		if (load64(address & ~7u, &data)) {
			unsigned const shift = 8 * (~address & 7);
			RT = (RT & ~(UINT64_MAX << shift)) | data << shift;
		}
		break;
	}
	case 0x1B: {                                       // LDR
		uint64_t data;
		if (load64(address & ~7u, &data)) {
			unsigned const shift = 8 * (address & 7);
			RT = (RT & ~(UINT64_MAX >> shift)) | data >> shift;
		}
		break;
	}
	case 0x20: { uint8_t data; if (load8(address, &data)) { RT = (uint64_t) (int64_t) (int8_t) data; } break; }
	case 0x21: { uint16_t data; if (load16(address, &data)) { RT = (uint64_t) (int64_t) (int16_t) data; } break; }
	case 0x22: {                                       // LWL
		uint32_t data;
		if (load32(address & ~3u, &data)) {
			unsigned const shift = 8 * (~address & 3);
			RT = WORD(((uint32_t) RT & ~(UINT32_MAX << shift)) | data << shift);
		}
		break;
	}
	case 0x23: { uint32_t data; if (load32(address, &data)) { RT = WORD(data); } break; }
	case 0x24: { uint8_t data; if (load8(address, &data)) { RT = data; } break; }
	case 0x25: { uint16_t data; if (load16(address, &data)) { RT = data; } break; }
	case 0x26: {                                       // LWR
		uint32_t data;
		if (load32(address & ~3u, &data)) {
			unsigned const shift = 8 * (address & 3);
			RT = WORD(((uint32_t) RT & ~(UINT32_MAX >> shift)) | data >> shift);
		}
		break;
	}
	case 0x27: { uint32_t data; if (load32(address, &data)) { RT = data; } break; }
	case 0x28: store8(address, (uint8_t) RT); break;
	case 0x29: store16(address, (uint16_t) RT); break;
	case 0x2A: storePart(address & ~3u, (uint32_t) RT >> 8 * (~address & 3), 0, (address & 3) + 1); break;
	case 0x2B: store32(address, (uint32_t) RT); break;
	case 0x2C: storePart(address & ~7u, RT >> 8 * (~address & 7), 0, (address & 7) + 1); break;
	case 0x2D: storePart(address & ~7u, RT << 8 * (address & 7), address & 7, 8 - (address & 7)); break;
	case 0x2E: storePart(address & ~3u, (uint64_t) (uint32_t) RT << 8 * (address & 3), address & 3, 4 - (address & 3)); break;
	case 0x2F: break;                                  // CACHE
	case 0x30: case 0x34: {                            // LL, LLD
		uint64_t data = 0;
		uint32_t word = 0;
		if (op >> 28 == 3 && (op >> 26 & 4 ? load64(address, &data) : load32(address, &word))) {
			RT = op >> 26 & 4 ? data : WORD(word);
			self->cop0[LINKED] = address, self->linked = 1;
			loop.touched = true;
		}
		break;
	}
	case 0x31: {
		uint32_t data;
		if (!(self->cop0[STATUS] & SR_CU1)) {
			unusable(1);
		} else if (load32(address, &data)) {
			singleSet(rt, data);
			loop.touched = true;
		}
		break;
	}
	case 0x35: {
		uint64_t data;
		if (!(self->cop0[STATUS] & SR_CU1)) {
			unusable(1);
		} else if (load64(address, &data)) {
			*doubleOf(rt) = data;
			loop.touched = true;
		}
		break;
	}
	case 0x37: { uint64_t data; if (load64(address, &data)) { RT = data; } break; }
	case 0x38: case 0x3C: {                            // SC, SCD
		bool const holds = self->linked && self->cop0[LINKED] == address;
		if (holds && op >> 26 & 4) {
			store64(address, RT);
		} else if (holds) {
			store32(address, (uint32_t) RT);
		}
		RT = holds;
		break;
	}
	case 0x39:
		if (self->cop0[STATUS] & SR_CU1) {
			store32(address, single(rt));
		} else {
			unusable(1);
		}
		break;
	case 0x3D:
		if (self->cop0[STATUS] & SR_CU1) {
			store64(address, *doubleOf(rt));
		} else {
			unusable(1);
		}
		break;
	case 0x3F: store64(address, RT); break;
	case 0x12: case 0x32: case 0x36: case 0x3A: case 0x3E: unusable(2); break;
	default: trap(RESERVED); break;
	}
}

// --- Its time ---

void r4600Run(struct R4600* p, const struct R4600Bus* b, int64_t until) {
	self = p, bus = b;
	now = p->clock, endAt = until;
	codePage = UINT32_MAX;
	loop.touched = true;
	for (;;) {
		if (p->timer <= now) {
			p->timer = NEVER;
			p->cop0[CAUSE] |= TIMER_ASKS;
		}
		if (p->next == p->pc + 4 && asks(p)) {
			enter(p, INTERRUPT, p->pc, false, 0x180);
		}
		if (now >= endAt) {
			break;
		}
		stopAt = p->timer < endAt ? p->timer : endAt;
		do {
			uint32_t op;
			at = p->pc;
			inSlot = p->next != at + 4;
			if (fetch(at, &op)) {
				p->pc = p->next;
				p->next += 4;
				execute(op);
				p->r[0] = 0;
			}
			now++;
		} while (now < stopAt || (p->next != p->pc + 4 && now < stopAt + 1000));  // (a jump right behind a jump, for ever, is no program)
	}
	p->clock = now;
}

void r4600Irq(struct R4600* p, unsigned line, bool on) {
	uint8_t const lines = (uint8_t) ((p->lines & ~(1u << line)) | (unsigned) on << line);
	if (lines != p->lines && p == self) {
		stopAt = now < stopAt ? now : stopAt;          // (from a write of its own, or between its turns, when it does no harm)
	}
	p->lines = lines;
}

void r4600Power(struct R4600* p) {
	memset(p, 0, sizeof(*p));
	p->pc = 0xBFC00000, p->next = p->pc + 4;
	p->cop0[STATUS] = SR_BEV | SR_ERL;
	p->cop0[COMPARE] = 0xFFFFFFFF;
	p->cop0[ID] = PROCESSOR, p->cop0[CONFIG] = SETTINGS;
	p->timer = NEVER;
	for (unsigned i = 0; i < R4600_TLB; i++) {         // pages that no program asks for
		p->tlb[i] = (struct R4600Entry) { .high = 0xFFFFFFFFA0000000 + ((uint64_t) i << 13) };
	}
}

void r4600Frame(struct R4600* p, int64_t cycles) {
	p->clock -= cycles, p->counted -= cycles;
	p->timer -= p->timer == NEVER ? 0 : cycles;
}

void r4600Loaded(struct R4600* p) {
	p->r[0] = 0;
	p->pc &= ~3u, p->next = p->pc + 4;
	p->cop0[INDEX] = p->cop0[INDEX] & 0x80000000 ? p->cop0[INDEX] : p->cop0[INDEX] & 63;
	p->lines &= OUTSIDE >> 10, p->linked &= 1;
	p->timer = p->timer < 0 ? 0 : p->timer;
	for (unsigned i = 0; i < R4600_TLB; i++) {
		p->tlb[i].mask &= 0x01FFE000;
	}
}
