/* Copyright (c) James Wallace
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's machine/6840ptm.cpp (BSD-3-Clause), whose lengths of a period and of a pulse it has. */

// Motorola's 6840: three counters of 16 bits, each with an output, that count the processor's clock down. (Their gates are open and their own clock
// inputs aren't connected: a counter set to count one stands still.) Times are in its clocks from the frame's start.

#ifndef ARQCADE_PTM6840_H
#define ARQCADE_PTM6840_H

#include <stdbool.h>
#include <stdint.h>

struct Ptm6840 {               // part of a board's state
	int64_t due[3];            // when each output changes next; INT64_MAX for never
	uint16_t latch[3], count[3];  // what each begins from, and what one that stands still shows
	uint8_t control[3];
	uint8_t high[3];           // each output, whether it's let out or not
	uint8_t fired[3];          // its one pulse is over
	uint8_t flags, seen;       // that a counter has run out, a bit for each, and which of them the program has read
	uint8_t upper, lower;      // the bytes that wait for their other half: of a write, and of a read
	uint8_t spare[3];
};

void ptm6840Reset(struct Ptm6840* p);
void ptm6840To(struct Ptm6840* p, int64_t clock);
void ptm6840Write(struct Ptm6840* p, unsigned address, uint8_t data, int64_t now);  // after ptm6840To, as the next
uint8_t ptm6840Read(struct Ptm6840* p, unsigned address, int64_t now);
bool ptm6840Irq(const struct Ptm6840* p);
uint8_t ptm6840Outputs(const struct Ptm6840* p);  // a bit for each
int64_t ptm6840Next(const struct Ptm6840* p);     // when anything changes next by itself; INT64_MAX for never
void ptm6840Frame(struct Ptm6840* p, int64_t clocks);
void ptm6840Loaded(struct Ptm6840* p);

#endif
