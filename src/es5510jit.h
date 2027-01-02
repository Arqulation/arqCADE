/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// A recompiler for the ES5510, laid out as arqGBA's is: a front end that keeps the blocks, a backend that writes them with cold code apart, and the exact
// processor for the rest. A program has no jumps and nothing falls inside of it, so a block is a whole program, and there are no links, no cycles to
// count and no loops to wait in. The chip ends up the same with it or without.
//
// ARQCADE_JIT=0 turns it off; ARQCADE_JITSTATS=1 tells what it did.

#ifndef ARQCADE_ES5510JIT_H
#define ARQCADE_ES5510JIT_H

#include "es5510.h"

#ifdef __APPLE__
#include <TargetConditionals.h>
#endif
#if (defined(__aarch64__) || defined(__x86_64__)) && !defined(_WIN32) && (!defined(__APPLE__) || TARGET_OS_OSX)
#define ES5510_JIT 1
#else
#define ES5510_JIT 0
#endif

struct Step;
extern bool es5510JitOn;           // for the tests
extern unsigned es5510JitAfter;    // the same: samples until a program is compiled

#if ES5510_JIT
// The program once, which is `step` to its `end`; false if the exact processor has to. changed: another number whenever it may be another program
bool es5510JitRun(struct Es5510* e, const struct Step* step, unsigned end, unsigned changed);
#else
static inline bool es5510JitRun(struct Es5510* e, const struct Step* step, unsigned end, unsigned changed) { (void) e, (void) step, (void) end, (void) changed; return false; }
#endif

#endif
