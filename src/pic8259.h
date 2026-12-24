/* Copyright (c) Wilbert Pol
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After Intel's 8259A data sheet and MAME's machine/pic8259.cpp (BSD-3-Clause). */

// Intel's 8259A, which NEC has as the µPD71059: eight requests for an interrupt, the first in order of which goes to the processor with a
// number of its own. By itself, and for processors that take the number in one byte: cascades and the 8080's mode are left out.

#ifndef ARQCADE_PIC8259_H
#define ARQCADE_PIC8259_H

#include <stdbool.h>
#include <stdint.h>

struct Pic8259 {           // part of a board's state
	uint8_t lines;         // the request inputs that are high
	uint8_t request, service, mask;
	uint8_t base;          // the number of the first one's interrupt
	uint8_t first;         // the one that goes before the others
	uint8_t step;          // which of the words that set it up is next; 0 when it is set up
	uint8_t mode;          // bit 3: levels ask, not edges; bit 1: alone; bit 0: a fourth word comes
	uint8_t automatic;     // an interrupt is over once it is taken
	uint8_t shows;         // bit 0: a read gives those in service, not those that ask; bit 2: the next read takes an interrupt
	int8_t asks;           // the one that it asks for, -1 for none
	uint8_t spare[5];
};

void pic8259Reset(struct Pic8259* p);
void pic8259Line(struct Pic8259* p, unsigned n, bool high);
void pic8259Write(struct Pic8259* p, unsigned a0, uint8_t data);
uint8_t pic8259Read(struct Pic8259* p, unsigned a0);
static inline bool pic8259Irq(const struct Pic8259* p) {  // its INT output
	return p->asks >= 0;
}
uint8_t pic8259Acknowledge(struct Pic8259* p);  // the interrupt is taken: its number
void pic8259Loaded(struct Pic8259* p);

#endif
