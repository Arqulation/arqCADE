/* Copyright (c) smf
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's devices/machine/6850acia.cpp (BSD-3-Clause). */

// The 6850 of Video System's race boards, for the line to a second cabinet: as much of it as can be seen while nothing answers. A bit lasts 16 of the
// clocks that it is given, which is an eighth of the clock of the 68000 that it hangs on. Times are that processor's cycles.

#ifndef ARQCADE_IREM_VSSERIAL_H
#define ARQCADE_IREM_VSSERIAL_H

#include <stdbool.h>
#include <stdint.h>

enum { VS_SERIAL_BIT = 128, VS_SERIAL_CLOCK = 8 };
struct VsSerial {                    // part of a board's state
	int64_t emptyAt, freeAt;         // when its data register can take the next byte, and when the last one has been sent
	uint8_t control;
	uint8_t spare[7];
};

static inline bool vsSerialRuns(const struct VsSerial* s) {
	return (s->control & 3) != 3;
}

static inline bool vsSerialAsks(const struct VsSerial* s, int64_t cycle) {  // for an interrupt
	return vsSerialRuns(s) && (s->control & 0x60) == 0x20 && cycle >= s->emptyAt;
}

static inline uint8_t vsSerialStatus(const struct VsSerial* s, int64_t now) {
	return (uint8_t) ((vsSerialRuns(s) && now >= s->emptyAt ? 2 : 0) | (vsSerialAsks(s, now) ? 0x80 : 0));
}

static inline void vsSerialControl(struct VsSerial* s, uint8_t data, int64_t now) {
	s->control = data;
	if (!vsSerialRuns(s)) {
		s->emptyAt = s->freeAt = now;
	}
}

static inline void vsSerialSend(struct VsSerial* s, int64_t now) {
	static const uint8_t bits[8] = { 11, 11, 10, 10, 11, 10, 11, 11 };  // of a byte on the line, with the ones around it
	if (vsSerialRuns(s) && now >= s->emptyAt) {
		int64_t const next = (now / VS_SERIAL_CLOCK + 1) * VS_SERIAL_CLOCK;
		s->emptyAt = next > s->freeAt ? next : s->freeAt;
		s->freeAt = s->emptyAt + bits[s->control >> 2 & 7] * VS_SERIAL_BIT;
	}
}

static inline void vsSerialPower(struct VsSerial* s) {
	*s = (struct VsSerial) { .control = 3 };
}

static inline void vsSerialFrame(struct VsSerial* s, int64_t cycles) {
	s->emptyAt -= cycles, s->freeAt -= cycles;
	s->emptyAt = s->emptyAt < -VS_SERIAL_CLOCK ? -VS_SERIAL_CLOCK : s->emptyAt;
	s->freeAt = s->freeAt < -VS_SERIAL_CLOCK ? -VS_SERIAL_CLOCK : s->freeAt;
}

static inline void vsSerialLoaded(struct VsSerial* s) {
	enum { MOST = 1000000 };
	s->emptyAt = s->emptyAt < MOST ? s->emptyAt : 0, s->freeAt = s->freeAt < MOST ? s->freeAt : 0;
}

#endif
