/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// What the boards of the maker's that have a TMS34061 and are built on `small` have in common: that chip, in the picture's time.

#ifndef ARQCADE_ITECH_ITECH_H
#define ARQCADE_ITECH_ITECH_H

#include "../tms34061.h"

struct ItechVideo {
	struct Tms34061* chip;
	struct Tms34061Memory memory;
	uint8_t alarm;           // which of small's is its interrupt
	uint8_t each;            // dots to one of its clocks,
	uint8_t lead;            // and the clocks between the blank's end and the first dot that is seen
	void (*asks)(bool on);   // its interrupt line
};

// An access of the program's, at a place whose second lowest bit is turned over on its way to the chip's registers.
uint8_t itechVideoRead(const struct ItechVideo* v, unsigned function, unsigned row, unsigned column);
void itechVideoWrite(const struct ItechVideo* v, unsigned function, unsigned row, unsigned column, uint8_t data);
void itechVideoMet(const struct ItechVideo* v);  // the alarm: the beam has come to the line of the interrupt

#endif
