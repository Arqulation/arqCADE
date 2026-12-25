/* Copyright (c) smf
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's devices/machine/adc083x.cpp (BSD-3-Clause). */

// National's ADC0834: an analog-to-digital converter with four inputs on three lines. After it is selected come a start bit, whether the input is
// measured against ground (or against its neighbor), and two bits for which input; then it gives eight bits, the highest first, and the same again
// from the lowest on.

#ifndef ARQCADE_ADC0834_H
#define ARQCADE_ADC0834_H

#include <stdbool.h>
#include <stdint.h>

struct Adc0834 {               // part of a board's state
	uint8_t off, clock, in, out;  // its pins; off: not selected
	uint8_t step;              // clocks since it was selected and the start bit came
	uint8_t asked;             // the three bits
	uint8_t value;
	uint8_t spare;
};

static inline void adc0834Power(struct Adc0834* a) {
	*a = (struct Adc0834) { .out = 1 };
}

// inputs: what is on the four, 0 to 255 for nothing to the full
static inline void adc0834Set(struct Adc0834* a, bool off, bool data, bool clock, const uint8_t inputs[4]) {
	enum { BITS = 3, FIRST = 5, LOWEST = 12, OVER = 20 };  // (in the falling clock 5 it gives a 0, from the next one on the bits)
	if (a->off != off) {
		a->step = a->asked = 0, a->out = 1;
	}
	a->off = off, a->in = data;
	if (!off && !a->clock && clock) {
		if (a->step ? a->step <= BITS : data) {
			a->asked = (uint8_t) (a->asked << 1 | (a->step && data));
			a->step++;
		}
	} else if (!off && a->clock && !clock && a->step > BITS) {
		if (a->step == BITS + 1) {
			unsigned const n = (a->asked >> 1 & 1) | (a->asked & 1) << 1;
			int const value = inputs[n] - (a->asked & 4 ? 0 : inputs[n ^ 1]);
			a->value = value > 0 ? (uint8_t) value : 0;
			a->out = 0;
		} else if (a->step <= LOWEST) {
			a->out = a->value >> (LOWEST - a->step) & 1;
		} else {
			a->out = a->step < OVER ? a->value >> (a->step - LOWEST) & 1 : 0;
		}
		a->step += a->step < OVER;
	}
	a->clock = clock;
}

#endif
