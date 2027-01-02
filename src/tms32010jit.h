/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// A recompiler for the TMS32010 and its kin, laid out as arqGBA's is: blocks that count their own cycles, a careful copy of a block that looks at the time
// before each instruction, links between blocks, cold code apart, and the exact processor for what is rare. Its program is a ROM, so there is no map of
// the memory that code was compiled from, and nothing has to come back. The processor ends up the same with it or without.
//
// A block is for one page of the RAM, one auxiliary register that is pointed to, and one way to deal with overflows. Nothing is compiled for the mode
// that is compared with MAME.
//
// ARQCADE_JIT=0 turns it off; ARQCADE_JITSTATS=1 tells what it did; ARQCADE_JITSMALL=1 leaves it little memory for code.

#ifndef ARQCADE_TMS32010JIT_H
#define ARQCADE_TMS32010JIT_H

#include "tms32010.h"

#ifdef __APPLE__
#include <TargetConditionals.h>
#endif
#if (defined(__aarch64__) || defined(__x86_64__)) && !defined(_WIN32) && (!defined(__APPLE__) || TARGET_OS_OSX)
#define TMS32010_JIT 1
#else
#define TMS32010_JIT 0
#endif

extern bool tms32010JitOn;                      // (to be turned off by the tests)

#if TMS32010_JIT
bool tms32010JitRun(struct Tms32010* p, const struct Tms32010Bus* b, int64_t until);  // false if the exact one has to do an instruction
void tms32010JitForget(void);                   // the program may be another
#else
static inline bool tms32010JitRun(struct Tms32010* p, const struct Tms32010Bus* b, int64_t until) { (void) p, (void) b, (void) until; return false; }
static inline void tms32010JitForget(void) { }
#endif

#endif
