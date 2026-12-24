/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// Intel's 8253: three counters of 16 bits, each in one of six modes. A counter is run by itself, by as many of its clocks as the board says, and
// gives for how many of them its output was high: that is the level of a sample, on a board that makes sound with it.

#ifndef ARQCADE_PIT8253_H
#define ARQCADE_PIT8253_H

#include <stdbool.h>
#include <stdint.h>

enum { PIT8253_COUNTERS = 3 };
struct Pit8253 {                  // part of a board's state
	struct Pit8253Counter {
		uint32_t left;            // clocks until its output's next change, while it counts
		uint16_t count, latched;  // the count as the program wrote it (0 is 65,536), and the one that waits to be read
		uint8_t control;          // its control word: what is written and read of a count, the mode, and whether it counts in decimal
		uint8_t doing;            // enum Doing in pit8253.c
		uint8_t out, gate;        // its pins
		uint8_t low, half;        // a count's first byte, and whether it is there
		uint8_t readHalf, holds;  // the same for reading; a latched count waits
		uint8_t spare[2];
	} counter[PIT8253_COUNTERS];
};
void pit8253Power(struct Pit8253* p);  // its gates are open
// All counters have to have run up to now before the next three.
void pit8253Write(struct Pit8253* p, unsigned address, uint8_t data);
uint8_t pit8253Read(struct Pit8253* p, unsigned address);
void pit8253Gate(struct Pit8253* p, unsigned counter, bool open);
int64_t pit8253Run(struct Pit8253* p, unsigned counter, int64_t clocks);
// In how many clocks its output may change next, by itself: UINT32_MAX for never
uint32_t pit8253Next(const struct Pit8253* p, unsigned counter);
void pit8253Loaded(struct Pit8253* p);

#endif
