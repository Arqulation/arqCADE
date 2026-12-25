/* Copyright (c) Angelo Salese
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later AND GPL-2.0-or-later
 *
 * After MAME's nichibutsu/nb1412m2.cpp (LGPL-2.1-or-later). */

// Nichibutsu's 1412M2: a chip with registers behind two addresses, and a ROM of its own. It gives out the ROM's bytes less a number that hangs on
// another of them, by which a program sees that it is there; it has a timer; and it plays samples out of the ROM. Most boards only use the first.
// Times are in its clocks from the frame's start.

#ifndef ARQCADE_IREM_NB1412_H
#define ARQCADE_IREM_NB1412_H

#include "../board.h"

enum { NB1412_KEPT = 0xA4 - 0x90 };
struct Nb1412 {                  // part of a board's state
	int64_t timer, sample;       // when the timer is done and the next sample is due, or INT64_MAX
	uint16_t from, key;          // the addresses of the byte to read, and of the one that says by how much it is off
	uint16_t first, next, step;  // of the samples: where they begin, which is next, and the clocks from one to the next
	uint8_t at;                  // the register
	uint8_t rate;                // of the timer, and of samples that begin: 1 to 4
	uint8_t done;                // the timer is
	uint8_t kept[NB1412_KEPT];   // registers 90 to A3, which hold what was written
	uint8_t spare[7];
};

void nb1412Power(struct Nb1412* c);
void nb1412Select(struct Nb1412* c, uint8_t at);
void nb1412Write(struct Nb1412* c, uint8_t data, int64_t now);
uint8_t nb1412Read(const struct Nb1412* c, const struct ArcMemory* rom);  // (the ROM's size is a power of 2)
int64_t nb1412Next(const struct Nb1412* c);                               // when nb1412Due has something to do
bool nb1412Due(struct Nb1412* c, const struct ArcMemory* rom, int64_t now, uint8_t* level);  // true: a sample for the DAC
void nb1412Frame(struct Nb1412* c, int64_t clocks);
void nb1412Loaded(struct Nb1412* c);

#endif
