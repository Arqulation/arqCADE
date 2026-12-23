/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// Intel's 8255: three ports of eight lines. From its data sheet, but for what no board here uses: strobed inputs and the
// two-way bus read as mode 0.

#ifndef ARQCADE_PPI_H
#define ARQCADE_PPI_H

#include <stdbool.h>
#include <stdint.h>

struct ArcPpi {
	uint8_t control;
	uint8_t latch[3];
	uint8_t empty[2];   // ports A and B in mode 1: /OBF, 1 when what was written has been taken
	uint8_t enabled[2]; // and their interrupts
};

void arcPpiReset(struct ArcPpi* p);
void arcPpiWrite(struct ArcPpi* p, unsigned n, uint8_t data);           // n: 0-2 the ports, 3 the control word
uint8_t arcPpiRead(const struct ArcPpi* p, unsigned n, uint8_t outside);  // outside: what drives the port's lines
void arcPpiTaken(struct ArcPpi* p, unsigned n);                         // /ACK: port n's byte is taken
uint8_t arcPpiPins(const struct ArcPpi* p, unsigned n, uint8_t floating);  // a port's lines, those that are inputs from floating

#endif
