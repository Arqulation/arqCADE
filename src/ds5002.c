/* Copyright (c) Steve Ellenoff, Manuel Abadia, Couriersud, David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's cpu/mcs51/ds5002fp.cpp and gaelco/gaelco_ds5002fp.cpp (BSD-3-Clause). */

#include "ds5002.h"

#include <string.h>

enum {
	PCON = 0x87, IP = 0xB8, CRCR = 0xC1, MCON = 0xC6, TA = 0xC7, RNR = 0xCF, RPCTL = 0xD8,
	ELSEWHERE = 4, WHOLE = 2,   // MCON's: all of it goes to other chips; nothing of it to the RAM's data half
	OUTWARD = 0x20, READY = 0x80,  // RPCTL's
	OPEN = 10,                  // cycles that a protected register can be written in
	NUMBER = 160,               // from one random number to the next
	FAR = 1000000,
};

static struct Ds5002* chip;
static struct Arc8051Bus bus;
static const struct ArcMemory *program, *inner;
static uint8_t kept[DS5002_RAM];  // how its RAM differs from the set's
static uint8_t (*readBoard)(uint16_t at);
static void (*writeBoard)(uint16_t at, uint8_t data);

#define S(n) chip->cpu.sfr[(n) - 0x80]

// Whether a place of data is in its own RAM: from the partition on, up to the end of the range
static bool inside(uint16_t at) {
	static const uint16_t ends[4] = { 0x1FFF, 0x3FFF, 0x7FFF, 0xFFFF };
	unsigned const part = S(MCON) >> 4;
	return !(S(MCON) & (ELSEWHERE | WHOLE)) && !(S(RPCTL) & OUTWARD) && part < 15 && at >= part << 12 && at <= ends[chip->range];
}

static uint8_t dataRead(uint16_t at) {
	if (S(MCON) & ELSEWHERE) {
		return 0;
	}
	return inside(at) ? at < DS5002_RAM ? program->data[at] ^ kept[at] : 0 : readBoard(at);
}

static void dataWrite(uint16_t at, uint8_t data) {
	if (S(MCON) & ELSEWHERE) {
		return;
	}
	if (!inside(at)) {
		writeBoard(at, data);
	} else if (at < DS5002_RAM) {
		kept[at] = data ^ program->data[at];
	}
}

static uint8_t special(uint8_t place, uint8_t holds) {
	bool const ready = chip->cpu.clock >= chip->number;
	if (place == RPCTL) {
		return (uint8_t) ((holds & ~READY) | (ready ? READY : 0));
	} else if (place == RNR) {
		if (!ready) {
			return 0;
		}
		chip->number = chip->cpu.clock + NUMBER;
		chip->random = 1664525 * chip->random + 1013904223;  // (MAME's; the chip takes noise)
		return (uint8_t) (chip->random >> 16);
	}
	return holds;
}

// Some bits of some registers only change shortly after AA and 55 have been written to TA, and others never.
static uint8_t specialSet(uint8_t place, uint8_t holds, uint8_t data) {
	uint8_t always, ever = 0xFF;
	bool const open = chip->cpu.clock - chip->opened <= OPEN;
	switch (place) {
	case TA:
		if (data == 0xAA && !open) {
			chip->opened = chip->cpu.clock;
		}
		return data;
	case PCON: always = 0xB9; break;
	case IP: always = 0x7F; break;
	case CRCR: always = 0xFF, ever = 0x0F; break;
	case MCON: always = 0x0F, ever = 0xF7; break;
	case RPCTL: always = 0xEF, ever = 0xFE; break;
	default: return data;
	}
	uint8_t const now = (open && S(TA) == 0x55 ? 0xFF : always) & ever;
	return (uint8_t) ((holds & ~now) | (data & now));
}

bool ds5002Load(const char* sram, const char* internal, uint8_t (*read)(uint16_t at), void (*write)(uint16_t at, uint8_t data)) {
	program = arcMemory(sram), inner = arcMemory(internal);
	if (!program || program->size < DS5002_RAM || !inner || inner->size < 0x100) {
		return false;
	}
	readBoard = read, writeBoard = write;
	bus = (struct Arc8051Bus) { .rom = program->data, .mask = DS5002_RAM - 1, .read = dataRead, .write = dataWrite, .special = special, .specialSet = specialSet };
	memset(kept, 0, sizeof(kept));
	arcKept = (struct ArcKept) { kept, sizeof(kept) };
	arcStatePart(kept, sizeof(kept), NULL);
	return true;
}

// Its RAM inside and three of its registers live on the battery too: they are what they were when its program was read out.
void ds5002Power(struct Ds5002* d) {
	memset(d, 0, sizeof(*d));
	chip = d;
	arc8051Reset(&d->cpu);
	memcpy(d->cpu.ram, inner->data, sizeof(d->cpu.ram));
	S(MCON) = inner->data[MCON], S(RPCTL) = inner->data[RPCTL], S(CRCR) = inner->data[CRCR];
	d->range = (uint8_t) ((S(MCON) >> 3 & 1) << 1 | (S(RPCTL) & 1));
	d->random = 0x9D14ABD7;
	d->opened = -FAR, d->number = NUMBER;
}

void ds5002To(struct Ds5002* d, int64_t cycle) {
	chip = d;
	arc8051Run(&d->cpu, &bus, cycle);
}

void ds5002Frame(struct Ds5002* d, int64_t cycles) {
	d->cpu.clock -= cycles;
	d->opened = d->opened < -FAR ? -FAR : d->opened - cycles;
	d->number = d->number < -FAR ? -FAR : d->number - cycles;
}

void ds5002Loaded(struct Ds5002* d) {
	arc8051Loaded(&d->cpu);
	d->range &= 3;
	d->opened = d->opened > FAR || d->opened < -2 * FAR ? -FAR : d->opened;
	d->number = d->number > FAR || d->number < -2 * FAR ? -FAR : d->number;
}
