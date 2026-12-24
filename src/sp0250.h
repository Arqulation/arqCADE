/* Copyright (c) Olivier Galibert
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later */

// General Instrument's SP0250 of 1981, which speaks: a pulse for every period of the voice, or noise, goes through six filters of the second order.
// A processor gives it 15 bytes for every stretch of speech, one stretch ahead of the one that sounds.

#ifndef ARQCADE_SP0250_H
#define ARQCADE_SP0250_H

#include <stdbool.h>
#include <stdint.h>

enum { SP0250_CLOCKS = 312, SP0250_FILTERS = 6, SP0250_BYTES = 15 };  // it makes a sample in so many of its clocks

struct Sp0250 {                  // part of a board's state
	struct Sp0250Filter {
		int16_t f, b, z1, z2;
	} filter[SP0250_FILTERS];
	int16_t loud;
	uint16_t noise;              // a shift register of 15 bits
	uint8_t next[SP0250_BYTES], given;  // the next stretch, and how much of it is there
	uint8_t voiced, period, into;       // the pulse's period, and how far into it
	uint8_t periods, gone;       // the stretch's length, and what has gone of it
	uint8_t spare[3];
};

void sp0250Power(struct Sp0250* s);
int sp0250Sample(struct Sp0250* s);  // the next one, from -64 to 63
void sp0250Write(struct Sp0250* s, uint8_t data);
static inline bool sp0250Asks(const struct Sp0250* s) {  // DRQ: it takes a byte
	return s->given < SP0250_BYTES;
}
void sp0250Loaded(struct Sp0250* s);

#endif
