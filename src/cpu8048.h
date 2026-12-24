/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// Intel's MCS-48 family as processors for boards (the 8048 and 8049, the 8035 and 8039 without a ROM of their own, and other makers' copies), on
// Arqulators' MCS-48.

#ifndef ARQCADE_CPU8048_H
#define ARQCADE_CPU8048_H

#include <stdbool.h>
#include <stdint.h>

#include "mcs48.h"

struct Arc8048 {                 // part of a board's state
	struct Mcs48 cpu;
	int64_t clock;               // in machine cycles, each 15 pulses of its crystal, from the frame's start; while it runs: where its instruction begins
	uint8_t irq;                 // its INT pin is pulled low
	uint8_t held;                // held in reset
	uint8_t clocked;             // T1 has a clock whose level can change with every machine cycle: it is asked for in each, with `clock` at that one
	uint8_t spare[5];
};
struct Arc8048Bus {
	const uint8_t* program;
	uint16_t lines;              // the last byte of its program
	uint8_t ram;                 // the last byte of its own memory: 3F in an 8048 or 8035, 7F in an 8049 or 8039
	uint8_t (*in)(unsigned port);                // what drives the pins of port 1 or 2, or of its bus (0); NULL: nothing, which reads as ones
	void (*out)(unsigned port, uint8_t data);    // one of these is written; may be NULL
	uint8_t (*read)(uint8_t at);                 // memory outside (MOVX); NULL as in
	void (*write)(uint8_t at, uint8_t data);
	bool (*test)(unsigned n);                    // the pins T0 and T1; NULL: low
	uint8_t (*expander)(int op, int port, uint8_t data);  // an 8243 at port 2: op 0 reads its port 4 to 7, 1 writes it, 2 ORs, 3 ANDs; may be NULL
};

void arc8048Power(struct Arc8048* p);
void arc8048Reset(struct Arc8048* p);
void arc8048Hold(struct Arc8048* p, bool held);  // its RESET pin
void arc8048Run(struct Arc8048* p, const struct Arc8048Bus* b, int64_t until);
void arc8048Frame(struct Arc8048* p, int64_t cycles);
void arc8048Loaded(struct Arc8048* p);

#endif
