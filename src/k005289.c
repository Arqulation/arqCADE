/* Copyright (c) Bryan McPhail
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's devices/sound/k005289.cpp (BSD-3-Clause). */

#include "k005289.h"

#include <string.h>

enum { WAVE = 32, WAVE_LINES = 0xE0, PERIOD = 0xFFF, MIDDLE = 8, LEVEL = 64 };  // (the last: a voice at its loudest is about a quarter of the whole)

void k005289Power(struct K005289* k) {
	memset(k, 0, sizeof(*k));
}

// The sum of what a voice puts out in so many clocks
static int32_t voiceRun(struct K005289Voice* v, const uint8_t* prom, unsigned clocks) {
	int32_t sum = 0;
	while (clocks) {
		int32_t const level = ((prom[v->wave | v->place] & 15) - MIDDLE) * v->volume;
		unsigned const some = (unsigned) v->clock < clocks ? (unsigned) v->clock : clocks;
		sum += level * (int32_t) some;
		v->clock = (int16_t) (v->clock - (int) some), clocks -= some;
		if (clocks) {
			v->place = (v->place + 1) % WAVE;
			v->clock = (int16_t) v->period + 1;
		}
	}
	return sum;
}

void k005289To(struct K005289* k, const uint8_t* proms, unsigned step, int64_t clock, struct ArcStream* s) {
	for (; k->at + (int64_t) step <= clock; k->at += step) {
		int32_t sum = 0;
		for (unsigned i = 0; i < K005289_VOICES; i++) {
			sum += voiceRun(&k->voices[i], proms + i * K005289_PROM, step);
		}
		int32_t const level = sum * LEVEL / (int32_t) step;
		arcStreamAdd(s, level, level);
	}
}

void k005289Latch(struct K005289* k, unsigned voice, unsigned address) {
	k->voices[voice].latch = (uint16_t) (~address & PERIOD);
}

void k005289Take(struct K005289* k, unsigned voice) {
	k->voices[voice].period = k->voices[voice].latch;
}

void k005289Pins(struct K005289* k, unsigned voice, uint8_t data) {
	k->voices[voice].wave = data & WAVE_LINES, k->voices[voice].volume = data & 15;
}

void k005289Frame(struct K005289* k, int64_t clocks) {
	k->at -= clocks;
}

void k005289Loaded(struct K005289* k) {
	k->at = k->at < -1000000 || k->at > 1000000 ? 0 : k->at;
	for (unsigned i = 0; i < K005289_VOICES; i++) {
		struct K005289Voice* const v = &k->voices[i];
		v->latch &= PERIOD, v->period &= PERIOD, v->place %= WAVE, v->wave &= WAVE_LINES, v->volume &= 15;
		v->clock = v->clock < 0 || v->clock > PERIOD + 1 ? 0 : v->clock;
	}
}
