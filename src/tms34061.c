/* Copyright (c) Zsolt Vasvari, Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's video/tms34061.cpp (BSD-3-Clause). */

#include "tms34061.h"

#include <string.h>

enum { BANKED = 0x0040, BANK = 3 };  // of the second control register: the places beyond 64 KB

void tms34061Power(struct Tms34061* t) {
	static uint16_t const first[TMS34061_REGISTERS] = {
		[TMS34061_SYNC_END] = 0x0010, [TMS34061_BLANK_END] = 0x0020, [TMS34061_BLANK_START] = 0x01F0, [TMS34061_TOTAL] = 0x0200,
		[TMS34061_V_SYNC_END] = 0x0004, [TMS34061_V_BLANK_END] = 0x0010, [TMS34061_V_BLANK_START] = 0x00F0, [TMS34061_V_TOTAL] = 0x0100,
		[TMS34061_CONTROL_1] = 0x7000, [TMS34061_CONTROL_2] = 0x0600, [TMS34061_XY_OFFSET] = 0x0010,
	};
	memset(t, 0, sizeof(*t));
	memcpy(t->registers, first, sizeof(first));
}

static void registerWrite(struct Tms34061* t, unsigned column, uint8_t data) {
	if (column >> 2 < TMS34061_REGISTERS) {
		uint16_t* const r = &t->registers[column >> 2];
		*r = (uint16_t) (column & 2 ? (*r & 0x00FF) | data << 8 : (*r & 0xFF00) | data);
	}
}

static uint8_t registerRead(struct Tms34061* t, unsigned column, unsigned line) {
	unsigned const n = column >> 2, total = t->registers[TMS34061_V_TOTAL];
	unsigned data = n < TMS34061_REGISTERS ? t->registers[n] : 0xFFFF;
	if (n == TMS34061_LINE) {
		data = total ? (line + t->registers[TMS34061_V_BLANK_END]) % total : 0;
	} else if (n == TMS34061_STATUS) {   // (reading it clears it, either half)
		t->registers[TMS34061_STATUS] = 0;
	}
	return (uint8_t) (column & 2 ? data >> 8 : data);
}

// The bits of X are as many as the offset register says. A step to either side carries into Y only if Y itself stays.
static uint32_t xyPlace(struct Tms34061* t, unsigned column, uint32_t size) {
	unsigned const offset = t->registers[TMS34061_XY_OFFSET];
	uint16_t* const xy = &t->registers[TMS34061_XY];
	uint32_t const place = (*xy | (uint32_t) (offset & 0x0F00) << 8) & (size - 1);
	unsigned across = 0;                 // the bits of X
	for (unsigned n = 0; n < 8; n++) {
		across = (offset & 0xFF) == 1u << n ? n + 2 : across;
	}
	unsigned const mask = (1u << across) - 1, x = column >> 1 & 3, y = column >> 3 & 3;
	unsigned now = *xy;
	unsigned const moved = x == 1 ? now + 1 : x == 2 ? now - 1 : x == 3 ? now & ~mask : now;
	now = y ? (now & ~mask) | (moved & mask) : moved;
	now = y == 1 ? now + mask + 1 : y == 2 ? now - mask - 1 : y == 3 ? now & mask : now;
	*xy = (uint16_t) now;
	return place;
}

static uint32_t placeOf(const struct Tms34061* t, unsigned row, unsigned column, uint32_t size) {
	unsigned const control = t->registers[TMS34061_CONTROL_2];
	return ((row * TMS34061_ROW + column) | (control & BANKED ? (uint32_t) (control & BANK) << 16 : 0)) & (size - 1);
}

static void rowMove(struct Tms34061* t, const struct Tms34061Memory* m, unsigned column, bool out) {
	uint32_t const at = placeOf(t, column, 0, m->size);
	if (out) {
		memcpy(t->shifter, m->data + at, TMS34061_ROW);
		return;
	}
	memcpy(m->data + at, t->shifter, TMS34061_ROW);
	if (m->latched) {
		memset(m->latched + at, t->latch, TMS34061_ROW);
	}
}

void tms34061Write(struct Tms34061* t, const struct Tms34061Memory* m, unsigned function, unsigned row, unsigned column, uint8_t data) {
	uint32_t at;
	switch (function) {
	case 0: case 2: registerWrite(t, column, data); return;
	case 1: at = xyPlace(t, column, m->size); break;
	case 3: at = placeOf(t, row, column, m->size); break;
	case 4: case 5: rowMove(t, m, column, function == 5); return;
	default: return;
	}
	m->data[at] = data;
	if (m->latched) {
		m->latched[at] = t->latch;
	}
}

uint8_t tms34061Read(struct Tms34061* t, const struct Tms34061Memory* m, unsigned function, unsigned row, unsigned column, unsigned line) {
	switch (function) {
	case 0: case 2: return registerRead(t, column, line);
	case 1: return m->data[xyPlace(t, column, m->size)];
	case 3: return m->data[(row * TMS34061_ROW + column) & (m->size - 1)];
	case 4: case 5: rowMove(t, m, column, function == 5); return 0;
	default: return 0;
	}
}

unsigned tms34061Line(const struct Tms34061* t) {
	unsigned const line = t->registers[TMS34061_INTERRUPT], first = t->registers[TMS34061_V_BLANK_END];
	return line >= first ? line - first : line + t->registers[TMS34061_V_TOTAL] >= first ? line + t->registers[TMS34061_V_TOTAL] - first : 0;
}

void tms34061Met(struct Tms34061* t) {
	t->registers[TMS34061_STATUS] |= 1;
}

uint32_t tms34061Start(const struct Tms34061* t, uint32_t size) {
	return ((uint32_t) t->registers[TMS34061_START] * (TMS34061_ROW / 4)) & (size - 1);
}
