/* Copyright (c) Dan Boris, Mirko Buffoni, Aaron Giles, Couriersud
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's devices/cpu/mcs48/mcs48.cpp (BSD-3-Clause), on Arqulators' MCS-48. */

// Intel's 8742, of the UPI-41 family: an MCS-48 whose bus is a pair of latches and a status byte that another processor reads and
// writes, with instructions of its own for them in place of those for a bus.

#ifndef ARQCADE_UPI41_H
#define ARQCADE_UPI41_H

#include <stdbool.h>
#include <stdint.h>

#include "mcs48.h"

struct Upi41 {            // part of a board's state
	struct Mcs48 cpu;
	int64_t clock;        // in machine cycles, each 15 of its crystal's
	uint8_t toIt, fromIt; // what each side was last given
	uint8_t status;       // bit 0: fromIt is still to be read; bit 1: toIt is; its upper half is the program's
	uint8_t flags;        // two pins of port 2 show the two bits
	uint8_t spare[4];
};
struct Upi41Bus {
	const uint8_t* program;                    // 2 KB
	uint8_t (*in)(unsigned port);              // what drives the pins of port 1 or 2
	void (*out)(unsigned port, uint8_t data);
	bool (*test)(unsigned n);                  // the pins T0 and T1
};

void upi41Power(struct Upi41* u, const struct Upi41Bus* b);
void upi41Reset(struct Upi41* u, const struct Upi41Bus* b);
void upi41Run(struct Upi41* u, const struct Upi41Bus* b, int64_t until);
uint8_t upi41Read(struct Upi41* u, const struct Upi41Bus* b, unsigned a0);  // the other processor's: its data, or (1) its status
void upi41Write(struct Upi41* u, const struct Upi41Bus* b, unsigned a0, uint8_t data);  // data, or a command
void upi41Loaded(struct Upi41* u);

#endif
