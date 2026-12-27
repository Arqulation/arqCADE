/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// A program that waits goes round a short loop that only reads memory. Nothing else runs while a processor does, so once a round has left everything as it
// was, without a write and without asking the board, all further ones up to the next event do too: they are skipped. (cpu68k.c, cpuz80.c and others have
// this in ways of their own.) It changes nothing but the time that it takes, so all modes do it.

#ifndef ARQCADE_WAITS_H
#define ARQCADE_WAITS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

extern bool arcWaitsRun;          // for tests: such loops are run after all

enum { ARC_WAIT_NEAR = 128, ARC_WAIT_CPU = 320 };  // the longest such loop, in bytes, and the most that a processor's registers take
struct ArcWait {                  // one for each kind of processor: a run starts with arcWaitStart
	uint32_t at;                  // where the loop starts
	bool whole;                   // cpu and clock are of this loop
	bool busy;                    // something was written or asked since: the bus's functions set it, once the board has done its part
	int64_t clock;                // when the last round started, and the registers then
	uint8_t cpu[ARC_WAIT_CPU];
};

static inline void arcWaitStart(struct ArcWait* w) {
	w->whole = false, w->busy = true;
}

// Called when the program has gone back by ARC_WAIT_NEAR bytes or less, to `at`. How many cycles may be skipped: at least the last instruction before
// `end`, when the next thing happens that isn't the program's own doing, is still run.
static inline int64_t arcWaitTurn(struct ArcWait* w, uint32_t at, const void* cpu, size_t size, int64_t clock, int64_t end) {
	if (w->at != at || w->busy) {
		w->at = at, w->whole = w->busy = false;
		return 0;
	}
	if (w->whole && !memcmp(w->cpu, cpu, size)) {
		int64_t const length = clock - w->clock;
		w->whole = false;
		return end - 1 > clock && length > 0 && !arcWaitsRun ? (end - 1 - clock) / length * length : 0;
	}
	memcpy(w->cpu, cpu, size);
	w->clock = clock, w->whole = true;
	return 0;
}

#endif
