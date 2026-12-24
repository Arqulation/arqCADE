/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

#include "ym2151.h"

#include <string.h>

#define OPM_NAME(x) arcOpm##x
#include "opm.inc"

enum { MOST = 1000 };  // samples made at once

void ym2151Power(struct Ym2151* y) {
	memset(y, 0, sizeof(*y));
	arcOpmPower(&y->chip);
	arcOpmReset(&y->chip);
}

void ym2151Reset(struct Ym2151* y) {
	arcOpmReset(&y->chip);
}

static void to(struct Ym2151* y, int64_t clock, struct ArcStream* s, bool one) {
	static int16_t out[2 * (MOST + 8)];
	while (y->at < clock) {
		int64_t const some = clock - y->at < MOST * YM2151_SAMPLE ? clock - y->at : MOST * YM2151_SAMPLE;
		unsigned const n = arcOpmRun(&y->chip, (uint32_t) some, out);
		for (unsigned i = 0; i < n; i++) {
			int32_t const left = out[2 * i], right = out[2 * i + 1];
			arcStreamAdd(s, one ? left + right : left, one ? left + right : right);
		}
		y->at += some;
	}
}

void ym2151To(struct Ym2151* y, int64_t clock, struct ArcStream* s) {
	to(y, clock, s, false);
}

void ym2151ToOne(struct Ym2151* y, int64_t clock, struct ArcStream* s) {
	to(y, clock, s, true);
}

void ym2151Write(struct Ym2151* y, unsigned port, uint8_t data) {
	if (port & 1) {
		arcOpmWrite(&y->chip, data);
	} else {
		arcOpmAddress(&y->chip, data);
	}
}

static uint32_t ahead(const struct Ym2151* y, int64_t now) {
	return now > y->at ? (uint32_t) (now - y->at) : 0;
}

uint8_t ym2151Read(const struct Ym2151* y, unsigned port, int64_t now) {
	return port & 1 ? arcOpmStatus(&y->chip, ahead(y, now)) : 0xFF;
}

bool ym2151Irq(const struct Ym2151* y, int64_t now) {
	return arcOpmIrq(&y->chip, ahead(y, now));
}

int64_t ym2151Next(const struct Ym2151* y) {
	uint32_t const next = arcOpmNextIrq(&y->chip);
	return next == 0 || next == UINT32_MAX ? INT64_MAX : y->at + next;
}

unsigned ym2151Pins(const struct Ym2151* y) {
	return arcOpmPins(&y->chip);
}

void ym2151Frame(struct Ym2151* y, int64_t cycles) {
	y->at -= cycles;
}

void ym2151Loaded(struct Ym2151* y) {
	arcOpmLoaded(&y->chip);
	y->at = y->at < -200000 || y->at > 200000 ? 0 : y->at;  // (it can be past the frame's end by an instruction, or before it by what nobody has asked for)
}
