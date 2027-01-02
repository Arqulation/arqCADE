/* Copyright (c) David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's devices/cpu/xa/xa.cpp and xa_ops.cpp (BSD-3-Clause), and Philips' XA user guide where those have no instruction. */

#include "cpuxa.h"

#include <string.h>

enum { FLAG_Z = 0x01, FLAG_N = 0x02, FLAG_V = 0x04, FLAG_AC = 0x40, FLAG_C = 0x80, MODE_SYSTEM = 0x80, MODE_BANK = 0x30, ENABLED_ALL = 0x80 };
enum Alu { ADD, ADDC, SUB, SUBB, CMP, AND, OR, XOR, MOV };
enum { REGISTERS = 7, STACK = 7, SFR = 0x400, WORD_STACKED = 2 };
enum { VECTOR_BREAK = 1, VECTOR_TRAPS = 16, VECTOR_IRQS = 32 };

static struct ArcXa* xa;
static const struct ArcXaBus* bus;
static int64_t end;

// --- Registers and memory. Words have their low byte first, but in instructions. ---

static uint16_t* reg(unsigned which) {
	which &= 7;
	return which == STACK ? xa->mode & MODE_SYSTEM ? &xa->system : &xa->user : &xa->r[which < 4 ? (xa->mode & MODE_BANK) / 4 + which : 12 + which];
}

static unsigned regGet(unsigned which, bool word) {
	return word ? *reg(which) : *reg(which >> 1) >> (which & 1) * 8 & 0xFF;
}

static void regSet(unsigned which, bool word, unsigned data) {
	uint16_t* const r = reg(word ? which : which >> 1);
	*r = (uint16_t) (word ? data : which & 1 ? (*r & 0x00FF) | (data & 0xFF) << 8 : (*r & 0xFF00) | (data & 0xFF));
}

static unsigned ramGet(unsigned at, bool word) {
	at &= word ? 0xFFFE : 0xFFFF;
	return at >= ARC_XA_RAM ? 0 : word ? xa->ram[at] | (unsigned) xa->ram[at + 1] << 8 : xa->ram[at];
}

static void ramSet(unsigned at, bool word, unsigned data) {
	at &= word ? 0xFFFE : 0xFFFF;
	if (at < ARC_XA_RAM) {
		xa->ram[at] = (uint8_t) data;
		if (word) {
			xa->ram[at + 1] = (uint8_t) (data >> 8);
		}
	}
}

static uint8_t sfrGet(unsigned at) {
	switch (at) {
	case 0x00: return xa->flags;
	case 0x01: return xa->mode;
	case 0x26: return xa->enabled;
	case 0x30: case 0x31: case 0x32: case 0x33: return bus->in(at & 3);
	case 0x70: case 0x71: case 0x72: case 0x73: return xa->ports[at & 3];
	case 0xF0: case 0xF1: case 0xF2: case 0xF3: return xa->ports[4 + (at & 3)];
	default: return 0;
	}
}

static void sfrSet(unsigned at, uint8_t data) {
	switch (at) {
	case 0x00: xa->flags = data; break;
	case 0x01: xa->mode = data; break;
	case 0x26: xa->enabled = data; break;
	case 0x30: case 0x31: case 0x32: case 0x33: bus->out(at & 3, data); break;
	case 0x40: xa->scr = data; break;
	case 0x70: case 0x71: case 0x72: case 0x73: xa->ports[at & 3] = data; break;
	case 0xF0: case 0xF1: case 0xF2: case 0xF3: xa->ports[4 + (at & 3)] = data; break;
	default: break;
	}
}

// What an instruction names with 11 bits: the first 1 KB of the RAM, and the special registers behind it
static unsigned directGet(unsigned at, bool word) {
	return at < SFR ? ramGet(at, word) : word ? sfrGet(at - SFR) | (unsigned) sfrGet(at - SFR + 1) << 8 : sfrGet(at - SFR);
}

static void directSet(unsigned at, bool word, unsigned data) {
	if (at < SFR) {
		ramSet(at, word, data);
		return;
	}
	sfrSet(at - SFR, (uint8_t) data);
	if (word) {
		sfrSet(at - SFR + 1, (uint8_t) (data >> 8));
	}
}

// A bit's number of ten: in the registers, in the RAM from 20 on, or in the special registers
static bool bitGet(unsigned bit) {
	unsigned const at = bit >> 3 & 0x3F;
	return (bit < 0x100 ? regGet(at, false) : bit < 0x200 ? ramGet(at, false) : sfrGet(at)) >> (bit & 7) & 1;
}

static void bitSet(unsigned bit, bool on) {
	unsigned const at = bit >> 3 & 0x3F, mask = 1u << (bit & 7), set = on ? mask : 0;
	if (bit < 0x100) {
		regSet(at, false, (regGet(at, false) & ~mask) | set);
	} else if (bit < 0x200) {
		ramSet(at, false, (ramGet(at, false) & ~mask) | set);
	} else {
		sfrSet(at, (uint8_t) ((sfrGet(at) & ~mask) | set));
	}
}

static uint8_t next(void) {
	return bus->rom[xa->pc++];
}

static unsigned nextWord(void) {
	unsigned const high = next();
	return high << 8 | next();
}

static unsigned nextData(bool word) {
	return word ? nextWord() : next();
}

static void push(uint16_t* stack, bool word, unsigned data) {
	*stack -= WORD_STACKED;
	ramSet(*stack, word, data);
}

static unsigned pull(uint16_t* stack, bool word) {
	unsigned const data = ramGet(*stack, word);
	*stack += WORD_STACKED;
	return data;
}

// --- The flags ---

static void flagsSet(unsigned which, unsigned to) {
	xa->flags = (uint8_t) ((xa->flags & ~which) | to);
}

static unsigned signAndZero(unsigned data, unsigned bits) {
	return (data >> (bits - 1) & 1 ? FLAG_N : 0) | (data ? 0 : FLAG_Z);
}

static void dataFlags(unsigned data, bool word) {
	flagsSet(FLAG_N | FLAG_Z, signAndZero(data & (word ? 0xFFFF : 0xFF), word ? 16 : 8));
}

static unsigned add(unsigned a, unsigned b, unsigned carry, bool word) {
	unsigned const bits = word ? 16 : 8, all = (1u << bits) - 1, sum = a + b + carry, half = (1u << (bits - 4)) - 1;
	flagsSet(FLAG_C | FLAG_AC | FLAG_V | FLAG_N | FLAG_Z, (sum > all ? FLAG_C : 0) | ((a & half) + (b & half) + carry > half ? FLAG_AC : 0)
		| ((a ^ sum) & (b ^ sum) & (all + 1) / 2 ? FLAG_V : 0) | signAndZero(sum & all, bits));
	return sum & all;
}

static unsigned subtract(unsigned a, unsigned b, unsigned carry, bool word) {
	unsigned const bits = word ? 16 : 8, all = (1u << bits) - 1, less = a - b - carry, half = (1u << (bits - 4)) - 1;
	flagsSet(FLAG_C | FLAG_AC | FLAG_V | FLAG_N | FLAG_Z, (b + carry > a ? FLAG_C : 0) | ((b & half) + carry > (a & half) ? FLAG_AC : 0)
		| ((a ^ b) & (a ^ less) & (all + 1) / 2 ? FLAG_V : 0) | signAndZero(less & all, bits));
	return less & all;
}

static unsigned alu(unsigned op, unsigned a, unsigned b, bool word) {
	unsigned const carry = xa->flags / FLAG_C;
	switch (op) {
	case ADD: return add(a, b, 0, word);
	case ADDC: return add(a, b, carry, word);
	case SUB: case CMP: return subtract(a, b, 0, word);
	case SUBB: return subtract(a, b, carry, word);
	case AND: a &= b; break;
	case OR: a |= b; break;
	case XOR: a ^= b; break;
	default: a = b; break;
	}
	dataFlags(a, word);
	return a;
}

// --- Jumps ---

static void jump(unsigned words) {
	xa->pc = (uint16_t) ((xa->pc + 2 * words) & 0xFFFE);
}

static void jumpIf(bool is, unsigned rel, unsigned cycles, unsigned otherwise) {
	if (is) {
		jump((unsigned) (int8_t) rel);
	}
	xa->clock += is ? cycles : otherwise;
}

static void enter(unsigned vector) {
	push(&xa->system, true, xa->mode);
	push(&xa->system, true, xa->flags);
	push(&xa->system, true, xa->pc);
	const uint8_t* const p = bus->rom + 4 * vector;
	xa->flags = p[0], xa->mode = p[1];
	xa->pc = (uint16_t) (p[2] | p[3] << 8);
}

static void call(unsigned to, unsigned cycles) {
	push(reg(STACK), true, xa->pc);
	xa->pc = (uint16_t) to;
	xa->clock += cycles;
}

static void interrupt(void) {
	for (unsigned i = 0; i < ARC_XA_IRQS; i++) {
		if (xa->asked & xa->enabled & 1u << i) {
			xa->asked &= (uint8_t) ~(1u << i);
			xa->serving = 1;
			enter(VECTOR_IRQS + i);
			return;
		}
	}
}

static bool isBranch(unsigned which) {
	unsigned const f = xa->flags;
	bool const c = f & FLAG_C, z = f & FLAG_Z, v = f & FLAG_V, n = f & FLAG_N;
	bool const is[8] = { c, z, v, n, c || z, n != v, z || n != v, false };  // (each has the jump if not, then the jump if so; the last is always)
	return is[which / 2] == (which & 1);
}

// --- Instructions ---

// An operand in memory: 2 [R], 3 [R+], 4 [R + 8 bits], 5 [R + 16 bits]
static unsigned placeOf(unsigned form, unsigned which, bool word) {
	uint16_t* const r = reg(which);
	unsigned const at = *r;
	if (form == 3) {
		*r += word ? 2 : 1;
	}
	return form < 4 ? at : (at + (form == 4 ? (unsigned) (int8_t) next() : nextWord())) & 0xFFFF;
}

// The eight operations and MOV between a register and a register or memory, either way round
static void aluRegister(unsigned op, unsigned form, bool word) {
	static const uint8_t cycles[2][7] = { { 0, 3, 4, 5, 6, 6, 4 }, { 0, 3, 3, 4, 5, 5, 4 } };
	unsigned const two = next(), high = two >> 4, low = two & 7;
	xa->clock += cycles[op == MOV][form];
	if (form == 1) {
		unsigned const data = alu(op, regGet(high, word), regGet(two & 15, word), word);
		if (op != CMP) {
			regSet(high, word, data);
		}
		return;
	}
	bool const isDirect = form == 6, toMemory = two & 8;
	unsigned const given = regGet(high, word), at = isDirect ? low << 8 | next() : placeOf(form, low, word);
	unsigned const held = toMemory && op == MOV ? 0 : isDirect ? directGet(at, word) : ramGet(at, word);
	unsigned const data = toMemory ? alu(op, held, given, word) : alu(op, regGet(high, word), held, word);
	if (op == CMP) {
		return;
	}
	if (!toMemory) {
		regSet(high, word, data);
	} else if (isDirect) {
		directSet(at, word, data);
	} else {
		ramSet(at, word, data);
	}
}

// The same with a number in the instruction; and ADDS and MOVS, whose number of four bits is there already
static void aluNumber(unsigned op, unsigned form, bool word, unsigned two, bool isShort) {
	static const uint8_t cycles[2][7] = { { 0, 3, 4, 5, 6, 6, 4 }, { 0, 3, 3, 4, 5, 5, 3 } };
	unsigned const which = two >> 4, number = (two & 7) - (two & 8);
	xa->clock += cycles[op == MOV][form];
	bool const isDirect = form == 6;
	unsigned const at = form == 1 ? 0 : isDirect ? (two & 0x70) << 4 | next() : placeOf(form, which, word);
	unsigned const data = isShort ? number & (word ? 0xFFFF : 0xFF) : nextData(word), was = xa->flags;
	unsigned const held = op == MOV ? 0 : form == 1 ? regGet(which, word) : isDirect ? directGet(at, word) : ramGet(at, word), now = alu(op, held, data, word);
	if (isShort) {
		flagsSet(FLAG_C | FLAG_AC | FLAG_V, was & (FLAG_C | FLAG_AC | FLAG_V));
	}
	if (op == CMP) {
		return;
	}
	if (form == 1) {
		regSet(which, word, now);
	} else if (isDirect) {
		directSet(at, word, now);
	} else {
		ramSet(at, word, now);
	}
}

enum Shift { LEFT, RIGHT_SIGNED, RIGHT, NORMALIZE, ROTATE_RIGHT, ROTATE_LEFT, ROTATE_RIGHT_CARRY, ROTATE_LEFT_CARRY };

// size: 0 a byte, 2 a word, 3 two registers. For NORMALIZE the count goes to a register.
static void shift(enum Shift how, unsigned size, unsigned which, unsigned count, unsigned countTo) {
	unsigned const bits = size == 3 ? 32 : size == 2 ? 16 : 8;
	uint32_t const top = 1u << (bits - 1);
	uint32_t data = size == 3 ? *reg(which & 6) | (uint32_t) *reg((which & 6) + 1) << 16 : regGet(which, size == 2);
	uint32_t const before = data;
	bool carry = how >= ROTATE_RIGHT_CARRY && xa->flags & FLAG_C;
	unsigned done = 0;
	for (; how == NORMALIZE ? data && !(data & top) : done < count; done++) {
		bool const low = data & 1, high = data & top;
		switch (how) {
		case LEFT: data <<= 1, carry = high; break;
		case NORMALIZE: data <<= 1; break;
		case RIGHT_SIGNED: data = data >> 1 | (high ? top : 0), carry = low; break;
		case RIGHT: data >>= 1, carry = low; break;
		case ROTATE_RIGHT: data = data >> 1 | (low ? top : 0); break;
		case ROTATE_LEFT: data = data << 1 | high; break;
		case ROTATE_RIGHT_CARRY: data = data >> 1 | (carry ? top : 0), carry = low; break;
		case ROTATE_LEFT_CARRY: data = data << 1 | carry, carry = high; break;
		}
		data &= top | (top - 1);
	}
	if (size == 3) {
		*reg(which & 6) = (uint16_t) data, *reg((which & 6) + 1) = (uint16_t) (data >> 16);
	} else {
		regSet(which, size == 2, data);
	}
	if (how == NORMALIZE) {
		regSet(countTo, false, done);
	}
	bool const keeps = how == ROTATE_RIGHT || how == ROTATE_LEFT;
	flagsSet((keeps ? 0 : FLAG_C) | (how == LEFT ? FLAG_V : 0) | FLAG_N | FLAG_Z,
		(!keeps && carry ? FLAG_C : 0) | (how == LEFT && (before ^ data) & top ? FLAG_V : 0) | signAndZero(data, bits));
	xa->clock += (size == 3 ? 6 : 4) + done / 2;
}

static void product(unsigned which, uint32_t result, bool isSigned, bool word) {
	flagsSet(FLAG_C | FLAG_V | FLAG_N | FLAG_Z, ((isSigned ? result + 0x8000 : result) >> (word ? 16 : 8) ? FLAG_V : 0) | (result ? 0 : FLAG_Z)
		| (result >> (word && isSigned ? 31 : 15) & 1 ? FLAG_N : 0));
	*reg(word ? which & 6 : which >> 1) = (uint16_t) result;
	if (word) {
		*reg(which | 1) = (uint16_t) (result >> 16);
	}
	xa->clock += 12;
}

// size: what the quotient has: 0 a byte from a byte, 1 a byte from a word, 2 a word from two
static void divide(unsigned which, unsigned size, uint32_t by, bool isSigned) {
	static const uint8_t cycles[2][3] = { { 12, 12, 22 }, { 14, 14, 24 } };
	unsigned const at = size == 2 ? which & 6 : size ? which : which >> 1;
	uint32_t const from = size == 2 ? *reg(at) | (uint32_t) *reg(at + 1) << 16 : size ? *reg(at) : regGet(which, false);
	xa->clock += cycles[isSigned][size];
	unsigned const bits = size == 2 ? 16 : 8;
	uint32_t const all = (1u << bits) - 1;
	if (!by) {
		flagsSet(FLAG_C | FLAG_V, FLAG_V);
		return;
	}
	uint32_t quotient = from / by, rest = from % by;
	bool tooLarge = quotient > all;
	if (isSigned) {
		int64_t const a = size == 2 ? (int32_t) from : (int16_t) from, b = size == 2 ? (int16_t) by : (int8_t) by, whole = a / b;
		quotient = (uint32_t) whole, rest = (uint32_t) (a % b);
		tooLarge = whole != (size == 2 ? (int16_t) whole : (int8_t) whole);
	}
	quotient &= all, rest &= all;
	flagsSet(FLAG_C | FLAG_V | FLAG_N | FLAG_Z, (tooLarge ? FLAG_V : 0) | signAndZero(quotient, bits));
	if (size == 2) {
		*reg(at) = (uint16_t) quotient, *reg(at + 1) = (uint16_t) rest;
	} else {
		*reg(at) = (uint16_t) (rest << 8 | quotient);
	}
}

// A list's registers: R0 to R7, or a half of the eight bytes of R0 to R7
static void registers(unsigned op, bool isPull, bool user, bool word) {
	unsigned const list = next(), first = op & 0x40 && !word ? 8 : 0;
	xa->clock += 2;
	for (unsigned i = 0; i < 8; i++) {
		unsigned const which = isPull ? i : 7 - i;
		if (list >> which & 1) {
			uint16_t* const stack = user ? &xa->user : reg(STACK);
			if (isPull) {
				regSet(first + which, word, pull(stack, word));
			} else {
				push(stack, word, regGet(first + which, word));
			}
			xa->clock += 2;
		}
	}
}

static void decimal(unsigned which) {
	unsigned const a = regGet(which, false);
	bool const low = (a & 15) > 9 || xa->flags & FLAG_AC, high = a + (low ? 6 : 0) > 0x9F || xa->flags & FLAG_C;
	unsigned const data = a + (low ? 6 : 0) + (high ? 0x60 : 0);
	regSet(which, false, data);
	flagsSet(FLAG_C | FLAG_N | FLAG_Z, (high ? FLAG_C : 0) | signAndZero(data & 0xFF, 8));
	xa->clock += 4;
}

static void group9(bool word) {
	unsigned const two = next(), which = two >> 4;
	if (!(two & 8)) {
		unsigned const from = placeOf(3, two & 7, word), to = placeOf(3, which, word), data = ramGet(from, word);
		ramSet(to, word, data);
		dataFlags(data, word);
		xa->clock += 6;
		return;
	}
	unsigned const data = regGet(which, word);
	xa->clock += 3;
	switch (two & 15) {
	case 8:
		decimal(which);
		xa->clock -= 3;
		break;
	case 9: regSet(which, word, xa->flags & FLAG_N ? 0xFFFF : 0); break;
	case 10:
		regSet(which, word, ~data);
		dataFlags(~data, word);
		break;
	case 11: regSet(which, word, subtract(0, data, 0, word)); break;
	case 12: case 14: {  // (A is R4L, DPTR is R6)
		unsigned const a = bus->rom[(regGet(8, false) + (two & 2 ? *reg(6) : xa->pc)) & 0xFFFF];
		regSet(8, false, a);
		dataFlags(a, false);
		xa->clock += 3;
		break;
	}
	case 15:
		if (word) {
			xa->user = *reg(which);
		} else {
			*reg(which) = xa->user;
		}
		break;
	default: break;
	}
}

static void bits(void) {
	unsigned const two = next(), bit = (two & 3) << 8 | next(), carry = xa->flags & FLAG_C;
	xa->clock += 4;
	switch (two >> 4) {
	case 0: case 1: bitSet(bit, two >> 4); break;
	case 2: flagsSet(FLAG_C, bitGet(bit) ? FLAG_C : 0); break;
	case 3: bitSet(bit, carry); break;
	case 4: case 5: flagsSet(FLAG_C, bitGet(bit) != (two >> 4 & 1) ? carry : 0); break;
	case 6: case 7: flagsSet(FLAG_C, bitGet(bit) != (two >> 4 & 1) ? FLAG_C : carry); break;
	default: break;
	}
}

static void stackOrCount(bool word) {  // 87, 8F
	unsigned const two = next(), three = next(), which = two >> 4, direct = (two & 7) << 8 | three;
	if (two & 8) {
		unsigned const data = regGet(which, word) - 1;
		regSet(which, word, data);
		dataFlags(data, word);
		jumpIf(!(xa->flags & FLAG_Z), three, 8, 5);
		return;
	}
	uint16_t* const stack = which & 1 ? reg(STACK) : &xa->user;
	if (which & 2) {
		push(stack, word, directGet(direct, word));
	} else {
		directSet(direct, word, pull(stack, word));
	}
	xa->clock += 5;
}

static void bitJumpOrMove(bool word) {  // 97, 9F
	unsigned const two = next(), three = next(), four = next();
	if (two & 0x80) {
		unsigned const bit = (two & 3) << 8 | three;
		bool const on = bitGet(bit), clears = two & 0x40;
		if (clears && on) {
			bitSet(bit, false);
		}
		jumpIf(on != (two >> 5 & 1), four, clears ? 11 : 10, clears ? 7 : 6);
		return;
	}
	unsigned const data = directGet((two & 7) << 8 | four, word);
	directSet((two & 0x70) << 4 | three, word, data);
	dataFlags(data, word);
	xa->clock += 4;
}

static void directAndPlace(bool word) {  // A0, A8
	unsigned const two = next(), direct = (two & 7) << 8 | next(), which = two >> 4;
	if (two & 8) {
		unsigned const data = directGet(direct, word);
		directSet(direct, word, regGet(which, word));
		regSet(which, word, data);
		xa->clock += 6;
		return;
	}
	unsigned const data = two & 0x80 ? ramGet(*reg(which), word) : directGet(direct, word);
	if (two & 0x80) {
		directSet(direct, word, data);
	} else {
		ramSet(*reg(which), word, data);
	}
	dataFlags(data, word);
	xa->clock += 4;
}

static void jumps(void) {  // D6
	unsigned const two = next();
	uint16_t* const r = reg(two);
	switch (two >> 4) {
	case 1:
		arcXaReset(xa, bus);
		xa->clock += 18;
		break;
	case 3:
		enter(VECTOR_TRAPS + (two & 15));
		xa->clock += 19;
		break;
	case 4:
		xa->pc = (uint16_t) ((regGet(8, false) + *reg(6)) & 0xFFFE);
		xa->clock += 5;
		break;
	case 6:
		xa->pc = (uint16_t) (bus->rom[*r] | bus->rom[(*r + 1) & 0xFFFF] << 8);
		*r += 2;
		xa->clock += 8;
		break;
	case 7:
		xa->pc = *r;
		xa->clock += 7;
		break;
	case 8:
		xa->pc = (uint16_t) pull(reg(STACK), true);
		xa->clock += 6;
		break;
	case 9:
		xa->pc = (uint16_t) pull(&xa->system, true);
		xa->flags = (uint8_t) pull(&xa->system, true);
		xa->mode = (uint8_t) pull(&xa->system, true);
		xa->serving = 0;
		xa->clock += 8;
		break;
	default:
		xa->clock += 3;
		break;
	}
}

static void shifts(unsigned op) {  // C0 to DF
	unsigned const size = op >> 2 & 3, kind = op & 3;
	bool const byNumber = op & 0x10;
	if (kind == 3 && byNumber) {
		unsigned const two = next();
		shift(size & 1 ? ROTATE_LEFT_CARRY : ROTATE_LEFT, op & 8 ? 2 : 0, two >> 4, two & 15, 0);
		return;
	}
	if (size == 1) {
		if (kind == 0) {
			unsigned const low = nextWord(), to = (low | (unsigned) next() << 16) & 0xFFFF;
			if (byNumber) {
				xa->pc = (uint16_t) to;
				xa->clock += 6;
			} else {
				call(to, 8);
			}
		} else if (kind == 1) {
			unsigned const words = nextWord();
			if (!byNumber) {
				push(reg(STACK), true, xa->pc);
			}
			jump(words);
			xa->clock += byNumber ? 6 : 4;
		} else if (kind == 2 && !byNumber) {
			call(*reg(next()), 5);
		} else if (kind == 2) {
			jumps();
		} else {
			next();
			xa->clock += 3;
		}
		return;
	}
	static const enum Shift how[4] = { RIGHT, LEFT, RIGHT_SIGNED, NORMALIZE };
	unsigned const two = next();
	shift(how[kind], size, two >> 4, !byNumber ? regGet(two & 15, false) & 31 : size == 3 ? two & 31 : two & 15, two & 15);
}

static void compareAndJump(bool word, bool isDirect) {  // E2, EA; E3, EB
	unsigned const two = next(), which = two >> 4, three = next();
	unsigned data, with, rel, cycles = 10;
	if (isDirect) {
		unsigned const at = (two & 7) << 8 | three;
		rel = next();
		if (two & 8) {
			data = directGet(at, word) - 1;
			directSet(at, word, data);
			dataFlags(data, word);
			jumpIf(!(xa->flags & FLAG_Z), rel, 9, 5);
			return;
		}
		data = regGet(which, word), with = directGet(at, word);
	} else {
		rel = three;
		with = nextData(word);
		data = two & 8 ? ramGet(*reg(which), word) : regGet(which, word);
		cycles = two & 8 ? 10 : 9;
	}
	dataFlags(data - with, word);
	flagsSet(FLAG_C, data < with ? FLAG_C : 0);
	jumpIf(data != with, rel, cycles, cycles - 3);
}

static void numbers(unsigned op) {  // the rest of E0 to EF
	switch (op) {
	case 0xEC: case 0xEE:
		jumpIf(!regGet(8, false) == (op == 0xEC), next(), 6, 3);
		return;
	case 0xE8: {
		unsigned const two = next(), which = two >> 4, data = next();
		switch (two & 15) {
		case 0: product(which, regGet(which, false) * data, false, false); break;
		case 1: divide(which, 0, data, false); break;
		case 3: divide(which, 1, data, false); break;
		case 11: divide(which, 1, data, true); break;
		default: xa->clock += 3; break;
		}
		return;
	}
	case 0xE9: {
		unsigned const two = next(), which = two >> 4, data = nextWord();
		switch (two & 15) {
		case 0: product(which, (uint32_t) *reg(which) * data, false, true); break;
		case 1: divide(which, 2, data, false); break;
		case 8: product(which, (uint32_t) ((int16_t) *reg(which) * (int16_t) data), true, true); break;
		case 9: divide(which, 2, data, true); break;
		default: xa->clock += 3; break;
		}
		return;
	}
	default: break;
	}
	unsigned const two = next(), which = two >> 4, with = two & 15;
	switch (op) {
	case 0xE0: product(which, regGet(which, false) * regGet(with, false), false, false); break;
	case 0xE1: divide(which, 0, regGet(with, false), false); break;
	case 0xE4: product(which, (uint32_t) *reg(which) * *reg(with), false, true); break;
	case 0xE5: divide(which, 1, regGet(with, false), false); break;
	case 0xE6: product(which, (uint32_t) ((int16_t) *reg(which) * (int16_t) *reg(with)), true, true); break;
	case 0xE7: divide(which, 1, regGet(with, false), true); break;
	case 0xED: divide(which, 2, *reg(with), false); break;
	default: divide(which, 2, *reg(with), true); break;  // EF
	}
}

static void others(unsigned op) {  // those of 0 to BF that end in 0, 7, 8 and F
	bool const word = op & 8;
	switch (op >> 4 << 4 | (op & 7)) {
	case 0x00:
		if (word) {
			bits();
		} else {
			xa->clock += 3;
		}
		break;
	case 0x07: case 0x17: case 0x27: case 0x37: case 0x47: case 0x57: case 0x67: case 0x77:
		registers(op, op & 0x20, op & 0x10, word);
		break;
	case 0x40: {
		unsigned const two = next(), by = word ? nextWord() : (unsigned) (int8_t) next();
		*reg(two >> 4) = (uint16_t) (*reg(two) + by);
		xa->clock += 3;
		break;
	}
	case 0x50: {
		unsigned const two = next(), at = *reg(two), data = ramGet(at, word);
		ramSet(at, word, regGet(two >> 4, word));
		regSet(two >> 4, word, data);
		xa->clock += 6;
		break;
	}
	case 0x60: {
		unsigned const two = next(), data = regGet(two & 15, word);
		regSet(two & 15, word, regGet(two >> 4, word));
		regSet(two >> 4, word, data);
		xa->clock += 5;
		break;
	}
	case 0x80: {
		unsigned const two = next(), at = placeOf(3, two & 7, word), data = word ? bus->rom[at] | (unsigned) bus->rom[(at + 1) & 0xFFFF] << 8 : bus->rom[at];
		regSet(two >> 4, word, data);
		dataFlags(data, word);
		xa->clock += 4;
		break;
	}
	case 0x87: stackOrCount(word); break;
	case 0x90: group9(word); break;
	case 0x97: bitJumpOrMove(word); break;
	case 0xA0: directAndPlace(word); break;
	case 0xA7: {  // (memory outside of it: nothing)
		unsigned const two = next();
		if (!(two & 8)) {
			regSet(two >> 4, word, 0);
		}
		xa->clock += 6;
		break;
	}
	case 0xB0: case 0xB7: {
		unsigned const two = next();
		shift(op & 7 ? ROTATE_RIGHT_CARRY : ROTATE_RIGHT, word ? 2 : 0, two >> 4, two & 15, 0);
		break;
	}
	default:
		xa->clock += 3;
		break;
	}
}

static void step(void) {
	unsigned const op = next(), form = op & 7;
	bool const word = op & 8;
	if (op < 0xC0) {
		if (form == 0 || form == 7) {
			others(op);
		} else if (op < 0x90) {
			aluRegister(op >> 4, form, word);
		} else if (op < 0xA0) {
			unsigned const two = next(), which = two & 15;
			aluNumber(which > MOV ? MOV : which, form, word, two, false);
		} else {
			aluNumber(op < 0xB0 ? ADD : MOV, form, word, next(), true);
		}
	} else if (op < 0xE0) {
		shifts(op);
	} else if (op < 0xF0) {
		if ((op & 7) == 2 || (op & 7) == 3) {
			compareAndJump(word, (op & 7) == 2);
		} else {
			numbers(op);
		}
	} else if (op == 0xFF) {
		enter(VECTOR_BREAK);
		xa->clock += 19;
	} else {
		unsigned const rel = next();
		jumpIf(isBranch(op & 15), rel, 6, 3);
	}
}

// --- For the board ---

void arcXaReset(struct ArcXa* p, const struct ArcXaBus* b) {
	memset(p->r, 0, sizeof(p->r));
	memset(p->ports, 0, sizeof(p->ports));
	p->user = p->system = 0x0100;
	p->flags = b->rom[0], p->mode = b->rom[1];
	p->pc = (uint16_t) (b->rom[2] | b->rom[3] << 8);
	p->enabled = p->asked = p->serving = p->scr = 0;
}

void arcXaRun(struct ArcXa* p, const struct ArcXaBus* b, int64_t until) {
	xa = p, bus = b, end = until;
	while (p->clock < end) {
		if (p->asked && !p->serving && p->enabled & ENABLED_ALL) {
			interrupt();
		}
		step();
	}
}

int64_t arcXaNow(void) {
	return xa->clock;
}

void arcXaStop(void) {
	end = INT64_MIN;
}

void arcXaLoaded(struct ArcXa* p) {
	p->asked &= (1 << ARC_XA_IRQS) - 1, p->serving &= 1;
	memset(p->spare, 0, sizeof(p->spare));
}
