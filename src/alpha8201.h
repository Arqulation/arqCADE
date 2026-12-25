/* Copyright (c) hap
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's alpha/alpha8201.cpp and cpu/hmcs40/hmcs40.cpp (BSD-3-Clause). */

// Alpha Denshi's helper chips ALPHA-8201, 8302, 8303 and 8304: Hitachi's 4-bit HD44801, whose program interprets another one that the board's
// processor leaves for it in the RAM that they share. Times are in its machine cycles, of four clocks each, from the frame's start.

#ifndef ARQCADE_ALPHA8201_H
#define ARQCADE_ALPHA8201_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum { ALPHA8201_CLOCKS = 4, ALPHA8201_ROM = 0x2000, ALPHA8201_SHARED = 0x400 };  // clocks to a cycle; bytes

struct Alpha8201 {             // part of a board's state
	int64_t clock;             // how far it has run
	uint16_t pc, op, before;   // before: the instruction ahead of this one
	uint16_t stack[4];
	uint16_t pins;             // its sixteen single ones
	uint16_t address;          // of the shared RAM
	uint8_t a, b, x, y, otherX, otherY, status, carry;
	uint8_t upper;             // of the program's address, for the jump that follows
	uint8_t blocked;           // no interrupt before the next instruction
	uint8_t allowed, asked, timerAsked;
	uint8_t seen[2], timerSeen;                // no request is taken while one of these is set
	uint8_t lines[2];
	uint8_t count, part, counting;             // the timer, what comes ahead of it, and whether it counts a line instead
	uint8_t ports[8];
	uint8_t bus;               // the RAM is its own, and not the board's
	uint8_t spare[5];
	uint8_t ram[0x100];        // of four bits each; not all are there
	uint8_t shared[ALPHA8201_SHARED];
};

void alpha8201Power(struct Alpha8201* c);
void alpha8201Run(struct Alpha8201* c, const uint8_t* rom, int64_t until);
// Both after alpha8201Run
void alpha8201Go(struct Alpha8201* c, bool on);
void alpha8201Bus(struct Alpha8201* c, bool its);
void alpha8201Loaded(struct Alpha8201* c);

#endif
