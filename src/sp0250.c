/* Copyright (c) Olivier Galibert
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's devices/sound/sp0250.cpp (BSD-3-Clause). */

#include "sp0250.h"

#include <string.h>

// A filter's coefficient: seven bits of size, from a ROM inside whose steps get finer as it grows, and one of sign
static int16_t coefficient(uint8_t byte) {
	unsigned const n = byte & 0x7F;
	unsigned const size = !n ? 0 : n < 38 ? 8 * n + 1 : n < 70 ? 4 * n + 149 : n < 97 ? 2 * n + 287 : n + 384;
	return (int16_t) (byte & 0x80 ? (int) size : -(int) size);
}

// The stretch that it has been given begins.
static void begin(struct Sp0250* s) {
	static const uint8_t places[SP0250_FILTERS] = { 0, 3, 6, 9, 11, 13 };
	for (unsigned i = 0; i < SP0250_FILTERS; i++) {
		s->filter[i] = (struct Sp0250Filter) { .b = coefficient(s->next[places[i]]), .f = coefficient(s->next[places[i] + 1]) };
	}
	s->loud = (int16_t) ((s->next[2] & 0x1F) << (s->next[2] >> 5));
	s->period = s->next[5];
	s->periods = s->next[8] & 0x3F, s->voiced = s->next[8] >> 6 & 1;
	s->given = s->into = s->gone = 0;
}

void sp0250Power(struct Sp0250* s) {
	memset(s, 0, sizeof(*s));
	s->noise = 0x7FFF;
	begin(s);
}

void sp0250Write(struct Sp0250* s, uint8_t data) {
	if (sp0250Asks(s)) {
		s->next[s->given++] = data;
	}
}

int sp0250Sample(struct Sp0250* s) {
	if (s->gone >= s->periods) {
		if (!sp0250Asks(s)) {
			begin(s);
		} else {  // (while it waits it does nothing for one period at a time)
			s->periods = 1, s->into = s->gone = 0;
		}
	}
	s->noise = (uint16_t) (s->noise >> 1 | ((s->noise ^ s->noise >> 1) & 1) << 14);
	int16_t z = s->voiced ? (s->into ? 0 : s->loud) : s->noise & 1 ? s->loud : (int16_t) -s->loud;
	for (unsigned i = 0; i < SP0250_FILTERS; i++) {
		struct Sp0250Filter* const f = &s->filter[i];
		z = (int16_t) (z + (f->z1 * f->f >> 8) + (f->z2 * f->b >> 9));
		f->z2 = f->z1, f->z1 = z;
	}
	if (s->into++ == s->period) {
		s->into = 0, s->gone++;
	}
	int const out = z >> 6;
	return out < -64 ? -64 : out > 63 ? 63 : out;
}

void sp0250Loaded(struct Sp0250* s) {
	s->given = s->given > SP0250_BYTES ? SP0250_BYTES : s->given;
	s->voiced &= 1, s->noise &= 0x7FFF, s->noise = s->noise ? s->noise : 0x7FFF;
}
