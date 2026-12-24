/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

#include "itech.h"
#include "../konami/small.h"

static bool isRegister(unsigned function) {
	return function == 0 || function == 2;
}

static void timed(const struct ItechVideo* v) {  // from here on it comes in every picture: where a line's blank begins
	const uint16_t* const r = v->chip->registers;
	unsigned const line = (tms34061Line(v->chip) + smallHw.lines - smallHw.blank) % smallHw.lines;
	int const dot = arcMameLike ? r[TMS34061_BLANK_START] : v->each * (r[TMS34061_BLANK_START] - r[TMS34061_BLANK_END] - v->lead);
	int64_t const frame = (int64_t) smallHw.dots * smallHw.lines, now = (int64_t) smallNow();
	int64_t at = (int64_t) line * smallHw.dots + dot;
	while (at <= now) {
		at += frame;
	}
	smallAlarm(v->alarm, at);
}

void itechVideoMet(const struct ItechVideo* v) {
	smallAlarm(v->alarm, (int64_t) smallNow() + (int64_t) smallHw.dots * smallHw.lines);
	tms34061Met(v->chip);
	v->asks(tms34061Asks(v->chip));
}

uint8_t itechVideoRead(const struct ItechVideo* v, unsigned function, unsigned row, unsigned column) {
	uint8_t const data = tms34061Read(v->chip, &v->memory, function, row, isRegister(function) ? column ^ 2 : column, smallLine());
	if (isRegister(function)) {
		v->asks(tms34061Asks(v->chip));
	}
	return data;
}

void itechVideoWrite(const struct ItechVideo* v, unsigned function, unsigned row, unsigned column, uint8_t data) {
	column = isRegister(function) ? column ^ 2 : column;
	if (tms34061Shows(function, column)) {
		smallDraw();
	}
	tms34061Write(v->chip, &v->memory, function, row, column, data);
	if (tms34061Times(function, column)) {
		timed(v);
	}
	if (isRegister(function)) {
		v->asks(tms34061Asks(v->chip));
	}
}
