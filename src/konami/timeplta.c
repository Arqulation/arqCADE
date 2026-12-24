/* Copyright (c) Nicola Salmoria
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's shared/timeplt_a.cpp (BSD-3-Clause). */

#include "timeplta.h"

enum { LATCH = SMALL_REGISTERS - 2, ASKED = SMALL_REGISTERS - 3 };  // small.registers

uint8_t timepltaIn(unsigned port) {
	// The clock divided by 512, then by ten in a counter whose bits come out in another order
	static const uint8_t counter[10] = { 0x00, 0x10, 0x20, 0x30, 0x40, 0x90, 0xA0, 0xB0, 0xA0, 0xD0 };
	return port ? counter[smallCycles(TIMEPLTA_CPU) / 512 % 10] : small.registers[LATCH];
}

uint8_t timepltaRead(uint16_t at) {
	switch (at >> 12) {
	case 4: return smallSoundRead(TIMEPLTA_FIRST, 1);
	case 6: return smallSoundRead(TIMEPLTA_SECOND, 1);
	default: return 0;
	}
}

void timepltaWrite(uint16_t at, uint8_t data) {
	if (at & 0x8000) {  // two capacitors for each output, switched by the address
		for (unsigned i = 0; i < 3; i++) {
			smallSoundFilter(TIMEPLTA_SECOND, i, at >> 2 * i & 3);
			smallSoundFilter(TIMEPLTA_FIRST, i, at >> (2 * i + 6) & 3);
		}
	} else if (at >= 0x4000) {
		smallSoundWrite(at >> 13 & 1 ? TIMEPLTA_SECOND : TIMEPLTA_FIRST, ~at >> 12 & 1, data);
	}
}

bool timepltaLoad(uint8_t* ram) {
	const uint8_t* const rom = smallRom(TIMEPLTA_CPU, 0, 0x3000);
	smallMap(TIMEPLTA_CPU, 0x0000, 0x2FFF, rom, NULL);
	for (unsigned at = 0x3000; at < 0x4000; at += TIMEPLTA_RAM) {
		smallMap(TIMEPLTA_CPU, at, at + TIMEPLTA_RAM - 1, ram, ram);
	}
	return rom != NULL;
}

void timepltaLatch(uint8_t data) {
	smallTo(TIMEPLTA_CPU);
	small.registers[LATCH] = data;
}

void timepltaTrigger(bool on) {
	if (on && !small.registers[ASKED]) {
		smallTo(TIMEPLTA_CPU);
		smallIrqOnce(TIMEPLTA_CPU);
	}
	small.registers[ASKED] = on;
}

void timepltaMute(bool mute) {
	smallSoundMute(mute);
}

const struct SmallChip timepltaChips[] = {
	{ TIMEPLTA_PSG, .in = timepltaIn }, { TIMEPLTA_PSG }, { .kind = SMALL_S_END },
};
