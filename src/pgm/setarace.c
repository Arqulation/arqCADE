/* Copyright (c) Luca Elia, Angelo Salese, Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's seta/seta.cpp, devices/machine/upd4992.cpp and devices/machine/ticket.cpp (BSD-3-Clause). */

#include "setarace.h"
#include "../board.h"
#include "../calendar.h"

#include <string.h>

enum { ROWS = 5, FIRST_ROW = 3, COIN_MILLIS = 150, HOPPERS = 2, DIGITS = 14 };

static uint64_t coinTicks;
static const uint32_t *keys[2][ROWS], *switches[2], *cabinet;
static struct { uint32_t mask; bool low; } coinBit[HOPPERS];

void setaRaceLoad(uint64_t base) {
	static const char* const rows[2][ROWS] = { { "KEY1.0", "KEY1.1", "KEY1.2", "KEY1.3", "KEY1.4" }, { "KEY2.0", "KEY2.1", "KEY2.2", "KEY2.3", "KEY2.4" } };
	struct ArcPortLine lines[4];
	unsigned const n = arcPortLines("COIN", lines, 4);
	coinTicks = base * COIN_MILLIS / 1000;
	for (unsigned i = 0; i < 2 * ROWS; i++) {
		keys[i / ROWS][i % ROWS] = arcPort(rows[i / ROWS][i % ROWS]);
	}
	switches[0] = arcPort("DSW1"), switches[1] = arcPort("DSW2_3"), cabinet = arcPort("CABINET");
	memset(coinBit, 0, sizeof(coinBit));
	for (unsigned i = 0; i < n && i < HOPPERS; i++) {
		coinBit[i].mask = lines[i].mask, coinBit[i].low = lines[i].low;
	}
}

void setaRacePower(struct SetaRace* r) {
	memset(r, 0, sizeof(*r));
	r->coin[0] = r->coin[1] = INT64_MAX;
}

uint16_t setaRaceKeys(const struct SetaRace* r) {
	uint16_t pressed = 0xFFFF;
	for (unsigned i = 0; i < ROWS; i++) {
		if (r->rows >> (FIRST_ROW + i) & 1) {
			pressed &= (uint16_t) ((*keys[1][i] & 0xFF) << 8 | (*keys[0][i] & 0xFF));
		}
	}
	return pressed;
}

// Three switches of eight, four of each at a time
uint16_t setaRaceSwitches(unsigned word) {
	unsigned const shift = (word & 1) * 4;
	return (uint16_t) ((*switches[0] >> shift & 15) | (*switches[1] >> shift & 15) << 4 | (*switches[1] >> (shift + 8) & 15) << 8);
}

// A digit of the time and date: two each for the seconds, minutes and hours, one for the weekday, two each for the day, month and year
uint8_t setaRaceClock(unsigned word, int64_t now) {
	static const uint8_t fields[] = { CALENDAR_SECOND, CALENDAR_MINUTE, CALENDAR_HOUR, CALENDAR_WEEKDAY, CALENDAR_DAY, CALENDAR_MONTH, CALENDAR_YEAR };
	uint8_t time[CALENDAR_FIELDS];
	unsigned const digit = word < 7 ? word : word + 1;
	if (digit >= DIGITS) {
		return 0;
	}
	calendarSet(time, now);
	uint8_t const field = fields[digit / 2], two = (uint8_t) (time[field] - (field == CALENDAR_WEEKDAY));
	return digit & 1 ? two >> 4 : two & 15;
}

static void run(struct SetaRace* r, uint64_t ticks) {
	for (unsigned i = 0; i < HOPPERS; i++) {
		while (r->coin[i] <= (int64_t) ticks) {
			r->passing[i] ^= 1;
			r->coin[i] += (int64_t) coinTicks;
		}
	}
}

uint16_t setaRaceCoins(struct SetaRace* r, uint16_t port, uint64_t ticks) {
	run(r, ticks);
	for (unsigned i = 0; i < HOPPERS; i++) {
		uint16_t const mask = (uint16_t) coinBit[i].mask;
		port = (uint16_t) ((port & ~mask) | (r->passing[i] != coinBit[i].low ? mask : 0));
	}
	return port;
}

static void motor(struct SetaRace* r, unsigned n, bool on, uint64_t ticks) {
	if (on && r->coin[n] == INT64_MAX) {
		r->coin[n] = (int64_t) (ticks + coinTicks);
	} else if (!on && r->coin[n] != INT64_MAX) {
		r->coin[n] = INT64_MAX;
		r->passing[n] = 0;
	}
}

void setaRaceWrite(struct SetaRace* r, bool out, uint16_t data, uint16_t mask, uint64_t ticks) {
	enum { MOTOR_1 = 0x201, MOTOR_2 = 0x102, LOCKED_1 = 4, LOCKED_2 = 8 };
	uint16_t* const to = out ? &r->out : &r->rows;
	run(r, ticks);
	*to = (uint16_t) ((*to & ~mask) | (data & mask));
	if (!(*cabinet & 1)) {  // one hopper for both players
		motor(r, 0, r->rows & MOTOR_1 && (r->out & (LOCKED_1 | LOCKED_2)) != (LOCKED_1 | LOCKED_2), ticks);
	} else {
		motor(r, 0, r->rows & MOTOR_1 && !(r->out & LOCKED_1), ticks);
		motor(r, 1, r->rows & MOTOR_2 && !(r->out & LOCKED_2), ticks);
	}
}

void setaRaceFrame(struct SetaRace* r, uint64_t ticks) {
	run(r, ticks);
	for (unsigned i = 0; i < HOPPERS; i++) {
		r->coin[i] -= r->coin[i] == INT64_MAX ? 0 : (int64_t) ticks;
	}
}

void setaRaceLoaded(struct SetaRace* r) {
	for (unsigned i = 0; i < HOPPERS; i++) {
		r->coin[i] = r->coin[i] < 0 ? 0 : r->coin[i];
		r->passing[i] &= 1;
	}
}
