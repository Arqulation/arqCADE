/* Copyright (c) Ville Linde, Barry Rodewald, Carl, Philip Bennett
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's devices/cpu/i386/cycles.h, i386.cpp, i386ops.hxx, i386op16.hxx, i386op32.hxx and i386segs.hxx (BSD-3-Clause): how many clocks each
 * instruction takes, and what a few of them leave in flags that Intel calls undefined. */

#include "cpu386.h"
#include "board.h"
#include "waits.h"

#include <stddef.h>
#include <string.h>

enum { EAX, ECX, EDX, EBX, ESP, EBP, ESI, EDI };
enum { ES, CS, SS, DS, FS, GS, NO_SEGMENT };
enum { ADD, OR, ADC, SBB, AND, SUB, XOR, CMP };
enum { ROL, ROR, RCL, RCR, SHL, SHR, SAL, SAR };
enum { TEST_BIT, SET_BIT, CLEAR_BIT, TURN_BIT };
enum { DIVIDE = 0, BREAK = 3, OVERFLOW = 4, BOUNDS = 5, INVALID = 6 };                 // the interrupts that instructions ask for
enum { CARRY = 0x01, PARITY = 0x04, AUX = 0x10, ZERO = 0x40, SIGN = 0x80, TRACE = 0x100, ENABLED = 0x200, DOWN = 0x400, OVER = 0x800, OTHERS = 0x7000,
	RESUME = 0x10000 };
enum { ACCESSED = 1, INTERRUPT_CLOCKS = 6, WHOLE = 0xFFFF };

static struct Arc386* p;
static struct Arc386Bus* bus;
static int64_t end;
static const uint8_t* code;                      // the page that instructions are read from
static uint32_t codePage;
static uint32_t first;                           // EIP of the instruction
static bool wide, far;                           // operands and addresses of 32 bits
static unsigned instead;                         // the segment that a prefix names
static unsigned repeats;                         // F2 or F3
static struct ArcWait wait_;
static bool onlyMemory;                          // what the board read just now

static struct {
	bool reg;
	uint8_t n, field, segment;
	uint32_t at, offset;
} rm;

static inline void spend(int clocks) {
	p->clock += clocks;
}

static inline void spendRm(int reg, int memory) {
	p->clock += rm.reg ? reg : memory;
}

static inline bool protectedMode(void) {
	return p->cr[0] & 1;
}

static inline void spendMode(int real, int protects) {
	p->clock += protectedMode() ? protects : real;
}

static inline unsigned width(void) {
	return wide ? 4 : 2;
}

// --- Memory ---

static uint32_t otherGet(uint32_t at, unsigned bytes) {
	unsigned const shift = (at & 3) * 8;
	uint32_t const mask = (0xFFFFFFFFu >> (32 - bytes * 8)) << shift;
	onlyMemory = false;
	uint32_t const data = bus->readOther ? (bus->readOther(at & ~3u, mask) & mask) >> shift : 0;
	wait_.busy |= !onlyMemory;
	return data;
}

static uint32_t get(uint32_t linear, unsigned bytes) {
	uint32_t const at = linear & bus->mask;
	unsigned const in = at % ARC386_PAGE;
	const uint8_t* const page = bus->read[at / ARC386_PAGE % ARC386_PAGES];
	if (page && in + bytes <= ARC386_PAGE) {
		const uint8_t* const b = page + in;
		return bytes == 4 ? b[0] | (uint32_t) b[1] << 8 | (uint32_t) b[2] << 16 | (uint32_t) b[3] << 24 : bytes == 2 ? b[0] | (uint32_t) b[1] << 8 : b[0];
	}
	if ((at & 3) + bytes > 4) {
		uint32_t data = 0;
		for (unsigned i = 0; i < bytes; i++) {
			data |= get(linear + i, 1) << 8 * i;
		}
		return data;
	}
	return otherGet(at, bytes);
}

static void put(uint32_t linear, uint32_t data, unsigned bytes) {
	uint32_t const at = linear & bus->mask;
	unsigned const in = at % ARC386_PAGE;
	uint8_t* const page = bus->write[at / ARC386_PAGE % ARC386_PAGES];
	if (page && in + bytes <= ARC386_PAGE) {
		uint8_t* const b = page + in;
		b[0] = (uint8_t) data;
		if (bytes > 1) {
			b[1] = (uint8_t) (data >> 8);
		}
		if (bytes > 2) {
			b[2] = (uint8_t) (data >> 16), b[3] = (uint8_t) (data >> 24);
		}
	} else if ((at & 3) + bytes > 4) {
		for (unsigned i = 0; i < bytes; i++) {
			put(linear + i, data >> 8 * i, 1);
		}
	} else if (bus->writeOther) {
		unsigned const shift = (at & 3) * 8;
		uint32_t const mask = (0xFFFFFFFFu >> (32 - bytes * 8)) << shift;
		bus->writeOther(at & ~3u, data << shift & mask, mask);
	}
	wait_.busy = true;
}

static inline uint8_t fetch(void) {
	uint32_t const at = (p->seg[CS].base + p->eip++) & bus->mask;
	if (at / ARC386_PAGE != codePage) {
		codePage = at / ARC386_PAGE, code = bus->read[codePage % ARC386_PAGES];
	}
	return code ? code[at % ARC386_PAGE] : (uint8_t) otherGet(at, 1);
}

// Several bytes at once where they are all in the page that instructions are read from now
static inline const uint8_t* fetchAll(unsigned bytes) {
	uint32_t const at = (p->seg[CS].base + p->eip) & bus->mask;
	if (__builtin_expect(at / ARC386_PAGE != codePage || !code || at % ARC386_PAGE + bytes > ARC386_PAGE, 0)) {
		return NULL;
	}
	p->eip += bytes;
	return code + at % ARC386_PAGE;
}

static uint16_t fetch16(void) {
	const uint8_t* const b = fetchAll(2);
	if (b) {
		return (uint16_t) (b[0] | b[1] << 8);
	}
	unsigned const low = fetch();
	return (uint16_t) (low | (unsigned) fetch() << 8);
}

static uint32_t fetch32(void) {
	const uint8_t* const b = fetchAll(4);
	if (b) {
		return b[0] | (uint32_t) b[1] << 8 | (uint32_t) b[2] << 16 | (uint32_t) b[3] << 24;
	}
	uint32_t const low = fetch16();
	return low | (uint32_t) fetch16() << 16;
}

static uint32_t fetchData(unsigned bytes) {      // a number in the instruction
	return bytes == 1 ? fetch() : bytes == 2 ? fetch16() : fetch32();
}

// --- Registers ---

static uint32_t regGet(unsigned n, unsigned bytes) {
	return bytes == 4 ? p->r[n] : bytes == 2 ? p->r[n] & 0xFFFF : n < 4 ? p->r[n] & 0xFF : p->r[n - 4] >> 8 & 0xFF;
}

static void regPut(unsigned n, uint32_t data, unsigned bytes) {
	if (bytes == 4) {
		p->r[n] = data;
	} else if (bytes == 2) {
		p->r[n] = (p->r[n] & 0xFFFF0000) | (data & 0xFFFF);
	} else if (n < 4) {
		p->r[n] = (p->r[n] & 0xFFFFFF00) | (data & 0xFF);
	} else {
		p->r[n - 4] = (p->r[n - 4] & 0xFFFF00FF) | (data & 0xFF) << 8;
	}
}

static uint32_t addressOf(unsigned mode, unsigned n, unsigned* segment) {
	uint32_t at;
	*segment = DS;
	if (!far) {
		static const uint8_t bases[8] = { EBX, EBX, EBP, EBP, ESI, EDI, EBP, EBX };
		if (mode == 0 && n == 6) {
			return fetch16();
		}
		at = p->r[bases[n]] + (n < 4 ? p->r[n & 1 ? EDI : ESI] : 0);
		*segment = n == 2 || n == 3 || n == 6 ? SS : DS;
		at += mode == 1 ? (uint32_t) (int8_t) fetch() : mode == 2 ? fetch16() : 0;
		return at & 0xFFFF;
	}
	if (n == 4) {
		unsigned const sib = fetch(), index = sib >> 3 & 7, base = sib & 7;
		if (base == EBP && mode == 0) {
			at = fetch32();
		} else {
			at = p->r[base], *segment = base == ESP || base == EBP ? SS : DS;
		}
		at += index == ESP ? 0 : p->r[index] << (sib >> 6);
	} else if (n == EBP && mode == 0) {
		return fetch32();
	} else {
		at = p->r[n], *segment = n == EBP ? SS : DS;
	}
	return at + (mode == 1 ? (uint32_t) (int8_t) fetch() : mode == 2 ? fetch32() : 0);
}

static void modrm(void) {
	unsigned const m = fetch();
	rm.field = m >> 3 & 7, rm.n = m & 7, rm.reg = m >= 0xC0;
	if (!rm.reg) {
		unsigned segment;
		rm.offset = addressOf(m >> 6, m & 7, &segment);
		rm.segment = (uint8_t) (instead == NO_SEGMENT ? segment : instead);
		rm.at = p->seg[rm.segment].base + rm.offset;
	}
}

static uint32_t rmGet(unsigned bytes) {
	return rm.reg ? regGet(rm.n, bytes) : get(rm.at, bytes);
}

static void rmPut(uint32_t data, unsigned bytes) {
	if (rm.reg) {
		regPut(rm.n, data, bytes);
	} else {
		put(rm.at, data, bytes);
	}
}

// --- Segments, and the ways to another place ---

static uint32_t descriptorAt(uint16_t selector) {
	return (selector & 4 ? p->local.base : p->globalBase) + (selector & ~7u);
}

static struct Arc386Segment described(uint16_t selector) {
	uint32_t const at = descriptorAt(selector), low = get(at, 4), high = get(at + 4, 4);
	uint32_t const limit = (low & 0xFFFF) | (high & 0xF0000);
	return (struct Arc386Segment) { .base = low >> 16 | (high & 0xFF) << 16 | (high & 0xFF000000), .limit = high & 0x800000 ? limit << 12 | 0xFFF : limit,
		.selector = selector, .rights = (uint8_t) (high >> 8), .large = high >> 22 & 1 };
}

static void segmentPut(unsigned n, uint16_t selector) {
	struct Arc386Segment* const s = &p->seg[n];
	if (!protectedMode()) {
		*s = (struct Arc386Segment) { .base = (uint32_t) selector << 4, .limit = 0xFFFF, .selector = selector, .rights = n == CS ? 0xFB : 0xF3 };
	} else if (selector & ~3) {
		*s = described(selector);
		if (!(s->rights & ACCESSED)) {
			s->rights |= ACCESSED;
			put(descriptorAt(selector) + 5, s->rights, 1);
		}
	} else {
		*s = (struct Arc386Segment) { .selector = selector };
	}
}

static inline void jump(uint32_t eip) {
	p->eip = wide ? eip : eip & 0xFFFF;
}

static uint32_t stackAt(uint32_t offset) {
	return p->seg[SS].base + (p->seg[SS].large ? offset : offset & 0xFFFF);
}

static void stackMove(uint32_t to) {
	regPut(ESP, to, p->seg[SS].large ? 4 : 2);
}

static void push(uint32_t data, unsigned bytes) {
	uint32_t const to = p->r[ESP] - bytes;
	put(stackAt(to), data, bytes);
	stackMove(to);
}

static void pushSegment(uint16_t selector, unsigned bytes) {  // (of a word of four bytes the upper two stay as they were)
	uint32_t const to = p->r[ESP] - bytes;
	put(stackAt(to), selector, 2);
	stackMove(to);
}

static uint32_t pop(unsigned bytes) {
	uint32_t const data = get(stackAt(p->r[ESP]), bytes);
	stackMove(p->r[ESP] + bytes);
	return data;
}

// --- Flags ---

static inline bool parityEven(void) {
	unsigned const x = (p->parity ^ p->parity >> 4) & 15;
	return !(0x6996 >> x & 1);
}

static uint32_t flagsGet(void) {
	return 2 | p->carry | (parityEven() ? PARITY : 0) | (p->aux & AUX) | (p->zero ? 0 : ZERO) | (p->sign >> 31 ? SIGN : 0) | (p->trace ? TRACE : 0)
		| (p->enabled ? ENABLED : 0) | (p->down ? DOWN : 0) | (p->over ? OVER : 0) | p->others;
}

static void arithmeticPut(uint32_t f) {          // the five that SAHF knows
	p->carry = f & CARRY, p->parity = f & PARITY ? 0 : 1, p->aux = f & AUX, p->zero = f & ZERO ? 0 : 1, p->sign = f & SIGN ? 0x80000000 : 0;
}

static void flagsPut(uint32_t f, unsigned bytes) {
	(void) bytes;
	arithmeticPut(f);
	p->trace = f & TRACE ? 1 : 0, p->enabled = f & ENABLED ? 1 : 0, p->down = f & DOWN ? 1 : 0, p->over = f & OVER ? 1 : 0;
	p->others = f & OTHERS;
}

static bool holds(unsigned condition) {
	bool now = false;
	switch (condition >> 1 & 7) {
	case 0: now = p->over; break;
	case 1: now = p->carry; break;
	case 2: now = !p->zero; break;
	case 3: now = p->carry || !p->zero; break;
	case 4: now = p->sign >> 31; break;
	case 5: now = parityEven(); break;
	case 6: now = p->sign >> 31 != p->over; break;
	case 7: now = p->sign >> 31 != p->over || !p->zero; break;
	default: break;
	}
	return now != (condition & 1);
}

static void interrupt(unsigned n, uint32_t back, bool fault) {
	uint32_t const f = flagsGet();
	if (!protectedMode()) {
		push(f, 2), push(p->seg[CS].selector, 2), push(back, 2);
		uint32_t const to = get(p->vectorsBase + n * 4, 4);
		segmentPut(CS, (uint16_t) (to >> 16));
		p->eip = to & 0xFFFF, p->enabled = 0;
	} else {
		uint32_t const low = get(p->vectorsBase + n * 8, 4), high = get(p->vectorsBase + n * 8 + 4, 4);
		unsigned const kind = high >> 8 & 15, bytes = kind & 8 ? 4 : 2;
		push(f | (fault || arcMameLike ? RESUME : 0), bytes), pushSegment(p->seg[CS].selector, bytes), push(back, bytes);
		segmentPut(CS, (uint16_t) (low >> 16));
		p->eip = (low & 0xFFFF) | (kind & 8 ? high & 0xFFFF0000 : 0);
		p->enabled &= kind & 1;                  // (a trap's gate leaves it)
		p->others &= 0x3000;
	}
	p->trace = 0, p->halted = 0;
}

static void refuse(unsigned n) {                 // the instruction, as if it hadn't begun
	spend(4);
	interrupt(n, first, true);
}

// --- Arithmetic. Operands are moved to the top of 32 bits, where the carry and the sign of any size are in the same place ---

static uint32_t resultOf(uint32_t top, unsigned shift) {
	uint32_t const r = top >> shift;
	p->zero = p->sign = top, p->parity = r;
	return r;
}

static uint32_t sum(uint32_t a, uint32_t b, uint32_t carry, unsigned bytes) {
	unsigned const shift = 32 - 8 * bytes;
	a <<= shift, b <<= shift;
	uint64_t const made = (uint64_t) a + b + ((uint64_t) carry << shift);
	uint32_t const r = (uint32_t) made;
	p->carry = made >> 32 & 1, p->over = ((a ^ r) & (b ^ r)) >> 31, p->aux = (a ^ b ^ r) >> shift;
	return resultOf(r, shift);
}

static uint32_t difference(uint32_t a, uint32_t b, uint32_t borrow, unsigned bytes) {
	unsigned const shift = 32 - 8 * bytes;
	a <<= shift, b <<= shift;
	uint64_t const made = (uint64_t) a - b - ((uint64_t) borrow << shift);
	uint32_t const r = (uint32_t) made;
	p->carry = made >> 32 & 1, p->over = ((a ^ b) & (a ^ r)) >> 31, p->aux = (a ^ b ^ r) >> shift;
	return resultOf(r, shift);
}

static uint32_t logic(uint32_t r, unsigned bytes) {
	unsigned const shift = 32 - 8 * bytes;
	p->carry = p->over = 0;
	return resultOf(r << shift, shift);
}

static inline uint32_t arithmetic(unsigned how, uint32_t a, uint32_t b, unsigned bytes) {
	switch (how) {
	case ADD: return sum(a, b, 0, bytes);
	case OR: return logic(a | b, bytes);
	case ADC: return sum(a, b, p->carry, bytes);
	case SBB: return difference(a, b, p->carry, bytes);
	case AND: return logic(a & b, bytes);
	case XOR: return logic(a ^ b, bytes);
	default: return difference(a, b, 0, bytes);
	}
}

static uint32_t stepped(uint32_t a, bool less, unsigned bytes) {  // INC and DEC, which leave the carry
	uint32_t const carry = p->carry, r = less ? difference(a, 1, 0, bytes) : sum(a, 1, 0, bytes);
	p->carry = carry;
	return r;
}

static uint32_t shifted(unsigned how, uint32_t a, unsigned count, unsigned bytes) {
	unsigned const bits = 8 * bytes;
	uint64_t const all = (UINT64_C(1) << bits) - 1, ring = all << 1 | 1;
	uint64_t x = a;
	count &= 31;
	if (!count) {
		return a;
	}
	switch (how) {
	case ROL:
		count %= bits;
		x = (x << count | x >> (bits - count)) & all;
		p->carry = x & 1, p->over = (x >> (bits - 1) ^ x) & 1;
		return (uint32_t) x;
	case ROR:
		count %= bits;
		x = (x >> count | x << (bits - count)) & all;
		p->carry = x >> (bits - 1) & 1, p->over = (x >> (bits - 1) ^ x >> (bits - 2)) & 1;
		return (uint32_t) x;
	case RCL:                                    // through the carry: a ring of one bit more
		count %= bits + 1;
		x |= (uint64_t) p->carry << bits;
		x = (x << count | x >> (bits + 1 - count)) & ring;
		p->carry = x >> bits & 1, p->over = (x >> bits ^ x >> (bits - 1)) & 1;
		return (uint32_t) (x & all);
	case RCR:
		count %= bits + 1;
		x |= (uint64_t) p->carry << bits;
		x = (x >> count | x << (bits + 1 - count)) & ring;
		p->carry = x >> bits & 1, p->over = (x >> (bits - 1) ^ x >> (bits - 2)) & 1;
		return (uint32_t) (x & all);
	case SHR:
		p->carry = x >> (count - 1) & 1, p->over = count == 1 ? a >> (bits - 1) & 1 : p->over;
		x >>= count;
		break;
	case SAR: {
		int64_t const s = (int64_t) (x << (64 - bits)) >> (64 - bits);
		p->carry = (uint32_t) (s >> (count - 1)) & 1, p->over = count == 1 ? 0 : p->over;
		x = (uint64_t) (s >> count) & all;
		break;
	}
	default:
		x <<= count;
		p->carry = x >> bits & 1, p->over = count == 1 ? (x >> bits ^ x >> (bits - 1)) & 1 : p->over;
		x &= all;
		break;
	}
	return resultOf((uint32_t) x << (32 - bits), 32 - bits);
}

static uint32_t shiftedDouble(bool right, uint32_t a, uint32_t more, unsigned count, unsigned bytes) {
	unsigned const bits = 8 * bytes;
	uint64_t const all = (UINT64_C(1) << bits) - 1;
	count &= 31;
	if (!count) {
		return a;
	}
	uint64_t x = right ? (uint64_t) more << bits | a : (uint64_t) a << bits | more;
	if (right) {
		p->carry = x >> (count - 1) & 1;
		x = (count > bits ? x >> count | (uint64_t) a << (2 * bits - count) : x >> count) & all;
	} else {
		x = count > bits ? x << count | (uint64_t) more << (count - bits) : x << count;
		p->carry = count > bits ? more >> (2 * bits - count) & 1 : a >> (bits - count) & 1;
		x = x >> bits & all;
	}
	uint32_t const r = (uint32_t) x;
	p->over = (r >> (bits - 1) ^ a >> (bits - 1)) & 1;
	return resultOf(r << (32 - bits), 32 - bits);
}

static int32_t signedOf(uint32_t x, unsigned bytes) {
	return bytes == 4 ? (int32_t) x : bytes == 2 ? (int16_t) x : (int8_t) x;
}

static uint32_t multiplied(uint32_t a, uint32_t b, unsigned bytes) {  // signed, as long as its operands
	int64_t const made = (int64_t) signedOf(a, bytes) * signedOf(b, bytes);
	p->carry = p->over = made != signedOf((uint32_t) made, bytes);
	return (uint32_t) made;
}

static void multiply(bool isSigned, uint32_t b, unsigned bytes) {     // the accumulator, into twice its length
	uint32_t const a = regGet(EAX, bytes);
	uint64_t const made = isSigned ? (uint64_t) ((int64_t) signedOf(a, bytes) * signedOf(b, bytes)) : (uint64_t) a * b;
	uint32_t const low = (uint32_t) made, high = (uint32_t) (made >> 8 * bytes);
	if (bytes == 1) {
		regPut(EAX, low, 2);
	} else {
		regPut(EAX, low, bytes), regPut(EDX, high, bytes);
	}
	p->carry = p->over = isSigned ? (int64_t) made != signedOf(low, bytes) : (high & (0xFFFFFFFFu >> (32 - 8 * bytes))) != 0;
}

static bool divide(bool isSigned, uint32_t b, unsigned bytes) {
	uint64_t const a = bytes == 1 ? regGet(EAX, 2) : (uint64_t) regGet(EDX, bytes) << 8 * bytes | regGet(EAX, bytes);
	uint64_t made, rest;
	if (!b) {
		return false;
	}
	if (isSigned) {
		int64_t const x = (int64_t) (a << (64 - 16 * bytes)) >> (64 - 16 * bytes), y = signedOf(b, bytes);
		if (x == INT64_MIN && y == -1) {
			return false;
		}
		int64_t const q = x / y;
		if (q != signedOf((uint32_t) q, bytes)) {
			return false;
		}
		made = (uint64_t) q, rest = (uint64_t) (x % y);
	} else {
		made = a / b, rest = a % b;
		if (made >> 8 * bytes) {
			return false;
		}
	}
	if (bytes == 1) {
		regPut(EAX, (uint32_t) (made & 0xFF) | (uint32_t) (rest & 0xFF) << 8, 2);
	} else {
		regPut(EAX, (uint32_t) made, bytes), regPut(EDX, (uint32_t) rest, bytes);
	}
	return true;
}

static void decimalAdjust(bool less) {           // DAA and DAS
	unsigned const al = regGet(EAX, 1);
	bool const low = (al & 15) > 9 || p->aux & AUX, high = al > 0x99 || p->carry;
	unsigned const by = (low ? 6 : 0) + (high ? 0x60 : 0);
	bool const borrow = less && low && al < 6;
	uint32_t const r = (less ? al - by : al + by) & 0xFF;
	regPut(EAX, r, 1);
	resultOf(r << 24, 24);
	p->aux = low ? AUX : 0, p->carry = high || borrow;
	spend(4);
}

static void asciiAdjust(int by) {                // AAA and AAS
	bool const wraps = (p->r[EAX] & 15) > 9 || p->aux & AUX;
	if (wraps) {
		regPut(EAX, p->r[EAX] + (uint32_t) (6 * by), 2), regPut(ESP, regGet(ESP, 1) + (uint32_t) by, 1);  // (byte register 4 is AH)
	}
	p->aux = wraps ? AUX : 0, p->carry = wraps;
	regPut(EAX, p->r[EAX] & 15, 1);
	spend(4);
}

// --- Strings ---

static uint32_t pointer(unsigned n) {
	return far ? p->r[n] : p->r[n] & 0xFFFF;
}

static void pointerMove(unsigned n, unsigned bytes) {
	regPut(n, p->down ? p->r[n] - bytes : p->r[n] + bytes, far ? 4 : 2);
}

static uint32_t portGet(uint16_t port, unsigned bytes) {
	uint32_t const data = bus->in ? bus->in(port, bytes) : 0xFFFFFFFF;
	wait_.busy = true;
	return data;
}

static void portPut(uint16_t port, uint32_t data, unsigned bytes) {
	if (bus->out) {
		bus->out(port, data, bytes);
	}
	wait_.busy = true;
}

static void string(unsigned op) {
	unsigned const bytes = op & 1 ? width() : 1;
	uint32_t const from = p->seg[instead == NO_SEGMENT ? DS : instead].base + pointer(ESI), to = p->seg[ES].base + pointer(EDI);
	switch (op & 0xFE) {
	case 0x6C:
		put(to, portGet((uint16_t) p->r[EDX], bytes), bytes);
		pointerMove(EDI, bytes);
		spendMode(15, 29);
		break;
	case 0x6E:
		portPut((uint16_t) p->r[EDX], get(from, bytes), bytes);
		pointerMove(ESI, bytes);
		spendMode(14, 28);
		break;
	case 0xA4:
		put(to, get(from, bytes), bytes);
		pointerMove(ESI, bytes), pointerMove(EDI, bytes);
		spend(8);
		break;
	case 0xA6: {
		uint32_t const a = get(from, bytes);
		difference(a, get(to, bytes), 0, bytes);
		pointerMove(ESI, bytes), pointerMove(EDI, bytes);
		spend(10);
		break;
	}
	case 0xAA:
		put(to, p->r[EAX], bytes);
		pointerMove(EDI, bytes);
		spend(5);
		break;
	case 0xAC:
		regPut(EAX, get(from, bytes), bytes);
		pointerMove(ESI, bytes);
		spend(5);
		break;
	default:
		difference(regGet(EAX, bytes), get(to, bytes), 0, bytes);
		pointerMove(EDI, bytes);
		spend(8);
		break;
	}
}

static bool isString(unsigned op) {
	return (op >= 0x6C && op < 0x70) || (op >= 0xA4 && op < 0xA8) || (op >= 0xAA && op < 0xB0);
}

// (An interrupt may come between two rounds: the instruction is then begun again)
static void repeated(unsigned op) {
	unsigned const kind = op & 0xFE;
	bool const compares = kind == 0xA6 || kind == 0xAE;
	int const start = kind == 0x6C || kind == 0x6E || kind == 0xA4 ? 8 : 5;
	int const more = kind == 0x6C || kind == 0x6E || kind == 0xA4 ? -4 : kind == 0xA6 ? -1 : kind == 0xAC ? 1 : 0;
	if (!pointer(ECX)) {
		spend(arcMameLike ? 0 : start);
		return;
	}
	spend(start);
	for (;;) {
		string(op);
		spend(more);
		regPut(ECX, p->r[ECX] - 1, far ? 4 : 2);
		if (!pointer(ECX) || (compares && !p->zero != (repeats == 0xF3))) {
			return;
		}
		if (p->clock >= end) {
			p->eip = first;
			spend(-start);
			return;
		}
	}
}

// --- Groups of instructions ---

static void arithmeticForm(unsigned op) {        // 00 to 3F
	unsigned const how = op >> 3, bytes = op & 1 ? width() : 1;
	switch (op & 7) {
	case 0: case 1: {
		modrm();
		uint32_t const a = rmGet(bytes), r = arithmetic(how, a, regGet(rm.field, bytes), bytes);
		if (how != CMP) {
			rmPut(r, bytes);
		}
		spendRm(2, how == CMP ? 5 : 7);
		break;
	}
	case 2: case 3: {
		modrm();
		uint32_t const b = rmGet(bytes), r = arithmetic(how, regGet(rm.field, bytes), b, bytes);
		if (how != CMP) {
			regPut(rm.field, r, bytes);
		}
		spendRm(2, 6);
		break;
	}
	default: {
		uint32_t const b = fetchData(bytes), r = arithmetic(how, regGet(EAX, bytes), b, bytes);
		if (how != CMP) {
			regPut(EAX, r, bytes);
		}
		spend(2);
		break;
	}
	}
}

static void arithmeticNumber(unsigned op) {      // 80 to 83
	unsigned const bytes = op & 1 ? width() : 1;
	modrm();
	uint32_t const b = op == 0x83 ? (uint32_t) (int8_t) fetch() : fetchData(bytes), a = rmGet(bytes);
	uint32_t const r = arithmetic(rm.field, a, bytes == 4 ? b : b & (0xFFFFFFFFu >> (32 - 8 * bytes)), bytes);
	if (rm.field != CMP) {
		rmPut(r, bytes);
	}
	spendRm(2, rm.field == CMP ? 5 : 7);
}

static void shiftForm(unsigned op) {             // C0, C1, D0 to D3
	unsigned const bytes = op & 1 ? width() : 1;
	modrm();
	unsigned const count = op < 0xD0 ? fetch() : op < 0xD2 ? 1 : p->r[ECX] & 0xFF;
	uint32_t const a = rmGet(bytes);             // (memory is read, whatever the count)
	rmPut(count & 31 ? shifted(rm.field, a, count, bytes) : a, bytes);
	spendRm(count & 31 && (rm.field == RCL || rm.field == RCR) ? 9 : 3, count & 31 && (rm.field == RCL || rm.field == RCR) ? 10 : 7);
}

static void unary(unsigned op) {                 // F6 and F7
	static const uint8_t clocks[3][4] = { { 17, 17, 14, 19 }, { 25, 25, 22, 27 }, { 41, 41, 38, 43 } };
	unsigned const bytes = op & 1 ? width() : 1;
	modrm();
	uint32_t const a = rmGet(bytes);
	switch (rm.field) {
	case 0: case 1: logic(a & fetchData(bytes), bytes), spendRm(2, 5); break;
	case 2: rmPut(~a, bytes), spendRm(2, 6); break;
	case 3: rmPut(difference(0, a, 0, bytes), bytes), spendRm(2, 6); break;
	default: {
		unsigned const which = rm.field & 3, clock = clocks[bytes >> 1][which];
		if (which < 2) {
			multiply(which & 1, a, bytes);
		} else if (!divide(which & 1, a, bytes)) {
			refuse(DIVIDE);
			return;
		}
		spendRm((int) clock, (int) clock + 3);
		break;
	}
	}
}

static void farGo(uint16_t selector, uint32_t eip) {
	segmentPut(CS, selector);
	jump(eip);
}

static void indirect(unsigned op) {              // FE and FF
	unsigned const bytes = op & 1 ? width() : 1;
	modrm();
	if (rm.field < 2) {
		rmPut(stepped(rmGet(bytes), rm.field, bytes), bytes);
		spendRm(2, 6);
		return;
	}
	if (!(op & 1) || rm.field == 7 || (rm.reg && rm.field & 1)) {
		refuse(INVALID);
		return;
	}
	uint32_t const to = rmGet(bytes);
	switch (rm.field) {
	case 2: push(p->eip, bytes), jump(to), spendRm(7, 10); break;
	case 3: {
		uint16_t const selector = (uint16_t) get(rm.at + bytes, 2);
		pushSegment(p->seg[CS].selector, bytes), push(p->eip, bytes);
		farGo(selector, to);
		spendMode(22, 38);
		break;
	}
	case 4: jump(to), spendRm(7, 10); break;
	case 5: farGo((uint16_t) get(rm.at + bytes, 2), to), spendMode(17, 31); break;
	default: push(to, bytes), spend(5); break;
	}
}

static void farLoad(unsigned segment) {          // LES and its like
	modrm();
	if (rm.reg) {
		refuse(INVALID);
		return;
	}
	uint32_t const to = get(rm.at, width());
	segmentPut(segment, (uint16_t) get(rm.at + width(), 2));
	regPut(rm.field, to, width());
	spendMode(7, 22);
}

static void bitForm(unsigned how, bool number) {  // number: which bit is in the instruction
	static const uint8_t clocks[2][2][2] = { { { 3, 12 }, { 6, 13 } }, { { 3, 6 }, { 6, 8 } } };
	unsigned const bytes = width(), bits = 8 * bytes;
	if (!number) {
		modrm();
	}
	uint32_t const bit = number ? fetch() : regGet(rm.field, bytes);
	if (!rm.reg && !number) {                    // (the bit may be anywhere before or behind)
		uint32_t const offset = rm.offset + (uint32_t) (signedOf(bit, bytes) >> (wide ? 5 : 4)) * bytes;
		rm.at = p->seg[rm.segment].base + (far ? offset : offset & 0xFFFF);
	}
	uint32_t const a = rmGet(bytes), one = 1u << bit % bits;
	p->carry = a & one ? 1 : 0;
	if (how != TEST_BIT) {
		rmPut(how == SET_BIT ? a | one : how == CLEAR_BIT ? a & ~one : a ^ one, bytes);
	}
	spend(clocks[number][how != TEST_BIT][!rm.reg]);
}

static void bitFind(bool last) {                 // BSF and BSR
	unsigned const bytes = width();
	modrm();
	uint32_t const a = rmGet(bytes);
	p->zero = a;
	if (a) {
		unsigned n = last ? 8 * bytes - 1 : 0, passed = 0;
		while (!(a >> n & 1)) {
			n = last ? n - 1 : n + 1, passed++;
		}
		regPut(rm.field, n, bytes);
		spend((int) (3 * passed));
	}
	spend(last ? 9 : 11);
}

static void systemTables(void) {                 // 0F 01
	modrm();
	unsigned const field = rm.field;
	if (field < 4 && !rm.reg) {
		uint32_t* const base = field & 1 ? &p->vectorsBase : &p->globalBase;
		uint16_t* const limit = field & 1 ? &p->vectorsLimit : &p->globalLimit;
		if (field < 2) {
			put(rm.at, *limit, 2), put(rm.at + 2, *base, 4);
		} else {
			*limit = (uint16_t) get(rm.at, 2), *base = get(rm.at + 2, 4) & (wide ? 0xFFFFFFFF : 0xFFFFFF);
		}
		spend(field < 2 ? 9 : 11);
	} else if (field == 4) {
		rmPut(p->cr[0], rm.reg ? width() : 2);
		spend(2);
	} else if (field == 6) {
		p->cr[0] = (p->cr[0] & ~14u) | (rmGet(2) & 15);  // (it can turn protected mode on and not off)
		spendRm(11, 14);
	} else {
		refuse(INVALID);
	}
}

static void systemSegments(void) {               // 0F 00
	modrm();
	if (!protectedMode() || rm.field > 5) {
		refuse(INVALID);
		return;
	}
	struct Arc386Segment* const which = rm.field & 1 ? &p->task : &p->local;
	switch (rm.field) {
	case 0: case 1: rmPut(which->selector, rm.reg ? width() : 2), spend(2); break;
	case 2: case 3: {
		uint16_t const selector = (uint16_t) rmGet(2);
		*which = selector & ~3 ? described(selector) : (struct Arc386Segment) { .selector = selector };
		spendRm(rm.field == 2 ? 20 : 23, rm.field == 2 ? 24 : 27);
		break;
	}
	default: {                                   // VERR and VERW: whether a segment could be read or written
		uint16_t const selector = (uint16_t) rmGet(2);
		unsigned const rights = selector & ~3 ? described(selector).rights : 0;
		bool const code = rights & 8, yes = rights & 0x10 && (rm.field == 4 ? !code || rights & 2 : !code && rights & 2);
		p->zero = !yes;
		spendRm(rm.field == 4 ? 10 : 15, rm.field == 4 ? 11 : 16);
		break;
	}
	}
}

static void systemLook(bool limit) {             // LAR and LSL
	modrm();
	uint16_t const selector = (uint16_t) rmGet(2);
	p->zero = !(selector & ~3);
	if (!p->zero) {
		regPut(rm.field, limit ? described(selector).limit : get(descriptorAt(selector) + 4, 4) & (wide ? 0xF0FF00 : 0xFF00), width());
	}
	spendRm(limit ? 21 : 15, limit ? 22 : 16);
}

static void controlMove(unsigned op) {           // 0F 20 to 26: control, debug and test registers
	unsigned const m = fetch(), n = m >> 3 & 7, reg = m & 7, kind = op >> 2 & 1 ? 2 : op & 1;
	uint32_t* const which = kind == 2 ? &p->tr[n] : kind ? &p->dr[n] : &p->cr[n & 3];
	if (op & 2) {
		*which = p->r[reg];
		spend(kind == 2 ? 12 : kind ? n < 4 ? 22 : 14 : n == 0 ? 11 : n == 2 ? 4 : 5);
		codePage = UINT32_MAX;
	} else {
		p->r[reg] = *which;
		spend(kind == 2 ? 12 : kind ? n < 4 ? 22 : 16 : 6);
	}
}

static void extended(void) {                     // 0F
	unsigned const op = fetch(), bytes = width();
	if (op >= 0x80 && op < 0x90) {
		uint32_t const by = wide ? fetch32() : (uint32_t) (int16_t) fetch16();
		bool const goes = holds(op);
		if (goes) {
			jump(p->eip + by);
		}
		spend(goes ? 7 : 3);
		return;
	}
	if (op >= 0x90 && op < 0xA0) {
		modrm();
		rmPut(holds(op), 1);
		spendRm(4, 5);
		return;
	}
	switch (op) {
	case 0x00: systemSegments(); break;
	case 0x01: systemTables(); break;
	case 0x02: case 0x03: systemLook(op & 1); break;
	case 0x06: p->cr[0] &= ~8u, spend(6); break;
	case 0x20: case 0x21: case 0x22: case 0x23: case 0x24: case 0x26: controlMove(op); break;
	case 0xA0: case 0xA8: pushSegment(p->seg[op == 0xA0 ? FS : GS].selector, bytes), spend(2); break;
	case 0xA1: case 0xA9: segmentPut(op == 0xA1 ? FS : GS, (uint16_t) pop(bytes)), spendMode(7, 21); break;
	case 0xA3: bitForm(TEST_BIT, false); break;
	case 0xAB: bitForm(SET_BIT, false); break;
	case 0xB3: bitForm(CLEAR_BIT, false); break;
	case 0xBB: bitForm(TURN_BIT, false); break;
	case 0xBA:
		modrm();
		if (rm.field < 4) {
			refuse(INVALID);
		} else {
			bitForm(rm.field & 3, true);
		}
		break;
	case 0xA4: case 0xA5: case 0xAC: case 0xAD: {
		modrm();
		unsigned const count = op & 1 ? p->r[ECX] & 0xFF : fetch();
		rmPut(shiftedDouble(op & 8, rmGet(bytes), regGet(rm.field, bytes), count, bytes), bytes);
		spendRm(3, 7);
		break;
	}
	case 0xAF: {
		modrm();
		uint32_t const b = rmGet(bytes);
		regPut(rm.field, multiplied(regGet(rm.field, bytes), b, bytes), bytes);
		spendRm(wide ? 41 : 25, wide ? 41 : 28);
		break;
	}
	case 0xB2: farLoad(SS); break;
	case 0xB4: farLoad(FS); break;
	case 0xB5: farLoad(GS); break;
	case 0xB6: case 0xB7: modrm(), regPut(rm.field, rmGet(op & 1 ? 2 : 1), bytes), spendRm(3, 6); break;
	case 0xBE: case 0xBF: modrm(), regPut(rm.field, (uint32_t) signedOf(rmGet(op & 1 ? 2 : 1), op & 1 ? 2 : 1), bytes), spendRm(3, 6); break;
	case 0xBC: case 0xBD: bitFind(op & 1); break;
	default: refuse(INVALID); break;
	}
}

static void enter(void) {
	unsigned const bytes = width(), room = fetch16(), levels = fetch() & 31;
	push(p->r[EBP], bytes);
	uint32_t const frame = p->r[ESP];
	for (unsigned i = 1; i < levels; i++) {
		regPut(EBP, p->r[EBP] - bytes, p->seg[SS].large ? 4 : 2);
		push(get(stackAt(p->r[EBP]), bytes), bytes);
	}
	if (levels) {
		push(frame, bytes);
	}
	regPut(EBP, frame, bytes);
	stackMove(p->r[ESP] - room);
	spend(10);
}

static void all(bool out) {                      // PUSHA and POPA
	unsigned const bytes = width();
	uint32_t const sp = p->r[ESP];
	for (unsigned i = 0; i < 8; i++) {
		if (out) {
			push(i == ESP ? sp : p->r[i], bytes);
		} else {
			uint32_t const data = pop(bytes);
			if (7 - i != ESP) {
				regPut(7 - i, data, bytes);
			}
		}
	}
	spend(out ? 18 : 24);
}

static void bound(void) {
	unsigned const bytes = width();
	modrm();
	if (rm.reg) {
		refuse(INVALID);
		return;
	}
	int32_t const at = signedOf(regGet(rm.field, bytes), bytes);
	if (at < signedOf(get(rm.at, bytes), bytes) || at > signedOf(get(rm.at + bytes, bytes), bytes)) {
		spend(44);
		interrupt(BOUNDS, first, true);
	} else {
		spend(10);
	}
}

static void loopForm(unsigned op) {              // E0 to E3
	int8_t const by = (int8_t) fetch();
	bool goes;
	if (op == 0xE3) {
		goes = !pointer(ECX);
		spend(goes ? 9 : 5);
	} else {
		regPut(ECX, p->r[ECX] - 1, far ? 4 : 2);
		goes = pointer(ECX) && (op == 0xE2 || !p->zero == (op == 0xE1));
		spend(11);
	}
	if (goes) {
		jump(p->eip + (uint32_t) by);
	}
}

static void portForm(unsigned op) {              // E4 to E7, EC to EF
	unsigned const bytes = op & 1 ? width() : 1;
	bool const number = !(op & 8);
	uint16_t const port = number ? fetch() : (uint16_t) p->r[EDX];
	if (op & 2) {
		portPut(port, regGet(EAX, bytes), bytes);
		spendMode(number ? 11 : 10, number ? 25 : 24);
	} else {
		regPut(EAX, portGet(port, bytes), bytes);
		spendMode(number ? 13 : 12, number ? 27 : 26);
	}
}

static void ignoreNext(void) {                   // no interrupt behind the next instruction either
	p->later |= p->enabled, p->enabled = 0;
}

static void instruction(void) {
	first = p->eip, wide = far = p->seg[CS].large, instead = NO_SEGMENT, repeats = 0;
	unsigned op, bytes;
again:
	op = fetch(), bytes = op & 1 ? width() : 1;
	if (op < 0x40 && (op & 7) < 6) {
		arithmeticForm(op);
		return;
	}
	if (repeats && isString(op)) {
		repeated(op);
		return;
	}
	switch (op) {
	case 0x26: case 0x2E: case 0x36: case 0x3E: instead = op >> 3 & 3; goto again;
	case 0x64: case 0x65: instead = op == 0x64 ? FS : GS; goto again;
	case 0x66: wide = !p->seg[CS].large; goto again;
	case 0x67: far = !p->seg[CS].large; goto again;
	case 0xF0: goto again;
	case 0xF2: case 0xF3: repeats = op; goto again;

	case 0x06: case 0x0E: case 0x16: case 0x1E: pushSegment(p->seg[op >> 3].selector, width()), spend(2); break;
	case 0x07: case 0x17: case 0x1F:
		segmentPut(op >> 3, (uint16_t) pop(width()));
		spendMode(7, 21);
		if (op == 0x17) {
			ignoreNext();
		}
		break;
	case 0x0F: extended(); break;
	case 0x27: case 0x2F: decimalAdjust(op == 0x2F); break;
	case 0x37: case 0x3F: asciiAdjust(op == 0x37 ? 1 : -1); break;

	case 0x40: case 0x41: case 0x42: case 0x43: case 0x44: case 0x45: case 0x46: case 0x47:
	case 0x48: case 0x49: case 0x4A: case 0x4B: case 0x4C: case 0x4D: case 0x4E: case 0x4F:
		regPut(op & 7, stepped(regGet(op & 7, width()), op & 8, width()), width());
		spend(2);
		break;
	case 0x50: case 0x51: case 0x52: case 0x53: case 0x54: case 0x55: case 0x56: case 0x57: push(p->r[op & 7], width()), spend(2); break;
	case 0x58: case 0x59: case 0x5A: case 0x5B: case 0x5C: case 0x5D: case 0x5E: case 0x5F: regPut(op & 7, pop(width()), width()), spend(4); break;
	case 0x60: case 0x61: all(op == 0x60); break;
	case 0x62: bound(); break;
	case 0x63: {
		modrm();
		unsigned const a = rmGet(2), b = regGet(rm.field, 2);
		p->zero = (a & 3) >= (b & 3);
		if (!p->zero) {
			rmPut((a & ~3u) | (b & 3), 2);
		}
		spendRm(20, 21);
		break;
	}
	case 0x68: push(fetchData(width()), width()), spend(2); break;
	case 0x6A: push((uint32_t) (int8_t) fetch(), width()), spend(2); break;
	case 0x69: case 0x6B: {
		modrm();
		uint32_t const a = rmGet(width()), b = op == 0x6B ? (uint32_t) (int8_t) fetch() : fetchData(width());
		regPut(rm.field, multiplied(a, b, width()), width());
		spendRm(wide ? 42 : 26, wide ? 43 : 27);
		break;
	}
	case 0x6C: case 0x6D: case 0x6E: case 0x6F: case 0xA4: case 0xA5: case 0xA6: case 0xA7: case 0xAA: case 0xAB: case 0xAC: case 0xAD: case 0xAE:
	case 0xAF: string(op); break;

	case 0x70: case 0x71: case 0x72: case 0x73: case 0x74: case 0x75: case 0x76: case 0x77:
	case 0x78: case 0x79: case 0x7A: case 0x7B: case 0x7C: case 0x7D: case 0x7E: case 0x7F: {
		int8_t const by = (int8_t) fetch();
		if (holds(op)) {
			jump(p->eip + (uint32_t) by);
			spend(7);
		} else {
			spend(3);
		}
		break;
	}
	case 0x80: case 0x81: case 0x82: case 0x83: arithmeticNumber(op); break;
	case 0x84: case 0x85: modrm(), logic(rmGet(bytes) & regGet(rm.field, bytes), bytes), spendRm(2, 5); break;
	case 0x86: case 0x87: {
		modrm();
		uint32_t const a = rmGet(bytes);
		rmPut(regGet(rm.field, bytes), bytes), regPut(rm.field, a, bytes);
		spendRm(3, 5);
		break;
	}
	case 0x88: case 0x89: modrm(), rmPut(regGet(rm.field, bytes), bytes), spend(2); break;
	case 0x8A: case 0x8B: modrm(), regPut(rm.field, rmGet(bytes), bytes), spendRm(2, 4); break;
	case 0x8C:
		modrm();
		rmPut(rm.field < 6 ? p->seg[rm.field].selector : 0, rm.reg ? width() : 2);
		spend(2);
		break;
	case 0x8D:
		modrm();
		if (rm.reg) {
			refuse(INVALID);
		} else {
			regPut(rm.field, rm.offset, width());
			spend(2);
		}
		break;
	case 0x8E:
		modrm();
		if (rm.field == CS || rm.field > 5) {
			refuse(INVALID);
			break;
		}
		segmentPut(rm.field, (uint16_t) rmGet(2));
		spendMode(rm.reg ? 2 : 5, rm.reg ? 18 : 19);
		if (rm.field == SS) {
			ignoreNext();
		}
		break;
	case 0x8F: {
		uint32_t const data = pop(width());      // (an address with ESP in it is made behind that)
		modrm();
		rmPut(data, width());
		spend(5);
		break;
	}
	case 0x90: spend(3); break;
	case 0x91: case 0x92: case 0x93: case 0x94: case 0x95: case 0x96: case 0x97: {
		uint32_t const a = p->r[EAX];
		regPut(EAX, p->r[op & 7], width()), regPut(op & 7, a, width());
		spend(3);
		break;
	}
	case 0x98: regPut(EAX, (uint32_t) signedOf(p->r[EAX], width() / 2), width()), spend(3); break;
	case 0x99: regPut(EDX, signedOf(p->r[EAX], width()) < 0 ? 0xFFFFFFFF : 0, width()), spend(2); break;
	case 0x9A: case 0xEA: {
		uint32_t const to = fetchData(width());
		uint16_t const selector = fetch16();
		if (op == 0x9A) {
			pushSegment(p->seg[CS].selector, width()), push(p->eip, width());
		}
		farGo(selector, to);
		spendMode(op == 0x9A ? 17 : 12, op == 0x9A ? 34 : 27);
		break;
	}
	case 0x9B: spend(7); break;
	case 0x9C: push(flagsGet(), width()), spend(4); break;
	case 0x9D: flagsPut(pop(width()), width()), spend(5); break;
	case 0x9E: arithmeticPut(p->r[EAX] >> 8), spend(3); break;
	case 0x9F: regPut(ESP, flagsGet() & 0xD7, 1), spend(2); break;  // (byte register 4 is AH)
	case 0xA0: case 0xA1: case 0xA2: case 0xA3: {
		uint32_t const at = p->seg[instead == NO_SEGMENT ? DS : instead].base + (far ? fetch32() : fetch16());
		if (op & 2) {
			put(at, regGet(EAX, bytes), bytes);
		} else {
			regPut(EAX, get(at, bytes), bytes);
		}
		spend(op == 0xA1 || op == 0xA2 ? 4 : 2);
		break;
	}
	case 0xA8: case 0xA9: logic(regGet(EAX, bytes) & fetchData(bytes), bytes), spend(2); break;
	case 0xB0: case 0xB1: case 0xB2: case 0xB3: case 0xB4: case 0xB5: case 0xB6: case 0xB7: regPut(op & 7, fetch(), 1), spend(2); break;
	case 0xB8: case 0xB9: case 0xBA: case 0xBB: case 0xBC: case 0xBD: case 0xBE: case 0xBF: regPut(op & 7, fetchData(width()), width()), spend(2); break;
	case 0xC0: case 0xC1: case 0xD0: case 0xD1: case 0xD2: case 0xD3: shiftForm(op); break;
	case 0xC2: case 0xC3: {
		unsigned const more = op == 0xC2 ? fetch16() : 0;
		jump(pop(width()));
		stackMove(p->r[ESP] + more);
		spend(10);
		break;
	}
	case 0xC4: farLoad(ES); break;
	case 0xC5: farLoad(DS); break;
	case 0xC6: case 0xC7: modrm(), rmPut(fetchData(bytes), bytes), spend(2); break;
	case 0xC8: enter(); break;
	case 0xC9: stackMove(p->r[EBP]), regPut(EBP, pop(width()), width()), spend(4); break;
	case 0xCA: case 0xCB: {
		unsigned const more = op == 0xCA ? fetch16() : 0;
		uint32_t const to = pop(width());
		farGo((uint16_t) pop(width()), to);
		stackMove(p->r[ESP] + more);
		spendMode(18, 32);
		break;
	}
	case 0xCC: spend(33 + 4), interrupt(BREAK, p->eip, false); break;
	case 0xCD: {
		unsigned const n = fetch();
		spend(37 + 4), interrupt(n, p->eip, false);
		break;
	}
	case 0xCE:
		if (p->over) {
			spend(35 + 4), interrupt(OVERFLOW, p->eip, false);
		} else {
			spend(3);
		}
		break;
	case 0xCF: {
		uint32_t const to = pop(width());
		uint16_t const selector = (uint16_t) pop(width());
		uint32_t const f = pop(width());
		farGo(selector, to);
		flagsPut(f, width());
		spend(22);
		break;
	}
	case 0xD4: {
		unsigned const by = fetch(), al = regGet(EAX, 1);
		if (!by) {
			refuse(DIVIDE);
			break;
		}
		regPut(EAX, al / by << 8 | al % by, 2);
		resultOf(al % by << 24, 24);
		spend(17);
		break;
	}
	case 0xD5: {
		unsigned const by = fetch(), al = (regGet(EAX, 1) + regGet(ESP, 1) * by) & 0xFF;
		regPut(EAX, al, 2);
		resultOf(al << 24, 24);
		spend(19);
		break;
	}
	case 0xD6: regPut(EAX, p->carry ? 0xFF : 0, 1), spend(3); break;
	case 0xD7: {
		uint32_t const at = p->r[EBX] + regGet(EAX, 1);
		regPut(EAX, get(p->seg[instead == NO_SEGMENT ? DS : instead].base + (far ? at : at & 0xFFFF), 1), 1);
		spend(5);
		break;
	}
	case 0xD8: case 0xD9: case 0xDA: case 0xDB: case 0xDC: case 0xDD: case 0xDE: case 0xDF: modrm(), spend(3); break;
	case 0xE0: case 0xE1: case 0xE2: case 0xE3: loopForm(op); break;
	case 0xE4: case 0xE5: case 0xE6: case 0xE7: case 0xEC: case 0xED: case 0xEE: case 0xEF: portForm(op); break;
	case 0xE8: case 0xE9: {
		uint32_t const by = fetchData(width());
		if (op == 0xE8) {
			push(p->eip, width());
		}
		jump(p->eip + by);
		spend(7);
		break;
	}
	case 0xEB: {
		int8_t const by = (int8_t) fetch();
		jump(p->eip + (uint32_t) by);
		spend(7);
		break;
	}
	case 0xF4: p->halted = 1, spend(5); break;
	case 0xF5: p->carry ^= 1, spend(2); break;
	case 0xF6: case 0xF7: unary(op); break;
	case 0xF8: case 0xF9: p->carry = op & 1, spend(2); break;
	case 0xFA: p->enabled = p->later = 0, spend(8); break;
	case 0xFB: p->later = 1, spend(8); break;
	case 0xFC: case 0xFD: p->down = op & 1, spend(2); break;
	case 0xFE: case 0xFF: indirect(op); break;
	default: refuse(INVALID); break;
	}
}

// --- What a board calls ---

void arc386Map(struct Arc386Bus* b, uint32_t start, uint32_t last, const uint8_t* read, uint8_t* write) {
	for (uint32_t at = 0; at <= last - start; at += ARC386_PAGE) {
		unsigned const page = (start + at) / ARC386_PAGE % ARC386_PAGES;
		b->read[page] = read ? read + at : NULL, b->write[page] = write ? write + at : NULL;
	}
}

void arc386Reset(struct Arc386* which) {
	int64_t const clock = which->clock;
	uint8_t const irq = which->irq, held = which->held;
	memset(which, 0, sizeof(*which));
	which->clock = clock, which->irq = irq, which->held = held;
	for (unsigned i = 0; i < 6; i++) {
		which->seg[i] = (struct Arc386Segment) { .limit = 0xFFFF, .rights = 0x93 };
	}
	which->seg[CS].selector = 0xF000, which->seg[CS].base = 0xFFFF0000;
	which->vectorsLimit = 0x3FF;
	which->cr[0] = 0x7FFFFFE0;
	which->eip = 0xFFF0;
	which->r[EDX] = 0x308;                       // a 386DX, of its last kind
	which->zero = which->parity = 1;
}

void arc386Power(struct Arc386* which) {
	memset(which, 0, sizeof(*which));
	arc386Reset(which);
}

int64_t arc386Now(void) {
	return p->clock;
}

void arc386OnlyMemory(void) {
	onlyMemory = true;
}

void arc386Stop(void) {
	end = p->clock;
}

void arc386Run(struct Arc386* which, struct Arc386Bus* itsBus, int64_t until) {
	p = which, bus = itsBus, end = until, codePage = UINT32_MAX;
	arcWaitStart(&wait_);
	if (p->held) {
		p->clock = p->clock < end ? end : p->clock;
		return;
	}
	while (p->clock < end) {
		if (p->irq && p->enabled) {
			unsigned const n = bus->vector ? bus->vector() : 0;
			spend(INTERRUPT_CLOCKS);
			interrupt(n, p->eip, false);
			wait_.busy = true;
		}
		if (p->halted) {
			p->clock = end;
			break;
		}
		p->enabled |= p->later, p->later = 0;
		uint32_t const from = p->eip;
		instruction();
		if (from - p->eip <= ARC_WAIT_NEAR) {
			size_t const clock = sizeof(p->clock);
			_Static_assert(offsetof(struct Arc386, clock) == 0 && sizeof(struct Arc386) - sizeof(p->clock) <= ARC_WAIT_CPU, "the clock comes first");
			p->clock += arcWaitTurn(&wait_, p->eip, (const char*) p + clock, sizeof(*p) - clock, p->clock, end);
		}
	}
}

void arc386Frame(struct Arc386* which, int64_t passed) {
	which->clock -= passed;
}

void arc386Loaded(struct Arc386* which) {
	which->carry &= 1, which->over &= 1;
	which->others &= OTHERS;
	which->enabled &= 1, which->down &= 1, which->trace &= 1, which->later &= 1, which->halted &= 1, which->held &= 1;
	for (unsigned i = 0; i < 6; i++) {
		which->seg[i].large &= 1;
	}
	int64_t const most = INT64_C(1) << 32;
	which->clock = which->clock > most || which->clock < -most ? 0 : which->clock;
}
