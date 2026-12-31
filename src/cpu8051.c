/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

#include "cpu8051.h"

#include <string.h>

enum {
	P0 = 0x80, SP = 0x81, DPL = 0x82, DPH = 0x83, PCON = 0x87, TCON = 0x88, TMOD = 0x89, TL0 = 0x8A, TL1 = 0x8B, TH0 = 0x8C, TH1 = 0x8D,
	P1 = 0x90, SCON = 0x98, SBUF = 0x99, P2 = 0xA0, IE = 0xA8, P3 = 0xB0, IP = 0xB8, PSW = 0xD0, ACC = 0xE0, B = 0xF0,
	T2CON = 0xC8, RCAP2L = 0xCA, RCAP2H = 0xCB, TL2 = 0xCC, TH2 = 0xCD,  // an 8052's
	CARRY = 0x80, HALF = 0x40, OVER = 0x04,
};

static struct Arc8051* p;
static const struct Arc8051Bus* bus;
static bool touched;                         // something out there, or that a timer or a port has to do with, was asked or written
bool arc8051Skips = true;

#define S(n) p->sfr[(n) - 0x80]
#define A S(ACC)

static inline uint8_t next(void) {
	return bus->rom[p->pc++ & bus->mask];
}

// The registers that are nothing but memory
static inline bool plain(uint8_t n) {
	return n == ACC || n == B || n == PSW || n == SP || n == DPL || n == DPH;
}

static inline bool port(uint8_t n) {
	return (n & 0xCF) == 0x80;  // 80, 90, A0, B0
}

static uint8_t get(uint8_t n) {
	if (n < 0x80) {
		return p->ram[n];
	}
	touched |= port(n) || (n >= TL0 && n <= TH1) || n == TL2 || n == TH2 || (bus->special && !plain(n));
	if (port(n)) {
		uint8_t pins = bus->in ? bus->in(n >> 4 & 3) : 0xFF;
		if (n == P3) {
			pins &= (uint8_t) ~((p->int0 ? 4 : 0) | (p->int1 ? 8 : 0));
		}
		return S(n) & pins;
	}
	if (n == PSW) {  // its lowest bit is the accumulator's parity
		return (uint8_t) ((S(PSW) & 0xFE) | __builtin_parity(A));
	}
	return bus->special ? bus->special(n, S(n)) : S(n);
}

// What an instruction that changes a place in it reads: a port's latch, not its pins
static uint8_t latch(uint8_t n) {
	return port(n) ? S(n) : get(n);
}

static uint8_t outside(uint16_t address) {
	touched |= !bus->steady;
	return bus->read ? bus->read(address) : 0xFF;
}

static void toOutside(uint16_t address, uint8_t data) {
	touched = true;
	if (bus->write) {
		bus->write(address, data);
	}
}

// The cycles that a bit takes at the serial port
static int32_t bitCycles(void) {
	unsigned const mode = S(SCON) >> 6;
	bool const fast = S(PCON) & 0x80;
	if (mode == 0 || mode == 2) {
		return mode ? fast ? 3 : 5 : 1;      // (32 or 64 clocks)
	}
	if (bus->more && (S(T2CON) & 0x10)) {
		return (0x10000 - (S(RCAP2H) << 8 | S(RCAP2L))) * 16 / 6 + 1;
	}
	return (0x100 - S(TH1)) * (fast ? 16 : 32);  // (timer 1 in its mode 2, as the manual has it for this)
}

static void send(uint8_t data) {
	static const uint8_t bits[4] = { 8, 9, 10, 10 };  // with the start bit, but not the stop bit
	if (bus->sent) {
		p->sending = data;
		p->sends = p->stops + bitCycles() * bits[S(SCON) >> 6];
		p->stops = 0;
	} else {
		S(SCON) |= 2;
	}
}

static void sendOn(int32_t cycles) {
	if (!p->sends) {
		p->stops = p->stops > cycles ? p->stops - cycles : 0;
		return;
	}
	p->sends -= cycles;
	if (p->sends <= 0) {
		int32_t const stop = bitCycles() + p->sends;
		p->stops = S(SCON) >> 6 && stop > 0 ? stop : 0, p->sends = 0;
		S(SCON) |= 2;
		bus->sent(p->sending);
	}
}

void arc8051Receive(struct Arc8051* cpu, uint8_t data) {
	uint8_t* const control = &cpu->sfr[SCON - 0x80];
	if ((*control & 0x11) == 0x10) {
		cpu->sfr[SBUF - 0x80] = data;
		*control |= 5;                       // (and its stop bit)
	}
}

static void set(uint8_t n, uint8_t data) {
	if (n < 0x80) {
		p->ram[n] = data;
		return;
	}
	touched |= !plain(n);
	if (n == SBUF) {  // (what is read there is the byte that came in)
		send(data);
		return;
	}
	S(n) = bus->specialSet && !port(n) && n != PSW ? bus->specialSet(n, S(n), data) : data;
	if (port(n) && bus->out) {
		bus->out(n >> 4 & 3, data);
	} else if (n == IE || n == IP) {
		p->hold = 1;
	}
}

static inline uint8_t* reg(unsigned n) {
	return &p->ram[(S(PSW) & 0x18) | n];
}

// @R0 and @R1, and the stack: RAM alone, of which an 8051 has none past 7F
static uint8_t indirect(uint8_t at) {
	return at < 0x80 || bus->more ? p->ram[at] : 0xFF;
}

static void setIndirect(uint8_t at, uint8_t data) {
	if (at < 0x80 || bus->more) {
		p->ram[at] = data;
	}
}

static void push(uint8_t data) {
	setIndirect(++S(SP), data);
}

static uint8_t pop(void) {
	return indirect(S(SP)--);
}

static void call(uint16_t to) {
	push((uint8_t) p->pc);
	push((uint8_t) (p->pc >> 8));
	p->pc = to;
}

static void ret(void) {
	uint8_t const high = pop();
	p->pc = (uint16_t) (high << 8 | pop());
}

static uint8_t bitPlace(uint8_t bit) {
	return bit < 0x80 ? (uint8_t) (0x20 + (bit >> 3)) : bit & 0xF8;
}

static bool getBit(uint8_t bit) {
	return get(bitPlace(bit)) >> (bit & 7) & 1;
}

static void setBit(uint8_t bit, bool to) {
	uint8_t const at = bitPlace(bit), mask = (uint8_t) (1 << (bit & 7)), old = latch(at);
	set(at, to ? old | mask : old & (uint8_t) ~mask);
}

static inline bool carry(void) {
	return S(PSW) & CARRY;
}

static inline void setCarry(bool c) {
	S(PSW) = (uint8_t) (c ? S(PSW) | CARRY : S(PSW) & ~CARRY);
}

static void flags(bool c, bool half, bool over) {
	S(PSW) = (uint8_t) ((S(PSW) & ~(CARRY | HALF | OVER)) | (c ? CARRY : 0) | (half ? HALF : 0) | (over ? OVER : 0));
}

static void add(uint8_t b, bool c) {
	unsigned const a = A, sum = a + b + c;
	flags(sum > 0xFF, (a & 15) + (b & 15) + c > 15, ~(a ^ b) & (a ^ sum) & 0x80);
	A = (uint8_t) sum;
}

static void subtract(uint8_t b) {
	unsigned const a = A, c = carry(), rest = a - b - c;
	flags(a < b + c, (a & 15) < (b & 15) + c, (a ^ b) & (a ^ rest) & 0x80);
	A = (uint8_t) rest;
}

static void adjust(void) {
	unsigned a = A;
	if ((a & 15) > 9 || (S(PSW) & HALF)) {
		a += 6;
	}
	if (a > 0xFF) {
		setCarry(true);
	}
	a &= 0xFF;
	if ((a >> 4) > 9 || carry()) {
		if (a + 0x60 > 0xFF) {
			setCarry(true);
		}
		a += 0x60;
	}
	A = (uint8_t) a;
}

static void jumpIf(bool yes) {
	int8_t const by = (int8_t) next();
	p->pc = (uint16_t) (p->pc + (yes ? by : 0));
}

static void compareJump(uint8_t a, uint8_t b) {
	setCarry(a < b);
	jumpIf(a != b);
}

// The operand that the low four bits of most opcodes choose: 5 a place, 6-7 @Ri, 8-F Rn
static uint8_t operand(unsigned low) {
	return low == 5 ? get(next()) : low < 8 ? indirect(*reg(low & 1)) : *reg(low & 7);
}

static uint16_t dptr(void) {
	return (uint16_t) (S(DPH) << 8 | S(DPL));
}

// Returns the cycles it took.
static unsigned instruction(void) {
	uint8_t const op = next(), low = op & 15;
	uint8_t n, m;
	if ((op & 0x1F) == 0x01 || (op & 0x1F) == 0x11) {  // AJMP, ACALL
		n = next();
		uint16_t const to = (uint16_t) ((p->pc & 0xF800) | (op >> 5) << 8 | n);
		if (op & 0x10) {
			call(to);
		} else {
			p->pc = to;
		}
		return 2;
	}
	if (low >= 4) {
		uint8_t* r;
		switch (op >> 4) {
		case 0x0: case 0x1: {  // INC, DEC
			uint8_t const by = op & 0x10 ? 0xFF : 1;
			if (low == 4) {
				A = (uint8_t) (A + by);
			} else if (low == 5) {
				n = next();
				set(n, (uint8_t) (latch(n) + by));
			} else if (low < 8) {
				n = *reg(low & 1);
				setIndirect(n, (uint8_t) (indirect(n) + by));
			} else {
				r = reg(low & 7);
				*r = (uint8_t) (*r + by);
			}
			return 1;
		}
		case 0x2: add(low == 4 ? next() : operand(low), false); return 1;
		case 0x3: add(low == 4 ? next() : operand(low), carry()); return 1;
		case 0x4: A |= low == 4 ? next() : operand(low); return 1;
		case 0x5: A &= low == 4 ? next() : operand(low); return 1;
		case 0x6: A ^= low == 4 ? next() : operand(low); return 1;
		case 0x7:  // MOV ..., #
			if (low == 4) {
				A = next();
			} else if (low == 5) {
				n = next();
				set(n, next());
				return 2;
			} else if (low < 8) {
				setIndirect(*reg(low & 1), next());
			} else {
				*reg(low & 7) = next();
			}
			return 1;
		case 0x8:
			if (low == 4) {  // DIV
				uint8_t const a = A, b = S(B);
				flags(false, S(PSW) & HALF, b == 0);
				if (b) {
					A = a / b, S(B) = a % b;
				}
				return 4;
			}
			if (low == 5) {  // (the source comes first)
				m = get(next());
				set(next(), m);
			} else {
				n = next();
				set(n, low < 8 ? indirect(*reg(low & 1)) : *reg(low & 7));
			}
			return 2;
		case 0x9: subtract(low == 4 ? next() : operand(low)); return 1;
		case 0xA:
			if (low == 4) {  // MUL
				unsigned const product = (unsigned) A * S(B);
				A = (uint8_t) product, S(B) = (uint8_t) (product >> 8);
				flags(false, S(PSW) & HALF, product > 0xFF);
				return 4;
			}
			if (low == 5) {
				return 1;  // (not an instruction)
			}
			m = get(next());
			if (low < 8) {
				setIndirect(*reg(low & 1), m);
			} else {
				*reg(low & 7) = m;
			}
			return 2;
		case 0xB:
			if (low == 4) {
				compareJump(A, next());
			} else if (low == 5) {
				m = get(next());
				compareJump(A, m);
			} else {
				m = low < 8 ? indirect(*reg(low & 1)) : *reg(low & 7);
				compareJump(m, next());
			}
			return 2;
		case 0xC:
			if (low == 4) {  // SWAP
				A = (uint8_t) (A << 4 | A >> 4);
			} else if (low == 5) {
				n = next();
				m = latch(n);
				set(n, A);
				A = m;
			} else if (low < 8) {
				n = *reg(low & 1);
				m = indirect(n);
				setIndirect(n, A);
				A = m;
			} else {
				r = reg(low & 7);
				m = *r, *r = A, A = m;
			}
			return 1;
		case 0xD:
			if (low == 4) {
				adjust();
				return 1;
			}
			if (low == 5) {  // DJNZ
				n = next();
				m = (uint8_t) (latch(n) - 1);
				set(n, m);
				jumpIf(m);
				return 2;
			}
			if (low < 8) {  // XCHD
				n = *reg(low & 1);
				m = indirect(n);
				setIndirect(n, (uint8_t) ((m & 0xF0) | (A & 15)));
				A = (uint8_t) ((A & 0xF0) | (m & 15));
				return 1;
			}
			r = reg(low & 7);
			jumpIf(--*r);
			return 2;
		case 0xE: A = low == 4 ? 0 : operand(low); return 1;
		default:
			if (low == 4) {
				A = (uint8_t) ~A;
			} else if (low == 5) {
				set(next(), A);
			} else if (low < 8) {
				setIndirect(*reg(low & 1), A);
			} else {
				*reg(low & 7) = A;
			}
			return 1;
		}
	}
	switch (op) {
	case 0x00: return 1;
	case 0x02: case 0x12:
		n = next(), m = next();
		if (op & 0x10) {
			call((uint16_t) (n << 8 | m));
		} else {
			p->pc = (uint16_t) (n << 8 | m);
		}
		return 2;
	case 0x03: A = (uint8_t) (A >> 1 | A << 7); return 1;
	case 0x13: m = A & 1, A = (uint8_t) (A >> 1 | (carry() ? 0x80 : 0)), setCarry(m); return 1;
	case 0x23: A = (uint8_t) (A << 1 | A >> 7); return 1;
	case 0x33: m = A >> 7, A = (uint8_t) (A << 1 | carry()), setCarry(m); return 1;
	case 0x10: case 0x20: case 0x30:  // JBC, JB, JNB
		n = next();
		if (op == 0x10) {
			bool const on = latch(bitPlace(n)) >> (n & 7) & 1;
			if (on) {
				setBit(n, false);
			}
			jumpIf(on);
		} else {
			jumpIf(getBit(n) == (op == 0x20));
		}
		return 2;
	case 0x22: ret(); return 2;
	case 0x32:
		ret();
		p->serving &= p->serving & 2 ? 1 : 0;
		p->hold = 1;
		return 2;
	case 0x40: jumpIf(carry()); return 2;
	case 0x50: jumpIf(!carry()); return 2;
	case 0x60: jumpIf(!A); return 2;
	case 0x70: jumpIf(A); return 2;
	case 0x80: jumpIf(true); return 2;
	case 0x42: n = next(), set(n, latch(n) | A); return 1;
	case 0x52: n = next(), set(n, latch(n) & A); return 1;
	case 0x62: n = next(), set(n, latch(n) ^ A); return 1;
	case 0x43: n = next(), m = next(), set(n, latch(n) | m); return 2;
	case 0x53: n = next(), m = next(), set(n, latch(n) & m); return 2;
	case 0x63: n = next(), m = next(), set(n, latch(n) ^ m); return 2;
	case 0x72: m = getBit(next()), setCarry(carry() || m); return 2;
	case 0x82: m = getBit(next()), setCarry(carry() && m); return 2;
	case 0xA0: m = getBit(next()), setCarry(carry() || !m); return 2;
	case 0xB0: m = getBit(next()), setCarry(carry() && !m); return 2;
	case 0x73: p->pc = (uint16_t) (dptr() + A); return 2;
	case 0x83: A = bus->rom[(uint16_t) (p->pc + A) & bus->mask]; return 2;
	case 0x93: A = bus->rom[(uint16_t) (dptr() + A) & bus->mask]; return 2;
	case 0x90: S(DPH) = next(), S(DPL) = next(); return 2;
	case 0xA3:
		if (!++S(DPL)) {
			S(DPH)++;
		}
		return 2;
	case 0x92: setBit(next(), carry()); return 2;
	case 0xA2: setCarry(getBit(next())); return 1;
	case 0xB2: n = next(), setBit(n, !(latch(bitPlace(n)) >> (n & 7) & 1)); return 1;
	case 0xC2: setBit(next(), false); return 1;
	case 0xD2: setBit(next(), true); return 1;
	case 0xB3: setCarry(!carry()); return 1;
	case 0xC3: setCarry(false); return 1;
	case 0xD3: setCarry(true); return 1;
	case 0xC0: push(get(next())); return 2;
	case 0xD0: n = next(), set(n, pop()); return 2;
	case 0xE0: A = outside(dptr()); return 2;
	case 0xE2: case 0xE3: A = outside((uint16_t) (S(P2) << 8 | *reg(op & 1))); return 2;
	case 0xF0: toOutside(dptr(), A); return 2;
	case 0xF2: case 0xF3: toOutside((uint16_t) (S(P2) << 8 | *reg(op & 1)), A); return 2;
	default: return 1;
	}
}

// A timer that counts cycles moves on; whether it went past its end
static bool count(unsigned mode, uint8_t* low, uint8_t* high, unsigned cycles) {
	unsigned value;
	switch (mode) {
	case 0:  // 13 bits
		value = (unsigned) (*high << 5 | (*low & 31)) + cycles;
		*low = value & 31, *high = (uint8_t) (value >> 5);
		return value > 0x1FFF;
	case 1:
		value = (unsigned) (*high << 8 | *low) + cycles;
		*low = (uint8_t) value, *high = (uint8_t) (value >> 8);
		return value > 0xFFFF;
	default:  // 8 bits, which start again from the upper byte
		value = *low + cycles;
		*low = (uint8_t) (value > 0xFF ? *high + (value - 0x100) % (0x100u - *high) : value);
		return value > 0xFF;
	}
}

// An 8052's third timer, 16 bits: it starts again from RCAP2, or goes on from 0; or it makes the serial port's clock, six times as fast
static void third(unsigned cycles) {
	bool const beats = S(T2CON) & 0x30;
	unsigned value = (unsigned) (S(TH2) << 8 | S(TL2)) + (beats ? 6 * cycles : cycles);
	if (value > 0xFFFF) {
		S(T2CON) |= beats ? 0 : 0x80;
		unsigned const from = beats || !(S(T2CON) & 1) ? (unsigned) (S(RCAP2H) << 8 | S(RCAP2L)) : 0;
		value = from + (value - 0x10000) % (0x10000 - from);
	}
	S(TH2) = (uint8_t) (value >> 8), S(TL2) = (uint8_t) value;
}

static void timers(unsigned cycles) {
	if (bus->more && (S(T2CON) & 6) == 4) {
		third(cycles);
	}
	if (p->sends | p->stops) {
		sendOn((int32_t) cycles);
	}
	uint8_t const run = S(TCON), mode = S(TMOD);
	if (bus->reloads) {
		unsigned const from = (unsigned) (S(TH1) << 8 | S(TL1)), now = (unsigned) (S(TH0) << 8 | S(TL0)) + (run & 0x10 ? cycles : 0);
		unsigned const then = now > 0xFFFF ? from + (now - 0x10000) % (0x10000 - from) : now;
		S(TL0) = (uint8_t) then, S(TH0) = (uint8_t) (then >> 8);
		S(TCON) |= now > 0xFFFF ? 0x20 : 0;
		return;
	}
	// (A gated one runs while its interrupt pin is high; one that counts a pin's edges has none to count.)
	bool const run0 = (run & 0x10) && !(mode & 4) && (!(mode & 8) || !p->int0);
	bool const run1 = !(mode & 0x40) && (!(mode & 0x80) || !p->int1);
	if ((mode & 3) == 3) {  // timer 0 as two of 8 bits, the second with timer 1's switch and flag
		unsigned const low = S(TL0) + (run0 ? cycles : 0), high = S(TH0) + (run & 0x40 ? cycles : 0);
		S(TL0) = (uint8_t) low, S(TH0) = (uint8_t) high;
		S(TCON) |= (uint8_t) ((low > 0xFF ? 0x20 : 0) | (high > 0xFF ? 0x80 : 0));
		if (run1 && (mode >> 4 & 3) != 3) {
			count(mode >> 4 & 3, &S(TL1), &S(TH1), cycles);
		}
		return;
	}
	if (run0 && count(mode & 3, &S(TL0), &S(TH0), cycles)) {
		S(TCON) |= 0x20;
	}
	if (run1 && (run & 0x40) && (mode >> 4 & 3) != 3 && count(mode >> 4 & 3, &S(TL1), &S(TH1), cycles)) {
		S(TCON) |= 0x80;
	}
}

void arc8051Pulse(struct Arc8051* cpu, unsigned timer) {
	struct Arc8051* const outer = p;
	p = cpu;
	uint8_t const mode = (uint8_t) (S(TMOD) >> 4 * timer);
	if ((mode & 4) && (S(TCON) & (timer ? 0x40 : 0x10)) && (!(mode & 8) || !(timer ? p->int1 : p->int0)) && (mode & 3) != 3
			&& count(mode & 3, timer ? &S(TL1) : &S(TL0), timer ? &S(TH1) : &S(TH0), 1)) {
		S(TCON) |= timer ? 0x80 : 0x20;
	}
	p = outer;
}

// The first interrupt that is due is taken. In order: INT0, timer 0, INT1, timer 1, the serial port, timer 2.
static unsigned interrupts(void) {
	uint8_t const t = S(TCON);
	S(TCON) |= (uint8_t) ((t & 1 ? p->int0 && !p->was0 : p->int0) ? 2 : 0) | (uint8_t) ((t & 4 ? p->int1 && !p->was1 : p->int1) ? 8 : 0);
	p->was0 = p->int0, p->was1 = p->int1;
	if (!(t & 1) && !p->int0) {
		S(TCON) &= (uint8_t) ~2;
	}
	if (!(t & 4) && !p->int1) {
		S(TCON) &= (uint8_t) ~8;
	}
	if (p->hold) {
		p->hold = 0;
		return 0;
	}
	uint8_t const on = S(IE);
	if (!(on & 0x80) || p->serving & 2) {
		return 0;
	}
	uint8_t const c = S(TCON);
	uint8_t const asked = (uint8_t) ((c >> 1 & 1) | (c >> 5 & 1) << 1 | (c >> 3 & 1) << 2 | (c >> 7) << 3 | (S(SCON) & 3 ? 16 : 0)
			| (bus->more && (S(T2CON) & 0xC0) ? 32 : 0)) & on;
	uint8_t const high = asked & S(IP), take = high ? high : p->serving ? 0 : asked;
	if (!take) {
		return 0;
	}
	unsigned const n = (unsigned) __builtin_ctz(take);
	static const uint8_t taken[6] = { 0x02, 0x20, 0x08, 0x80, 0, 0 };
	if (n == 1 || n == 3 || (n == 0 && (c & 1)) || (n == 2 && (c & 4))) {
		S(TCON) &= (uint8_t) ~taken[n];
	}
	p->serving |= high ? 2 : 1;
	call((uint16_t) (3 + 8 * n));
	return 2;
}

void arc8051Reset(struct Arc8051* cpu) {
	int64_t const clock = cpu->clock;
	uint8_t const int0 = cpu->int0, int1 = cpu->int1;
	memset(cpu, 0, sizeof(*cpu));
	cpu->clock = clock, cpu->int0 = cpu->was0 = int0, cpu->int1 = cpu->was1 = int1;
	cpu->sfr[SP - 0x80] = 7;
	cpu->sfr[P0 - 0x80] = cpu->sfr[P1 - 0x80] = cpu->sfr[P2 - 0x80] = cpu->sfr[P3 - 0x80] = 0xFF;
}

// --- Loops that only wait ---

// The cycles that may pass before a byte has left or a timer runs over, where that sets a flag which isn't set
static int64_t quiet(void) {
	int64_t least = p->sends && p->sends < 1000000 ? p->sends - 1 : 1000000;
	uint8_t const run = S(TCON), mode = S(TMOD);
	if ((mode & 3) == 3 || (mode >> 4 & 3) == 3) {
		return 0;
	}
	for (unsigned i = 0; i < 2; i++) {
		unsigned const how = bus->reloads && !i ? 1 : mode >> 4 * i & 3, low = S(TL0 + i), high = S(TH0 + i);
		int64_t const left = how == 0 ? 0x1FFF - (int) (high << 5 | (low & 31)) : how == 1 ? 0xFFFF - (int) (high << 8 | low) : 0xFF - (int) low;
		if (run & 0x10 << 2 * i && !(run & 0x20 << 2 * i) && left < least) {  // (whether its gate lets it run or not)
			least = left;
		}
	}
	if (bus->more && (S(T2CON) & 0xB6) == 4) {  // (one that gives the serial port its pace sets none)
		int64_t const left = 0xFFFF - (S(TH2) << 8 | S(TL2));
		least = left < least ? left : least;
	}
	return least;
}

static struct {
	struct Arc8051 then;                     // as it was at a jump back
	unsigned others, misses, pass;
	bool looks;
} wait;

static bool same(void) {
	const struct Arc8051* const t = &wait.then;
	if (p->pc != t->pc || memcmp(p->ram, t->ram, sizeof(p->ram)) || p->int0 != t->int0 || p->int1 != t->int1 || p->was0 != t->was0 || p->was1 != t->was1 ||
		p->serving != t->serving || p->hold != t->hold || !p->sends != !t->sends) {
		return false;
	}
	uint8_t now[128];
	memcpy(now, p->sfr, sizeof(now));
	memcpy(&now[TL0 - 0x80], &t->sfr[TL0 - 0x80], 4), memcpy(&now[TL2 - 0x80], &t->sfr[TL2 - 0x80], 2);
	return !memcmp(now, t->sfr, sizeof(now));
}

// At a jump back: if all is as it was here before, and nobody was asked, it goes on like that until a timer runs over
static void back(int64_t until) {
	if (!wait.looks) {
		if (wait.pass) {
			wait.pass--;
			return;
		}
		wait.then = *p, wait.looks = true, wait.others = 0, touched = false;
		return;
	}
	if (!touched && p->pc != wait.then.pc && ++wait.others < 4) {
		return;
	}
	if (touched || !same()) {
		wait.misses = wait.misses < 32 ? 2 * wait.misses + 1 : 63, wait.pass = wait.misses, wait.looks = false;
		return;
	}
	int64_t const each = p->clock - wait.then.clock, left = until - 1 - p->clock, room = quiet();
	int64_t const times = each > 0 ? (left < room ? left : room) / each : 0;
	if (times > 0) {
		timers((unsigned) (times * each));
		p->clock += times * each;
	}
	wait.then.clock = p->clock, wait.others = 0, wait.misses = 0;
}

void arc8051Run(struct Arc8051* cpu, const struct Arc8051Bus* b, int64_t until) {
	struct Arc8051* const outer = p;         // (one that has sent a byte may have the other catch up)
	const struct Arc8051Bus* const outside = bus;
	p = cpu, bus = b;
	wait.looks = false, wait.pass = 0;
	while (p->clock < until) {
		uint16_t const from = p->pc;
		unsigned cycles = interrupts();
		if (!cycles) {
			cycles = instruction();
		}
		timers(cycles);
		p->clock += cycles;
		if (p->pc <= from && from - p->pc < 128 && arc8051Skips) {
			back(until);
		}
	}
	p = outer, bus = outside;
	wait.looks = false, touched = true;
}

void arc8051Loaded(struct Arc8051* cpu) {
	cpu->int0 = cpu->int0 != 0, cpu->int1 = cpu->int1 != 0, cpu->was0 = cpu->was0 != 0, cpu->was1 = cpu->was1 != 0;
	cpu->serving &= 3;
	cpu->sends = cpu->sends < 0 ? 0 : cpu->sends, cpu->stops = cpu->stops < 0 ? 0 : cpu->stops;
	cpu->clock = cpu->clock < -100 || cpu->clock > 100000 ? 0 : cpu->clock;
}
