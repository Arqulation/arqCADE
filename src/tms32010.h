/* Copyright (c) Tony La Porta
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's devices/cpu/tms320c1x/tms320c1x.cpp (BSD-3-Clause), and Texas Instruments' TMS32010 user's guide. */

// Texas Instruments' TMS32010 and its kin (TMS320C10, C15, C16): a signal processor of 16-bit words with its RAM, and mostly its program too, inside. A
// board has it for sums that its other processor is too slow for, or as a guard against copies. It has eight ports, an interrupt, and a pin that
// its program can test.

#ifndef ARQCADE_TMS32010_H
#define ARQCADE_TMS32010_H

#include <stdbool.h>
#include <stdint.h>

enum { TMS32010_CLOCKS = 4 };  // of its crystal to a cycle
struct Tms32010 {              // part of a board's state
	int64_t clock;             // in cycles
	uint32_t acc, product;
	uint16_t t, status, pc;
	uint16_t ar[2];
	uint16_t stack[4];         // the last one is its top
	uint8_t asks;              // an interrupt is to come
	uint8_t puts;              // the last instruction puts it off to the end of the next
	uint8_t held;              // in reset
	uint8_t stops;             // the run ends with this instruction
	uint8_t spare[2];
	uint16_t ram[256];
};
struct Tms32010Bus {
	const uint16_t* program;   // words in the host's order
	uint16_t mask;             // of its addresses
	uint16_t words;            // of RAM: 144, or 256 in the C15 and C16
	uint16_t (*in)(unsigned port);
	void (*out)(unsigned port, uint16_t data);
	bool (*bio)(void);         // its /BIO is low
	void (*table)(uint16_t at, uint16_t data);  // it writes to its program's memory; NULL where that is a ROM
};

void tms32010Power(struct Tms32010* p);
void tms32010Reset(struct Tms32010* p);
void tms32010Run(struct Tms32010* p, const struct Tms32010Bus* b, int64_t until);  // (may not be called from its own bus)
static inline void tms32010Interrupt(struct Tms32010* p) {  // its /INT goes low
	p->asks = 1;
}
static inline void tms32010Stop(struct Tms32010* p) {       // for its own bus: no further instruction in this run
	p->stops = 1;
}
void tms32010Loaded(struct Tms32010* p);

#endif
