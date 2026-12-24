/* Copyright (c) Angelo Salese, cam900
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's devices/machine/v3021.cpp (BSD-3-Clause). */

#include "v3021.h"

#include "board.h"

#include <string.h>

enum { CONTROL, CHANGES, FIRST_TIME, SET_TIME = 14, GET_TIME = 15, NO_SETTING = 0x10, ADDRESS_BITS = 4, DATA_BITS = 8 };

void v3021Power(struct V3021* c, int64_t seconds) {
	memset(c, 0, sizeof(*c));
	calendarSet(c->time, seconds);
	if (arcMameLike) {  // (MAME makes the week's number up)
		c->time[CALENDAR_WEEK] = (uint8_t) (((c->time[CALENDAR_DAY] >> 4) * 10 + (c->time[CALENDAR_DAY] & 15)) % 7 + 1);
	}
}

void v3021Run(struct V3021* c, uint32_t passed, uint32_t second) {
	c->part += passed;
	if (c->part >= second) {
		c->part -= second;
		calendarSecond(c->time);
	}
}

static void addressed(struct V3021* c) {
	c->count = 0;
	if (c->address == GET_TIME) {
		c->ram[CHANGES] = 0;
		for (unsigned i = 0; i < V3021_TIMES; i++) {
			static const uint8_t bits[V3021_TIMES] = { 1, 2, 4, 8, 0x10, 0x20, 0x40, 0x80 };
			c->ram[CHANGES] |= c->ram[FIRST_TIME + i] != c->time[i] ? bits[i] : 0;
			c->ram[FIRST_TIME + i] = c->time[i];
		}
	} else if (c->address == SET_TIME) {
		if (!(c->ram[CONTROL] & NO_SETTING)) {
			c->ram[CHANGES] = 0;
			memcpy(c->time, c->ram + FIRST_TIME, V3021_TIMES);
			c->part = 0;
		}
	} else {
		c->shift = c->address < V3021_REGISTERS ? c->ram[c->address] : 0;
		c->inData = true;
	}
}

// A read while the chip waits for an address isn't a bit of it: the address begins anew, so that eight reads bring the two sides together.
bool v3021Read(struct V3021* c) {
	bool const bit = c->shift & 1;
	c->shift >>= 1;
	if (!c->inData || ++c->count >= DATA_BITS) {
		c->count = c->inData = 0;
	}
	return bit;
}

void v3021Write(struct V3021* c, bool bit) {
	if (!c->inData) {
		c->address = (uint8_t) (c->address >> 1 | bit << (ADDRESS_BITS - 1));
		if (++c->count >= ADDRESS_BITS) {
			addressed(c);
		}
		return;
	}
	c->shift = (uint8_t) (c->shift >> 1 | bit << (DATA_BITS - 1));
	if (++c->count >= DATA_BITS) {
		if (c->address != CHANGES && c->address < V3021_REGISTERS) {
			c->ram[c->address] = c->shift;
		}
		c->count = c->inData = 0;
	}
}

void v3021Loaded(struct V3021* c) {
	c->address &= 15, c->inData &= 1;
	c->count &= DATA_BITS - 1;
}
