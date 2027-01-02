/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The Hyperstone's recompiler, laid out as arqGBA's is: blocks that count their own cycles, a careful copy of a block that checks for what is due before
// each instruction, links between blocks, a map of the memory that code was compiled from, removed blocks that come back with their code, and loops that
// only wait passed over. What isn't compiled runs on the exact processor (e132.c), as does the stretch up to an event until a block has earned its careful
// copy. The processor ends up the same with it or without.
//
// ARQCADE_JIT=0 turns it off; ARQCADE_JITSTATS=1 tells what it did.

#ifndef ARQCADE_E132JIT_H
#define ARQCADE_E132JIT_H

#include "e132.h"

#ifdef __APPLE__
#include <TargetConditionals.h>
#endif
#if (defined(__aarch64__) || defined(__x86_64__)) && !defined(_WIN32) && (!defined(__APPLE__) || TARGET_OS_OSX)
#define E132_JIT 1
#else
#define E132_JIT 0
#endif

enum { E132_MAP_SHIFT = 6, E132_MAP = 0x10000 };  // a byte of the map stands for this many bits of the host's address
extern uint8_t* e132Code;                         // nonzero where code may have been compiled from; never NULL
extern bool e132JitOn;                            // for the tests
static inline unsigned e132CodeAt(const void* at) {
	return (unsigned) ((uintptr_t) at >> E132_MAP_SHIFT) & (E132_MAP - 1);
}

#if E132_JIT
bool e132JitRun(struct E132* p, struct E132Bus* b);  // from where the processor is; false if the exact one has to go on
void e132JitWritten(const void* at, unsigned size);
void e132JitNext(uint32_t pc);                       // where the exact one got to without a branch, or 1
void e132JitMapped(uint32_t page);
void e132JitLoaded(void);                            // the memory may be another
void e132JitForget(void);
#else
static inline bool e132JitRun(struct E132* p, struct E132Bus* b) { (void) p, (void) b; return false; }
static inline void e132JitWritten(const void* at, unsigned size) { (void) at, (void) size; }
static inline void e132JitNext(uint32_t pc) { (void) pc; }
static inline void e132JitMapped(uint32_t page) { (void) page; }
static inline void e132JitLoaded(void) { }
static inline void e132JitForget(void) { }
#endif

// The exact processor's, for compiled code
int64_t e132Limit(void);                             // when it has to look around
uint32_t e132ReadOutside(struct E132* p, uint32_t pc, uint32_t at, unsigned size);
void e132WriteOutside(struct E132* p, uint32_t pc, uint32_t at, uint32_t data, unsigned size);
bool e132WriteOver(uint32_t at, const uint32_t data[2], unsigned size);  // whether it was for the picture (bus->over), and is stored
void e132One(struct E132* p, struct E132Bus* b);     // one instruction
void e132Again(struct E132* p, uint32_t pc, uint32_t sr);  // a short way back, which ends at pc, is taken
void e132Wrote(void);                                // so it isn't only waiting

#endif
