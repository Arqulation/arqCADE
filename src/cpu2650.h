/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// Signetics' 2650. It is used as the Z80 is (src/board.h). Its program lies in four pages of 8 KiB, which it only leaves by a branch, and the
// addresses it returns to are kept in the processor itself.

#ifndef ARQCADE_CPU2650_H
#define ARQCADE_CPU2650_H

#include <stdbool.h>
#include <stdint.h>

enum { ARC_2650_CONTROL, ARC_2650_DATA };   // the ports of its instructions of one byte
struct Arc2650 {                 // part of a board's state
	int64_t clock, event;        // in pulses of its clock, three to a machine cycle, from the frame's start; while it runs, clock is where its
	                             // instruction ends
	uint16_t pc;
	uint16_t stack[8];
	uint8_t r[7];                // R0, and R1 to R3 of both sets
	uint8_t upper, lower;        // the two halves of its program status, without the sense input
	uint8_t irq;                 // the INTREQ line
	uint8_t vector;              // what is on the bus when that is taken: how far from address 0 its routine is, or with the highest bit where
	                             // its address is
	uint8_t held;                // held in reset
	uint8_t halted;
	uint8_t spare;
};
struct Arc2650Bus {
	const uint8_t* read[128];    // memory, in pages of 256 bytes; where there is none, the calls below
	uint8_t* write[128];
	uint8_t (*readOther)(uint16_t address);
	void (*writeOther)(uint16_t address, uint8_t data);
	uint8_t (*in)(uint8_t port);              // the 256 ports that an instruction names; NULL reads as 0
	void (*out)(uint8_t port, uint8_t data);
	uint8_t (*inOwn)(unsigned which);         // ARC_2650_CONTROL and ARC_2650_DATA; NULL reads as 0
	void (*outOwn)(unsigned which, uint8_t data);
	void (*event)(int64_t now);  // called when the clock gets to Arc2650.event, which it sets anew
	void (*acknowledge)(void);   // the interrupt is taken; may be NULL
	bool (*sense)(void);         // its sense input; may be NULL
	void (*flag)(bool on);       // its flag output changes; may be NULL
};

void arc2650Map(struct Arc2650Bus* b, uint16_t start, uint16_t end, const void* read, void* write);  // whole pages; end: the last byte
void arc2650Power(struct Arc2650* p);
void arc2650Reset(struct Arc2650* p);
void arc2650Run(struct Arc2650* p, const struct Arc2650Bus* b, int64_t until);  // may be called from another's bus, never its own
void arc2650Frame(struct Arc2650* p, int64_t clocks);
void arc2650Loaded(struct Arc2650* p);

#endif
