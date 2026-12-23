/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// National's ADC0808 and ADC0809: eight analog inputs, one of which a write chooses and starts to convert. After National's data
// sheet, with the clocks from the write to the result as MAME's machine/adc0808.cpp counts them. The boards here keep its EOC in a
// flip-flop that asks for an interrupt until the result is read.

#ifndef ARQCADE_ADC0808_H
#define ARQCADE_ADC0808_H

#include <stdint.h>

enum { ADC0808_CLOCKS = 66 };
struct Adc0808 {      // part of a board's state
	int64_t done;     // when the conversion under way ends, in the board's ticks
	uint8_t busy, input, result, asks;
	uint8_t spare[4];
};
static inline void adc0808Start(struct Adc0808* a, unsigned input, int64_t now, int64_t ticks) {  // ticks: ADC0808_CLOCKS' length
	a->input = input & 7, a->busy = 1, a->done = now + ticks;
}
static inline void adc0808Done(struct Adc0808* a, uint8_t level) {
	a->busy = 0, a->asks = 1, a->result = level;
}
static inline uint8_t adc0808Read(struct Adc0808* a) {
	a->asks = 0;
	return a->result;
}

#endif
