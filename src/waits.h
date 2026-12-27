/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// A program that waits goes round a short loop that only reads memory. Nothing else runs while a processor does, so once some rounds have left everything as
// it was, without a write and without asking the board, all further ones up to the next event do too: they are skipped. It may take several to come back to
// the same, as with a loop in a loop: the registers are kept at the 1st, 2nd, 4th, 8th round and so on, and each is compared with the last ones kept. (cpu68k.c, cpuz80.c and others have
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
	uint32_t at;                  // where the program had gone back to
	uint32_t rounds, keep;        // since the last write or question, 0 while cpu and clock aren't of these; at which of them they are kept next
	bool busy;                    // something was written or asked since: the bus's functions set it, once the board has done its part
	int64_t clock;                // when that was, and the registers then
	uint8_t cpu[ARC_WAIT_CPU];
};

static inline void arcWaitStart(struct ArcWait* w) {
	w->rounds = 0, w->busy = true;
}

// Called when the program has gone back by ARC_WAIT_NEAR bytes or less, to `at`. How many cycles may be skipped: at least the last instruction before
// `end`, when the next thing happens that isn't the program's own doing, is still run.
static inline int64_t arcWaitTurn(struct ArcWait* w, uint32_t at, const void* cpu, size_t size, int64_t clock, int64_t end) {
	if (w->busy) {
		w->rounds = 0, w->keep = 1, w->busy = false;
		return 0;
	}
	if (w->rounds && w->at == at && !memcmp(w->cpu, cpu, size)) {
		int64_t const length = clock - w->clock;
		w->rounds = 0, w->keep = 1;
		return end - 1 > clock && length > 0 && !arcWaitsRun ? (end - 1 - clock) / length * length : 0;
	}
	if (++w->rounds >= w->keep) {
		memcpy(w->cpu, cpu, size);
		w->at = at, w->clock = clock;
		w->rounds = w->keep, w->keep = w->keep < 1u << 30 ? w->keep * 2 : w->keep;
	}
	return 0;
}

#endif
