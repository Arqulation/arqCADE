/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The 68020's recompiler, laid out as arqGBA's is (see sh3jit.h, e132jit.h and m20jit.h, whose pieces these are): blocks that count their own clocks, a
// careful copy of a block that looks for what is due before each instruction, links between blocks, a map of the memory that code was compiled from, and
// removed blocks that come back with their code. The processor itself (Arqulators' cpu/m68020) runs what isn't compiled, and any instruction that finds
// something else than plain memory, before that one has changed anything. The loops that only wait are cpu68020.c's: it knows how to pass them over. The
// processor ends up the same with the recompiler or without.
//
// ARQCADE_JIT=0 turns it off; ARQCADE_JITSTATS=1 tells what it did.

#ifndef ARQCADE_M20JIT_H
#define ARQCADE_M20JIT_H

#include "m68020.h"

#include <stdbool.h>
#include <stdint.h>

#ifdef __APPLE__
#include <TargetConditionals.h>
#endif
#if (defined(__aarch64__) || defined(__x86_64__)) && !defined(_WIN32) && (!defined(__APPLE__) || TARGET_OS_OSX)
#define M20_JIT 1
#else
#define M20_JIT 0
#endif

enum { M20_MAP_SHIFT = 6, M20_MAP = 0x10000 };  // a byte of the map stands for 64 bytes of the host's memory; it starts again after 4 MiB

// What the recompiler needs of the processor that runs (cpu68020.c)
struct M20Host {
	struct M68020* cpu;              // which it works on in place
	const uint8_t* const* read;      // by the 4 KiB; words in the host's order
	uint8_t* const* write;
	unsigned reach;                  // address lines
	const void* id;                  // the processor whose turn it is: each keeps its blocks
	// One instruction at PC, with `room` clocks left. Gives what is left then; leaves: an interrupt can be taken, or the processor has stopped
	int32_t (*step)(int32_t room, bool* leaves);
	// A read of what isn't plain memory, at the clock that `room` stands for then. If compiled code has to leave, the instruction is run once more, by step:
	// its read gives the value of `again` then, and asks nobody
	uint32_t (*load)(uint32_t address, unsigned size, int32_t* room, bool* leaves);
	void (*again)(uint32_t value);
};

extern bool m20JitOn;                // (to be turned off by the tests)
extern bool m20PatchAll;             // (for the tests: all numbers in a program that may change are read as it runs)
extern bool m20Fresh;                // (for the tests: a program that writes over the longword that it is in doesn't go on with the old one)
extern const uint8_t* m20Code;       // nonzero where code may have been compiled from; never NULL
static inline bool m20CodeAt(const uint8_t* at) {
	return m20Code[(uintptr_t) at >> M20_MAP_SHIFT & (M20_MAP - 1)];
}

#if M20_JIT
bool m20JitTurn(const struct M20Host* h); // it's this processor's turn: before anything else. False if there is no recompiler
bool m20JitRun(const struct M20Host* h, int32_t* room);  // from PC on, which was jumped to; false if the processor itself has to go on
void m20JitWritten(const uint8_t* at, unsigned size);
// Loops back to `pc` that may only wait are the processor's own, which knows how to pass them over (cpum20.c):
bool m20JitWaits(uint32_t pc);       // is there one?
void m20JitWaited(uint32_t pc);      // turns of it were passed over
void m20JitBusy(uint32_t pc);        // it does something: to be compiled, as others are
void m20JitLoaded(void);             // the memory may be another
void m20JitForget(void);
#else
static inline bool m20JitTurn(const struct M20Host* h) { (void) h; return false; }
static inline bool m20JitRun(const struct M20Host* h, int32_t* room) { (void) h, (void) room; return false; }
static inline void m20JitWritten(const uint8_t* at, unsigned size) { (void) at, (void) size; }
static inline bool m20JitWaits(uint32_t pc) { (void) pc; return false; }
static inline void m20JitWaited(uint32_t pc) { (void) pc; }
static inline void m20JitBusy(uint32_t pc) { (void) pc; }
static inline void m20JitLoaded(void) { }
static inline void m20JitForget(void) { }
#endif

#endif
