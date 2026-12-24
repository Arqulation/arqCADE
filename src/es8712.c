/* Copyright (c) Quench, David Graves, R. Belmont
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's devices/sound/es8712.cpp (BSD-3-Clause). */

#include "es8712.h"

#include <string.h>

enum { REACH = 0x100000 };

void es8712Power(struct Es8712* e) {
	memset(e, 0, sizeof(*e));
}

static void step(struct Es8712* e, const uint8_t* rom, uint32_t size) {
	if (e->playing && (e->place >= REACH || e->place > e->to)) {
		e->playing = 0, e->low = 0, e->ended = 1;
	}
	if (!e->playing) {
		msm5205Reset(&e->voice);
		return;
	}
	unsigned const byte = e->place < size ? rom[e->place] : 0;
	msm6585Next(&e->voice, e->low ? byte & 15 : byte >> 4);
	e->place += e->low;
	e->low ^= 1;
}

void es8712To(struct Es8712* e, const uint8_t* rom, uint32_t size, int64_t samples, struct ArcStream* s) {
	for (; e->at < samples; e->at++) {
		step(e, rom, size);
		arcStreamAdd(s, e->voice.level, e->voice.level);
	}
}

void es8712Reset(struct Es8712* e) {
	e->playing = 0, e->ended = 0;
}

void es8712Write(struct Es8712* e, unsigned at, uint8_t data) {
	if (at < 6) {
		uint32_t* const place = at < 3 ? &e->from : &e->to;
		unsigned const shift = at % 3 * 8;
		*place = ((*place & ~(UINT32_C(0xFF) << shift)) | (uint32_t) data << shift) & (REACH - 1);
	} else if (at == 6 && e->from >= e->to) {  // (nothing to play)
		e->ended |= e->playing;
		e->playing = 0;
	} else if (at == 6 && !e->playing) {
		e->playing = 1, e->ended = 0;
		e->place = e->from;
	}
}

int64_t es8712Next(const struct Es8712* e) {
	return !e->playing ? INT64_MAX : e->place > e->to ? e->at + 1 : e->at + 2 * ((int64_t) e->to - e->place + 1) - e->low + 1;
}

void es8712Frame(struct Es8712* e, int64_t samples) {
	e->at -= samples;
}

void es8712Loaded(struct Es8712* e) {
	msm5205Loaded(&e->voice);
	e->low &= 1, e->playing &= 1, e->ended &= 1;
	e->from &= REACH - 1, e->to &= REACH - 1, e->place &= 2 * REACH - 1;
	e->at = 0;
}
