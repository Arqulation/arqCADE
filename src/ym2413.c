/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

#include "ym2413.h"

#include <string.h>

#define OPLL_NAME(x) ym2413Opll##x
#include "opll.inc"

void ym2413Power(struct Ym2413* y) {
	memset(y, 0, sizeof(*y));
	ym2413OpllPower(&y->fm);
}

void ym2413To(struct Ym2413* y, int64_t clock, struct ArcStream* s) {
	for (; y->at + YM2413_SAMPLE <= clock; y->at += YM2413_SAMPLE) {
		int32_t const sound = ym2413OpllClock(&y->fm);
		arcStreamAdd(s, sound, sound);
	}
}

void ym2413Write(struct Ym2413* y, unsigned port, uint8_t data) {
	if (port & 1) {
		ym2413OpllWrite(&y->fm, data);
	} else {
		ym2413OpllAddress(&y->fm, data);
	}
}

void ym2413Frame(struct Ym2413* y, int64_t cycles) {
	y->at -= cycles;
}

void ym2413Loaded(struct Ym2413* y) {
	ym2413OpllLoaded(&y->fm);
	y->at = y->at < -100000 || y->at > 100000 ? 0 : y->at;
}
