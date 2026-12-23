/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// National's ADC0804, from its data sheet: a write starts it, and 66 to 73 clocks and one to begin later the input's level is there
// to read. Times are in the board's ticks from the frame's start.

#ifndef ARQCADE_ADC0804_H
#define ARQCADE_ADC0804_H

#include <stdint.h>

enum { ADC0804_CLOCKS = 74 };
struct Adc0804 {  // part of a board's state
	int64_t done;     // when the conversion under way ends
	uint8_t busy, result;
	uint8_t ready;    // /INTR is low: a result nobody has read
	uint8_t spare[5];
};
// Before anything about it is looked at or the input changes: input is what is on it since the last time
static inline void adc0804To(struct Adc0804* a, int64_t now, uint8_t input) {
	if (a->busy && now >= a->done) {
		a->busy = 0, a->ready = 1, a->result = input;
	}
}
static inline void adc0804Start(struct Adc0804* a, int64_t now, int64_t ticks) {  // ticks: a conversion's
	a->ready = 0;
	if (!a->busy) {
		a->busy = 1, a->done = now + ticks;
	}
}
static inline uint8_t adc0804Read(struct Adc0804* a) {
	a->ready = 0;
	return a->result;
}

#endif
