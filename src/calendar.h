/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The time as clock chips keep it: numbers of two decimal digits, one in each half of a byte. The years are 2000 to 2099.

#ifndef ARQCADE_CALENDAR_H
#define ARQCADE_CALENDAR_H

#include <stdint.h>

enum { CALENDAR_SECOND, CALENDAR_MINUTE, CALENDAR_HOUR, CALENDAR_DAY, CALENDAR_MONTH, CALENDAR_YEAR, CALENDAR_WEEKDAY, CALENDAR_WEEK, CALENDAR_FIELDS };

void calendarSet(uint8_t time[CALENDAR_FIELDS], int64_t secondsSince2000);  // the weekday is 1 to 7, from Sunday on
void calendarSecond(uint8_t time[CALENDAR_FIELDS]);                         // a second later

#endif
