/* Copyright (c) Christian Brunschen
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 * After MAME 0.289's devices/cpu/es5510/es5510.cpp (BSD-3-Clause); see LICENSES/BSD-3-Clause-MAME.txt. */

// What the ES5510's exact processor (es5510.c), its recompiler's front end (es5510jit.c) and the backend (es5510jit-a64.c) share

#ifndef ARQCADE_ES5510JIT_INTERNAL_H
#define ARQCADE_ES5510JIT_INTERNAL_H

#include "es5510jit.h"

#include <stddef.h>

enum { WORD = 0xFFFFFF, MINUS = 0x800000, MOST = 0x7FFFFF };
enum { NEGATIVE = 0x80, CARRY = 0x40, OVER = 0x20, LESS = 0x10, ZERO = 8, NOT = 4, FLAGS = 0xF8 };
enum { ADD, SUB, ADDU, SUBU, CMP, AND, OR, XOR, ABS, MOV, ASL2, ASL8, LS15, DIFF, ASR, END };
enum { REG = 1, DELAY = 2 };                    // where a result goes
enum { READ, WRITE, DUMP, NOTHING };            // a memory cycle; the last, one with the I/O space that nothing is in
enum { FROM_DELAY, FROM_A, FROM_B, FROM_IO };   // and what its address counts from
enum {
	OUT_RIGHT = 240, OUT_LEFT, SUM_LOW, SUM_HIGH, MEMORY_WORD, LENGTH, BASE_A, BASE_B, BASE, SIGNAL, FLAGS_AT, MASK_AT,
	MINUS_ONE, LEAST, MAXIMUM, NIL
};

struct Step {
	uint8_t a, b, c, d;     // the registers its operands are read from
	uint8_t to, toKind, product, productKind;
	uint8_t op, kind, from;
	uint8_t toWay, productWay;
	bool skips, adds;
	bool plain;             // nobody asks for the flags of its sum
	bool sums, multiplies, fetches;  // somebody asks for its sum, its product, and the word that its memory cycle reads
};
enum { NOWHERE, SIMPLY, SPECIALLY };            // how a register is written: not at all, as it is, or by es5510Special()

// The exact processor's
void es5510Special(struct Es5510* e, unsigned n, int32_t v);
int32_t es5510Operate(unsigned op, int32_t a, int32_t b, unsigned* flags);

static inline unsigned es5510CycleOf(const struct Step* s) {  // the memory cycle as it goes on
	return s->from != FROM_IO || (!s->fetches && s->kind == READ) ? s->kind : s->kind == WRITE ? DUMP : NOTHING;
}

#if ES5510_JIT

enum {
	BLOCKS = 8,
	HOT_ROOM = 96 << 10, COLD_ROOM = 96 << 10,
	COMPILE_AFTER = 32,        // samples with the same program: one that is still being written isn't worth it
	SHORTEST = 4,              // of the programs it takes: what waits from one sample to the next then comes from two steps of the same one
};

// What compiled code counts on besides the program
struct Mode {
	uint8_t memoryShift, productShift, outs, end;
};
struct Block {
	uint64_t program[ES5510_STEPS];
	struct Mode mode;
	bool valid, failed;
	uint64_t used;             // when it was last asked for
	uint8_t *hot, *cold;       // its places
	void (*code)(struct Es5510* e);
};

bool es5510BackendInit(uint8_t** code);     // memory for all blocks
bool es5510BackendCompile(struct Block* b, const struct Step* step);

// Helpers, called from compiled code
uint64_t es5510HelpOperate(uint32_t op, uint32_t a, uint32_t b);  // op: with the flags << 8; gives the result, with the flags after it << 32
uint64_t es5510HelpWrap(uint32_t at, uint32_t length);

#endif
#endif
