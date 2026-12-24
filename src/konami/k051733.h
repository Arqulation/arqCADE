/* Copyright (c) Fabio Priuli, Acho A. Tang, R. Belmont
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's konami/k051733.cpp (BSD-3-Clause). */

// Konami's 051733: it divides, takes roots, gives numbers that look random, says whether two objects touch and from which side, and makes an
// interrupt after so many pulses on a pin.

#ifndef ARQCADE_K051733_H
#define ARQCADE_K051733_H

#include <stdbool.h>
#include <stdint.h>

enum { K051733_REGISTERS = 32 };

struct K051733 {           // part of a board's state
	uint8_t registers[K051733_REGISTERS];
	uint16_t random, left;
	uint8_t spare[4];
};
void k051733Power(struct K051733* k);
uint8_t k051733Read(struct K051733* k, unsigned n);
void k051733Write(struct K051733* k, unsigned n, uint8_t data);
bool k051733Pulse(struct K051733* k);  // on the pin: true if it pulls its NMI line for a moment

#endif
