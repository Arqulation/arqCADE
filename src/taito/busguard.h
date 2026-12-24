/* Copyright (c) Nicola Salmoria, Vas Crabb
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's taito/taitosjsec.cpp (BSD-3-Clause). */

// Taito's first way of guarding a board with a 68705: a latch each way between it and the first Z80, and besides it can take that Z80's bus
// and read and write its memory. A board has one of these. Times are in the board's ticks.

#ifndef ARQCADE_TAITO_BUSGUARD_H
#define ARQCADE_TAITO_BUSGUARD_H

#include "../board.h"
#include "../cpu6805.h"

struct BusGuard {              // part of a board's state
	struct Arc6805 cpu;
	uint16_t address;
	uint8_t asked, answer, seen;   // the latches to it and from it, and what it read from the other's memory
	uint8_t ready, taken;          // the first holds something for it; the Z80 has had the second
	uint8_t a, b;                  // what it puts on its ports
	uint8_t bus;                   // it has asked for the bus
	uint8_t spare[6];
};
struct BusGuardWiring {
	const uint8_t* program;
	struct ArcZ80* cpu;            // whose bus it takes
	struct ArcZ80Bus* bus;
	const struct ArcClock *clock, *own;  // that Z80's, and its own: each cycle four of its crystal's
	bool shares;                   // it has the bus without asking for it, and the Z80 goes on (as MAME has it on one board)
};

void busGuardWire(struct BusGuard* guard, const struct BusGuardWiring* how);  // at load; what they point to has to stay where it is
void busGuardPower(void);
void busGuardReset(void);
void busGuardRun(uint64_t ticks);      // the Z80 and it, from where they are to a time
uint64_t busGuardNow(void);            // for what is on that Z80's bus: the time, of whichever of the two uses it
uint8_t busGuardRead(void);
void busGuardWrite(uint8_t data);
void busGuardFlags(bool* waits, bool* had);  // what was written waits for it; what it gave has been read
void busGuardLoaded(void);

#endif
