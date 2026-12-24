/* Copyright (c) Peter Trauner, Mathis Rosenhauer
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's machine/6522via.cpp (BSD-3-Clause), and MOS's MCS6522 data sheet. */

// MOS Technology's 6522 (VIA): two ports of eight pins, each with two lines beside it as the 6821's have (pia.h), and two timers. What its shift
// register would do by itself isn't there: it only holds a byte. Times are in its clocks from the frame's start.

#ifndef ARQCADE_VIA6522_H
#define ARQCADE_VIA6522_H

#include <stdbool.h>
#include <stdint.h>

struct Via6522 {               // part of a board's state
	int64_t runsOut[2];        // when each timer does next; and it counts down from FFFF after that
	uint16_t start[2];         // what they begin from
	uint8_t out[2], direction[2], held[2];  // of ports A and B: and what was on their pins at the first line's edge
	uint8_t first[2], second[2];  // the lines' levels as they come in
	uint8_t line[2];           // the second ones as the chip has them, when they go out
	uint8_t runs[2];           // a timer is still on its way to its interrupt
	uint8_t shift, mode, edges, flags, asks;  // its registers for these: B, C, D, E
	uint8_t seventh;           // port B's highest pin as the first timer has it
	uint8_t spare[2];
};
struct Via6522Bus {
	uint8_t (*in)(unsigned port);                               // what drives a port's pins: 0 is A, 1 is B
	void (*out)(unsigned port, uint8_t data, uint8_t driven);  // what it puts on them (1 where it drives none), and which it drives
	void (*line)(unsigned port, bool high);                     // the second line has changed, as it goes out. These may be NULL
};

void via6522Power(struct Via6522* v);
void via6522Reset(struct Via6522* v, const struct Via6522Bus* b);
uint8_t via6522Read(struct Via6522* v, const struct Via6522Bus* b, unsigned at, int64_t now);
void via6522Write(struct Via6522* v, const struct Via6522Bus* b, unsigned at, uint8_t data, int64_t now);
void via6522First(struct Via6522* v, const struct Via6522Bus* b, unsigned port, bool high);   // CA1 or CB1
void via6522Second(struct Via6522* v, unsigned port, bool high);  // CA2 or CB2
void via6522Pulse(struct Via6522* v);           // port B's pin 6 falls, which the second timer may count
void via6522To(struct Via6522* v, const struct Via6522Bus* b, int64_t now);  // the timers go on to there: before the ones above, too
int64_t via6522Next(const struct Via6522* v);  // when one of them runs out
bool via6522Asks(const struct Via6522* v);     // for an interrupt
void via6522Frame(struct Via6522* v, int64_t clocks);
void via6522Loaded(struct Via6522* v);

#endif
