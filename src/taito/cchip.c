/* Copyright (c) Jonathan Gevaryahu, David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's taito/taitocchip.cpp (BSD-3-Clause). */

#include "cchip.h"
#include "upd7810.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { FIXED = 0x1000, OWN = 0x2000, PAGE = 0x400, PAGES = 8, BANK = 0x600 };

static struct {
	struct Upd7810 cpu;
	struct ArcClock clock;
	uint8_t ram[PAGES * PAGE];
	uint8_t page[2];     // the one its processor sees, and the one the 68000 does
	uint8_t shared[4];   // in the gate array
	uint8_t spare[2];
} chip;
static struct {
	uint8_t* fixed;
	const uint8_t* own;
	uint64_t hertz, base;  // the processor's states a second, and the board's ticks
	struct CchipWires wires;
} hw;

static uint8_t side(unsigned who, unsigned n) {
	return n < PAGE ? chip.ram[chip.page[who] * PAGE + n] : n < BANK ? chip.shared[n & 3] : 0;
}

static void sideSet(unsigned who, unsigned n, uint8_t data) {
	if (n < PAGE) {
		chip.ram[chip.page[who] * PAGE + n] = data;
	} else if (n == BANK) {
		chip.page[who] = data & (PAGES - 1);
	} else {
		chip.shared[n & 3] = data;
	}
}

static uint8_t updBusRead(uint16_t a) {
	return a < 0x1000 ? hw.fixed[a] : a < 0x1800 ? side(0, a & 0x7FF) : a >= 0x2000 && a < 0x4000 ? hw.own[a & (OWN - 1)] : 0;
}

static void updBusWrite(uint16_t a, uint8_t data) {
	if (a >= 0x1000 && a < 0x1800) {
		sideSet(0, a & 0x7FF, data);
	}
}

static uint8_t wire(unsigned n) {
	return hw.wires.in ? hw.wires.in(n) : 0;
}

static void wireOut(unsigned n, uint8_t data) {
	if (hw.wires.out && n < 3) {
		hw.wires.out(n, data);
	}
}

#define upd chip.cpu
#define UPD_READ(a) updBusRead(a)
#define UPD_WRITE(a, data) updBusWrite(a, data)
#define UPD_PORT_IN(n) ((n) < 3 ? wire(n) : 0xFF)
#define UPD_PORT_OUT(n, data) wireOut(n, data)
#define UPD_ANALOG(n) ((uint8_t) (wire(3) >> (n) & 1 ? 0xFF : 0))
#include "upd7810.inc"

bool cchipLoad(uint64_t hertz, uint64_t ticksSecond, const struct CchipWires* wires, char* problem, size_t size) {
	const struct ArcMemory* const own = arcMemory("cchip:cchip_eprom");
	cchipUnload();
	hw.fixed = arcChipFile("cchip", 0x43021521, FIXED);
	if (!hw.fixed || !own || own->size < OWN) {
		snprintf(problem, size, "Taito's C-Chip needs its own ROM: cchip.zip, with cchip_upd78c11.bin, beside the set or in the system folder");
		return false;
	}
	hw.own = own->data;
	if (wires) {
		hw.wires = *wires;
	}
	hw.hertz = hertz / 3, hw.base = ticksSecond;
	arcStatePart(&chip, sizeof(chip), NULL);
	return true;
}

void cchipUnload(void) {
	free(hw.fixed);
	memset(&hw, 0, sizeof(hw));
}

void cchipPower(void) {
	memset(&chip, 0, sizeof(chip));
	arcClockSet(&chip.clock, hw.hertz, hw.base);
	updPower();
}

void cchipLoaded(void) {
	updLoaded();
	chip.cpu.clock = chip.cpu.clock < 0 || chip.cpu.clock > 100000 ? 0 : chip.cpu.clock;
	chip.clock.hertz = hw.hertz, chip.clock.base = hw.base, chip.clock.rest %= hw.base;
	chip.page[0] &= PAGES - 1, chip.page[1] &= PAGES - 1;
}

void cchipTo(uint64_t ticks) {
	updRun(arcCycles(&chip.clock, ticks));
}

uint8_t cchipRead(unsigned n) {
	return side(1, n & 0x7FF);
}

void cchipWrite(unsigned n, uint8_t data) {
	sideSet(1, n & 0x7FF, data);
}

void cchipInterrupt(void) {
	updInt1(true);
	updInt1(false);
}

void cchipFrame(uint64_t ticks) {
	cchipTo(ticks);
	updFrame(arcClockFrame(&chip.clock, ticks));
}
