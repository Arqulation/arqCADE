/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// Ricoh's RP5C01, and Toshiba's TC8521, which is the same: a clock whose digits are registers of four bits, and 13 bytes of RAM
// (its data sheet). Its alarm's pin isn't here: no board so far has it wired.

#ifndef ARQCADE_RP5C01_H
#define ARQCADE_RP5C01_H

#include <stdint.h>

enum { RP5C01_DIGITS = 13 };
struct Rp5c01 {
	uint32_t part;                      // of a second, in the unit its owner counts in
	uint8_t digits[2][RP5C01_DIGITS];   // the time's (from its seconds up to its years), and the alarm's with the 24 hours' mark
	uint8_t ram[RP5C01_DIGITS];
	uint8_t mode;
	uint8_t spare;
};

void rp5c01Power(struct Rp5c01* c, int64_t secondsSince2000);
void rp5c01Loaded(struct Rp5c01* c);
void rp5c01Run(struct Rp5c01* c, uint32_t passed, uint32_t second);  // second: a second in the owner's unit
uint8_t rp5c01Read(const struct Rp5c01* c, unsigned n);
void rp5c01Write(struct Rp5c01* c, unsigned n, uint8_t data);

#endif
