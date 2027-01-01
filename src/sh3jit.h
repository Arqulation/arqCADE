/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The SH-3's recompiler, laid out as arqGBA's is (see e132jit.h, whose pieces these are): blocks that count their own clocks, a careful copy of a block that
// looks for what is due wherever the exact processor does, links between blocks, a map of the memory that code was compiled from, and removed blocks that
// come back with their code. The cache is followed line by line, so a program takes as long as it does on the exact processor (cpush3.c), which runs what
// isn't compiled, and the loops that only wait: it knows how to pass them over. The processor ends up the same with the recompiler or without.
//
// A block begins where the exact processor looks around: at a jump's target, or with a line of the cache. Nothing is compiled for the mode that is compared
// with MAME.
//
// ARQCADE_JIT=0 turns it off; ARQCADE_JITSTATS=1 tells what it did.

#ifndef ARQCADE_SH3JIT_H
#define ARQCADE_SH3JIT_H

#include "cpush3.h"

#ifdef __APPLE__
#include <TargetConditionals.h>
#endif
#if (defined(__aarch64__) || defined(__x86_64__)) && !defined(_WIN32) && (!defined(__APPLE__) || TARGET_OS_OSX)
#define SH3_JIT 1
#else
#define SH3_JIT 0
#endif

enum { SH3_MAP_SHIFT = 6, SH3_MAP = 0x10000 };  // a byte of the map stands for 64 bytes of area 3; it starts again after 4 MiB
extern uint8_t* sh3Code;                        // nonzero where code may have been compiled from; never NULL
extern bool sh3JitOn;                           // (to be turned off by the tests)
static inline unsigned sh3CodeAt(uint32_t at) {
	return at >> SH3_MAP_SHIFT & (SH3_MAP - 1);
}

#if SH3_JIT
bool sh3JitRun(struct ArcSh3* p, const struct ArcSh3Bus* b, bool* inside);  // false if the exact one has to go on; inside: within a line
void sh3JitWritten(uint32_t at, unsigned size);
bool sh3JitWorks(void);                         // there is one, and it isn't turned off
bool sh3JitWaits(uint32_t pc);                  // whether a loop from here on is one for the exact processor
void sh3JitWaited(uint32_t pc);                 // rounds of it were passed over
void sh3JitLoaded(void);                        // the memory may be another
void sh3JitForget(void);
#else
static inline bool sh3JitRun(struct ArcSh3* p, const struct ArcSh3Bus* b, bool* inside) { (void) p, (void) b, (void) inside; return false; }
static inline void sh3JitWritten(uint32_t at, unsigned size) { (void) at, (void) size; }
static inline bool sh3JitWorks(void) { return false; }
static inline bool sh3JitWaits(uint32_t pc) { (void) pc; return false; }
static inline void sh3JitWaited(uint32_t pc) { (void) pc; }
static inline void sh3JitLoaded(void) { }
static inline void sh3JitForget(void) { }
#endif

// The exact processor's, for compiled code
int64_t sh3Limit(void);                         // when it has to look around
uint32_t sh3Load(struct ArcSh3* p, uint32_t address, int size, uint32_t pc, int64_t* clock);
void sh3Store(struct ArcSh3* p, uint32_t address, uint32_t data, int size, uint32_t pc, int64_t* clock);
bool sh3Status(struct ArcSh3* p, uint32_t sr);  // SR is loaded, unless it changes the bank of registers: then false
void sh3Line(struct ArcSh3* p, uint32_t pc, int64_t* clock);
void sh3Prefetch(struct ArcSh3* p, uint32_t address, int64_t clock);

#endif
