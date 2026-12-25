/* Copyright (c) James Wallace
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's machine/6840ptm.cpp (BSD-3-Clause). */

// Motorola's 6840: three counters of 16 bits that count its own clock or edges at pins of theirs, start over from what they were given, and ask for an
// interrupt each time. Times are in units of the board's choosing, of which each cycle of its clock (`cycle`) is a whole number, from the frame's start.

#ifndef ARQCADE_PTM6840_H
#define ARQCADE_PTM6840_H

#include <stdbool.h>
#include <stdint.h>

enum { PTM6840_TIMERS = 3 };
struct Ptm6840 {                       // part of a board's state
	int64_t at[PTM6840_TIMERS];        // when a counter that counts the chip's clock is through, INT64_MAX for never
	int64_t rest[PTM6840_TIMERS];      // what was left when it was stopped, INT64_MAX for none
	uint16_t latch[PTM6840_TIMERS], count[PTM6840_TIMERS];
	uint8_t control[PTM6840_TIMERS];
	uint8_t runs, high, gates, clocks, fired;  // a bit for each: it counts the chip's clock, its output, its two pins, and that its one pulse is over
	uint8_t status, seen;              // seen: which of its asking bits a program has read
	uint8_t low, upper;                // the byte that waits for the other one
	uint8_t scale;                     // the third one's divider by 8
	uint8_t asks;                      // its interrupt line
	uint8_t spare;
};

void ptm6840Reset(struct Ptm6840* p);
int64_t ptm6840Next(const struct Ptm6840* p);  // when something happens next
void ptm6840To(struct Ptm6840* p, int64_t cycle, int64_t now);
uint8_t ptm6840Read(struct Ptm6840* p, unsigned at, int64_t cycle, int64_t now);  // all after ptm6840To
void ptm6840Write(struct Ptm6840* p, unsigned at, uint8_t data, int64_t cycle, int64_t now);
void ptm6840Clock(struct Ptm6840* p, unsigned which, bool high, int64_t cycle, int64_t now);
void ptm6840Gate(struct Ptm6840* p, unsigned which, bool high, int64_t cycle, int64_t now);
bool ptm6840Shows(const struct Ptm6840* p, unsigned which);  // a counter's output, as its pin has it
void ptm6840Frame(struct Ptm6840* p, int64_t units);
void ptm6840Loaded(struct Ptm6840* p);

#endif
