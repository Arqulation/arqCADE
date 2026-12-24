/* Copyright (c) Allard van der Bas
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's nichibutsu/wiping_a.cpp (BSD-3-Clause). */

#include "wipingsound.h"

#include <string.h>

enum { STEP = 15, WAVE = 16, WAVE_STEPS = 32, SAMPLE = 128, SECOND = 0x2000, LEVEL = 32 };  // (a wave's bytes, and those from one sample's start to the next's)

void wipingSoundPower(struct WipingSound* w) {
	memset(w, 0, sizeof(*w));
}

// What a voice's wave or sample is at: four bits around 8, or none once a sample has ended
static int voiceLevel(struct WipingVoice* v, const struct ArcMemory* rom) {
	uint32_t const step = v->sampled ? v->at >> STEP : v->at >> STEP & (WAVE_STEPS - 1), at = v->from + step / 2;
	uint8_t const byte = at < rom->size ? rom->data[at] : 0xFF;
	if (v->sampled && (!v->plays || byte == 0xFF)) {
		v->plays = 0;
		return 0;
	}
	return ((step & 1 ? byte & 15 : byte >> 4) - 8) * v->volume;
}

void wipingSoundTo(struct WipingSound* w, int64_t sample, const struct ArcMemory* rom, struct ArcStream* s) {
	for (; w->at < sample; w->at++) {
		int sum = 0;
		for (unsigned i = 0; i < WIPING_VOICES; i++) {
			struct WipingVoice* const v = &w->voices[i];
			if (v->volume && v->frequency) {
				v->at += 16u * v->frequency;
				sum += voiceLevel(v, rom);
			}
		}
		arcStreamAdd(s, sum * LEVEL, sum * LEVEL);
	}
}

// A voice's registers are eight nibbles in either half: its frequency (three, the lowest first), its wave, its sample's upper half and its volume (the
// eighth) in the lower one, the sample's lower half in the upper one. All of them count once something is written to the lower half; a write to
// the upper one starts the voice's sample.
void wipingSoundWrite(struct WipingSound* w, unsigned at, uint8_t data) {
	bool const upper = at >= SECOND;
	if ((at & (SECOND - 1)) < sizeof(w->registers[0])) {
		w->registers[upper][at & (sizeof(w->registers[0]) - 1)] = data & 15;
	}
	if (upper) {
		struct WipingVoice* const v = &w->voices[at >> 3 & (WIPING_VOICES - 1)];
		if (v->sampled) {
			v->at = 0, v->plays = 1;
		}
		return;
	}
	for (unsigned i = 0; i < WIPING_VOICES && at < sizeof(w->registers[0]); i++) {
		struct WipingVoice* const v = &w->voices[i];
		const uint8_t* const r = &w->registers[0][i * 8];
		v->frequency = (uint16_t) (r[2] << 8 | r[1] << 4 | r[0]), v->volume = r[7];
		v->sampled = r[5] != 0, v->plays &= v->sampled;
		v->from = (uint16_t) (v->sampled ? (r[5] << 4 | w->registers[1][i * 8 + 5]) * SAMPLE : r[3] * WAVE);
	}
}

void wipingSoundFrame(struct WipingSound* w, int64_t samples) {
	w->at -= samples;
}

void wipingSoundLoaded(struct WipingSound* w) {
	w->at = 0;
	for (unsigned i = 0; i < WIPING_VOICES; i++) {
		struct WipingVoice* const v = &w->voices[i];
		v->frequency &= 0xFFF, v->volume &= 15, v->sampled &= 1, v->plays &= 1;
	}
}
