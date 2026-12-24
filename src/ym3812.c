/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

#include "ym3812.h"

#include <string.h>

#define OPL_NAME(x) ym3812Opl##x
#define OPL_WAVES
#include "opl.inc"

void ym3812Power(struct Ym3812* y) {
	memset(y, 0, sizeof(*y));
	ym3812OplPower(&y->fm);
}

void ym3812To(struct Ym3812* y, int64_t clock, struct ArcStream* s) {
	for (; y->at + YM3812_SAMPLE <= clock; y->at += YM3812_SAMPLE) {
		int32_t const sound = ym3812OplClock(&y->fm);
		arcStreamAdd(s, sound, sound);
	}
}

void ym3812Write(struct Ym3812* y, unsigned port, uint8_t data) {
	if (port & 1) {
		ym3812OplWrite(&y->fm, data);
	} else {
		ym3812OplAddress(&y->fm, data);
	}
}

uint8_t ym3812Read(struct Ym3812* y, unsigned port) {
	return port & 1 ? 0xFF : ym3812OplStatus(&y->fm);
}

bool ym3812Irq(const struct Ym3812* y) {
	return ym3812OplIrq(&y->fm);
}

int64_t ym3812Next(const struct Ym3812* y) {
	return y->at + (int64_t) ym3812OplQuiet(&y->fm) * YM3812_SAMPLE;
}

void ym3812Frame(struct Ym3812* y, int64_t cycles) {
	y->at -= cycles;
}

void ym3812Loaded(struct Ym3812* y) {
	ym3812OplLoaded(&y->fm);
	y->at = y->at < -100000 || y->at > 100000 ? 0 : y->at;
}
