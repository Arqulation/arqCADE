/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// Intel's 8051 and 8751 as boards have them: the program inside, 128 bytes of RAM, two timers and five interrupts; and the 8052 and 8032 with their
// 256 bytes and third timer. Written from Intel's MCS-51 user's manual. The serial port sends whole bytes, each for as long as its bits take.

#ifndef ARQCADE_CPU8051_H
#define ARQCADE_CPU8051_H

#include <stdbool.h>
#include <stdint.h>

enum { ARC_8051_DIVIDER = 12 };  // clocks to a cycle

struct Arc8051Bus {
	const uint8_t* rom;
	uint32_t mask;                                   // its size less one
	uint8_t (*read)(uint16_t address);               // MOVX; NULL where nothing is out there: it reads as ones
	void (*write)(uint16_t address, uint8_t data);   // may be NULL
	uint8_t (*in)(unsigned port);                    // what is on a port's pins from outside; NULL for all ones
	void (*out)(unsigned port, uint8_t data);        // a port's latch is written; may be NULL
	// For a relative with registers of its own: what one (neither a port nor the PSW) reads as, and what it holds after a write. NULL for an 8051.
	uint8_t (*special)(uint8_t place, uint8_t holds);
	uint8_t (*specialSet)(uint8_t place, uint8_t holds, uint8_t data);
	bool more;                                       // an 8052
	bool reloads;                                    // an 87C751: its one timer has 16 bits and starts again from what is where TL1 and TH1 would be
	bool steady;                                     // read has no effect, and gives the same until write is called
	void (*sent)(uint8_t data);                      // a byte has left by the serial port; NULL where that leads nowhere: it is gone at once then
};
struct Arc8051 {
	uint8_t ram[256];   // the upper half is an 8052's, for @R0, @R1 and the stack alone
	uint8_t sfr[128];   // from 0x80
	uint16_t pc;
	uint8_t int0, int1; // the pins asked for: 1 for low
	uint8_t was0, was1; // and as last looked at
	uint8_t serving;    // bit 0: an interrupt of low priority, bit 1: of high
	uint8_t hold;       // the next instruction goes before any interrupt
	uint8_t sending;    // the byte at the serial port
	uint8_t spare[3];
	int32_t sends;      // cycles until it has left, 0 for none,
	int32_t stops;      // and until the stop bit behind it is over
	int64_t clock;      // the cycles it has run from the frame's start
};

void arc8051Reset(struct Arc8051* p);
extern bool arc8051Skips;                            // whether loops that only wait are passed over: the same but for the time it takes (for tests)
void arc8051Run(struct Arc8051* p, const struct Arc8051Bus* bus, int64_t until);
void arc8051Loaded(struct Arc8051* p);
void arc8051Pulse(struct Arc8051* p, unsigned timer);  // on pin T0 or T1, for a timer that counts them
void arc8051Receive(struct Arc8051* p, uint8_t data);  // a byte has come in by its serial port; lost if it doesn't listen or still has the one before

#endif
