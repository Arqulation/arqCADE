/* Copyright (c) hap
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's sega/315_5296.cpp (BSD-3-Clause). */

// Sega's 315-5296: eight ports of eight pins, each port in or out, and three pins of its own that only go out

#ifndef ARQCADE_S5296_H
#define ARQCADE_S5296_H

#include <stdint.h>

struct S5296 {      // part of a board's state; all 0 at power
	uint8_t out[8]; // what was written to each port
	uint8_t way;    // a bit for each: 1 is out
	uint8_t count;  // bits 2 to 0 are its own pins, and the rest the clocks it can give
};

uint8_t s5296Read(const struct S5296* io, unsigned n, const uint32_t* const in[8]);
// pins: a port's have changed
void s5296Write(struct S5296* io, unsigned n, uint8_t data, void (*pins)(unsigned port, uint8_t data));

#endif
