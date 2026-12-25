/* Copyright (c) Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After Analog Devices' ADSP-2100 Family User's Manual, with MAME's devices/cpu/adsp2100 (BSD-3-Clause) beside it. */

// Analog Devices' ADSP-2101 and 2105: signal processors with programs of 24-bit words and data of 16, an instruction a cycle, two address generators
// with ring buffers, an adder, a multiplier that adds up in 40 bits, a shifter, loops without jumps, and two sets of the registers they work with.
// Its serial ports, its timer and the registers at 3FE0 on are the board's to do: it is told of what is written to the ports and of the timer's switch.

#ifndef ARQCADE_CPU2105_H
#define ARQCADE_CPU2105_H

#include <stdbool.h>
#include <stdint.h>

enum { ARC_2105_PAGE = 8, ARC_2105_PAGES = 64 };       // 256 words to a page
enum Arc2105Line { ARC_2105_IRQ0, ARC_2105_IRQ1, ARC_2105_IRQ2, ARC_2105_SPORT0_IN, ARC_2105_SPORT0_OUT, ARC_2105_TIMER };  // 0 and 1 are the second serial port's too

struct Arc2105Set {                                    // the registers that it has twice
	int64_t mr;                                        // 40 bits, with their sign
	uint32_t sr;
	uint16_t ax[2], ay[2], mx[2], my[2], ar, af, mf, si;
	int8_t se, sb;
	uint8_t spare[2];
};
struct Arc2105 {                                       // part of a board's state
	int64_t clock;                                     // cycles from the frame's start
	struct Arc2105Set own, other;
	uint16_t i[8], l[8], base[8];                      // where in memory, a ring's length and its beginning
	int16_t m[8];                                      // the steps
	uint32_t loops[4];                                 // end << 4 | while what holds
	uint16_t pcs[16], counters[4];
	uint16_t pc, loop, counter;                        // loop: where the innermost one ends, FFFF for none
	uint8_t statuses[4][3];
	uint8_t pcDepth, loopDepth, counterDepth, statusDepth;
	uint8_t astat, mstat, sstat, imask, icntl, px;
	uint8_t lines, latched;                            // the interrupts' lines, a bit for each, and their edges
	uint8_t idle;
	uint8_t isSerial;                                  // IRQ0 and IRQ1 are the second serial port's, whose interrupts are always edges
	uint8_t spare[2];
};

struct Arc2105Bus {
	uint32_t* program[ARC_2105_PAGES];                 // words of 24 bits, to be read and written
	uint32_t* shared[ARC_2105_PAGES];                  // data memory that is the upper 16 bits of such words
	const uint16_t* read[ARC_2105_PAGES];              // other data memory
	uint16_t* write[ARC_2105_PAGES];
	uint16_t (*readOther)(uint16_t at);                // where there is none of these
	void (*writeOther)(uint16_t at, uint16_t data);
	uint32_t (*programRead)(uint16_t at);              // the same for program memory; or NULL
	void (*programWrite)(uint16_t at, uint32_t data);
	void (*sent)(unsigned port, uint16_t data);        // a word for one of the serial ports
	void (*timer)(bool on);                            // it is switched on or off
};

void arc2105Power(struct Arc2105* p);
void arc2105Reset(struct Arc2105* p);                  // its registers stay as they are
void arc2105Boot(uint32_t* program, const uint8_t* rom);  // what it does by itself at a reset: a page of 8 to 2,048 words out of a ROM of bytes
void arc2105Run(struct Arc2105* p, const struct Arc2105Bus* b, int64_t until);
void arc2105Stop(void);                                // ends the turn after this instruction
void arc2105Irq(struct Arc2105* p, enum Arc2105Line line, bool on);
void arc2105Index(struct Arc2105* p, unsigned n, unsigned at);  // sets an address register from outside
void arc2105Frame(struct Arc2105* p, int64_t cycles);
void arc2105Loaded(struct Arc2105* p);

#endif
