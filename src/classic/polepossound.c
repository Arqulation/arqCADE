/* Copyright (c) Derrick Renaud, Nicola Salmoria, Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's namco/polepos_a.cpp and sound/namco.cpp (BSD-3-Clause). */

// Eight voices go through waves in a PROM, each as loud as its registers say on four loudspeakers, two in front of the player and two behind. The
// engine is a recording for each eighth of its speed, which goes through three filters. Both pairs of loudspeakers are heard together here.

#include "polepos.h"

#include <math.h>
#include <string.h>

enum { PHASE = 0x3FFFFF, PLACE = 17, HALFWAY = 8, LOUD = 32768 / (128 * POLEPOS_VOICES) };
enum { ENGINE_RATE = 24000, ENGINE_CLOCK = 3072000 / 16, PAIRS = 2 };

static struct ArcStream voices, engines;
static struct { double a1, a2, b0, b1, b2; } sets[3];
static uint32_t engineClock;

// --- The circuit of the custom chips' sounds ---

#define DAC_54XX (1.0 / (1.0 / RES_K(47) + 1.0 / RES_K(22) + 1.0 / RES_K(10) + 1.0 / RES_K(4.7)))
#define VREF (5.0 * (RES_K(1) / (RES_K(1.5) + RES_K(1))))

static const discrete_dac_r1_ladder dac54 = { 4, { RES_K(47), RES_K(22), RES_K(10), RES_K(4.7) }, 0, 0, 0, 0 };
static const discrete_dac_r1_ladder dac52 = { 4, { RES_K(100), RES_K(47), RES_K(22), RES_K(10) }, 0, 0, 0, 0 };
static const discrete_op_amp_filt_info filter1 = { DAC_54XX + RES_K(22), 0, RES_K(12), 0, RES_K(120), CAP_U(0.0022), CAP_U(0.0022), 0, VREF, 5, 0 };
static const discrete_op_amp_filt_info filter2 = { DAC_54XX + RES_K(15), 0, RES_K(15), 0, RES_K(120), CAP_U(0.022), CAP_U(0.022), 0, VREF, 5, 0 };
static const discrete_op_amp_filt_info filter3 = { DAC_54XX + RES_K(22), 0, RES_K(22), 0, RES_K(180), CAP_U(0.047), CAP_U(0.047), 0, VREF, 5, 0 };

DISCRETE_SOUND_START(circuit)
	DISCRETE_INPUT_DATA(NODE_01)
	DISCRETE_INPUT_DATA(NODE_02)
	DISCRETE_INPUT_DATA(NODE_03)
	DISCRETE_INPUT_DATA(NODE_04)
	DISCRETE_DAC_R1(NODE_20, NODE_03, 4, &dac54)
	DISCRETE_OP_AMP_FILTER(NODE_21, 1, NODE_20, 0, DISC_OP_AMP_FILTER_IS_BAND_PASS_1M, &filter1)
	DISCRETE_ADDER2(NODE_11, 1, NODE_21, -VREF)
	DISCRETE_DAC_R1(NODE_30, NODE_02, 4, &dac54)
	DISCRETE_OP_AMP_FILTER(NODE_31, 1, NODE_30, 0, DISC_OP_AMP_FILTER_IS_BAND_PASS_1M, &filter2)
	DISCRETE_ADDER2(NODE_12, 1, NODE_31, -VREF)
	DISCRETE_DAC_R1(NODE_40, NODE_01, 4, &dac54)
	DISCRETE_OP_AMP_FILTER(NODE_41, 1, NODE_40, 0, DISC_OP_AMP_FILTER_IS_BAND_PASS_1M, &filter3)
	DISCRETE_ADDER2(NODE_13, 1, NODE_41, -VREF)
	DISCRETE_DAC_R1(NODE_50, NODE_04, 4, &dac52)
	DISCRETE_ADDER2(NODE_51, 1, NODE_50, -VREF)
	DISCRETE_FILTER2(NODE_52, 1, NODE_51, 100, 1.0 / 0.3, DISC_FILTER_HIGHPASS)
	DISCRETE_FILTER2(NODE_53, 1, NODE_52, 1200, 1.0 / 0.8, DISC_FILTER_LOWPASS)
	DISCRETE_GAIN(NODE_54, NODE_53, 0.5)
	DISCRETE_CLAMP(NODE_14, NODE_54, 0, 5.0 - OP_AMP_VP_RAIL_OFFSET - VREF)
	DISCRETE_OUTPUT(NODE_11, 32767 / 2)
	DISCRETE_OUTPUT(NODE_12, 32767 / 2)
	DISCRETE_OUTPUT(NODE_13, 32767 / 2)
	DISCRETE_OUTPUT(NODE_14, 32767 / 2)
DISCRETE_SOUND_END
const struct ArcNodeEntry* const poleposCircuit = circuit;

// --- The engine's filters ---

static void filterSet(unsigned n, bool high, double hertz, double damp, double gain) {
	double const rate = arcMameLike ? 48000 : ENGINE_RATE;  // (MAME sets them for its mixer's rate, and runs them at the engine's)
	double const t = 2 * rate, w = t * tan(3.14159265358979323846 * hertz / rate), d = t * t + damp * w * t + w * w;
	sets[n].a1 = 2 * (w * w - t * t) / d, sets[n].a2 = (t * t - damp * w * t + w * w) / d;
	sets[n].b0 = gain * (high ? t * t : damp * w * t) / d;
	sets[n].b1 = high ? -2 * sets[n].b0 : 0, sets[n].b2 = high ? sets[n].b0 : -sets[n].b0;
}

static void bandSet(unsigned n, double r1, double r2, double r3, double c) {  // an amplifier with two capacitors alike
	double const in = 1 / (1 / r1 + 1 / r2);
	filterSet(n, false, 1 / (2 * 3.14159265358979323846 * sqrt(in * r3 * c * c)), 2 * c / sqrt(r3 / in * c * c), r2 / (r1 + r2) * -r3 / in / 2);
}

static void engineTo(struct PoleposSound* s, const uint8_t* recordings, int64_t to) {
	static const double out[3] = { RES_K(4.7), RES_K(7.5), RES_K(10) };
	double const all = 1 / (1 / out[0] + 1 / out[1] + 1 / out[2]);
	if (!s->runs) {
		for (; s->engineAt < to; s->engineAt++) {
			arcStreamAdd(&engines, 0, 0);
		}
		return;
	}
	uint32_t const clock = engineClock * ((s->high + 1u) * 64 + s->low + 1) / (64 * 64), step = (clock << 12) / ENGINE_RATE;
	unsigned const slot = s->high >> 3 & 7;
	double const loud = ((slot & 1 ? 1000 : 200) + (slot & 2 ? 2200 : 200) + (slot & 4 ? 4700 : 200) + 2200) / 10000.0;  // resistors, or switches over them
	for (; s->engineAt < to; s->engineAt++) {
		double const x = (3.4 / 255 * recordings[slot << 11 | (s->place >> 12 & 0x7FF)] - 2) * loud;
		double sum = 0;
		for (unsigned i = 0; i < 3; i++) {
			struct PoleposFilter* const f = &s->filters[i];
			double const y = -sets[i].a1 * f->y[0] - sets[i].a2 * f->y[1] + sets[i].b0 * x + sets[i].b1 * f->x[0] + sets[i].b2 * f->x[1];
			f->x[1] = f->x[0], f->x[0] = x;
			f->y[1] = f->y[0], f->y[0] = y;
			sum += (y > 1.5 ? 1.5 : y < -2 ? -2 : y) / out[i];           // (as far as an amplifier of five volts goes)
		}
		int32_t const sound = (int32_t) (sum * all / 2 * 32768 * PAIRS);
		arcStreamAdd(&engines, sound, sound);
		s->place += step;
	}
}

// --- The voices ---

static void voicesTo(struct PoleposSound* s, const uint8_t* waves, int64_t to) {
	struct { uint32_t pace; const uint8_t* wave; int32_t left, right; unsigned which; } heard[POLEPOS_VOICES];
	unsigned count = 0;
	for (unsigned v = 0; v < POLEPOS_VOICES && s->on; v++) {
		const uint8_t* const r = &s->registers[v * 4];
		int32_t const left = (r[3] >> 4) + (r[0x23] >> 4), right = (r[3] & 15) + (r[2] >> 4);
		if (!(r[0x23] & 8) && (left | right)) {                          // (one that isn't heard stands still)
			heard[count].pace = (uint32_t) (r[1] << 8 | r[0]), heard[count].wave = &waves[(r[0x23] & 7) << 5];
			heard[count].left = left, heard[count].right = right, heard[count++].which = v;
		}
	}
	int32_t const level = s->level * (int32_t) (32768 / 16 * 0.12 / 0.80 * PAIRS);
	while (s->at < to) {
		for (unsigned i = 0; i < count; i++) {
			uint32_t* const phase = &s->phase[heard[i].which];
			int32_t const wave = (heard[i].wave[*phase >> PLACE] & 15) - HALFWAY;
			s->left += wave * heard[i].left, s->right += wave * heard[i].right;
			*phase = (*phase + heard[i].pace) & PHASE;
		}
		s->at++;
		if (++s->have == POLEPOS_STEPS) {
			arcStreamAdd(&voices, s->left * LOUD / POLEPOS_STEPS + level, s->right * LOUD / POLEPOS_STEPS + level);
			s->left = s->right = 0, s->have = 0;
		}
	}
}

void poleposSoundTo(struct PoleposSound* s, const uint8_t* waves, const uint8_t* recordings, int64_t dots) {
	voicesTo(s, waves, dots / POLEPOS_STEP);
	engineTo(s, recordings, dots / POLEPOS_BEAT);
}

void poleposSoundWrite(struct PoleposSound* s, unsigned at, uint8_t data) {
	s->registers[at & 0x3F] = data;
}

void poleposSoundOn(struct PoleposSound* s, bool on) {
	s->on = on;
	if (!on) {
		s->low = s->high = s->runs = 0;
	}
}

void poleposSoundMix(int32_t* sums, unsigned n) {
	arcStreamMix(&voices, sums, n);
	arcStreamMix(&engines, sums, n);
}

void poleposSoundLoad(void) {
	arcStreamPart(&voices);
	arcStreamPart(&engines);
}

void poleposSoundPower(struct PoleposSound* s, double rate, bool copy) {
	memset(s, 0, sizeof(*s));
	engineClock = copy && arcMameLike ? 0 : ENGINE_CLOCK;                // (MAME gives the copies' engine no clock)
	bandSet(0, RES_K(220), RES_K(33), RES_K(390), CAP_U(0.01));
	bandSet(1, RES_K(150), RES_K(22), RES_K(330), CAP_U(0.0047));
	filterSet(2, true, 950, 1 / 0.707, 1);
	arcStreamSet(&voices, 6144000.0 / (POLEPOS_STEP * POLEPOS_STEPS), rate, 0.80);
	arcStreamSet(&engines, ENGINE_RATE, rate, 0.90 * 0.77);
}

void poleposSoundFrame(struct PoleposSound* s, int64_t dots) {
	s->at -= dots / POLEPOS_STEP, s->engineAt -= dots / POLEPOS_BEAT;
}

void poleposSoundLoaded(struct PoleposSound* s) {
	for (unsigned i = 0; i < POLEPOS_VOICES; i++) {
		s->phase[i] &= PHASE;
	}
	for (unsigned i = 0; i < 3; i++) {
		struct PoleposFilter* const f = &s->filters[i];
		for (unsigned k = 0; k < 2; k++) {
			f->x[k] = fabs(f->x[k]) < 64 ? f->x[k] : 0, f->y[k] = fabs(f->y[k]) < 64 ? f->y[k] : 0;
		}
	}
	s->on &= 1, s->runs &= 1, s->low &= 62, s->high &= 63, s->level &= 15, s->have %= POLEPOS_STEPS;
	s->at = s->at < -POLEPOS_STEPS || s->at > 192000 ? 0 : s->at;
	s->engineAt = s->engineAt < -4 || s->engineAt > ENGINE_RATE ? 0 : s->engineAt;
	arcStreamLoaded(&voices);
	arcStreamLoaded(&engines);
}
