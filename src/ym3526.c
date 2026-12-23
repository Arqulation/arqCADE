/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

#include "ym3526.h"

#include <string.h>

#define OPL_NAME(x) ym3526Opl##x
#include "opl.inc"

void ym3526Power(struct Ym3526* y) {
	memset(y, 0, sizeof(*y));
	ym3526OplPower(&y->fm);
}

void ym3526To(struct Ym3526* y, int64_t clock, struct ArcStream* s) {
	for (; y->at + YM3526_SAMPLE <= clock; y->at += YM3526_SAMPLE) {
		int32_t const sound = ym3526OplClock(&y->fm);
		arcStreamAdd(s, sound, sound);
	}
}

void ym3526Write(struct Ym3526* y, unsigned port, uint8_t data) {
	if (port & 1) {
		ym3526OplWrite(&y->fm, data);
	} else {
		ym3526OplAddress(&y->fm, data);
	}
}

uint8_t ym3526Read(struct Ym3526* y, unsigned port) {
	return port & 1 ? 0xFF : ym3526OplStatus(&y->fm);
}

bool ym3526Irq(const struct Ym3526* y) {
	return ym3526OplIrq(&y->fm);
}

int64_t ym3526Next(const struct Ym3526* y) {
	return y->at + (int64_t) ym3526OplQuiet(&y->fm) * YM3526_SAMPLE;
}

void ym3526Frame(struct Ym3526* y, int64_t cycles) {
	y->at -= cycles;
}

void ym3526Loaded(struct Ym3526* y) {
	ym3526OplLoaded(&y->fm);
	y->at = y->at < -100000 || y->at > 100000 ? 0 : y->at;
}
