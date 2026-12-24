/* Copyright (c) hap
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's sound/tc8830f.cpp (BSD-3-Clause). */

// Toshiba's TC8830F as chkun has it: recorded sounds of a bit a sample out of its own ROM, controlled through four pins, a nibble at a time. Only the
// commands that this needs are here.

#ifndef ARQCADE_KONAMI_TC8830F_H
#define ARQCADE_KONAMI_TC8830F_H

#include <stdbool.h>
#include <stdint.h>

enum { TC8830F_CLOCKS = 16 };  // to a sample here; one of the chip's own lasts for one to four of them

struct Tc8830fRom {
	const uint8_t* data;
	uint32_t size;             // a power of two
};
struct Tc8830f {
	uint32_t at, stop;         // bytes of the ROM
	int32_t step, level;
	uint8_t playing;
	uint8_t bit;               // of the byte
	uint8_t past;              // the last bits
	uint8_t rate, wait;        // how many samples a bit doesn't last out of four, and how many of them are over
	uint8_t command, nibble;   // what is being written, and which nibble of it comes next; 0: a command
	uint8_t phrase;
};
void tc8830fReset(struct Tc8830f* c, const struct Tc8830fRom* rom);
void tc8830fWrite(struct Tc8830f* c, const struct Tc8830fRom* rom, uint8_t nibble);
int32_t tc8830fStep(struct Tc8830f* c, const struct Tc8830fRom* rom);  // a sample of 16 bits
void tc8830fLoaded(struct Tc8830f* c);                                  // out of a state

#endif
