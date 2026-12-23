/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// ST's M48T35: 32 KB of battery-kept RAM whose last 8 bytes are a calendar (its data sheet, table 5); and its MK48T08, the same with 8 KB.

#ifndef ARQCADE_M48T35_H
#define ARQCADE_M48T35_H

#include <stdint.h>

enum { M48T35_SIZE = 0x8000, MK48T08_SIZE = 0x2000 };
struct M48t35 {
	int64_t seconds;      // since 2000-01-01, a Saturday
	uint32_t part;        // of a second, in the unit its owner counts in
	uint8_t shown[8];     // the calendar as the bus sees it, still while it's being read or written
};

void m48t35Set(struct M48t35* t, int64_t secondsSince2000);
// The time passes; second is a second in the owner's unit.
void m48t35Run(struct M48t35* t, uint32_t passed, uint32_t second);
uint8_t m48t35Read(const struct M48t35* t, const uint8_t* ram, uint16_t size, uint16_t address);
void m48t35Write(struct M48t35* t, uint8_t* ram, uint16_t size, uint16_t address, uint8_t data);

#endif
