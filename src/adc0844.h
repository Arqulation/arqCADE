/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// National's ADC0844: four analog inputs, of which a write chooses one, or two whose difference is wanted, and starts to convert. After National's
// data sheet, with the 40 microseconds to the result as MAME's machine/adc0844.cpp has them.

#ifndef ARQCADE_ADC0844_H
#define ARQCADE_ADC0844_H

#include <stdbool.h>
#include <stdint.h>

enum { ADC0844_MICROSECONDS = 40 };
struct Adc0844 {      // part of a board's state
	int64_t done;     // when the conversion under way ends, in the board's ticks; INT64_MAX for none
	uint8_t channel, result;
	uint8_t asks;     // its INTR pin
	uint8_t spare[5];
};
static inline void adc0844Power(struct Adc0844* a) {
	*a = (struct Adc0844) { .done = INT64_MAX, .channel = 15, .result = 0xFF };
}
static inline void adc0844Start(struct Adc0844* a, uint8_t channel, int64_t now, int64_t ticks) {  // ticks: the microseconds' length
	a->channel = channel & 15, a->asks = 0, a->done = now + ticks;
}
static inline void adc0844Done(struct Adc0844* a, const uint8_t levels[4]) {  // at that time
	int const first = levels[a->channel & 3];
	int result = first;
	if (a->channel >= 12) {  // against the fourth
		result = a->channel == 15 ? 0 : 0xFF - (levels[3] - first);
	} else if (!(a->channel & 4)) {
		result = 0xFF - (levels[(a->channel & 3) ^ 1] - first);
	}
	a->result = (uint8_t) (result < 0 ? 0 : result > 0xFF ? 0xFF : result);
	a->done = INT64_MAX, a->asks = 1;
}
static inline uint8_t adc0844Read(struct Adc0844* a) {
	a->asks = 0;
	return a->result;
}

#endif
