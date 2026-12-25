/* Copyright (c) Karl Stenerud, NaokiS
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's devices/cpu/m68000/mcf5206e.cpp (BSD-3-Clause). */

// Motorola's MCF5206E, a ColdFire: the 68020's instructions that it kept, on Arqulators' 68EC020 (cpu/m68020), and its own parts as far as a program here
// uses them: 8 KB of memory, two timers, the interrupts with their masks, the parallel port, and its I2C lines with nothing on them.

#ifndef ARQCADE_COLDFIRE_H
#define ARQCADE_COLDFIRE_H

#include "board.h"

enum { COLDFIRE_OWN = 0x400, COLDFIRE_RAM = 0x2000, COLDFIRE_TIMERS = 2, COLDFIRE_PINS = 3 };
struct Coldfire {                       // part of a board's state
	struct M68020 cpu;
	int64_t clock;                      // cycles from the frame's start, like these:
	int64_t due[COLDFIRE_TIMERS];       // when a timer comes to its end, INT64_MAX: never,
	int64_t since[COLDFIRE_TIMERS];     // and when it began
	int64_t round[COLDFIRE_TIMERS];     // how long it takes each time
	uint32_t base;                      // MBAR: where its own registers are; bit 0: that they are
	uint32_t random;
	uint16_t asked;                     // the interrupts, numbered as in its mask
	uint8_t level;                      // what they come to
	uint8_t out;                        // the parallel port's
	uint8_t own[COLDFIRE_OWN];          // its registers, as they were written
	uint16_t ram[COLDFIRE_RAM / 2];     // at FFFFE000, words in the host's order
};
struct ColdfireBus {                    // the first 16 MB, as the 68EC020's
	const uint8_t* read[ARC_68K_PAGES];
	uint8_t* write[ARC_68K_PAGES];
	uint32_t (*readOther)(uint32_t address, uint32_t mask);
	void (*writeOther)(uint32_t address, uint32_t data, uint32_t mask);
	uint8_t (*pins)(void);              // the parallel port's
};
void coldfireMap(struct ColdfireBus* b, uint32_t start, uint32_t end, const void* read, void* write);  // end: its last byte
void coldfirePower(struct Coldfire* c, struct ColdfireBus* b);
void coldfireReset(struct Coldfire* c, struct ColdfireBus* b);
void coldfireRun(struct Coldfire* c, struct ColdfireBus* b, int64_t until);
void coldfirePin(struct Coldfire* c, unsigned level, bool on);  // an interrupt from outside: 1, 4 or 7. It is forgotten once it is taken
int64_t coldfireNow(void);                                      // while it runs, for the board's functions
void coldfireFrame(struct Coldfire* c, int64_t cycles);
void coldfireLoaded(struct Coldfire* c);

#endif
