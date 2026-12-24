/* Copyright (c) David Haywood, Charles MacDonald
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's dataeast/deco146.cpp and dataeast/deco104.cpp (BSD-3-Clause). */

// Data East's 146 (60, 66 and 75 are the same) and 104: a board's inputs and its latch for the sound, and its guard. What is written to its 128
// words of RAM is read back at 1,024 other addresses with its bits moved about, some changed by a mask and an exclusive-or, and reading one of them
// brings the other half of the RAM in. It can also choose other chips by an address's upper bits; the boards use that for the guard itself alone.

#ifndef ARQCADE_DECO146_H
#define ARQCADE_DECO146_H

#include <stdbool.h>
#include <stdint.h>

struct Deco146 {              // part of a board's state
	uint16_t ram[2][0x80];
	uint16_t turned, masked;  // the exclusive-or, and the bits that read as 0
	uint16_t last, wrote;     // the address last written to, and what: read at once, that comes back as it is
	uint8_t kept, half;       // whether that may still happen; which half of the RAM is in
	uint8_t selects[6];       // which upper address bits choose what: the first is the guard
};
enum Deco146Wires {           // how the ten lower address lines reach the chip
	DECO146_STRAIGHT, DECO146_BACKWARDS, DECO146_WOVEN, DECO146_PKTGALDX,
};
struct Deco146Look {
	bool is104;
	bool crossed;             // some address lines are inverted for reading
	uint8_t wires;            // enum Deco146Wires
	uint16_t (*port)(unsigned n);  // the inputs, 0 to 2
};

void deco146Power(struct Deco146* g);
void deco146Loaded(struct Deco146* g);
uint32_t deco146Address(uint32_t address);  // the 68000's address as most boards wire it to the chip
uint16_t deco146Read(struct Deco146* g, const struct Deco146Look* look, uint32_t address);
bool deco146Write(struct Deco146* g, const struct Deco146Look* look, uint32_t address, uint16_t data, uint16_t mask);  // whether that was for the sound's latch

#endif
