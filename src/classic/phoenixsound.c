/* Copyright (c) Juergen Buchmueller, Derrick Renaud
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's phoenix/phoenix_a.cpp (BSD-3-Clause) and pleiads.cpp (GPL-2.0-or-later). */

#include "phoenixsound.h"

#include <string.h>

enum { MOST = 32767, RATE = PHOENIX_SOUND_RATE, NOISE = 1 << 18, SLOW = 400, TONE1_CLOCK = 8000 };
enum { PA5, PA6, PB4, PC4, PC5 };          // pleiads': the capacitors by the latch and the bit that charge them
enum { C24, C25 };                         // phoenix's
enum { PC4_LEAST = MOST * 7 / 50 };        // that one never runs empty

static const struct Circuit {
	uint32_t up[5], down[5];               // how long the capacitors take to charge and to run empty, in microseconds
	uint16_t second, third, noise;         // hertz, at most
	uint8_t pa5, pc5, bit, amplifier;      // kiloohms: which part of each level gets through
} circuits[] = {
	[CIRCUIT_PLEIADS] = { { 3300000, 726, 100000, 66000, 3300 }, { 2200000, 100000, 100000, 22000, 100000 }, 351, 582, 1412, 33, 47, 47, 20 },
	[CIRCUIT_NAUGHTYB] = { { 3300000, 726, 100000, 500000, 3300 }, { 2200000, 100000, 100000, 200000, 100000 }, 351, 322, 713, 100, 78, 47, 20 },
	[CIRCUIT_POPFLAME] = { { 3300000, 726, 20000, 242, 220000 }, { 2200000, 100000, 20000, 220, 100000 }, 1309, 1108, 713, 33, 47, 20, 20 },
};
enum { FOURTH = 1315 };
static const struct Circuit* parts;
static uint32_t bits[NOISE / 32];          // of the shift register, one after another

void phoenixSoundLoad(enum PhoenixCircuit circuit) {
	uint32_t shift = 0;
	parts = circuit == CIRCUIT_PHOENIX ? NULL : &circuits[circuit];
	for (unsigned i = 0; i < NOISE; i++) {
		bits[i / 32] = bits[i / 32] >> 1 | shift << 31;
		shift = shift << 1 | (~(shift >> 16 ^ shift >> 17) & 1);
	}
}

// A capacitor that goes toward `to`, the faster the farther away it still is. Each part of its way makes `rest` smaller, of which RATE is one step
static int32_t tankTo(struct PhoenixTank* t, int32_t to, uint32_t microseconds, bool slip) {
	int32_t const way = to > t->level ? to - t->level : t->level - to;
	if (way) {
		t->rest -= (int32_t) (way * INT64_C(1000000) / microseconds);
		if (t->rest <= 0) {
			int32_t const n = -t->rest / RATE + 1, step = n < way ? n : way;
			t->rest += slip ? RATE : n * RATE;
			t->level += to > t->level ? step : -step;
		}
	}
	return t->level;
}

static void noiseTo(struct PhoenixSound* s, int32_t hertz) {
	s->noiseRest -= hertz;
	if (s->noiseRest <= 0) {
		s->noiseRest += RATE;
		s->place = (s->place + 1) & (NOISE - 1);
		s->bit = bits[s->place / 32] >> (s->place & 31) & 1;
	}
}

static int32_t phoenixSample(struct PhoenixSound* s) {
	int32_t const first = MOST - tankTo(&s->tank[C24], s->latch[0] & 0x40 ? 0 : MOST, s->latch[0] & 0x40 ? 136000 : 9044, false);
	int32_t const second = tankTo(&s->tank[C25], s->latch[0] & 0x80 ? MOST : 0, s->latch[0] & 0x80 ? 9044 : 319600, false);
	noiseTo(s, 588 + 6325 * ((first + second) / 2) / 32768);
	s->slowRest -= SLOW;
	if (s->slowRest <= 0) {
		s->slowRest += RATE;
		s->slow = s->bit;
	}
	return ((s->bit ? 0 : first) + (s->slow ? 0 : second)) / 2;
}

static int32_t square(struct PhoenixTone* t, int32_t hertz) {  // 1 or 0
	t->rest -= hertz;
	if (t->rest <= 0) {
		t->rest += RATE;
		t->count ^= 1;
	}
	return t->count & 1;
}

static int32_t firstTone(struct PhoenixSound* s) {  // a counter that starts anew from the latch, and turns the wave over each time
	struct PhoenixTone* const t = &s->tone[0];
	if ((s->latch[0] & 15) != 15) {
		t->rest -= TONE1_CLOCK;
		if (t->rest <= 0) {
			t->rest += RATE;
			if ((++t->count & 0x1F) == 16) {
				t->count = (~t->count & 0x20) | (s->latch[0] & 15);
			}
		}
	}
	return t->count & 0x20 ? MOST : -MOST;
}

static int32_t middleTones(struct PhoenixSound* s) {
	bool const charges = s->latch[1] & 0x10;
	int32_t const level = MOST - tankTo(&s->tank[PB4], charges ? MOST : 0, charges ? parts->up[PB4] : parts->down[PB4], false);
	if (!(s->latch[1] & 0x20)) {
		return 0;
	}
	if (level < MOST) {
		square(&s->tone[1], parts->second * level / 32768);
		square(&s->tone[2], parts->third / 3 + parts->third * 2 / 3 * level / 33768);
	}
	return ((s->tone[1].count & 1 ? MOST : -MOST) + (s->tone[2].count & 1 ? MOST : -MOST)) / 2;
}

static int32_t lastTone(struct PhoenixSound* s) {
	bool const c4 = s->latch[2] & 0x10, c5 = s->latch[2] & 0x20, a5 = s->latch[0] & 0x20;
	int32_t level = tankTo(&s->tank[PC4], c4 ? MOST : PC4_LEAST, c4 ? parts->up[PC4] : parts->down[PC4], false);
	int32_t const vc5 = tankTo(&s->tank[PC5], c5 ? MOST : 0, c5 ? parts->up[PC5] : parts->down[PC5], !c5);
	int32_t const va5 = tankTo(&s->tank[PA5], a5 ? MOST : 0, a5 ? parts->up[PA5] : parts->down[PA5], !a5);
	int32_t const all = parts->amplifier + parts->bit, both = parts->pa5 + parts->pc5;
	level = s->bit ? level + (MOST - level) * parts->amplifier / all : level * parts->bit / all;
	int32_t const loud = vc5 * parts->pa5 / both + va5 * parts->pc5 / both;
	return square(&s->tone[3], FOURTH * level / 32768) ? loud : -loud;
}

static int32_t noise(struct PhoenixSound* s) {
	bool const charges = s->latch[0] & 0x40;
	int32_t const level = charges || s->bit ? tankTo(&s->tank[PA6], charges ? MOST : 0, charges ? parts->up[PA6] : parts->down[PA6], false) : s->tank[PA6].level;
	noiseTo(s, s->latch[0] & 0x10 ? parts->noise * 2 / 3 : parts->noise / 3);
	int32_t const sum = (level + (s->latch[0] & 0x80 ? MOST : 0)) / 2;
	return s->bit ? sum : -sum;
}

void phoenixSoundTo(struct PhoenixSound* s, int64_t sample, struct ArcStream* out) {
	for (; s->at < sample; s->at++) {
		int32_t sum;
		if (parts) {
			sum = firstTone(s) / 2;
			sum += middleTones(s) / 2;
			sum += lastTone(s);
			sum += noise(s);
			sum = sum > MOST ? MOST : sum < -MOST - 1 ? -MOST - 1 : sum;
		} else {
			sum = phoenixSample(s);
		}
		arcStreamAdd(out, sum, sum);
	}
}

void phoenixSoundPower(struct PhoenixSound* s) {
	memset(s, 0, sizeof(*s));
	s->tank[PC4].level = parts ? PC4_LEAST : 0;
}

void phoenixSoundFrame(struct PhoenixSound* s, int64_t samples) {
	s->at -= samples;
}

void phoenixSoundLoaded(struct PhoenixSound* s) {
	s->at = 0;
	for (unsigned i = 0; i < 5; i++) {
		s->tank[i].level &= MOST;
		s->tank[i].rest = s->tank[i].rest > RATE || s->tank[i].rest < -(1 << 29) ? 0 : s->tank[i].rest;
	}
	for (unsigned i = 0; i < 4; i++) {
		s->tone[i].rest = s->tone[i].rest > RATE || s->tone[i].rest < 0 ? 0 : s->tone[i].rest;
		s->tone[i].count &= i ? 1 : 0x3F;
	}
	s->noiseRest = s->noiseRest > RATE || s->noiseRest < 0 ? 0 : s->noiseRest;
	s->slowRest = s->slowRest > RATE || s->slowRest < 0 ? 0 : s->slowRest;
	s->place &= NOISE - 1, s->bit &= 1, s->slow &= 1;
}

// --- The first one's two tones: a square each, from a counter whose clock a voltage moves ---

static const discrete_555_desc effect1_555 = { DISC_555_OUT_COUNT_F_X, 5, DEFAULT_555_VALUES };
static const discrete_555_desc effect2_555 = { DISC_555_OUT_ENERGY, 5, DEFAULT_555_CHARGE, 4.0 };
static const discrete_comp_adder_table effect2_cap_sel = { DISC_COMP_P_CAPACITOR, CAP_U(0.01), 2, { CAP_U(0.47), CAP_U(1) } };
static const discrete_mixer_desc effect2_mixer1 = { DISC_MIXER_IS_RESISTOR, { RES_K(10), RES_K(5.1) + RES_K(5.1), RES_K(5) }, { 0 }, { 0 },
	0, RES_K(10), 0, 0, 0, 1 };
static const discrete_mixer_desc effect2_mixer2 = { DISC_MIXER_IS_RESISTOR, { RES_K(5.1), RES_K(5.1) }, { 0 }, { 0 }, 0, 0, 0, 0, 0, 1 };
static const discrete_mixer_desc effect2_mixer3 = { DISC_MIXER_IS_RESISTOR, { RES_K(10), RES_K(5.1), RES_K(5) }, { 0 }, { 0 }, 0, RES_K(10),
	0, 0, 0, 1 };
static const discrete_mixer_desc mixer = { DISC_MIXER_IS_RESISTOR, { RES_K(10+47), RES_K(10+20), RES_K(20), RES_K(20) }, { 0 }, { CAP_U(10),
	CAP_U(10), CAP_U(.1), CAP_U(10) }, 0, RES_K(10), 0, CAP_U(10), 0, 40000 };

DISCRETE_SOUND_START(tones)
	DISCRETE_INPUT_DATA(PHOENIX_1_DATA)
	DISCRETE_INPUT_LOGIC(PHOENIX_1_FREQ)
	DISCRETE_INPUT_LOGIC(PHOENIX_1_FILT)
	DISCRETE_INPUT_DATA(PHOENIX_2_DATA)
	DISCRETE_INPUT_DATA(PHOENIX_2_FREQ)
	DISCRETE_INPUT_LOGIC(PHOENIX_3_EN)
	DISCRETE_INPUT_LOGIC(PHOENIX_4_EN)
	DISCRETE_RCDISC4(NODE_20, 1, PHOENIX_1_FREQ, 470, RES_K(100), RES_K(33), CAP_U(6.8), 12, 1)
	DISCRETE_555_ASTABLE_CV(NODE_21, 1, RES_K(47), RES_K(47), CAP_U(.001), NODE_20, &effect1_555)
	DISCRETE_NOTE(NODE_22, 1, NODE_21, PHOENIX_1_DATA, 0x0f, 1, DISC_CLK_BY_COUNT | DISC_OUT_IS_ENERGY)
	DISCRETE_SWITCH(NODE_23, 1, PHOENIX_1_FILT, DEFAULT_TTL_V_LOGIC_1, DEFAULT_TTL_V_LOGIC_1 * RES_K(100) / (RES_K(10) + RES_K(100)))
	DISCRETE_MULTIPLY(NODE_24, NODE_22, NODE_23)
	DISCRETE_RCFILTER(NODE_25, NODE_24, 1.0/(1.0/RES_K(10) + 1.0/RES_K(100)), CAP_U(.047))
	DISCRETE_SWITCH(NODE_10, 1, PHOENIX_1_FILT, NODE_24, NODE_25)
	DISCRETE_COMP_ADDER(NODE_30, PHOENIX_2_FREQ, &effect2_cap_sel)
	DISCRETE_TRANSFORM2(NODE_31, PHOENIX_2_FREQ, 2, "01&1/")
	DISCRETE_SWITCH(NODE_32, 1, NODE_31, DEFAULT_TTL_V_LOGIC_1, DEFAULT_TTL_V_LOGIC_1 / 2)
	DISCRETE_555_ASTABLE(NODE_33, 1, RES_K(47), RES_K(100), NODE_30, &effect2_555)
	DISCRETE_555_ASTABLE(NODE_34, 1, RES_K(510), RES_K(510), CAP_U(1), &effect2_555)
	DISCRETE_MIXER3(NODE_35, 1, NODE_33, NODE_34, 5, &effect2_mixer1)
	DISCRETE_MIXER2(NODE_36, 1, NODE_34, NODE_35, &effect2_mixer2)
	DISCRETE_RCFILTER(NODE_37, NODE_36, 1.0/ (1.0/RES_K(5.1) + (1.0/(RES_K(5.1) + 1.0/(1.0/RES_K(10) + 1.0/RES_K(5) + 1.0/RES_K(10))))), CAP_U(100))
	DISCRETE_MIXER3(NODE_38, 1, NODE_33, NODE_37, 5, &effect2_mixer3)
	DISCRETE_555_ASTABLE_CV(NODE_39, 1, RES_K(20), RES_K(20), CAP_U(0.001), NODE_38, &effect1_555)
	DISCRETE_NOTE(NODE_40, 1, NODE_39, PHOENIX_2_DATA, 0x0f, 1, DISC_CLK_BY_COUNT | DISC_OUT_IS_ENERGY)
	DISCRETE_MULTIPLY(NODE_11, NODE_40, NODE_32)
	DISCRETE_MIXER4(NODE_90, 1, NODE_10, NODE_11, 0, 0, &mixer)
	DISCRETE_OUTPUT(NODE_90, 1)
DISCRETE_SOUND_END

const struct ArcNodeEntry* phoenixTones(void) {
	return tones;
}
