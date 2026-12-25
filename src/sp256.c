/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

#include "sp256.h"

#define SP0256_NAME(x) sp256##x
#define SP0256_BUS const uint8_t
#define SP0256_ROM(m, a) (m)[a]
#define SP0256_WIDE 1
#define sp256Loaded sp256ChipLoaded  // (the name is this file's own)
#include "sp0256.inc"
#undef sp256Loaded

void sp256Power(struct Sp256* s) {
	memset(s, 0, sizeof(*s));
	sp256Reset(&s->chip);
}

void sp256To(struct Sp256* s, const uint8_t* rom, int64_t sample, struct ArcStream* to) {
	while (s->at < sample) {
		int16_t made[64];
		int64_t const left = sample - s->at;
		unsigned const n = left < 64 ? (unsigned) left : 64;
		sp256Run(rom, &s->chip, made, n);
		for (unsigned i = 0; i < n; i++) {
			arcStreamAdd(to, made[i], made[i]);
		}
		s->at += n;
	}
}

void sp256Address(struct Sp256* s, uint8_t data) {
	sp256Ald(&s->chip, data);
}

bool sp256Takes(struct Sp256* s, const uint8_t* rom, int64_t sample, struct ArcStream* to) {
	while (sp256Lrq(&s->chip) && s->at < sample) {
		sp256To(s, rom, s->at + 1, to);
	}
	return !sp256Lrq(&s->chip);
}

void sp256Frame(struct Sp256* s, int64_t samples) {
	s->at -= samples;
}

void sp256Loaded(struct Sp256* s) {
	sp256ChipLoaded(&s->chip);
	s->at = s->at < -4096 || s->at > 4096 ? 0 : s->at;
}
