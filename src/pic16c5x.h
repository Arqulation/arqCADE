/* Copyright (c) Tony La Porta
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's devices/cpu/pic16c5x/pic16c5x.cpp (BSD-3-Clause), and Microchip's data sheet of the PIC16C5X. */

// Microchip's PIC16C54 to PIC16C58: a small controller with its program inside, of 12-bit words. Boards have it as a guard against copies, or
// to play their sounds. It has two or three ports, whose pins its program makes inputs or outputs one by one, a timer, a watchdog, and no interrupts.

#ifndef ARQCADE_PIC16C5X_H
#define ARQCADE_PIC16C5X_H

#include <stdbool.h>
#include <stdint.h>

enum { PIC16C5X_CLOCKS = 4 };  // of its crystal to a cycle
struct Pic16c5x {              // part of a board's state
	int64_t clock;             // in cycles
	uint32_t watched;          // cycles since the watchdog was last seen to
	uint16_t pc, stack[2];     // the second is its top
	uint16_t divided;          // what the prescaler has counted
	uint8_t w, status, option, select, timer;
	uint8_t latch[3];          // what it would put on each port
	uint8_t inputs[3];         // and which pins it doesn't drive
	uint8_t waits;             // cycles until the timer goes on after a write to it
	uint8_t pin;               // the timer's own, T0CKI
	uint8_t asleep;
	uint8_t held;              // in reset
	uint8_t stops;             // the run ends with this instruction
	uint8_t spare[4];
	uint8_t ram[128];
};
struct Pic16c5xBus {
	const uint16_t* program;   // words in the host's order
	uint16_t mask;             // of its addresses: 1FF in the C54 and C55, 3FF in the C56, 7FF in the C57 and C58
	bool banked;               // four banks of RAM: the C57 and C58
	bool three;                // ports: the C55 and C57
	uint32_t watchdog;         // cycles in which it has to be seen to (18 ms), or 0 where a fuse has switched it off
	uint8_t (*in)(unsigned port);                               // what the board puts on the pins
	void (*out)(unsigned port, uint8_t data, uint8_t driven);   // what they are now, as far as it drives them
};

void pic16c5xPower(struct Pic16c5x* p, const struct Pic16c5xBus* b);
void pic16c5xReset(struct Pic16c5x* p, const struct Pic16c5xBus* b);
void pic16c5xRun(struct Pic16c5x* p, const struct Pic16c5xBus* b, int64_t until);  // (may not be called from its own bus)
void pic16c5xPin(struct Pic16c5x* p, bool high);     // T0CKI
static inline void pic16c5xStop(struct Pic16c5x* p) {  // for its own bus: no further instruction in this run
	p->stops = 1;
}
void pic16c5xLoaded(struct Pic16c5x* p);

#endif
