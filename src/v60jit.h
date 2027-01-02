/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The V60's and V70's recompiler, laid out as arqGBA's is (see sh3jit.h and e132jit.h, whose pieces these are): blocks that count their own clocks, a
// careful copy of a block that looks for what is due before each instruction, links between blocks, a map of the memory that code was compiled from, and
// removed blocks that come back with their code. The processor itself (Arqulators' cpu/v60) runs what isn't compiled, and any instruction that finds
// something else than plain memory, before that one has changed anything. The loops that only wait are cpuv60.c's: it knows how to pass them over. The
// processor ends up the same with the recompiler or without.
//
// ARQCADE_JIT=0 turns it off; ARQCADE_JITSTATS=1 tells what it did.

#ifndef ARQCADE_V60JIT_H
#define ARQCADE_V60JIT_H

#include "v60.h"

#include <stdbool.h>
#include <stdint.h>

#ifdef __APPLE__
#include <TargetConditionals.h>
#endif
#if (defined(__aarch64__) || defined(__x86_64__)) && !defined(_WIN32) && (!defined(__APPLE__) || TARGET_OS_OSX)
#define V60_JIT 1
#else
#define V60_JIT 0
#endif

enum { V60_MAP_SHIFT = 6, V60_MAP = 0x10000 };  // a byte of the map stands for 64 bytes of the host's memory; it starts again after 4 MiB

// What the recompiler needs of the processor that runs (cpuv60.c)
struct V60Host {
	struct V60* cpu;                 // which it works on in place; icount is right whenever anything outside of compiled code runs
	const uint8_t* const* read;      // by the 4 KiB
	uint8_t* const* write;
	unsigned reach;                  // address lines
	const void* id;                  // the processor whose turn it is: each keeps its blocks
	uint32_t (*load)(uint32_t address, unsigned size);               // an access as an instruction makes it, to whatever is there
	void (*store)(uint32_t address, uint32_t data, unsigned size);
	void (*again)(uint32_t value);   // the next step's first load that isn't of plain memory has been made, and gave this
	void (*step)(void);              // one instruction at PC, with its clocks and a look at the interrupt line behind it
};

extern bool v60JitOn;                // (to be turned off by the tests)
extern const uint8_t* v60Code;       // nonzero where code may have been compiled from; never NULL
static inline bool v60CodeAt(const uint8_t* at) {
	return v60Code[(uintptr_t) at >> V60_MAP_SHIFT & (V60_MAP - 1)];
}

#if V60_JIT
bool v60JitTurn(const struct V60Host* h); // it's this processor's turn: before anything else. False if there is no recompiler
bool v60JitRun(const struct V60Host* h);  // from PC on; false if the processor itself has to go on
void v60JitWritten(const uint8_t* at, unsigned size);
// Loops back to `pc` that may only wait are the processor's own, which knows how to pass them over (cpuv60.c):
bool v60JitWaits(uint32_t pc);       // is there one?
void v60JitWaited(uint32_t pc);      // turns of it were passed over
void v60JitBusy(uint32_t pc);        // it does something: to be compiled, as others are
void v60JitLoaded(void);             // the memory may be another
void v60JitForget(void);
#else
static inline bool v60JitTurn(const struct V60Host* h) { (void) h; return false; }
static inline bool v60JitRun(const struct V60Host* h) { (void) h; return false; }
static inline void v60JitWritten(const uint8_t* at, unsigned size) { (void) at, (void) size; }
static inline bool v60JitWaits(uint32_t pc) { (void) pc; return false; }
static inline void v60JitWaited(uint32_t pc) { (void) pc; }
static inline void v60JitBusy(uint32_t pc) { (void) pc; }
static inline void v60JitLoaded(void) { }
static inline void v60JitForget(void) { }
#endif

#endif
