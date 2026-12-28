/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The 68020's instructions, taken apart ahead of time for its recompiler, with the clocks that each takes besides its bus cycles. Only what programs use
// often: the rest is M20C_STEP or M20C_OTHER, for the processor itself (Arqulators' cpu/m68020, whose clocks these are).

#ifndef ARQCADE_M20CODE_H
#define ARQCADE_M20CODE_H

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

enum { M20C_LONGEST = 14, M20C_NONE = 0xFF };  // the bytes that have to be there for an instruction

// Where an operand is. Registers are 0 to 15: D0 to D7, A0 to A7
struct M20Operand {
	enum {
		M20C_REG,        // in register `reg`
		M20C_IMM,        // it is `by`, clipped to its size
		M20C_MEM,        // at reg + by + index << shift; without either register where they are M20C_NONE
		M20C_INC,        // at reg, which then goes on by `step`
		M20C_DEC,        // at reg, once that has gone back by `step`
	} kind;
	uint8_t reg, index, shift, step;
	bool wide;           // the index is a longword; or else a word with its sign
	uint32_t by;
	uint8_t field, bytes;  // where `by` is in the instruction, if it is there as it is (bytes is 0 otherwise)
	bool live;           // it is to be read there each time, as the program changes it (this is the recompiler's)
};

enum M20Kind {
	M20C_OTHER,          // unknown here, with no length: it ends a block
	M20C_STEP,           // unknown but for its length: it goes on behind it, unless it traps
	M20C_MOVE,           // a to b, with flags
	M20C_MOVEA,          // a, with its sign, to b
	M20C_ADD, M20C_SUB, M20C_AND, M20C_OR, M20C_EOR, M20C_CMP,  // b with a
	M20C_ADDA, M20C_SUBA, M20C_CMPA,                            // the same on an address register: a with its sign. Only the last has flags
	M20C_TST, M20C_CLR, M20C_NEG, M20C_NEGX, M20C_NOT,          // b
	M20C_EXT,            // b, from `from` bytes
	M20C_SWAP, M20C_EXG, // b; a and b
	M20C_ADDX, M20C_SUBX,
	M20C_BTST, M20C_BCHG, M20C_BCLR, M20C_BSET,                 // b's bit a
	M20C_ASR, M20C_ASL, M20C_LSR, M20C_LSL, M20C_ROXR, M20C_ROXL, M20C_ROR, M20C_ROL,  // b by a
	M20C_MULU, M20C_MULS,                                       // b by a, both words
	M20C_LEA, M20C_PEA,  // a's address, to b or the stack
	M20C_SCC,            // b
	M20C_LINK, M20C_UNLK,                                       // b; by `list`
	M20C_STORES, M20C_LOADS,                                    // the registers of `list` to b, or from a
	M20C_NOP,
	// What follows ends a block, or may
	M20C_BCC,            // to `to`, on `cond`; `more` clocks if it does
	M20C_DBCC,           // to `to` unless `cond`, or once b's word has run out; `more` clocks then
	M20C_BRA, M20C_BSR, M20C_JMP, M20C_JSR, M20C_RTS,
};

struct M20Inst {
	uint32_t pc, to, list;
	uint8_t kind, size, from, cond, length;
	uint8_t clocks;      // of its own, however it goes on;
	uint8_t more;        // and these besides
	struct M20Operand a, b;
};

struct M20Reader {
	const uint8_t* p;    // words in the host's order, as the 68000s' memory is
	uint32_t pc, at;
	unsigned more;       // clocks that the longer forms of an index take besides the table's
	bool bad, full;      // full: there was such a one
};

static inline uint32_t m20cWord(struct M20Reader* r) {
	uint16_t w;
	memcpy(&w, r->p + r->at, 2);
	r->at += 2;
	return w;
}

static inline uint32_t m20cLong(struct M20Reader* r) {
	uint32_t const high = m20cWord(r);
	return high << 16 | m20cWord(r);
}

static inline uint32_t m20cNumber(struct M20Reader* r, unsigned size) {
	uint32_t const v = size == 4 ? m20cLong(r) : m20cWord(r);
	return size == 1 ? v & 0xFF : v;
}

// The columns of cpu/m68020's clocks: 12 is what there isn't
static inline unsigned m20cMode(unsigned mode, unsigned n) {
	return mode < 7 ? mode : n < 5 ? 7 + n : 12;
}

static inline void m20cOperand(struct M20Reader* r, unsigned mode, unsigned n, unsigned size, struct M20Operand* o) {
	unsigned const column = m20cMode(mode, n);
	uint32_t const here = r->pc + r->at;     // what is relative to the program is so to its own extension word
	*o = (struct M20Operand) { .kind = M20C_MEM, .reg = (uint8_t) (8 + n), .index = M20C_NONE, .step = (uint8_t) (size == 1 && n == 7 ? 2 : size) };
	unsigned const field = r->at;
	switch (column) {
	case 0: o->kind = M20C_REG, o->reg = (uint8_t) n; break;
	case 1: o->kind = M20C_REG; break;
	case 2: break;
	case 3: o->kind = M20C_INC; break;
	case 4: o->kind = M20C_DEC; break;
	case 5: o->by = (uint32_t) (int16_t) m20cWord(r); break;
	case 7: o->reg = M20C_NONE, o->by = (uint32_t) (int16_t) m20cWord(r); break;
	case 8: o->reg = M20C_NONE, o->by = m20cLong(r); break;
	case 9: o->reg = M20C_NONE, o->by = here + (uint32_t) (int16_t) m20cWord(r); break;
	case 6: case 10: {
		uint32_t const w = m20cWord(r);
		o->index = (uint8_t) (w >> 12), o->wide = w >> 11 & 1, o->shift = w >> 9 & 3;
		o->by = (uint32_t) (int8_t) w;
		if (w & 0x100) {
			r->full = true, r->bad |= w & 7;  // (those by way of memory are the processor's own)
			unsigned const bytes = (w & 0x30) == 0x20 ? 2 : (w & 0x30) == 0x30 ? 4 : 0;
			o->by = bytes == 2 ? (uint32_t) (int16_t) m20cWord(r) : bytes ? m20cLong(r) : 0;
			r->more += bytes == 2 ? 2 : bytes ? 6 : 0;
			o->index = w & 0x40 ? M20C_NONE : o->index;
			if (w & 0x80) {
				o->reg = M20C_NONE;
				break;
			}
		}
		if (column == 10) {
			o->reg = M20C_NONE, o->by += here;
		}
		break;
	}
	case 11: o->kind = M20C_IMM, o->by = m20cNumber(r, size); break;
	default: r->bad = true;
	}
	if (column == 5 || column == 7 || column == 8 || column == 11) {
		o->field = (uint8_t) field, o->bytes = (uint8_t) (r->at - field);
	}
}

static const uint8_t m20cClocks[5][12] = {   // fetched; fetched behind a word, or a longword; its address; that behind a word. (Its sixth is with JMP)
	{ 0, 0, 1, 1, 2, 2, 4, 1, 1, 2, 4, 2 }, { 2, 0, 1, 3, 2, 2, 6, 2, 3, 2, 6, 4 }, { 4, 0, 1, 5, 4, 4, 8, 4, 5, 4, 8, 6 },
	{ 0, 0, 2, 2, 2, 2, 4, 2, 4, 2, 4, 0 }, { 2, 0, 2, 4, 2, 4, 6, 4, 4, 4, 6, 0 },
};
enum { M20C_FETCH, M20C_FETCHW, M20C_FETCHL, M20C_WHERE, M20C_WHEREW };

// Kinds of places, by column
enum { M20C_DATA = 0xFFD, M20C_ALL = 0xFFF, M20C_CHANGED = 0x1FD, M20C_MEMORY = 0x1FC, M20C_CONTROL = 0x7E4, M20C_PLACES = 0x1E4 };

static inline void m20cDecode(const uint8_t* p, uint32_t pc, struct M20Inst* i) {
	static const uint8_t sizes[4] = { 1, 2, 4, 0 };
	struct M20Reader r = { .p = p, .pc = pc };
	uint32_t const op = m20cWord(&r);
	unsigned const mode = op >> 3 & 7, n = op & 7, x = op >> 9 & 7, column = m20cMode(mode, n), size = sizes[op >> 6 & 3];
	bool const inMemory = column >= 2 && column <= 10;
	struct M20Operand const dx = { .kind = M20C_REG, .reg = (uint8_t) x, .index = M20C_NONE }, dy = { .kind = M20C_REG, .reg = (uint8_t) n, .index = M20C_NONE };
	struct M20Operand const ax = { .kind = M20C_REG, .reg = (uint8_t) (8 + x), .index = M20C_NONE }, ay = { .kind = M20C_REG, .reg = (uint8_t) (8 + n), .index = M20C_NONE };
	struct M20Operand const quick = { .kind = M20C_IMM, .by = ((x - 1) & 7) + 1, .reg = M20C_NONE, .index = M20C_NONE };
	unsigned kind = M20C_OTHER, places = 0, clocks = 0;
	*i = (struct M20Inst) { .pc = pc, .size = (uint8_t) size, .a = quick, .b = dy };
#define PLACE(o, bytes) m20cOperand(&r, mode, n, (bytes), &(o))
#define TIME(way) (column < 12 ? m20cClocks[way][column] + (column == 11 && i->size == 4 && (way) < M20C_WHERE ? 2u : 0u) + (r.full && (way) >= M20C_WHERE ? 2u : 0u) : 0u)
#define CHANGE(way) (inMemory ? TIME(way) + 1 : ((way) != M20C_FETCH ? TIME(way) : 0) + 2)
	switch (op >> 12) {
	case 0: {
		static const uint8_t kinds[8] = { M20C_OR, M20C_AND, M20C_SUB, M20C_ADD, 0, M20C_EOR, M20C_CMP, 0 };
		static const uint8_t bits[4] = { M20C_BTST, M20C_BCHG, M20C_BCLR, M20C_BSET };
		bool const byRegister = op & 0x100;
		if (byRegister || x == 4) {
			if (byRegister && mode == 1) {   // MOVEP
				(void) m20cWord(&r);
				kind = M20C_STEP, places = M20C_ALL;
				break;
			}
			kind = bits[op >> 6 & 3];
			places = kind != M20C_BTST ? M20C_CHANGED : byRegister ? M20C_DATA : M20C_DATA & ~0x800;
			i->a = dx;
			if (!byRegister) {
				i->a = quick, i->a.by = m20cWord(&r);
			}
			i->size = column ? 1 : 4;
			PLACE(i->b, 1);
			unsigned const way = byRegister ? M20C_FETCH : M20C_FETCHW;
			clocks = !column ? 4 : TIME(way) + (kind == M20C_BTST ? 4 : 1);
		} else if (size && kinds[x]) {
			kind = kinds[x], places = kind == M20C_CMP ? M20C_CHANGED | 0x600 : M20C_CHANGED;
			i->a.by = m20cNumber(&r, size), i->a.field = 2, i->a.bytes = size == 4 ? 4 : 2;
			PLACE(i->b, size);
			unsigned const way = size == 4 ? M20C_FETCHL : M20C_FETCHW;
			clocks = kind == M20C_CMP ? TIME(way) + 2 : CHANGE(way);
		}
		break;
	}
	case 1: case 2: case 3: {
		unsigned const to = op >> 6 & 7, target = m20cMode(to, x);
		i->size = op >> 12 == 1 ? 1 : op >> 12 == 2 ? 4 : 2;
		kind = to == 1 ? M20C_MOVEA : M20C_MOVE, places = i->size == 1 ? M20C_DATA : M20C_ALL;
		if ((to == 1 && i->size == 1) || target > 8) {
			kind = M20C_OTHER;
			break;
		}
		PLACE(i->a, i->size);
		clocks = TIME(M20C_FETCH);
		r.full = false;
		m20cOperand(&r, to, x, i->size, &i->b);
		r.more += r.full;
		bool const kept = !inMemory;
		clocks += to < 2 ? 2 : target == 8 ? 2 + kept : target == 6 ? (column < 2 ? 4 : 2) : !kept ? 0 : target == 4 || target == 5 ? 2 : 1;
		break;
	}
	case 4:
		if (op & 0x100) {
			if ((op & 0x1C0) == 0x1C0 && column) {
				kind = M20C_LEA, places = M20C_CONTROL, i->b = ax, i->size = 4;
				PLACE(i->a, 4);
				clocks = TIME(M20C_WHERE) + 2;
			} else if ((op & 0xFF8) == 0x9C0) {
				kind = M20C_EXT, places = M20C_ALL, i->size = 4, i->from = 1, clocks = 4;
			}
			break;
		}
		if (size && (x < 4 || x == 5)) {
			static const uint8_t kinds[6] = { M20C_NEGX, M20C_CLR, M20C_NEG, M20C_NOT, 0, M20C_TST };
			kind = kinds[x], places = kind != M20C_TST ? M20C_CHANGED : size == 1 ? M20C_DATA : M20C_ALL;
			PLACE(i->b, size);
			clocks = kind == M20C_TST ? TIME(M20C_FETCH) + 2 : !column ? 2 : (kind == M20C_CLR ? TIME(M20C_WHERE) : TIME(M20C_FETCH)) + 1;
		} else if (x == 4 && (op & 0x80) && !mode) {
			kind = M20C_EXT, places = M20C_ALL, i->size = op & 0x40 ? 4 : 2, i->from = op & 0x40 ? 2 : 1, clocks = 4;
		} else if ((x == 4 || x == 6) && (op & 0x80)) {
			bool const loads = x == 6;
			unsigned const bytes = i->size = op & 0x40 ? 4 : 2;
			kind = loads ? M20C_LOADS : M20C_STORES, places = loads ? M20C_CONTROL | 8 : M20C_PLACES | 0x10;
			i->list = m20cWord(&r);
			PLACE(*(loads ? &i->a : &i->b), bytes);
			clocks = TIME(M20C_WHEREW) + (loads ? 8 + (unsigned) __builtin_popcount(i->list) : 4);
		} else if (x == 6) {                 // MULU.L and so on, DIVU.L and so on
			struct M20Operand o;
			(void) m20cWord(&r);
			PLACE(o, 4);
			kind = M20C_STEP, places = M20C_DATA;
		} else if (x == 4 && (op & 0xC0) == 0x40) {
			if (!mode) {
				kind = M20C_SWAP, places = M20C_ALL, i->size = 4, clocks = 4;
			} else {
				kind = M20C_PEA, places = M20C_CONTROL, i->size = 4;
				PLACE(i->a, 4);
				clocks = TIME(M20C_WHERE) + 2;
			}
		} else if ((op & 0xFF8) == 0xE50 || (op & 0xFF8) == 0x808) {
			kind = M20C_LINK, places = M20C_ALL, i->b = ay, i->size = 4;
			i->list = op & 0x800 && !(op & 0x400) ? m20cLong(&r) : (uint32_t) (int16_t) m20cWord(&r);
			clocks = (op & 0xFF8) == 0x808 ? 3 : 2;
		} else if ((op & 0xFF8) == 0xE58) {
			kind = M20C_UNLK, places = M20C_ALL, i->b = ay, i->size = 4, clocks = 3;
		} else if (op == 0x4E71) {
			kind = M20C_NOP, places = 0x1FFF, clocks = 2;
		} else if (op == 0x4E75) {
			kind = M20C_RTS, places = 0x1FFF, i->size = 4, clocks = 7;
		} else if ((op & 0xF80) == 0xE80) {
			static const uint8_t jump[12] = { 0, 0, 2, 0, 0, 4, 6, 2, 2, 4, 6, 0 };
			kind = op & 0x40 ? M20C_JMP : M20C_JSR, places = M20C_CONTROL, i->size = 4;
			PLACE(i->a, 4);
			clocks = (column < 12 ? jump[column] : 0) + (op & 0x40 ? 4 : 2);
		}
		break;
	case 5:
		if (size) {
			bool const adds = !(op & 0x100);
			if (mode == 1) {
				kind = size == 1 ? M20C_OTHER : adds ? M20C_ADDA : M20C_SUBA, places = M20C_ALL, i->b = ay, i->size = 4, clocks = 2;
				break;
			}
			kind = adds ? M20C_ADD : M20C_SUB, places = M20C_CHANGED;
			PLACE(i->b, size);
			clocks = CHANGE(M20C_FETCH);
		} else if (mode == 1) {
			kind = M20C_DBCC, places = M20C_ALL, i->size = 2, i->cond = op >> 8 & 15, clocks = 6, i->more = 4;
			uint32_t const from = pc + 2;
			i->to = from + (uint32_t) (int16_t) m20cWord(&r);
		} else {
			kind = M20C_SCC, places = M20C_CHANGED, i->size = 1, i->cond = op >> 8 & 15;
			PLACE(i->b, 1);
			clocks = !column ? 4 : TIME(M20C_WHERE) + 3;
		}
		break;
	case 6: {
		unsigned const cond = op >> 8 & 15, by = op & 0xFF;
		uint32_t const from = pc + 2;
		i->to = from + (by == 0 ? (uint32_t) (int16_t) m20cWord(&r) : by == 0xFF ? m20cLong(&r) : (uint32_t) (int8_t) by);
		kind = cond == 0 ? M20C_BRA : cond == 1 ? M20C_BSR : M20C_BCC, places = 0x1FFF, i->cond = (uint8_t) cond, i->size = 4;
		clocks = cond == 0 ? 6 : cond == 1 ? 4 : by == 0 || by == 0xFF ? 6 : 4, i->more = (uint8_t) (cond > 1 ? 6 - clocks : 0);
		break;
	}
	case 7:
		if (!(op & 0x100)) {
			kind = M20C_MOVE, places = 0x1FFF, i->size = 4, i->a.by = (uint32_t) (int8_t) op, i->b = dx, clocks = 2;
		}
		break;
	case 8: case 9: case 11: case 12: case 13: {
		static const uint8_t kinds[16] = { [8] = M20C_OR, [9] = M20C_SUB, [11] = M20C_CMP, [12] = M20C_AND, [13] = M20C_ADD };
		unsigned const what = op >> 12;
		bool const logic = what == 8 || what == 12, back = op & 0x100;
		if (!size) {
			i->size = logic ? 2 : back ? 4 : 2;
			places = logic ? M20C_DATA : M20C_ALL;
			PLACE(i->a, i->size);
			if (logic) {
				kind = what == 8 ? M20C_STEP : back ? M20C_MULS : M20C_MULU, i->b = dx, clocks = TIME(M20C_FETCH) + 27;
			} else {
				kind = what == 9 ? M20C_SUBA : what == 11 ? M20C_CMPA : M20C_ADDA, i->b = ax, clocks = TIME(M20C_FETCH) + (what == 11 ? 4 : 2);
			}
		} else if (!back) {
			kind = kinds[what], places = logic || size == 1 ? M20C_DATA : M20C_ALL, i->b = dx;
			PLACE(i->a, size);
			clocks = TIME(M20C_FETCH) + 2;
		} else if (mode > 1 || (what == 11 && !mode)) {
			kind = what == 11 ? M20C_EOR : kinds[what], places = what == 11 ? M20C_CHANGED : M20C_MEMORY, i->a = dx;
			PLACE(i->b, size);
			clocks = CHANGE(M20C_FETCH);
		} else if (what == 9 || what == 13) {
			kind = mode ? M20C_STEP : what == 9 ? M20C_SUBX : M20C_ADDX, places = M20C_ALL, i->a = dy, i->b = dx, clocks = 2;
		} else if (what == 12 && (op & 0xC0) != 0 && (mode ? true : size == 2)) {
			bool const mixed = (op & 0xF8) == 0x88;
			kind = mixed || size == 2 ? M20C_EXG : M20C_OTHER, places = M20C_ALL, i->size = 4, clocks = 2;
			i->a = mixed || !mode ? dx : ax, i->b = mode ? ay : dy;
		} else if (what == 11) {
			kind = M20C_STEP, places = M20C_ALL;  // CMPM
		} else if (size == 1) {
			kind = M20C_STEP, places = M20C_ALL;  // ABCD and SBCD
		}
		break;
	}
	case 14:
		if (size) {
			static const uint8_t kinds[4] = { M20C_ASR, M20C_LSR, M20C_ROXR, M20C_ROR };
			unsigned const what = op >> 3 & 3;
			kind = kinds[what] + (op >> 8 & 1), places = 0x1FFF;
			i->a = op & 0x20 ? dx : quick;
			clocks = what == 1 ? (op & 0x20 ? 6 : 4) : what == 0 && !(op & 0x100) ? 6 : what == 2 ? 12 : 8;
		} else if (op & 0x800) {             // bit fields
			struct M20Operand o;
			bool const changes = x == 5 || x == 6 || x == 7;
			(void) m20cWord(&r);
			PLACE(o, 1);
			kind = M20C_STEP, places = (changes && (op & 0x100 ? x == 7 || x == 5 || x == 6 : true) ? M20C_PLACES : M20C_CONTROL) | 1;
			kind = changes ? M20C_OTHER : kind;
		} else {
			struct M20Operand o;
			PLACE(o, 2);
			kind = M20C_STEP, places = M20C_MEMORY;
		}
		break;
	default: break;
	}
#undef PLACE
#undef TIME
#undef CHANGE
	kind = r.bad || !(places >> column & 1) ? M20C_OTHER : kind;
	i->kind = (uint8_t) kind, i->clocks = (uint8_t) (clocks + r.more), i->length = (uint8_t) (kind == M20C_OTHER ? 0 : r.at);
}

// The bus cycles that it takes, if none of its operands is across two longwords
static inline unsigned m20cCycles(const struct M20Inst* i) {
	bool const a = i->a.kind >= M20C_MEM, b = i->b.kind >= M20C_MEM;
	switch (i->kind) {
	case M20C_MOVE: case M20C_MOVEA: case M20C_CMP: case M20C_BTST: case M20C_TST: case M20C_CLR: case M20C_SCC: return (unsigned) a + b;
	case M20C_LEA: case M20C_JMP: return 0;
	case M20C_PEA: case M20C_LINK: case M20C_UNLK: case M20C_BSR: case M20C_JSR: case M20C_RTS: return 1;
	case M20C_STORES: case M20C_LOADS: return (unsigned) __builtin_popcount(i->list);
	default: return (unsigned) a + 2 * b;
	}
}

#endif
