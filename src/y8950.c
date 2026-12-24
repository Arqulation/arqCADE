/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

#include "y8950.h"

#include <string.h>

static uint8_t* memory;  // the one that is running (nothing writes there: see y8950Write)
#define OPL_NAME(x) y8950Opl##x
#define OPL_MEMORY(y) memory
#define OPL_MEMORY_SIZE Y8950_MEMORY
#include "opl.inc"

static void from(const uint8_t* rom) {
	memory = (uint8_t*) rom;
}

void y8950Power(struct Y8950* y) {
	memset(y, 0, sizeof(*y));
	y8950OplPower(&y->fm);
}

void y8950To(struct Y8950* y, const uint8_t* rom, int64_t clock, struct ArcStream* s) {
	from(rom);
	for (; y->at + Y8950_SAMPLE <= clock; y->at += Y8950_SAMPLE) {
		int32_t const sound = y8950OplClock(&y->fm);
		arcStreamAdd(s, sound, sound);
	}
}

void y8950Write(struct Y8950* y, const uint8_t* rom, unsigned port, uint8_t data) {
	from(rom);
	if (!(port & 1)) {
		y8950OplAddress(&y->fm, data);
	} else if (y->fm.address == 0x07 && (data & 0x60) == 0x60) {
		y8950OplWrite(&y->fm, data & 0x1F);  // to record, or to store what the program gives: there is no RAM to take it
	} else {
		y8950OplWrite(&y->fm, data);
	}
}

uint8_t y8950Read(struct Y8950* y, const uint8_t* rom, unsigned port) {
	from(rom);
	return port & 1 ? y8950OplRead(&y->fm) : y8950OplStatus(&y->fm);
}

bool y8950Irq(const struct Y8950* y) {
	return y8950OplIrq(&y->fm);
}

int64_t y8950Next(const struct Y8950* y) {
	return y->at + (int64_t) y8950OplQuiet(&y->fm) * Y8950_SAMPLE;
}

void y8950Frame(struct Y8950* y, int64_t cycles) {
	y->at -= cycles;
}

void y8950Loaded(struct Y8950* y) {
	y8950OplLoaded(&y->fm);
	y->at = y->at < -100000 || y->at > 100000 ? 0 : y->at;
}
