/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

#include "oki6295.h"

#include <string.h>

struct From {
	const struct Oki6295Rom* rom;
	uint32_t bank;
};
static inline uint8_t romRead(const struct From* f, uint32_t at) {
	return f->rom->data[(at < f->rom->fixed ? at : at + f->bank) & (f->rom->size - 1)];
}
#define MSM6295_NAME(x) boardOki##x
#define MSM6295_BUS const struct From
#define MSM6295_ROM(m, s, a) romRead(m, a)
#include "msm6295.inc"

void oki6295Power(struct Oki6295* o, bool high) {
	memset(o, 0, sizeof(*o));
	boardOkiPower(&o->chip, high);
}

void oki6295To(struct Oki6295* o, const struct Oki6295Rom* rom, int64_t samples, struct ArcStream* s) {
	struct From const from = { rom, o->bank };
	while (o->at < samples) {
		int32_t made[64] = { 0 };
		uint32_t const n = samples - o->at < 64 ? (uint32_t) (samples - o->at) : 64;
		if (!boardOkiRun(&from, &o->chip, made, n)) {
			memset(made, 0, sizeof(made));
		}
		for (uint32_t i = 0; i < n; i++) {
			arcStreamAdd(s, made[i], made[i]);
		}
		o->at += n;
	}
}

void oki6295Write(struct Oki6295* o, const struct Oki6295Rom* rom, uint8_t data) {
	struct From const from = { rom, o->bank };
	boardOkiWrite(&from, &o->chip, data);
}

void oki6295Pin7(struct Oki6295* o, bool high) {
	boardOkiPin7(&o->chip, high);
}

uint8_t oki6295Read(const struct Oki6295* o) {
	return boardOkiRead(&o->chip);
}

void oki6295Frame(struct Oki6295* o, int64_t samples) {
	o->at -= samples;
}

void oki6295Loaded(struct Oki6295* o) {
	boardOkiLoaded(&o->chip);
	o->at = 0;
}
