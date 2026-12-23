/* Copyright (c) David Haywood, Vas Crabb
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's shared/taito68705.cpp (BSD-3-Clause). */

// Taito's usual wiring of a 68705 that guards a board against copies: a latch each way between it and a Z80, and for each a flag that
// says whether what was put there is still to be read. A board has one of these.

#ifndef ARQCADE_TAITOGUARD_H
#define ARQCADE_TAITOGUARD_H

#include "cpu6805.h"

struct TaitoGuard {              // part of a board's state
	struct Arc6805 cpu;
	uint8_t toIt, fromIt;        // the latches
	uint8_t toFull, fromFull;    // the flags
	uint8_t reads;               // it has the first latch on its port A
	uint8_t a, control;          // what it puts on that port, and on the one that the latches are worked from
	uint8_t held;                // in reset
};
struct TaitoGuardWiring {
	const uint8_t* program;
	bool onC;                    // the latches are worked from its port C, and it has switches on port B
	bool inverted;               // it sees the flags the other way round
	uint8_t (*in)(void);         // those switches
	void (*out)(uint8_t data, uint8_t was, uint8_t a);  // the rest of port B, when that isn't on C, and what is on port A then; or NULL
};

void taitoGuardWire(struct TaitoGuard* guard, const struct TaitoGuardWiring* how);  // at load; both have to stay where they are
void taitoGuardPower(void);
void taitoGuardRun(int64_t until);        // in its own cycles, each four of its crystal's. Before the two below
uint8_t taitoGuardRead(void);
void taitoGuardWrite(uint8_t data);
void taitoGuardHold(bool held);
void taitoGuardLoaded(void);

#endif
