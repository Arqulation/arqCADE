/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The V60's instructions, taken apart ahead of time: for the loops that only wait (cpuv60.c) and for its recompiler. Only what programs use often: the rest
// is V60_OTHER, for the processor itself (Arqulators' cpu/v60). After NEC's manual's formats, with the addressing modes as cpu/v60's am2.inc has them.

#ifndef ARQCADE_V60CODE_H
#define ARQCADE_V60CODE_H

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

enum { V60_LONGEST = 24, V60_NONE = 0xFF };  // the bytes that have to be there for an instruction

// Where an operand is
struct V60Operand {
	enum {
		V60_REG,         // in register `base`
		V60_IMM,         // it is `by`
		V60_MEM,         // at base + by + index * its size
		V60_IND,         // at (what is at base + by) + then + index * its size
		V60_INC,         // at base, which then goes on by its size
		V60_DEC,         // at base, once that has gone back by its size
	} kind;
	uint8_t base, index; // registers, or V60_NONE
	uint8_t length;      // in the program
	uint32_t by, then;
};

enum V60Kind {
	V60_OTHER,           // unknown here, with no length
	V60_STEP,            // unknown but for its length: it goes on behind it, and `a` and `b` tell nothing
	V60_MOV,             // a, of `from` bytes (with its sign: `sign`), to b
	V60_MOVEA,           // a's address to b
	V60_ADD, V60_SUB, V60_CMP, V60_AND, V60_OR, V60_XOR,  // b with a
	V60_NOT, V60_NEG,    // a, to b
	V60_MUL, V60_MULU,
	V60_SHL, V60_SHA,    // b by a, a byte with a sign
	V60_TEST1, V60_SET1, V60_CLR1, V60_NOT1,              // b's bit a
	V60_UP, V60_DOWN, V60_TEST,                           // a
	V60_PUSH, V60_POP, V60_PUSHM, V60_POPM, V60_PREPARE, V60_DISPOSE,
	V60_NOP,
	// What follows ends a block, or may
	V60_BCC,             // to `to`, on `cond`
	V60_DBCC,            // the same once register `base` of a is one less, and isn't 0
	V60_TB,              // if that register is 0
	V60_BR, V60_BSR, V60_JMP, V60_JSR, V60_RSR, V60_RET, V60_CALL,
};
// The branches' conditions, as their first byte's lowest four bits
enum { V60_V, V60_NV, V60_L, V60_NL, V60_E, V60_NE, V60_NH, V60_H, V60_N, V60_P, V60_ALWAYS, V60_NEVER, V60_LT, V60_GE, V60_LE, V60_GT };

struct V60Inst {
	uint32_t pc, to;
	uint8_t kind, size, from, cond;   // size: of b, or of the only operand
	bool sign;
	uint8_t length;
	struct V60Operand a, b;
};

static inline uint32_t v60Bytes(const uint8_t* p, unsigned size) {  // with its sign
	int16_t half;
	uint32_t word;
	switch (size) {
	case 1: return (uint32_t) (int8_t) p[0];
	case 2: memcpy(&half, p, 2); return (uint32_t) half;
	default: memcpy(&word, p, 4); return word;
	}
}

// `more` is the bit that comes with the operand's first byte (MAME's modm). False for what there isn't
static inline bool v60Operand(const uint8_t* p, bool more, uint32_t pc, unsigned size, struct V60Operand* o) {
	unsigned const high = p[0] >> 5, low = p[0] & 31, bytes = 1u << (high & 3);
	*o = (struct V60Operand) { .kind = V60_MEM, .base = (uint8_t) low, .index = V60_NONE, .length = 1 };
	if (!more) {
		if (high < 7) {
			o->kind = high < 4 ? V60_MEM : V60_IND;
			if (high != 3) {
				unsigned const n = high < 4 ? bytes : 1u << (high - 4);
				o->by = v60Bytes(p + 1, n), o->length = (uint8_t) (1 + n);
			}
			return true;
		}
		o->base = V60_NONE;
		if (low < 16) {
			o->kind = V60_IMM, o->by = low;
			return true;
		} else if (low == 20) {
			o->kind = V60_IMM, o->by = v60Bytes(p + 1, size), o->length = (uint8_t) (1 + size);
			return size <= 4;
		}
		unsigned const n = (low & 3) == 3 ? 4 : 1u << (low & 3);
		if (low < 20 || (low >= 24 && low < 28)) {
			o->kind = low < 20 ? V60_MEM : V60_IND;
			o->by = v60Bytes(p + 1, n) + ((low & 3) == 3 ? 0 : pc), o->length = (uint8_t) (1 + n);
			return true;
		} else if (low >= 28 && low < 31) {
			o->kind = V60_IND, o->by = v60Bytes(p + 1, n) + pc, o->then = v60Bytes(p + 1 + n, n), o->length = (uint8_t) (1 + 2 * n);
			return true;
		}
		return false;
	}
	switch (high) {
	case 0: case 1: case 2:
		o->kind = V60_IND, o->by = v60Bytes(p + 1, bytes), o->then = v60Bytes(p + 1 + bytes, bytes), o->length = (uint8_t) (1 + 2 * bytes);
		return true;
	case 3: o->kind = V60_REG; return true;
	case 4: o->kind = V60_INC; return true;
	case 5: o->kind = V60_DEC; return true;
	case 6: {
		unsigned const mode = p[1] >> 5, n = (mode & 3) == 3 ? 0 : 1u << (mode & 3);
		o->index = (uint8_t) low, o->base = p[1] & 31;
		if (mode < 7) {
			o->kind = mode < 4 ? V60_MEM : V60_IND;
			o->by = n ? v60Bytes(p + 2, n) : 0, o->length = (uint8_t) (2 + n);
			return true;
		}
		unsigned const which = p[1] & 7, m = (which & 3) == 3 ? 4 : 1u << (which & 3);
		if (!(p[1] & 16) || which > 3) {
			return false;
		}
		o->kind = p[1] & 8 ? V60_IND : V60_MEM, o->base = V60_NONE;
		o->by = v60Bytes(p + 2, m) + ((which & 3) == 3 ? 0 : pc), o->length = (uint8_t) (2 + m);
		return true;
	}
	default: return false;
	}
}

static inline bool v60Writes(unsigned kind) {  // b, or the only operand
	return kind != V60_CMP && kind != V60_TEST1 && kind != V60_TEST;
}

static inline void v60Decode(const uint8_t* p, uint32_t pc, struct V60Inst* i) {
	static const uint8_t twos[0x40] = {  // from 80 on
		V60_ADD, V60_MUL, V60_ADD, V60_MUL, V60_ADD, V60_MUL, 0, V60_TEST1, V60_OR, V60_STEP, V60_OR, V60_STEP, V60_OR, V60_STEP, 0, 0,
		V60_STEP, V60_MULU, V60_STEP, V60_MULU, V60_STEP, V60_MULU, 0, V60_SET1, V60_STEP, V60_STEP, V60_STEP, V60_STEP, V60_STEP, V60_STEP, 0, 0,
		V60_AND, V60_STEP, V60_AND, V60_STEP, V60_AND, V60_STEP, 0, V60_CLR1, V60_SUB, V60_SHL, V60_SUB, V60_SHL, V60_SUB, V60_SHL, 0, 0,
		V60_XOR, V60_STEP, V60_XOR, V60_STEP, V60_XOR, V60_STEP, 0, V60_NOT1, V60_CMP, V60_SHA, V60_CMP, V60_SHA, V60_CMP, V60_SHA, 0, 0,
	};
	static const uint8_t ones[0x30] = {  // from D0 on
		V60_DOWN, V60_DOWN, V60_DOWN, V60_DOWN, V60_DOWN, V60_DOWN, V60_JMP, V60_JMP, V60_UP, V60_UP, V60_UP, V60_UP, V60_UP, V60_UP, V60_PREPARE, V60_PREPARE,
		0, 0, V60_RET, V60_RET, V60_POPM, V60_POPM, V60_POP, V60_POP, V60_JSR, V60_JSR, 0, 0, V60_PUSHM, V60_PUSHM, V60_PUSH, V60_PUSH,
		V60_TEST, V60_TEST, V60_TEST, V60_TEST, V60_TEST, V60_TEST,
	};
	unsigned const op = p[0];
	*i = (struct V60Inst) { .pc = pc, .to = 1, .kind = V60_OTHER, .size = 4, .from = 4, .length = 1 };
	if (op >= 0x60 && op < 0x80) {
		unsigned const n = op < 0x70 ? 1 : 2;
		i->cond = op & 15, i->length = (uint8_t) (1 + n), i->to = pc + v60Bytes(p + 1, n);
		i->kind = i->cond == V60_ALWAYS ? V60_BR : i->cond == V60_NEVER ? V60_OTHER : V60_BCC;
		return;
	} else if (op == 0xC6 || op == 0xC7) {
		static const uint8_t conds[8] = { V60_V, V60_L, V60_E, V60_NH, V60_N, V60_ALWAYS, V60_LT, V60_LE };
		i->a = (struct V60Operand) { .kind = V60_REG, .base = p[1] & 31, .index = V60_NONE, .length = 1 };
		i->cond = conds[p[1] >> 5] ^ (op & 1), i->length = 4, i->to = pc + v60Bytes(p + 2, 2);
		i->kind = i->cond == V60_NEVER ? V60_TB : V60_DBCC;
		return;
	} else if (op >= 0xD0) {
		i->kind = ones[op - 0xD0];
		i->size = i->from = op < 0xD6 || (op >= 0xD8 && op < 0xDE) || op >= 0xF0 ? (uint8_t) (1 << (op >> 1 & 3)) : op == 0xD6 || op == 0xD7 || op == 0xE8 || op == 0xE9 ? 1 : 4;
		if (op >= 0xD8 && op < 0xDE) {
			i->size = i->from = (uint8_t) (1 << ((op - 0xD8) >> 1));
		}
		if (i->kind && (!v60Operand(p + 1, op & 1, pc, i->size, &i->a) || ((i->kind == V60_JMP || i->kind == V60_JSR || i->kind == V60_UP || i->kind == V60_DOWN
			|| i->kind == V60_POP) && i->a.kind == V60_IMM) || ((i->kind == V60_JMP || i->kind == V60_JSR) && i->a.kind == V60_REG))) {
			i->kind = V60_OTHER;
		}
		i->length = (uint8_t) (1 + i->a.length);
		return;
	}
	switch (op) {
	case 0x48: i->kind = V60_BSR, i->length = 3, i->to = pc + v60Bytes(p + 1, 2); return;
	case 0xCA: i->kind = V60_RSR; return;
	case 0xCC: i->kind = V60_DISPOSE; return;
	case 0x00: case 0xCD: i->kind = V60_NOP; return;  // (HALT does nothing here, either)
	case 0x09: i->kind = V60_MOV, i->size = i->from = 1; break;
	case 0x1B: i->kind = V60_MOV, i->size = i->from = 2; break;
	case 0x2D: i->kind = V60_MOV; break;
	case 0x0A: i->kind = V60_MOV, i->size = 2, i->from = 1, i->sign = true; break;
	case 0x0B: i->kind = V60_MOV, i->size = 2, i->from = 1; break;
	case 0x0C: i->kind = V60_MOV, i->from = 1, i->sign = true; break;
	case 0x0D: i->kind = V60_MOV, i->from = 1; break;
	case 0x1C: i->kind = V60_MOV, i->from = 2, i->sign = true; break;
	case 0x1D: i->kind = V60_MOV, i->from = 2; break;
	case 0x38: case 0x3A: case 0x3C: i->kind = V60_NOT, i->size = i->from = (uint8_t) (1 << (op >> 1 & 3)); break;
	case 0x39: case 0x3B: case 0x3D: i->kind = V60_NEG, i->size = i->from = (uint8_t) (1 << (op >> 1 & 3)); break;
	case 0x40: case 0x42: case 0x44: i->kind = V60_MOVEA, i->from = (uint8_t) (1 << (op >> 1 & 3)); break;
	case 0x49: i->kind = V60_CALL, i->from = 1; break;
	default:
		if (op < 0x80 || op >= 0xC0 || !twos[op - 0x80]) {
			return;
		}
		i->kind = twos[op - 0x80];
		i->size = i->from = op & 7 ? (uint8_t) (1 << (op >> 1 & 3)) : 1;
		if ((op & 7) == 7) {
			i->size = i->from = 4;
		} else if (op & 1 && (op & 8)) {         // shifts and turns: the count is a byte
			i->from = 1;
		}
		break;
	}
	// Two operands: both as modes, or one of them a register
	unsigned const how = p[1];
	bool good;
	if (how & 0x80) {
		good = v60Operand(p + 2, how & 0x40, pc, i->from, &i->a) && v60Operand(p + 2 + i->a.length, how & 0x20, pc, i->size, &i->b);
		i->length = (uint8_t) (2 + i->a.length + i->b.length);
	} else {
		struct V60Operand* const mode = how & 0x20 ? &i->a : &i->b;
		*(how & 0x20 ? &i->b : &i->a) = (struct V60Operand) { .kind = V60_REG, .base = how & 31, .index = V60_NONE };
		good = v60Operand(p + 2, how & 0x40, pc, how & 0x20 ? i->from : i->size, mode);
		i->length = (uint8_t) (2 + mode->length);
	}
	if (!good || (i->b.kind == V60_IMM && v60Writes(i->kind) && i->kind != V60_CALL)
		|| ((i->kind == V60_MOVEA || i->kind == V60_CALL) && (i->a.kind == V60_REG || i->a.kind == V60_IMM || (i->kind == V60_CALL && i->b.kind == V60_REG)))) {
		i->kind = V60_OTHER;
	}
	if (i->kind == V60_CALL && i->b.kind == V60_IMM) {
		i->kind = V60_OTHER;
	}
}

#endif
