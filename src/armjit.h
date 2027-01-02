/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The ARM946E-S's recompiler, laid out as arqGBA's is (see e132jit.h, whose pieces these are): blocks that count their own clocks, a careful copy of a
// block that looks for what is due before every instruction, links between blocks, a map of the memory that code was compiled from, and removed blocks that
// come back with their code. Which instructions are compiled follows arqNDS's. The rest are handed to the exact processor (cpuarm.inc) one by one from
// inside of a block, and so are the loops that only wait: it knows how to pass them over. The processor ends up the same with the recompiler or without.
//
// ARQCADE_JIT=0 turns it off; ARQCADE_JITSTATS=1 tells what it did.

#ifndef ARQCADE_ARMJIT_H
#define ARQCADE_ARMJIT_H

#include "cpuarm.h"

#ifdef __APPLE__
#include <TargetConditionals.h>
#endif
#if (defined(__aarch64__) || defined(__x86_64__)) && !defined(_WIN32) && (!defined(__APPLE__) || TARGET_OS_OSX)
#define ARM_JIT 1
#else
#define ARM_JIT 0
#endif

enum { ARM_MAP_SHIFT = 6, ARM_MAP = 0x10000 };  // a byte of the map stands for 64 bytes of memory that can be written; it starts again after 4 MiB
extern uint8_t* armCode;                        // nonzero where code may have been compiled from; never NULL
extern bool armJitOn;                           // (to be turned off by the tests)
static inline unsigned armCodeAt(uint32_t at) {
	return at >> ARM_MAP_SHIFT & (ARM_MAP - 1);
}

#if ARM_JIT
bool armJitRun(struct ArcArm* p, const struct ArcArmBus* b, bool* ran);  // false if the exact one has to go on
void armJitWritten(uint32_t at, unsigned size);
void armJitWaited(uint32_t pc);                 // rounds of the loop there were passed over
void armJitLoaded(void);                        // the memory may be another, or elsewhere
void armJitForget(void);
#else
static inline bool armJitRun(struct ArcArm* p, const struct ArcArmBus* b, bool* ran) { (void) p, (void) b, (void) ran; return false; }
static inline void armJitWritten(uint32_t at, unsigned size) { (void) at, (void) size; }
static inline void armJitWaited(uint32_t pc) { (void) pc; }
static inline void armJitLoaded(void) { }
static inline void armJitForget(void) { }
#endif

// The exact processor's, for compiled code
struct Inst;
int64_t armLimit(void);                         // when the run ends
bool armDue(void);                              // an interrupt comes before the next instruction
uint32_t armLoad(uint32_t address, int size, uint32_t pc, int64_t clock);
void armStore(uint32_t address, uint32_t data, int size, uint32_t pc, int64_t clock);
uint32_t armOpcode(uint32_t pc, bool thumb);    // as it is in memory
bool armExecute(const struct Inst* in, int64_t* clock);  // an instruction whose condition is met; false if it isn't simply the next one's turn
int armTakes(const struct Inst* in);            // how long, but for multiplications

#endif
