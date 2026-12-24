/* Copyright (c) Darren Olafson, Quench, Stephane Humbert
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's toaplan/toaplan_dsp.cpp (BSD-3-Clause). */

// The TMS320C10 beside the main processor on Toaplan's boards of 1987 to 1989: it does sums that the main processor leaves for it in its RAM.
//
// A sum begins with its /INT. It reads what to do from the main processor's memory, and writes what comes out back there, a zero in the first or second
// word at last. For that it asks for the bus by its port 3 (bit 15), waits at its /BIO until it has it, and keeps the main processor off the bus until
// it gives it back (a zero); it does so twice for each sum, and in between the two work side by side. MAME instead halts the main processor from the
// start of each sum to its end, and so does the mode that is compared with it.

#ifndef ARQCADE_TOAPLAN_DSP_H
#define ARQCADE_TOAPLAN_DSP_H

#include "../board.h"
#include "../tms32010.h"

enum { TOAPLAN_DSP_HERTZ = 14000000 / TMS32010_CLOCKS };

struct ToaplanDsp {
	struct Tms32010 chip;
	struct ArcClock clock;
	int64_t wants;                 // when it wants the bus, in the main processor's cycles
	uint16_t at;                   // where it reads and writes: which of the main processor's memories (3 bits), and the word in it
	uint8_t owns, asks;            // it has the bus; it has asked for it
	uint8_t ends;                  // it has written that it is done
	uint8_t runs;                  // MAME's: it isn't halted
	uint8_t reads;                 // of a copy's 8741
	uint8_t spare[1];
};

struct ToaplanDspBus {
	uint16_t program[0x1000];
	uint16_t (*read)(uint16_t at);
	bool (*write)(uint16_t at, uint16_t data);  // true for the zero that ends a sum
	const struct ArcClock* main;                // the main processor's clock
	bool asks;                                  // a copy, whose program asks an 8741 whether it may
	bool falls;                                 // MAME begins at the fall of its /INT here, and else at the rise that follows
};

bool toaplanDspLoad(struct ToaplanDspBus* bus);              // its program, big-endian words in "dsp:dsp"
void toaplanDspPower(struct ToaplanDsp* d, struct ToaplanDspBus* bus, uint64_t base);
void toaplanDspSet(struct ToaplanDsp* d, struct ToaplanDspBus* bus);  // after a state was loaded too
// Its /INT changes, `now` in the main processor's cycles: for how many of them that has to stand still at once
int64_t toaplanDspLine(bool high, int64_t now);
// The main processor has come to `wants`, and gives it the bus: for how many cycles
int64_t toaplanDspGiven(int64_t now);
// The end of a frame of `ticks`, and of `main` of the main processor's cycles
void toaplanDspFrame(uint64_t ticks, int64_t main);

#endif
