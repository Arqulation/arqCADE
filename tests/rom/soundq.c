/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The QSound board's test program: a tune on two of the chip's voices, one going from side to side, kept in time by the
// board's 250 interrupts a second. It counts notes at 0xcffe and takes the 68000's word at 0xcfff, both shared RAM.

#include <stdint.h>

__at(0xCFFE) volatile uint8_t notes;
__at(0xCFFF) volatile uint8_t command;
__at(0xD000) volatile uint8_t dataHigh;
__at(0xD001) volatile uint8_t dataLow;
__at(0xD002) volatile uint8_t place;
__at(0xD007) volatile uint8_t ready;

static volatile uint8_t ticks;

void interrupted(void) __critical __interrupt(0) {
	ticks++;
}

static void put(uint8_t reg, uint16_t value) {
	while (!(ready & 0x80)) {
	}
	dataHigh = value >> 8;
	dataLow = (uint8_t) value;
	place = reg;
}

static const uint16_t pitches[] = { 0x0B22, 0x0D3F, 0x10B2, 0x1644, 0x10B2, 0x0D3F, 0x0C80, 0x0EDF, 0x12BF, 0x1900, 0x12BF, 0x0EDF, 0x0858, 0x0B22, 0x0D3F, 0x10B2 };

void main(void) {
	uint8_t next = 0, step = 0;
	for (uint8_t v = 0; v < 2; v++) {
		uint8_t const r = v << 3;
		put((uint8_t) (r + 0xF8) & 0x7F, 0x8000);  // (a voice's bank is kept with the voice before)
		put(r | 1, v ? 0x140 : 0x100);
		put(r | 2, pitches[0]);
		put(r | 3, 0);
		put(r | 4, 0x40);
		put(r | 5, v ? 0x180 : 0x140);
		put(r | 6, 0);
		put(0x80 | v, 0x120);
	}
	for (uint8_t i = 0; i < 4; i++) {
		put(0xE4 + i, 0x3FFF);
	}
	__asm__("ei");
	uint16_t volume = 0;
	for (;;) {
		if ((uint8_t) (ticks - next) >= 128) {
			continue;
		}
		next++;
		if (!(next & 31)) {
			put(step & 1 ? 0x0A : 0x02, pitches[(step + command) & 15]);
			volume = 0x1800;
			notes = ++step;
			put(0x81, 0x110 + (step & 31));
		}
		volume -= volume >> 5;
		put(0x06, volume);
		put(0x0E, volume >> 1);
	}
}
