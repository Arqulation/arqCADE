/* Copyright (c) Aaron Giles, Vas Crabb
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's cpu/m6805/m6805.cpp, m68705.cpp and 6805ops.hxx (BSD-3-Clause), and Motorola's M6805 HMOS family user's manual. */

// Motorola's 68705: an 8-bit microcontroller with its program, RAM, three ports and a timer inside. Boards of the 1980s have it as a
// guard against copies. The P3 and P5 have 2 KB of addresses; the U3 and R3 4 KB, and a fourth port.

#ifndef ARQCADE_CPU6805_H
#define ARQCADE_CPU6805_H

#include <stdbool.h>
#include <stdint.h>

struct Arc6805 {          // part of a board's state
	int64_t clock;        // in its own cycles, each four of its crystal's
	uint16_t pc;
	uint8_t a, x, sp, cc;
	uint8_t latch[3], direction[3];
	uint8_t timer, control, divided;  // what it counts down from, its control, and the divider before it
	uint8_t line, waits;  // the /INT pin, held low; and what asks to be served: 1 for the pin, 2 for the timer
	uint8_t held;         // in reset
	uint8_t spare;
	uint8_t ram[112];
};
struct Arc6805Bus {
	const uint8_t* program;  // from its address 0
	bool wide;               // 4 KB
	uint8_t (*in)(unsigned port);                               // what drives a port's pins
	void (*out)(unsigned port, uint8_t data, uint8_t driven);  // what it puts on them, and which of them it drives
};

void arc6805Power(struct Arc6805* p, const struct Arc6805Bus* b);
void arc6805Reset(struct Arc6805* p, const struct Arc6805Bus* b);
void arc6805Run(struct Arc6805* p, const struct Arc6805Bus* b, int64_t until);  // (may not be called from its own bus)
void arc6805Line(struct Arc6805* p, bool low);  // its /INT
void arc6805Loaded(struct Arc6805* p);

#endif
