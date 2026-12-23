/* Copyright (c) Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's sega/315_5195.cpp (BSD-3-Clause). */

// Sega's 315-5195: the program tells it where each of a 68000's eight regions is, and it answers wherever none of them does.
// It also passes bytes to and from the sound processor, asks for interrupts, and moves words for a protection controller.
// (Copied boards without it have a fixed map, which goes through here too.)

#ifndef ARQCADE_S5195_H
#define ARQCADE_S5195_H

#include "../board.h"

struct S5195 {              // part of a board's state
	uint8_t map[0x20];      // the registers
	uint8_t toSound, fromSound;
	uint8_t irq;            // the level the 68000 is asked for
	uint8_t spare;
};
struct S5195Area {
	uint8_t region, kind;   // kind: the board's own number for it
	bool writeOnly;
	uint32_t size;
	uint32_t there;         // how much of it can be read: beyond that is nothing
	uint32_t half, at;      // the address bits that say which of two in one region is meant, and this one's
	const uint8_t* read;    // memory in the host's order; NULL for the board's functions
	uint8_t* write;
	uint32_t first, last;   // where it stands on a board without the chip
};
enum { S5195_AREAS = 20 };
struct S5195Board {
	struct S5195* chip;
	struct Arc68k* cpu;
	struct Arc68kBus* bus;
	struct S5195Area areas[S5195_AREAS];  // the first that has an address answers; a size of 0 for none
	bool fixed;             // no chip: areas are at first to last
	uint16_t nothing;       // and what is read where there are none
	uint16_t (*read)(const struct S5195Area* area, uint32_t at, uint16_t mask);
	void (*write)(const struct S5195Area* area, uint32_t at, uint16_t data, uint16_t mask);
	void (*sound)(uint8_t data);  // a byte for the sound processor: it goes into chip->toSound
	void (*heard)(void);    // the sound processor's byte is read; may be NULL
};

void s5195Load(struct S5195Board* b);  // sets the bus's functions; b stays the caller's, and is used until the next
void s5195Map(void);                   // after the registers or the areas have changed by other means
void s5195Irq(int level);
uint16_t s5195Read(unsigned n);        // the registers, as a controller sees them too
uint16_t s5195Word(uint32_t address);  // the 68000's memory, for a chip that reads it by itself
void s5195Write(unsigned n, uint8_t data);
static inline void s5195Put(uint16_t* at, uint16_t data, uint16_t mask) {
	*at = (uint16_t) ((*at & ~mask) | (data & mask));
}

#endif
