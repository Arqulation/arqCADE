/* Copyright (c) Angelo Salese, David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's devices/machine/rtc9701.cpp (BSD-3-Clause). */

#include "rtc9701.h"

#include <string.h>

enum { COMMAND, TIME_WRITE, TIME_READ, WORD_WRITE, WORD_READ, ENABLE, STATES };
enum { COMMAND_BITS = 4, TIME_ADDRESS = 4, TIME_BITS = 8, WORD_ADDRESS = 12, WORD_BITS = 16, ENABLE_BITS = 12 };

// The registers of the time: the weekday is a bit of seven, the last one is for alarms, that no board uses
static const uint8_t fields[8] = { CALENDAR_SECOND, CALENDAR_MINUTE, CALENDAR_HOUR, CALENDAR_WEEKDAY, CALENDAR_DAY, CALENDAR_MONTH, CALENDAR_YEAR, CALENDAR_FIELDS };

static uint8_t timeRead(const struct Rtc9701* c, unsigned reg) {
	unsigned const field = fields[reg & 7];
	return field == CALENDAR_FIELDS ? 0x20 : field == CALENDAR_WEEKDAY ? (uint8_t) (1u << ((c->time[field] + 6u) % 7)) : c->time[field];
}

static void timeWrite(struct Rtc9701* c, unsigned reg, uint8_t data) {
	unsigned const field = fields[reg & 7];
	if (field == CALENDAR_WEEKDAY) {
		for (uint8_t day = 0; day < 7; day++) {
			if (data >> day & 1) {
				c->time[field] = day + 1;
			}
		}
	} else if (field != CALENDAR_FIELDS) {
		c->time[field] = data;
	}
}

void rtc9701Power(struct Rtc9701* c, int64_t seconds) {
	memset(c, 0, sizeof(*c));
	calendarSet(c->time, seconds);
}

void rtc9701Run(struct Rtc9701* c, uint32_t passed, uint32_t second) {
	c->part += passed;
	if (c->part >= second) {
		c->part -= second;
		calendarSecond(c->time);
	}
}

static void begin(struct Rtc9701* c, unsigned state) {
	c->state = (uint8_t) state;
	c->count = 0;
	c->address = c->data = 0;
}

static void bitIn(struct Rtc9701* c, uint8_t* eeprom, bool bit) {
	static const uint8_t states[16] = { [0x0] = TIME_WRITE, [0x2] = WORD_WRITE, [0x6] = ENABLE, [0x8] = TIME_READ, [0xA] = WORD_READ };
	static const uint8_t addressBits[STATES] = { COMMAND_BITS, TIME_ADDRESS, TIME_ADDRESS, WORD_ADDRESS, WORD_ADDRESS, ENABLE_BITS };
	bool const addressed = c->count >= addressBits[c->state];
	if (addressed) {
		c->data = (uint16_t) (c->data << 1 | bit);
	} else {
		c->address = (uint16_t) (c->address << 1 | bit);
	}
	c->count += c->count < 0xFF;
	uint8_t* const word = &eeprom[c->address & 0x1FE];  // (the address is one of bytes, and its lowest bit says nothing)
	if (c->state == TIME_WRITE && c->count == TIME_ADDRESS + TIME_BITS) {
		timeWrite(c, c->address, (uint8_t) c->data);
		begin(c, COMMAND);
	} else if (c->state == WORD_WRITE && c->count == WORD_ADDRESS + WORD_BITS) {
		word[0] = (uint8_t) (c->data >> 8), word[1] = (uint8_t) c->data;
		begin(c, COMMAND);
	} else if (addressed || c->count < addressBits[c->state]) {
		return;
	} else if (c->state == COMMAND) {
		begin(c, states[c->address & 15]);
	} else if (c->state == TIME_READ) {
		c->data = (uint16_t) (timeRead(c, c->address) << 8);
	} else if (c->state == WORD_READ) {
		c->data = (uint16_t) (word[0] << 8 | word[1]);
	} else if (c->state == ENABLE) {  // (writes are taken whether they were allowed or not)
		begin(c, COMMAND);
	}
}

void rtc9701Set(struct Rtc9701* c, uint8_t eeprom[RTC9701_BYTES], bool select, bool clock, bool in) {
	if (!select) {
		begin(c, COMMAND);
	} else if (clock && !c->clock) {
		bitIn(c, eeprom, in);
	}
	c->clock = clock, c->selected = select;
}

bool rtc9701Out(const struct Rtc9701* c) {
	return ((c->state == TIME_READ && c->count >= TIME_ADDRESS) || (c->state == WORD_READ && c->count >= WORD_ADDRESS)) && c->data >> 15;
}

void rtc9701Loaded(struct Rtc9701* c) {
	c->state = c->state < STATES ? c->state : COMMAND;
}
