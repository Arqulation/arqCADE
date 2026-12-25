/* Copyright (c) Steve Ellenoff, Manuel Abadia, Couriersud, David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's cpu/mcs51/ds5002fp.cpp and gaelco/gaelco_ds5002fp.cpp (BSD-3-Clause). */

// Dallas' DS5002FP, an 8051 for secrets: its program lies in battery-backed RAM beside it, enciphered with a key that it loses when somebody opens it.
// Boards have it to do a part of the game's work, in memory that it shares with the main processor. The programs here have been read out of the chip.
// Left out are the interrupt of a failing supply, which would only make it put its things away, the watchdog, and its checksum.

#ifndef ARQCADE_DS5002_H
#define ARQCADE_DS5002_H

#include "board.h"
#include "cpu8051.h"

enum { DS5002_RAM = 0x8000 };
struct Ds5002 {                 // part of a board's state
	struct Arc8051 cpu;
	int64_t opened;             // the cycle at which its protected registers were opened
	int64_t number;             // the cycle from which on it has a new random number
	uint32_t random;
	uint8_t range;              // how much of the RAM it takes for data, as when it was reset
	uint8_t spare[3];
};

// The set's memories for it ("...:sram", "...:internal"), or false. read and write: the other side of its bus. What its program changes in that RAM is
// kept, as the difference from the set's.
bool ds5002Load(const char* sram, const char* internal, uint8_t (*read)(uint16_t at), void (*write)(uint16_t at, uint8_t data));
void ds5002Power(struct Ds5002* d);
void ds5002To(struct Ds5002* d, int64_t cycle);  // in its machine's cycles, ARC_8051_DIVIDER of its clocks
void ds5002Frame(struct Ds5002* d, int64_t cycles);
void ds5002Loaded(struct Ds5002* d);

#endif
