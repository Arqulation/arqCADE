/* Copyright (c) Aaron Giles, Frank Palazzolo
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's sound/astrocde.cpp (BSD-3-Clause). */

#include "astrocadeio.h"

#include <string.h>

enum { NOISE_CLOCKS = 64 };
enum { MASTER, TONE_A, TONE_B, TONE_C, VIBRATO, LOUD_C, LOUD_AB, NOISE };  // the registers

static uint8_t turned(uint8_t data) {      // the bits the other way round
	data = (uint8_t) (data >> 4 | data << 4);
	data = (uint8_t) ((data >> 2 & 0x33) | (data & 0x33) << 2);
	return (uint8_t) ((data >> 1 & 0x55) | (data & 0x55) << 1);
}

static int32_t levelNow(const struct AstrocadeSound* s) {
	const uint8_t* const r = s->regs;
	return (s->on & 1 ? r[LOUD_AB] & 15 : 0) + (s->on & 2 ? r[LOUD_AB] >> 4 : 0) + (s->on & 4 ? r[LOUD_C] & 15 : 0)
		+ (r[LOUD_C] & 0x20 && s->noise & 0x4000 ? r[NOISE] >> 4 : 0);
}

static void overflow(struct AstrocadeSound* s) {  // the clock that the tones count
	const uint8_t* const r = s->regs;
	s->master = (uint8_t) ~r[MASTER];
	if (r[LOUD_C] & 0x10) {
		s->master = (uint8_t) (s->master + (turned((uint8_t) (s->noise >> 7)) & r[NOISE]));
	} else if (!(s->slow >> (r[VIBRATO] >> 6) & 0x200)) {
		s->master = (uint8_t) (s->master + (r[VIBRATO] & 0x3F));
	}
	for (unsigned i = 0; i < 3; i++) {
		if (!++s->counts[i]) {
			s->on ^= (uint8_t) (1u << i);
			s->counts[i] = (uint8_t) ~r[TONE_A + i];
		}
	}
}

void astrocadeTo(struct AstrocadeSound* s, int64_t clock, struct ArcStream* out, unsigned sides) {
	while (s->at < clock) {
		int64_t run = clock - s->at;
		run = run > 256 - s->master ? 256 - s->master : run;
		run = run > NOISE_CLOCKS - s->beat ? NOISE_CLOCKS - s->beat : run;
		int32_t const level = levelNow(s);
		for (unsigned left = (unsigned) run; left;) {
			unsigned const part = left < (unsigned) (ASTROCADE_CYCLES - s->count) ? left : (unsigned) (ASTROCADE_CYCLES - s->count);
			s->sum += level * (int32_t) part, s->count = (uint16_t) (s->count + part), left -= part;
			if (s->count == ASTROCADE_CYCLES) {
				arcStreamAdd(out, sides & 1 ? s->sum : 0, sides & 2 ? s->sum : 0);
				s->sum = 0, s->count = 0;
			}
		}
		s->at += run;
		s->beat = (uint8_t) (s->beat + run);
		if (s->beat == NOISE_CLOCKS) {
			s->noise = (uint16_t) (s->noise << 1 | (~(s->noise >> 14 ^ s->noise >> 13) & 1));
			s->beat = 0, s->slow++;
		}
		s->master = (uint8_t) (s->master + run);
		if (!s->master) {
			overflow(s);
		}
	}
}

void astrocadeWrite(struct AstrocadeSound* s, unsigned port, uint8_t data) {
	s->regs[port & 8 ? port >> 8 & 7 : port & 7] = data;
}

void astrocadePower(struct AstrocadeSound* s) {   // (a reset leaves its time as it is)
	int64_t const at = s->at;
	int32_t const sum = s->sum;
	uint16_t const count = s->count;
	memset(s, 0, sizeof(*s));
	s->at = at, s->sum = sum, s->count = count;
}

void astrocadeFrame(struct AstrocadeSound* s, int64_t clocks) {
	s->at -= clocks;
}

void astrocadeLoaded(struct AstrocadeSound* s) {
	s->count %= ASTROCADE_CYCLES, s->beat %= NOISE_CLOCKS, s->on &= 7;
	s->sum = s->sum < 0 || s->sum > ASTROCADE_FULL ? 0 : s->sum;
	s->at = s->at < -1000 || s->at > 1000 ? 0 : s->at;
}
