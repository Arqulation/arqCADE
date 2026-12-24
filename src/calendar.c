/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

#include "calendar.h"

#include <stdbool.h>
#include <string.h>

static uint8_t bcd(unsigned v) {
	return (uint8_t) (v / 10 % 10 << 4 | v % 10);
}

static unsigned number(uint8_t v) {
	return (v >> 4) * 10u + (v & 15);
}

static unsigned monthDays(unsigned month, unsigned year) {
	static const uint8_t days[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
	return days[(month + 11) % 12] + (month == 2 && year % 4 == 0);
}

static void dayOver(uint8_t* time) {
	unsigned const day = number(time[CALENDAR_DAY]), month = number(time[CALENDAR_MONTH]), year = number(time[CALENDAR_YEAR]);
	bool const newWeek = time[CALENDAR_WEEKDAY] >= 7;
	time[CALENDAR_WEEKDAY] = newWeek ? 1 : time[CALENDAR_WEEKDAY] + 1;
	time[CALENDAR_WEEK] = newWeek ? bcd(number(time[CALENDAR_WEEK]) + 1) : time[CALENDAR_WEEK];
	if (day < monthDays(month, year)) {
		time[CALENDAR_DAY] = bcd(day + 1);
		return;
	}
	time[CALENDAR_DAY] = 1;
	time[CALENDAR_MONTH] = month < 12 ? bcd(month + 1) : 1;
	if (month >= 12) {
		time[CALENDAR_YEAR] = bcd((year + 1) % 100);
		time[CALENDAR_WEEK] = 0;
	}
}

void calendarSecond(uint8_t time[CALENDAR_FIELDS]) {
	static const uint8_t most[3] = { 59, 59, 23 };
	for (unsigned i = CALENDAR_SECOND; i <= CALENDAR_HOUR; i++) {
		unsigned const now = number(time[i]);
		if (now < most[i]) {
			time[i] = bcd(now + 1);
			return;
		}
		time[i] = 0;
	}
	dayOver(time);
}

void calendarSet(uint8_t time[CALENDAR_FIELDS], int64_t seconds) {
	seconds = seconds < 0 ? 0 : seconds % (INT64_C(36525) * 86400);
	unsigned const rest = (unsigned) (seconds % 86400);
	memset(time, 0, CALENDAR_FIELDS);
	time[CALENDAR_SECOND] = bcd(rest % 60), time[CALENDAR_MINUTE] = bcd(rest / 60 % 60), time[CALENDAR_HOUR] = bcd(rest / 3600);
	time[CALENDAR_DAY] = time[CALENDAR_MONTH] = 1;
	time[CALENDAR_WEEKDAY] = 7;  // (2000 began on a Saturday)
	for (int64_t days = seconds / 86400; days > 0; days--) {
		dayOver(time);
	}
}
