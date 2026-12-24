/* Copyright (c) Nicola Salmoria, Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * How loud it is: after MAME's sound/namco.cpp (BSD-3-Clause). */

#include "wsg.h"

#include <string.h>

enum { PHASE = 0xFFFFF, PLACE = 15, HALFWAY = 8, FULL = 32768, LOUDEST = 128 * WSG_VOICES };

void wsgPower(struct Wsg* w) {
	memset(w, 0, sizeof(*w));
	w->on = 1;
}

static int32_t step(struct Wsg* w, const uint8_t* waves) {
	int32_t sum = 0;
	for (unsigned v = 0; v < WSG_VOICES; v++) {
		sum += ((waves[w->wave[v] << 5 | w->phase[v] >> PLACE] & 15) - HALFWAY) * w->volume[v];
		w->phase[v] = (w->phase[v] + w->pace[v]) & PHASE;
	}
	return w->on ? sum : 0;
}

void wsgTo(struct Wsg* w, const uint8_t* waves, int64_t to, struct ArcStream* s) {
	bool const silent = !w->on || !(w->volume[0] | w->volume[1] | w->volume[2]);
	while (w->at < to) {
		if (silent && !w->have && to - w->at >= WSG_STEPS) {
			for (unsigned v = 0; v < WSG_VOICES; v++) {
				w->phase[v] = (w->phase[v] + WSG_STEPS * w->pace[v]) & PHASE;
			}
			w->at += WSG_STEPS;
			arcStreamAdd(s, 0, 0);
			continue;
		}
		w->sum += step(w, waves);
		w->at++;
		if (++w->have == WSG_STEPS) {
			int32_t const sound = w->sum * (FULL / WSG_STEPS) / LOUDEST;
			arcStreamAdd(s, sound, sound);
			w->sum = 0, w->have = 0;
		}
	}
}

void wsgWrite(struct Wsg* w, unsigned which, uint8_t data) {
	unsigned const at = which & 15, voice = at < 6 ? 0 : (at - 1) / 5;
	unsigned const digit = at - voice * 5;  // 0 to 4 of the number, or 5 for what comes after it
	uint32_t* const number = which & 16 ? &w->pace[voice] : &w->phase[voice];
	data &= 15;
	if (digit < 5) {
		*number = (*number & ~(15u << digit * 4)) | (uint32_t) data << digit * 4;
	} else if (which & 16) {
		w->volume[voice] = data;
	} else {
		w->wave[voice] = data & 7;
	}
}

void wsgOn(struct Wsg* w, bool on) {
	w->on = on;
}

void wsgFrame(struct Wsg* w, int64_t steps) {
	w->at -= steps;
}

void wsgLoaded(struct Wsg* w) {
	for (unsigned v = 0; v < WSG_VOICES; v++) {
		w->phase[v] &= PHASE, w->pace[v] &= PHASE, w->wave[v] &= 7, w->volume[v] &= 15;
	}
	w->on &= 1, w->have %= WSG_STEPS;
	w->at = w->at < -WSG_STEPS || w->at > WSG_HERTZ ? 0 : w->at;
}
