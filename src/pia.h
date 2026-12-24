/* Copyright (c) Aaron Giles, Nathan Woods
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's machine/6821pia.cpp (BSD-3-Clause), and Motorola's MC6821 data sheet. */

// Motorola's 6821 (and MOS's 6520): two ports of eight pins, each with two lines beside it. The first only comes in, and tells of its
// edges; the second does too, or goes out: as the program says, or by itself to shake hands over the port's data.

#ifndef ARQCADE_PIA_H
#define ARQCADE_PIA_H

#include <stdbool.h>
#include <stdint.h>

struct Pia {                   // part of a board's state
	uint8_t latch[2], direction[2], control[2];  // of ports A and B
	uint8_t flags[2];          // as they stand in the control's upper bits: 80 for the first line, 40 for the second
	uint8_t first[2], second[2];  // the lines' levels as they come in
	uint8_t out[2];            // the second as the chip has it, when it goes out
	uint8_t spare[2];
};
struct PiaBus {
	uint8_t (*in)(unsigned port);                               // what drives a port's pins; ports count from 0
	void (*out)(unsigned port, uint8_t data, uint8_t driven);  // what it puts on them (1 where it drives none), and which it drives
	void (*line)(unsigned port, bool high);                     // the second line has changed, as it is seen outside. These may be NULL
	void (*asks)(void);                                         // what piaAsks says may have changed
	bool open;                                                  // port A's outputs give way to what drives its pins from outside
};

void piaPower(struct Pia* p);
void piaReset(struct Pia* p, const struct PiaBus* b);
uint8_t piaRead(struct Pia* p, const struct PiaBus* b, unsigned at);
void piaWrite(struct Pia* p, const struct PiaBus* b, unsigned at, uint8_t data);
void piaFirst(struct Pia* p, const struct PiaBus* b, unsigned port, bool high);   // CA1 or CB1
void piaSecond(struct Pia* p, const struct PiaBus* b, unsigned port, bool high);  // CA2 or CB2
bool piaAsks(const struct Pia* p, unsigned port);    // for an interrupt
bool piaLine(const struct Pia* p, unsigned port);    // CA2 or CB2 as it is seen outside
uint8_t piaPins(const struct Pia* p, unsigned port);  // what it puts on a port's pins, as out gets it
void piaLoaded(struct Pia* p);

#endif
