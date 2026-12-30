/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// What the TMS32010 recompiler's front end (tms32010jit.c) and its backend (tms32010jit-a64.c) share

#ifndef ARQCADE_TMS32010JIT_INTERNAL_H
#define ARQCADE_TMS32010JIT_INTERNAL_H

#include "tms32010jit.h"

#include <stddef.h>

#if TMS32010_JIT

enum { OVERFLOWS = 0x8000, SATURATES = 0x4000, MASKED = 0x2000, POINTER = 0x0100, PAGE = 0x0001, COUNTS = 0x01FF };  // as in tms32010.c
enum {
	MAX_INSTS = 32,
	WORDS = 0x1000, MODES = 8,
	COMPILE_AFTER = 2,
	CODE_SIZE = 960 << 10,       // (all of it within reach of a conditional branch)
	 SMALL_CODE = 192 << 10,
	HOT_ROOM = 24 << 10, COLD_ROOM = 32 << 10,   // more than a block can need
	BLOCKS = 8192, LINKS = 65536,
};

struct Inst {
	uint16_t pc, op;
	uint16_t next, to;         // the word behind it, as the exact processor counts; and where a branch goes
	uint8_t cost, before;      // before: the cycles of the block up to it
	uint8_t mode, after;       // as it begins, and as it ends
	bool puts;                 // it puts an interrupt off
};
enum { NEXT, LATE, LEFT };     // why compiled code left: for a block that it isn't linked to; it hasn't the time for the block; it was asked to, or the time is up
struct Block {
	uint16_t pc;
	uint8_t mode;
	uint8_t* entry;
	uint8_t* late;             // the branch to its careful copy
	uint8_t* twin;
};
struct Link {
	uint8_t* site;
	struct Block* from;
	uint16_t pc;
	uint8_t kind;
};
struct Jit {
	const uint16_t* program;
	struct Tms32010Bus bus;
	int64_t end;               // when this run is over
	uint8_t *code, *codeEnd;
	uint8_t *start, *hot, *hotEnd, *cold, *coldEnd;
	struct Link links[LINKS];
	struct Block blocks[BLOCKS];
	unsigned linkCount, blockCount;
	struct Block* at[MODES][WORDS];
	uint8_t hits[MODES][WORDS];
	uint16_t copy[WORDS];
	uint32_t inside;           // where the time was up within a block, and then how far the exact processor has come from there: no block begins here
	uint8_t* leave;            // saves the registers and goes back
	uint32_t (*enter)(struct Tms32010* p, void* code, uint32_t room);
	bool ready, killed, changed, stats;
	uint64_t compiled, carefuls, flushes, entries, exact;
};

static inline uint16_t modeBits(unsigned mode) {
	return (uint16_t) ((mode & 1 ? PAGE : 0) | (mode & 2 ? POINTER : 0) | (mode & 4 ? SATURATES : 0));
}
static inline unsigned modeOf(unsigned status) {
	return (status & PAGE ? 1u : 0) | (status & POINTER ? 2u : 0) | (status & SATURATES ? 4u : 0);
}

bool tms32010BackendInit(struct Jit* j, size_t size);
void tms32010BackendCompile(struct Jit* j, struct Block* b, const struct Inst* in, unsigned count, bool careful);  // there is room for it
void tms32010BackendLink(uint8_t* site, const void* to);

#endif
#endif
