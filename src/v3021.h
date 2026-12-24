/* Copyright (c) Angelo Salese, cam900
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's devices/machine/v3021.cpp (BSD-3-Clause). */

// EM Microelectronic-Marin's V3021: a clock on one line of data. Each access carries a bit: four of an address, the lowest first, then the eight of
// that register. Two addresses carry no data: they copy the time to the registers or back.

#ifndef ARQCADE_V3021_H
#define ARQCADE_V3021_H

#include "calendar.h"

#include <stdbool.h>
#include <stdint.h>

enum { V3021_REGISTERS = 10, V3021_TIMES = CALENDAR_FIELDS };
struct V3021 {                        // part of a board's state
	uint32_t part;                    // of a second, in the unit its owner counts in
	uint8_t time[V3021_TIMES];        // as calendar.h has it, which is this chip's order too
	uint8_t ram[V3021_REGISTERS];     // control, what changed, and the time as it was copied
	uint8_t address, shift, count;
	uint8_t inData;
	uint8_t spare[2];
};

void v3021Power(struct V3021* c, int64_t secondsSince2000);
void v3021Run(struct V3021* c, uint32_t passed, uint32_t second);  // second: a second in the owner's unit
bool v3021Read(struct V3021* c);
void v3021Write(struct V3021* c, bool bit);
void v3021Loaded(struct V3021* c);

#endif
