/* Copyright (c) Ernesto Corvi
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's cpu/mb88xx/mb88xx.cpp (BSD-3-Clause). */

// Fujitsu's MB8841 to MB8844: controllers of four bits with their program and their RAM inside, which Namco put into its custom chips (50XX to 54XX).

#ifndef ARQCADE_MB88XX_H
#define ARQCADE_MB88XX_H

#include <stdbool.h>
#include <stdint.h>

enum { MB88_CLOCKS = 6, MB88_RAM = 128 };  // clocks to a cycle
struct Mb88 {                    // part of a board's state
	int64_t clock;               // in cycles, from the frame's start
	uint8_t ram[MB88_RAM];
	uint16_t stack[4];           // with the flags in the highest bits
	uint16_t pc;
	uint8_t depth, a, x, y;
	uint8_t jumps, zero, carry, over, full;  // jumps: ST, which lets the next jump or call happen; over: the timer's; full: the serial buffer's
	uint8_t on, asked, busy;     // which interrupts are let through (and what the timer and the serial buffer do), which wait, and whether one is served
	uint8_t high, low, before;   // the timer, and the cycles before it goes on
	uint8_t serial;
	uint8_t line;                // the interrupt's
	uint8_t o;                   // what the port of eight lines has
	uint8_t held;                // in reset
	uint8_t counted;             // bits that have come over its serial line
	uint8_t count;               // the line that its timer can count instead
};
struct Mb88Bus {
	const uint8_t* program;
	uint16_t mask;               // of the program: 7FF or 3FF
	uint8_t (*k)(void);          // the port that is only read, and the four that are both; any may be NULL
	uint8_t (*in)(unsigned port);
	void (*out)(unsigned port, uint8_t data);
	void (*o)(uint8_t data, bool upper);  // eight lines, of which half are written at once, and four
	void (*p)(uint8_t data);
	bool (*serial)(void);
};

void mb88Power(struct Mb88* c);
void mb88Reset(struct Mb88* c);  // (its memory stays)
void mb88Run(struct Mb88* c, const struct Mb88Bus* b, int64_t until);
void mb88Stop(void);             // for what it calls: its run ends after this instruction. (Its clock is still where this one began)
void mb88Irq(struct Mb88* c, bool on);
void mb88Count(struct Mb88* c, bool on);  // the timer goes on as this one falls
void mb88Loaded(struct Mb88* c);

#endif
