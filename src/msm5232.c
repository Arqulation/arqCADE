/* Copyright (c) Jarek Burczynski, Hiromitsu Shioya
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * After MAME's sound/msm5232.cpp (GPL-2.0-or-later). */

#include "msm5232.h"

#include <string.h>

enum {
	HALVES = 2 * MSM5232_SAMPLE, GROUP = 4, OCTAVES = 4,
	NOISE_PART = 8, NOISE_PARTS = MSM5232_SAMPLE / NOISE_PART, NOISE_EVERY = 128 / NOISE_PART,  // clocks; parts of a sample; parts to a bit
	KEY = 0x80, NOISE = 0xD8, HIGHEST = 0x57, NOTES = 12,
	ATTACK = 8, DECAY = 10, CONTROL = 12, HOLDS = 0x10,
};
enum { CHARGES, FALLS, RELEASED, EMPTY };
#define FULL 0x80000000u
#define TURNS 0x66666666u        // four fifths: a voice that isn't held falls from there

// The counters of an octave's twelve notes: each a semitone, of an equal temperament, above the one before
static const uint16_t notes[NOTES] = { 478, 451, 426, 402, 379, 358, 338, 319, 301, 284, 268, 253 };

static unsigned periodOf(unsigned pitch) {  // in half clocks
	return pitch == 0 ? 506 : pitch == HIGHEST ? 13 : pitch > 7 * NOTES ? notes[NOTES - 1] : notes[(pitch - 1) % NOTES];
}

static unsigned bitOf(unsigned pitch) {     // the counter's, for the lowest octave
	return pitch == 0 || pitch == HIGHEST ? 7 : pitch > 7 * NOTES ? 1 : 7 - (pitch - 1) / NOTES;
}

// How much of its way a capacitor goes in a sample, of 2^32: through so many ohms, of which each step of `slow` halves the
// time that they are there. (The chip's clock makes the switching: at 2,119,040 Hz the times are those of its data sheet.)
static uint32_t part(uint32_t ohms, unsigned nanofarads, unsigned slow) {
	unsigned const halvings = slow & 4 ? slow & 5 : slow;  // (the second bit does nothing beside the third)
	uint64_t const x = ((uint64_t) MSM5232_SAMPLE << 32) * 100000 * 1000 / ((uint64_t) ohms * nanofarads * 211904 << halvings);
	uint64_t const x2 = x * x >> 32, x3 = x2 * x >> 32;
	return (uint32_t) (x - x2 / 2 + x3 / 6);
}

enum { ATTACK_OHMS = 870, DECAY_OHMS = 17400, SLOW_OHMS = 101000 };  // (from the times in the data sheet, and one that was measured)

static uint32_t some(uint32_t whole, uint32_t part_) {  // (at least one, so that it gets there)
	return (uint32_t) (((uint64_t) whole * part_ + 0xFFFFFFFF) >> 32);
}

void msm5232Power(struct Msm5232* m) {
	memset(m, 0, sizeof(*m));
	for (unsigned v = 0; v < MSM5232_VOICES; v++) {
		m->voice[v].left = 1, m->voice[v].does = EMPTY;
	}
	m->random = 1;
}

void msm5232Write(struct Msm5232* m, unsigned at, uint8_t data) {
	if (at >= MSM5232_REGS) {
		return;
	}
	m->regs[at] = data;
	if (at < MSM5232_VOICES) {
		struct Msm5232Voice* const v = &m->voice[at];
		if (data & KEY) {
			v->noise = data >= NOISE;
			v->pitch = v->noise ? v->pitch : data & 0x7F;
			v->does = CHARGES;
		} else {
			v->does = m->regs[CONTROL + at / GROUP] & HOLDS ? FALLS : RELEASED;
		}
	} else if (at >= CONTROL && (data & HOLDS)) {
		for (unsigned v = 0; v < GROUP; v++) {
			uint8_t* const does = &m->voice[(at - CONTROL) * GROUP + v].does;
			*does = *does == FALLS ? CHARGES : *does;
		}
	}
}

// How loud the outputs that are on and high are together, with each octave's bit at `bits`
static inline int32_t high(unsigned counter, const uint8_t bits[OCTAVES], const int32_t loud[OCTAVES], unsigned on) {
	int32_t n = 0;
	for (unsigned o = 0; o < on; o++) {
		n += counter >> bits[o] & 1 ? loud[o] : 0;
	}
	return n;
}

static int64_t sums[ARC_STREAM_MAX];
static uint8_t noisy[ARC_STREAM_MAX][NOISE_PARTS];  // the noise's four bits, in each part of a sample

static void noiseStep(struct Msm5232* m) {
	uint32_t const next = (m->random ^ (m->random & 1 ? 0x24000 : 0)) >> 1;
	m->changes = (uint8_t) (m->changes + ((next ^ m->random) >> 16 & 1));
	m->random = next;
}

static void noiseRun(struct Msm5232* m, unsigned count, bool heard) {
	for (unsigned v = 0; v < MSM5232_VOICES; v++) {
		heard |= m->voice[v].noise && m->voice[v].does != EMPTY;
	}
	if (!heard) {
		unsigned const parts = m->randomAt + count * NOISE_PARTS;
		for (unsigned n = parts / NOISE_EVERY; n; n--) {
			noiseStep(m);
		}
		m->randomAt = (uint8_t) (parts % NOISE_EVERY);
		return;
	}
	for (unsigned i = 0; i < count; i++) {
		for (unsigned p = 0; p < NOISE_PARTS; p++) {
			noisy[i][p] = m->changes & 15;
			if (++m->randomAt == NOISE_EVERY) {
				m->randomAt = 0;
				noiseStep(m);
			}
		}
	}
}

static void voiceRun(struct Msm5232Voice* v, unsigned count, uint8_t control, const int32_t octaves[OCTAVES], uint32_t attack, uint32_t decay,
	uint32_t release) {
	unsigned const period = periodOf(v->pitch), lowest = bitOf(v->pitch);
	uint8_t bits[OCTAVES];
	int32_t loud[OCTAVES], all = 0;
	unsigned on = 0;
	for (unsigned o = 0; o < OCTAVES; o++) {  // (from the lowest octave's output to the highest's. The counter has no bits below its first)
		if (control >> o & 1) {
			loud[on] = octaves[o], all += octaves[o];
			bits[on++] = (uint8_t) (v->noise ? OCTAVES - 1 - o : lowest > o ? lowest - o : 0);
		}
	}
	if (v->does == EMPTY || (!v->level && v->does != CHARGES)) {
		v->does = EMPTY;
		if (!v->noise) {
			uint32_t const passed = count * HALVES;
			if (passed < v->left) {
				v->left = (uint16_t) (v->left - passed);
			} else {
				uint32_t const over = passed - v->left;
				v->counter = (uint8_t) (v->counter + 1 + over / period), v->left = (uint16_t) (period - over % period);
			}
		}
		return;
	}
	int32_t now = high(v->counter, bits, loud, on);
	for (unsigned i = 0; i < count; i++) {
		if (v->does == CHARGES) {
			v->level += some(FULL - v->level, attack);
			v->does = !(control & HOLDS) && v->level >= TURNS ? FALLS : CHARGES;
		} else {
			v->level -= some(v->level, v->does == FALLS ? decay : release);
		}
		int32_t sum = 0;
		if (v->noise) {
			for (unsigned p = 0; p < NOISE_PARTS; p++) {
				sum += high(noisy[i][p], bits, loud, on) * (HALVES / NOISE_PARTS);
			}
		} else {
			unsigned left = HALVES;
			while (left >= v->left) {
				sum += now * v->left, left -= v->left;
				v->left = (uint16_t) period, v->counter++;
				now = high(v->counter, bits, loud, on);
			}
			sum += now * (int) left, v->left = (uint16_t) (v->left - left);
		}
		sums[i] += (int64_t) (2 * sum - all * HALVES) * (v->level >> 12);
	}
}

void msm5232RunApart(struct Msm5232* m, unsigned nanofarads, unsigned count, const struct Msm5232Loud* loud, struct ArcStream* s) {
	bool const solo = loud->solo[0] || loud->solo[1];
	struct Msm5232Voice last = m->voice[MSM5232_VOICES - 1];
	count = count < ARC_STREAM_MAX ? count : ARC_STREAM_MAX;
	noiseRun(m, count, loud->noise || (solo && last.noise));
	memset(sums, 0, count * sizeof(sums[0]));
	for (unsigned g = 0; g < MSM5232_VOICES / GROUP; g++) {
		uint8_t const falls = m->regs[DECAY + g];
		uint32_t const attack = part(ATTACK_OHMS, nanofarads, m->regs[ATTACK + g] & 7);
		uint32_t const decay = part(falls & 8 ? SLOW_OHMS : DECAY_OHMS, nanofarads, falls & 7), release = part(DECAY_OHMS, nanofarads, 0);
		for (unsigned v = 0; v < GROUP; v++) {
			voiceRun(&m->voice[g * GROUP + v], count, m->regs[CONTROL + g], loud->octaves[g], attack, decay, release);
		}
	}
	if (solo) {
		int32_t const octaves[OCTAVES] = { loud->solo[0], loud->solo[1] };
		last.level = FULL, last.does = CHARGES;
		voiceRun(&last, count, HOLDS | 3, octaves, 0, 0, 0);
	}
	for (unsigned i = 0; i < count; i++) {  // (a voice: half of 2 * HALVES times 2^19, for 1,024)
		int32_t sound = (int32_t) (sums[i] / ((int64_t) (2 * HALVES) << (8 + 16)));
		if (loud->noise) {
			int parts = 0;
			for (unsigned p = 0; p < NOISE_PARTS; p++) {  // (its bit has changed an odd number of times while it is high)
				parts += noisy[i][p] & 1 ? 1 : -1;
			}
			sound += (int32_t) ((int64_t) parts * loud->noise / (4 * NOISE_PARTS));
		}
		arcStreamAdd(s, sound, sound);
	}
}

void msm5232Run(struct Msm5232* m, unsigned count, const int32_t loud[2], struct ArcStream* s) {
	struct Msm5232Loud all = { .noise = 0 };
	for (unsigned i = 0; i < 2 * OCTAVES; i++) {
		all.octaves[i / OCTAVES][i % OCTAVES] = loud[i / OCTAVES];
	}
	msm5232RunApart(m, 1000, count, &all, s);
}

void msm5232Loaded(struct Msm5232* m) {
	for (unsigned i = 0; i < MSM5232_VOICES; i++) {
		struct Msm5232Voice* const v = &m->voice[i];
		v->level = v->level > FULL ? FULL : v->level;
		v->pitch = v->pitch > HIGHEST ? HIGHEST : v->pitch;
		v->left = v->left < 1 ? 1 : v->left > 506 ? 506 : v->left;
		v->noise &= 1, v->does &= 3;
	}
	m->random &= 0x1FFFF, m->random += !m->random;
	m->randomAt %= NOISE_EVERY;
}
