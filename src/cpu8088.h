/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// Intel's 8088, an 8086 on a bus of 8 bits. It is used as the Z80 is (src/board.h).
//
// Its cycles are MAME's, which are the 8086's. Not counted: the four more for each word in memory, those it waits for its program's bytes, and the way into
// an interrupt's routine. A real one is slower by a third or so.

#ifndef ARQCADE_CPU8088_H
#define ARQCADE_CPU8088_H

#include <stdbool.h>
#include <stdint.h>

struct Arc8088 {                 // part of a board's state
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
	uint8_t spare;
};
enum { ARC_8088_PAGE = 10, ARC_8088_PAGES = 1 << (20 - ARC_8088_PAGE) };
struct Arc8088Bus {
	const uint8_t* read[ARC_8088_PAGES];  // memory, in pages of 1 KiB; where there is none, the calls below
	uint8_t* write[ARC_8088_PAGES];
	uint8_t (*readOther)(uint32_t address);
	void (*writeOther)(uint32_t address, uint8_t data);
	uint8_t (*in)(uint16_t port);         // NULL reads as FF
	void (*out)(uint16_t port, uint8_t data);
	uint8_t (*acknowledge)(void);         // INTR is taken: gives the number on the bus, and may lower the line; NULL for Arc8088.vector
	void (*event)(int64_t now);           // called when the clock gets to Arc8088.event, which it sets anew
};

void arc8088Map(struct Arc8088Bus* b, uint32_t start, uint32_t end, const void* read, void* write);  // whole pages; end: the last byte
void arc8088Power(struct Arc8088* p);
void arc8088Reset(struct Arc8088* p);
void arc8088Run(struct Arc8088* p, const struct Arc8088Bus* b, int64_t until);  // may be called from another's bus, never its own
void arc8088Stop(void);          // its run ends after this instruction
void arc8088Frame(struct Arc8088* p, int64_t cycles);
void arc8088Loaded(struct Arc8088* p);

#endif
