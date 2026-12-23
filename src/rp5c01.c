/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

#include "rp5c01.h"

#include <string.h>

enum { SECOND = 0, MINUTE = 2, HOUR = 4, WEEKDAY = 6, DAY = 7, MONTH = 9, YEAR = 11 };
enum { WHOLE_DAY = 10, LEAP = 11 };  // among the alarm's: 24 hours to a day, and the years since a leap year
enum { MODE = 13, RESETS = 15, RUNS = 8, RESET_ALARM = 1 };

static unsigned number(const struct Rp5c01* c, unsigned at) {
	return c->digits[0][at + 1] * 10u + c->digits[0][at];
}

static void set(struct Rp5c01* c, unsigned at, unsigned value) {
	c->digits[0][at] = (uint8_t) (value % 10), c->digits[0][at + 1] = (uint8_t) (value / 10 % 10);
}

static unsigned monthDays(unsigned month, unsigned leap) {
	static const uint8_t days[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
	return days[(month + 11) % 12] + (month == 2 && leap == 0);
}

static void dayOver(struct Rp5c01* c) {
	c->digits[0][WEEKDAY] = (uint8_t) ((c->digits[0][WEEKDAY] + 1) % 7);
	unsigned const month = number(c, MONTH);
	if (number(c, DAY) < monthDays(month, c->digits[1][LEAP])) {
		set(c, DAY, number(c, DAY) + 1);
		return;
	}
	set(c, DAY, 1);
	set(c, MONTH, month < 12 ? month + 1 : 1);
	if (month >= 12) {
		set(c, YEAR, (number(c, YEAR) + 1) % 100);
		c->digits[1][LEAP] = (c->digits[1][LEAP] + 1) & 3;
	}
}

static void secondOver(struct Rp5c01* c) {
	static const struct {
		uint8_t at, most;
	} counts[] = { { SECOND, 59 }, { MINUTE, 59 }, { HOUR, 23 } };  // (12 hours to a half day aren't made: no board so far asks for it)
	for (unsigned i = 0; i < 3; i++) {
		unsigned const now = number(c, counts[i].at);
		if (now < counts[i].most) {
			set(c, counts[i].at, now + 1);
			return;
		}
		set(c, counts[i].at, 0);
	}
	dayOver(c);
}

void rp5c01Power(struct Rp5c01* c, int64_t seconds) {
	memset(c, 0, sizeof(*c));
	seconds = seconds < 0 ? 0 : seconds % (INT64_C(36525) * 86400);
	unsigned const rest = (unsigned) (seconds % 86400);
	set(c, SECOND, rest % 60), set(c, MINUTE, rest / 60 % 60), set(c, HOUR, rest / 3600);
	set(c, DAY, 1), set(c, MONTH, 1);
	c->digits[0][WEEKDAY] = 6;  // (2000 began on a Saturday)
	c->digits[1][WHOLE_DAY] = 1;
	for (int64_t days = seconds / 86400; days > 0; days--) {
		dayOver(c);
	}
}

void rp5c01Loaded(struct Rp5c01* c) {
	for (unsigned i = 0; i < RP5C01_DIGITS; i++) {
		c->digits[0][i] &= 15, c->digits[1][i] &= 15;
	}
	c->digits[1][LEAP] &= 3;
}

void rp5c01Run(struct Rp5c01* c, uint32_t passed, uint32_t second) {
	if (!(c->mode & RUNS)) {
		return;
	}
	c->part += passed;
	if (c->part >= second) {
		c->part = 0;
		secondOver(c);
	}
}

uint8_t rp5c01Read(const struct Rp5c01* c, unsigned n) {
	n &= 15;
	if (n >= MODE) {
		return n == MODE ? c->mode : 0;
	}
	switch (c->mode & 3) {
	case 2:
		return c->ram[n] & 15;
	case 3:
		return c->ram[n] >> 4;
	default:
		return c->digits[c->mode & 3][n];
	}
}

void rp5c01Write(struct Rp5c01* c, unsigned n, uint8_t data) {
	static const uint8_t bits[2][RP5C01_DIGITS] = {
		{ 15, 7, 15, 7, 15, 3, 7, 15, 3, 15, 1, 15, 15 }, { 0, 0, 15, 7, 15, 3, 7, 15, 3, 0, 1, 3, 0 },
	};
	n &= 15, data &= 15;
	if (n == MODE) {
		c->mode = data;
	} else if (n == RESETS && (data & RESET_ALARM)) {
		memset(c->digits[1] + MINUTE, 0, MONTH - MINUTE);
	} else if (n < MODE) {
		switch (c->mode & 3) {
		case 2:
			c->ram[n] = (c->ram[n] & 0xF0) | data;
			break;
		case 3:
			c->ram[n] = (uint8_t) (data << 4) | (c->ram[n] & 15);
			break;
		default:
			c->digits[c->mode & 3][n] = data & bits[c->mode & 3][n];
			break;
		}
	}
}
