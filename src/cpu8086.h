/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// Intel's 8086, whose bus has 16 bits. It is used as the 8088 is (src/cpu8088.h), and its cycles are MAME's in the same way; its ports aren't here, as
// no board of ours has any.

#ifndef ARQCADE_CPU8086_H
#define ARQCADE_CPU8086_H

#include <stdbool.h>
#include <stdint.h>

struct Arc8086 {                 // part of a board's state
	int64_t clock, event;        // from the frame's start; event: INT64_MAX for none
	uint16_t r[8];               // AX, CX, DX, BX, SP, BP, SI, DI
	uint16_t segment[4];         // ES, CS, SS, DS
	uint16_t pc, flags;
	uint8_t irq;                 // the INTR line
	uint8_t nmi;                 // an edge on NMI waits
	uint8_t vector;              // what is on the bus when INTR is taken, if the board has no function for it
	uint8_t held;                // held in reset
	uint8_t halted;
	uint8_t deaf;                // no interrupt comes before the next instruction
	uint8_t trap;                // 1: the trap flag is set, and one more instruction runs; 2: it has
	uint8_t waits;               // its TEST input is high, for which a WAIT waits
};
enum { ARC_8086_PAGE = 10, ARC_8086_PAGES = 1 << (20 - ARC_8086_PAGE) };
struct Arc8086Bus {
	const uint8_t* read[ARC_8086_PAGES];  // memory, in pages of 1 KiB; where there is none, the calls below
	uint8_t* write[ARC_8086_PAGES];
	uint16_t (*readOther)(uint32_t address);  // of an even address, whichever of its bytes are wanted
	void (*writeOther)(uint32_t address, uint16_t data, uint16_t mask);  // mask: ff00 for an odd byte, 00ff for an even one, or both
	uint8_t (*acknowledge)(void);         // INTR is taken: gives the number on the bus, and may lower the line; NULL for Arc8086.vector
	void (*event)(int64_t now);           // called when the clock gets to Arc8086.event, which it sets anew
};

void arc8086Map(struct Arc8086Bus* b, uint32_t start, uint32_t end, const void* read, void* write);  // whole pages; end: the last byte
void arc8086Power(struct Arc8086* p);
void arc8086Reset(struct Arc8086* p);
void arc8086Run(struct Arc8086* p, const struct Arc8086Bus* b, int64_t until);  // may be called from another's bus, never its own
void arc8086Stop(void);          // its run ends after this instruction
void arc8086Frame(struct Arc8086* p, int64_t cycles);
void arc8086Loaded(struct Arc8086* p);

#endif
