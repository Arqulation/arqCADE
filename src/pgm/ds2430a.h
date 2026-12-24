/* Copyright (c) AJR
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's devices/machine/ds2430a.cpp (BSD-3-Clause). */

// Dallas' DS2430A: an EEPROM of 32 bytes on one line, which both ends pull low. The length of a pulse says what it is: 480 µs resets the chip,
// 60 µs are a 0, less than 15 µs are a 1 or ask for a bit. Times are in nanoseconds from the frame's start.

#ifndef ARQCADE_DS2430A_H
#define ARQCADE_DS2430A_H

#include <stdbool.h>
#include <stdint.h>

enum { DS2430A_BYTES = 32, DS2430A_NUMBER = 8 };

struct Ds2430a {                  // part of a board's state
	uint8_t data[DS2430A_BYTES], scratch[DS2430A_BYTES];
	uint8_t number[DS2430A_NUMBER];  // the one burnt into the chip: its kind, its own number and a checksum
	uint8_t once[DS2430A_NUMBER];    // what is written for the register that can be set once
	int64_t began;                // when the line went low last, or before when it isn't looked at
	int64_t next;                 // when the chip does something by itself, or INT64_MAX
	uint16_t bits;                // of what is going on
	uint8_t doing;                // enum Doing in ds2430a.c
	uint8_t shift, command, first;
	uint8_t in, out;              // what the board and the chip make of the line: 0 is low
};

void ds2430aPower(struct Ds2430a* d);  // its data and number stay
void ds2430aSet(struct Ds2430a* d, bool high, int64_t nanos);
bool ds2430aRead(struct Ds2430a* d, int64_t nanos);
void ds2430aFrame(struct Ds2430a* d, int64_t nanos);
void ds2430aLoaded(struct Ds2430a* d);

#endif
