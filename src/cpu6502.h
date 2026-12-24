/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The 6502 on Arqulators' instructions, a bus access to each of its cycles, and Rockwell's R65C02 with its instructions for single bits.
// Data East's boards have the NMOS one behind logic of their own, which hides the program from those who copy it.

#ifndef ARQCADE_CPU6502_H
#define ARQCADE_CPU6502_H

#include <stdbool.h>
#include <stdint.h>

#include "m6502.h"

enum Arc6502Kind {
	ARC_6502, ARC_65C02,
	ARC_DECO_222,         // instructions' first bytes have bits 5 and 6 the other way round: the 222, the C10707
	ARC_DECO_CPU6,        // those at odd addresses have bits 4 to 7 in another order
	ARC_DECO_CPU7,        // the first one after a write has, where the address has bits 2 and 8
	ARC_DECO_CPU16,       // the vectors are elsewhere, high byte first, and some unused opcodes talk to the board
};

struct Arc6502 {          // part of a board's state
	int64_t clock, event; // in its own cycles, from the frame's start
	struct M6502 cpu;     // (its irq has a bit for each of the board's sources)
	uint8_t held;         // in reset
	uint8_t wrote;        // the CPU7's: something was written since the last instruction began
	uint8_t irq, nmi;     // the interrupts that there were when it stopped
	uint8_t inTime;       // one that comes now is taken before its next instruction
	uint8_t spare[3];
};
struct Arc6502Bus {
	const uint8_t* read[256];  // memory, in pages of 256 bytes; where there is none, the calls below
	uint8_t* write[256];
	uint8_t (*readOther)(uint16_t address);
	void (*writeOther)(uint16_t address, uint8_t data);
	void (*event)(int64_t now);  // called when the clock gets to Arc6502.event, which it sets anew
	void (*acknowledge)(void);   // the interrupt is taken; may be NULL
	uint8_t (*in)(unsigned port);              // the CPU16's ports 0 and 1
	void (*out)(unsigned port, uint8_t data);  // and its port 0
	enum Arc6502Kind kind;
	const uint8_t* opcodes[256];               // where the first byte of each instruction reads as something else than data; the 6502's and the CPU16's
};

void arc6502Map(struct Arc6502Bus* b, unsigned start, unsigned end, const uint8_t* read, uint8_t* write);  // whole pages, up to end
void arc6502Power(struct Arc6502* p, const struct Arc6502Bus* b);
void arc6502Reset(struct Arc6502* p, const struct Arc6502Bus* b);
void arc6502Run(struct Arc6502* p, const struct Arc6502Bus* b, int64_t until);  // (may not be called from its own bus)
// After an interrupt was asked for between two instructions, at a time that the last one had already passed: it is taken now, not after another one
static inline void arc6502Seen(struct Arc6502* p) {
	bool const asks = p->cpu.nmi || (p->cpu.irq && !(p->cpu.p & 4));
	p->cpu.intNow |= asks, p->cpu.intPrev |= asks;
}
void arc6502Stop(void);  // called from its bus: it returns after this instruction
void arc6502Frame(struct Arc6502* p, int64_t cycles);
void arc6502Loaded(struct Arc6502* p);

#endif
