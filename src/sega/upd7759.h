/* Copyright (c) Juergen Buchmueller, Mike Balfour, Howie Cohen, Olivier Galibert, Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's sound/upd7759.cpp (BSD-3-Clause). */

// NEC's µPD7759, which speaks from ADPCM data. Alone, with /MD high, it reads its own ROM, from which /ST has it say one of up to 256 things.
// With /MD low the sound processor feeds it a byte each time it asks (/DRQ).

#ifndef ARQCADE_UPD7759_H
#define ARQCADE_UPD7759_H

#include <stdbool.h>
#include <stdint.h>

enum { UPD7759_CLOCK = 640000 };  // its own ceramic resonator

struct Upd7759 {
	int32_t left;       // clocks to the next step
	int32_t afterLeft;  // and the step's after /DRQ is let go
	int16_t sample;
	uint16_t nibbles;
	uint8_t fifo, reset, md, drq, state, after;
	uint8_t slave, wanted, last, header, rate, heard, repeat;
	int8_t level;
	uint8_t data;
	uint8_t start;      // the line /ST
	uint8_t spare[2];
	uint32_t offset, repeatOffset;  // where it reads in its ROM
};
struct Upd7759Rom {     // of a chip alone
	const uint8_t* data;
	uint32_t size;
	uint32_t bank;      // of 128 KB
};

void upd7759Power(struct Upd7759* u);
// Each gives true when /DRQ has just been asserted, which is an NMI on Sega's boards.
bool upd7759Step(struct Upd7759* u);                 // when `left` clocks have gone by
void upd7759StepAlone(struct Upd7759* u, const struct Upd7759Rom* rom);  // the same for one with its own ROM
void upd7759Reset(struct Upd7759* u, bool high);
void upd7759Md(struct Upd7759* u, bool high);
void upd7759Start(struct Upd7759* u, bool high);     // of a chip alone: it says what `fifo` has the number of when the line falls
static inline bool upd7759Busy(const struct Upd7759* u) {
	return u->state != 0;
}
void upd7759Loaded(struct Upd7759* u);

#endif
