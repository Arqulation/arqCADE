/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The sound board's test program: a tune on the YM2151, kept in time by its timer A's interrupt, and a drum on the
// MSM6295 each time the 68000 sends a command with its top bit set.

#include <stdint.h>

__at(0xF000) volatile uint8_t ymAddress;
__at(0xF001) volatile uint8_t ymData;
__at(0xF002) volatile uint8_t oki;
__at(0xF008) volatile uint8_t latch;

static volatile uint8_t ticks;

static void ym(uint8_t reg, uint8_t value) {
	while (ymAddress & 0x80) {
	}
	ymAddress = reg;
	while (ymAddress & 0x80) {
	}
	ymData = value;
}

void interrupted(void) __critical __interrupt(0) {
	ticks++;
	ymAddress = 0x14;
	ymData = 0x15;  // timer A's flag cleared, and it goes on
}

static const uint8_t keys[] = { 0x3E, 0x44, 0x48, 0x4E, 0x48, 0x44, 0x41, 0x45, 0x4A, 0x51, 0x4A, 0x45, 0x39, 0x3E, 0x44, 0x49 };

void main(void) {
	uint8_t was = 0, step = 0, next = 0;
	for (uint8_t c = 0; c < 8; c++) {
		ym(0x08, c);
	}
	for (uint8_t c = 0; c < 3; c++) {
		ym(0x20 + c, c == 1 ? 0x7C : c == 2 ? 0xBC : 0xFC);  // left and right, one side each for two of them
		ym(0x28 + c, 0);
		ym(0x30 + c, 0);
		ym(0x38 + c, c << 4);
		for (uint8_t o = 0; o < 32; o += 8) {
			ym(0x40 + o + c, 0x01 + (o >> 3));
			ym(0x60 + o + c, o == 24 ? 0x08 : o == 16 ? 0x10 : 0x28);
			ym(0x80 + o + c, 0x1F);
			ym(0xA0 + o + c, 0x0A);
			ym(0xC0 + o + c, 0x04);
			ym(0xE0 + o + c, 0x46);
		}
	}
	ym(0x18, 0xC0), ym(0x19, 0x20), ym(0x1B, 2);
	ym(0x10, 0x83), ym(0x11, 0);  // 500 steps of 64 clocks: 112 a second
	ym(0x14, 0x15);
	__asm__("ei");
	for (;;) {
		uint8_t const now = latch;
		if (now != was) {
			was = now;
			if (now & 0x80) {
				oki = 0x80 | 1 + (now & 1);
				oki = now & 2 ? 0x20 : 0x10;
			}
		}
		if ((uint8_t) (ticks - next) < 128) {
			next = ticks + 14;
			__asm__("di");
			uint8_t const c = step % 3;
			ym(0x08, c);
			ym(0x28 + c, keys[step & 15]);
			ym(0x08, 0x78 | c);
			__asm__("ei");
			step++;
		}
	}
}
