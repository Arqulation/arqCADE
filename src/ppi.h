/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// Intel's 8255: three ports of eight lines. From its data sheet, but for what no board here uses: nothing comes in over the two-way bus, and
// arcPpiRead gives a strobed input as one of mode 0, for boards that don't strobe it.

#ifndef ARQCADE_PPI_H
#define ARQCADE_PPI_H

#include <stdbool.h>
#include <stdint.h>

struct ArcPpi {
	uint8_t control;
	uint8_t latch[3];
	uint8_t empty[2];   // ports A in mode 1 or 2 and B in mode 1: /OBF, 1 when what was written has been taken; an input's: not IBF, 0 when a byte waits
	uint8_t enabled[2]; // and their interrupts
};

void arcPpiReset(struct ArcPpi* p);
void arcPpiWrite(struct ArcPpi* p, unsigned n, uint8_t data);           // n: 0-2 the ports, 3 the control word
uint8_t arcPpiRead(const struct ArcPpi* p, unsigned n, uint8_t outside);  // outside: what drives the port's lines
void arcPpiTaken(struct ArcPpi* p, unsigned n);                         // /ACK: port n's byte is taken
void arcPpiStrobe(struct ArcPpi* p, unsigned n, uint8_t data);          // /STB: a byte for port n, if that is an input of mode 1
uint8_t arcPpiTake(struct ArcPpi* p, unsigned n);                       // the program reads that input
uint8_t arcPpiPins(const struct ArcPpi* p, unsigned n, uint8_t floating);  // a port's lines, those that are inputs from floating

#endif
