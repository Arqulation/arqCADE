/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

#include "m48t35.h"

#include <stdbool.h>
#include <string.h>

enum { CALENDAR = M48T35_SIZE - 8, CONTROL = 0, SECOND, MINUTE, HOUR, DAY, DATE, MONTH, YEAR };
enum { WRITE = 0x80, READ = 0x40, STOP = 0x80 };

static uint8_t bcd(int v) {
	return (uint8_t) (v / 10 << 4 | v % 10);
}

static int number(uint8_t v) {
	return (v >> 4) * 10 + (v & 15);
}

static int monthDays(int month, int year) {
	static const uint8_t days[] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
	return days[month] + (month == 1 && year % 4 == 0);
}

static void show(struct M48t35* t) {
	int64_t days = t->seconds / 86400 % 36525;  // (its year has two digits)
	int const rest = (int) (t->seconds % 86400);
	int year = 0, month = 0;
	uint8_t const weekday = (uint8_t) ((days + 6) % 7 + 1);
	while (days >= 365 + (year % 4 == 0)) {
		days -= 365 + (year % 4 == 0);
		year++;
	}
	while (days >= monthDays(month, year)) {
		days -= monthDays(month++, year);
	}
	t->shown[SECOND] = (uint8_t) ((t->shown[SECOND] & STOP) | bcd(rest % 60));
	t->shown[MINUTE] = bcd(rest / 60 % 60);
	t->shown[HOUR] = bcd(rest / 3600);
	t->shown[DAY] = (uint8_t) ((t->shown[DAY] & 0x40) | weekday);
	t->shown[DATE] = bcd((int) days + 1);
	t->shown[MONTH] = bcd(month + 1);
	t->shown[YEAR] = bcd(year);
}

// The calendar's registers as written, taken as the time
static void take(struct M48t35* t) {
	int const year = number(t->shown[YEAR]) % 100;
	int const month = (number(t->shown[MONTH] & 0x1F) + 11) % 12;
	int64_t days = (int64_t) year * 365 + (year + 3) / 4 + number(t->shown[DATE] & 0x3F) - 1;
	for (int m = 0; m < month; m++) {
		days += monthDays(m, year);
	}
	t->seconds = days * 86400 + number(t->shown[HOUR] & 0x3F) * 3600 + number(t->shown[MINUTE] & 0x7F) * 60 + number(t->shown[SECOND] & 0x7F);
	t->seconds = t->seconds < 0 ? 0 : t->seconds;
	t->part = 0;
}

void m48t35Set(struct M48t35* t, int64_t seconds) {
	memset(t, 0, sizeof(*t));
	t->seconds = seconds < 0 ? 0 : seconds;
	show(t);
}

void m48t35Run(struct M48t35* t, uint32_t passed, uint32_t second) {
	if (t->shown[SECOND] & STOP) {
		return;
	}
	t->part += passed;
	if (t->part >= second) {
		t->part -= second;
		t->seconds++;
		if (!(t->shown[CONTROL] & (WRITE | READ))) {
			show(t);
		}
	}
}

uint8_t m48t35Read(const struct M48t35* t, const uint8_t* ram, uint16_t address) {
	return address >= CALENDAR && address < M48T35_SIZE ? t->shown[address - CALENDAR] : ram[address & (M48T35_SIZE - 1)];
}

void m48t35Write(struct M48t35* t, uint8_t* ram, uint16_t address, uint8_t data) {
	if (address < CALENDAR || address >= M48T35_SIZE) {
		ram[address & (M48T35_SIZE - 1)] = data;
		return;
	}
	unsigned const reg = address - CALENDAR;
	uint8_t const was = t->shown[CONTROL];
	if (reg == CONTROL) {
		t->shown[CONTROL] = data;
		if (was & WRITE && !(data & WRITE)) {
			take(t);
		}
		if (!(data & (WRITE | READ))) {
			show(t);
		}
	} else if (was & WRITE) {
		t->shown[reg] = data;
	}
}
