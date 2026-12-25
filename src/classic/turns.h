/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// Several processors that share a board's memory run in turns, and how long a turn is decides how soon one sees what another did. These turns are
// the same as MAME's, so that a board can be compared with it: one lasts up to the next thing that happens or for the longest time that the
// board allows, and all of them end it early, where one of them stopped (arcZ80Stop) or had no time left for another cycle.
//
// Times are in units of the board's choosing, of which each processor's cycle is a whole number, counted from the frame's start.

#ifndef ARQCADE_TURNS_H
#define ARQCADE_TURNS_H

#include <stdbool.h>
#include <stdint.h>

enum { TURNS_MOST = 8, LATER_MOST = 16 };
struct TurnsCpu {
	void (*run)(int64_t until);  // in its own cycles
	const int64_t* clock;        // how far it is, in the same
	int32_t cycle;               // units a cycle
	const uint8_t* held;         // set while it is held in reset: it has its turn after all others then (or NULL)
	int32_t early;               // units by which its cycles come before the others' (a hair, beside MAME)
};
struct Turns {
	struct TurnsCpu cpus[TURNS_MOST];  // in the order in which they run
	unsigned count;
	int64_t longest;
	int64_t fine;                  // the longest that a turn is allowed to be before fineUntil (or NULL), where two talk to one another
	const int64_t* fineUntil;
	int64_t (*next)(void);         // when the next thing happens, after which a turn can't go on
	void (*happen)(int64_t now);   // does what is due by now
};
void turnsRun(const struct Turns* t, int64_t from, int64_t until);

// MAME ends a turn whenever it mixes its sound: a 50th of a second after the start, and from then on every so many units as this says. (Its libretro
// core, with which the boards are compared, waits for one second divided by the square of its frame rate; its own program waits for a 50th again.)
// second: the units in one; part: what is left over below a unit, in the board's state
int64_t turnsMixed(int64_t second, uint64_t* part);

// What one did to another, which happens once all have come to that time: in a board's state
struct Later {
	struct LaterOne {
		int64_t at;
		uint16_t what;
		uint8_t data, spare[5];
	} list[LATER_MOST];
	uint32_t count, spare;
};
void laterAdd(struct Later* l, int64_t at, unsigned what, uint8_t data);
int64_t laterNext(const struct Later* l);             // when the first is, INT64_MAX for none
bool laterTake(struct Later* l, int64_t now, struct LaterOne* one);  // the first that is due by now
void laterFrame(struct Later* l, int64_t units);
void laterLoaded(struct Later* l);

#endif
