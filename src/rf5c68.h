/* Copyright (c) Olivier Galibert, Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's devices/sound/rf5c68.cpp (BSD-3-Clause). */

// Ricoh's RF5C68: eight voices of samples from 64 KiB of its own RAM

#ifndef ARQCADE_RF5C68_H
#define ARQCADE_RF5C68_H

#include <stdbool.h>
#include <stdint.h>

enum { RF5C68_DIVIDER = 384 };  // clocks to a sample

struct Rf5c68 {
	uint8_t ram[0x10000];
	struct {
		uint32_t at;     // in 1/2048 of a sample
		uint16_t step, loop;
		uint8_t start, volume, pan, on;
	} voices[8];
	uint8_t on, voice, bank;
	uint8_t spare;
};

void rf5c68Power(struct Rf5c68* r);
void rf5c68Write(struct Rf5c68* r, unsigned address, uint8_t data);  // 13 bits, the upper half its RAM
uint8_t rf5c68Read(const struct Rf5c68* r, unsigned address);
void rf5c68Clock(struct Rf5c68* r, int32_t out[2]);  // a sample, left and right

#endif
