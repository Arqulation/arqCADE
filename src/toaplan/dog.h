/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// A watchdog: it resets its board when the program hasn't been heard for a time. Some sleep until they hear it first; others are awake from the
// start, and there are programs that first of all wait for their bite. Times are in the board's ticks from the frame's start.

#ifndef ARQCADE_DOG_H
#define ARQCADE_DOG_H

#include <stdbool.h>
#include <stdint.h>

enum { DOG_SECONDS = 3 };             // (as MAME has it for all of these boards, where nobody has measured it)
struct Dog {                          // part of a board's state
	int64_t bites;                    // when, or INT64_MAX while it sleeps
};

static inline void dogPower(struct Dog* d, bool awake, uint32_t ticksOfSecond) {
	d->bites = awake ? DOG_SECONDS * (int64_t) ticksOfSecond : INT64_MAX;
}

static inline void dogHears(struct Dog* d, uint64_t now, uint32_t ticksOfSecond) {
	d->bites = (int64_t) now + DOG_SECONDS * (int64_t) ticksOfSecond;
}

static inline void dogFrame(struct Dog* d, uint32_t ticks) {
	d->bites -= d->bites == INT64_MAX ? 0 : ticks;
}

static inline void dogLoaded(struct Dog* d, uint32_t ticksOfSecond) {
	int64_t const most = DOG_SECONDS * (int64_t) ticksOfSecond;
	d->bites = d->bites == INT64_MAX || (d->bites >= 0 && d->bites <= most + ticksOfSecond) ? d->bites : most;
}

#endif
