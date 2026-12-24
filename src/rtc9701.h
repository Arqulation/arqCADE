/* Copyright (c) Angelo Salese, David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's devices/machine/rtc9701.cpp (BSD-3-Clause). */

// Epson's RTC-9701: a clock and an EEPROM of 256 words on one serial line. After the chip's select goes low, four bits of a command come in at the clock's
// rising edges, then an address (four bits for the clock, twelve for the EEPROM), then the data, or the data goes out. The highest bit comes first.

#ifndef ARQCADE_RTC9701_H
#define ARQCADE_RTC9701_H

#include "calendar.h"

#include <stdbool.h>
#include <stdint.h>

enum { RTC9701_BYTES = 512 };
struct Rtc9701 {                      // part of a board's state; the EEPROM's bytes are the board's, each word's upper byte first
	uint32_t part;                    // of a second, in the unit its owner counts in
	uint8_t time[CALENDAR_FIELDS];
	uint16_t address, data;
	uint8_t state, count;             // what it is at, and how many bits of that have come
	uint8_t clock, selected;
};

void rtc9701Power(struct Rtc9701* c, int64_t secondsSince2000);
void rtc9701Run(struct Rtc9701* c, uint32_t passed, uint32_t second);  // second: a second in the owner's unit
void rtc9701Set(struct Rtc9701* c, uint8_t eeprom[RTC9701_BYTES], bool select, bool clock, bool in);
bool rtc9701Out(const struct Rtc9701* c);
void rtc9701Loaded(struct Rtc9701* c);

#endif
