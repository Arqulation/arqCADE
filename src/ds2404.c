/* Copyright (c) Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's devices/machine/ds2404.cpp (BSD-3-Clause). */

#include "ds2404.h"

#include <string.h>

enum { IDLE, COMMAND, LOW, HIGH, LAST, RUNS };          // steps
enum { SKIP_ROM = 0xCC, WRITE = 0x0F, COPY = 0x55, READ = 0xF0 };
enum { COUNTER = 0x202, PAD = 32 };

static uint8_t* placeOf(struct Ds2404* d, uint8_t* ram) {  // NULL for none
	return d->address < DS2404_RAM ? &ram[d->address] : d->address >= COUNTER && d->address < COUNTER + sizeof(d->counter) ? &d->counter[d->address - COUNTER] : NULL;
}

void ds2404Power(struct Ds2404* d, uint32_t time) {
	memset(d, 0, sizeof(*d));
	for (unsigned i = 0; i < 4; i++) {
		d->counter[1 + i] = (uint8_t) (time >> 8 * i);
	}
}

void ds2404Reset(struct Ds2404* d) {
	d->step = IDLE;
}

static void begin(struct Ds2404* d, uint8_t* ram) {
	d->step = RUNS, d->offset = d->address & (PAD - 1);
	if (d->command == READ) {
		d->address--;                                   // (the first clock brings it to the first byte)
	} else if (d->command == COPY) {
		for (unsigned i = 0; i <= d->last; i++, d->address++) {
			uint8_t* const to = placeOf(d, ram);
			if (to) {
				*to = i < PAD ? d->pad[i] : 0;
			}
		}
	}
}

void ds2404Write(struct Ds2404* d, uint8_t* ram, uint8_t data) {
	switch (d->step) {
	case IDLE: d->step = data == SKIP_ROM ? COMMAND : IDLE; break;
	case COMMAND: d->command = data, d->step = data == WRITE || data == COPY || data == READ ? LOW : COMMAND; break;
	case LOW: d->low = data, d->step = HIGH; break;
	case HIGH:
		d->address = (uint16_t) (data << 8 | d->low);
		if (d->command == COPY) {
			d->step = LAST;
		} else {
			begin(d, ram);
		}
		break;
	case LAST: d->last = data, begin(d, ram); break;
	default:
		if (d->command == WRITE && d->offset < PAD) {
			d->pad[d->offset++] = data;
		}
		break;
	}
}

uint8_t ds2404Read(const struct Ds2404* d, const uint8_t* ram) {
	unsigned const at = d->address;
	if (d->step != RUNS || d->command != READ) {
		return 0;
	}
	return at < DS2404_RAM ? ram[at] : at >= COUNTER && at < COUNTER + sizeof(d->counter) ? d->counter[at - COUNTER] : 0;
}

void ds2404Clock(struct Ds2404* d) {
	d->address = (uint16_t) (d->address + (d->step == RUNS && d->command == READ));
}

void ds2404Frame(struct Ds2404* d, uint32_t ticks, uint32_t hertz) {
	for (d->part += (int64_t) ticks * 256; d->part >= hertz; d->part -= hertz) {
		for (unsigned i = 0; i < sizeof(d->counter) && !++d->counter[i]; i++) {}
	}
}

void ds2404Loaded(struct Ds2404* d) {
	d->step = d->step > RUNS ? IDLE : d->step;
	d->part = d->part < 0 || d->part > INT64_C(1) << 40 ? 0 : d->part;
}
