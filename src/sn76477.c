/* Copyright (c) Zsolt Vasvari
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's sound/sn76477.cpp (BSD-3-Clause), which thanks Derrick Renaud: its voltages and formulas are measured on a chip. */

#include "sn76477.h"

#include <math.h>
#include <string.h>

enum { VOLT = 1 << 28 };
#define VOLTS(v) ((int32_t) ((v) * VOLT + 0.5))

static const int32_t oneShotTop = VOLTS(2.5), slfBottom = VOLTS(0.33), slfTop = VOLTS(2.37), above = VOLTS(0.35), vcoTop = VOLTS(2.72);
static const int32_t filterTop = VOLTS(5.0), filterHigh = VOLTS(3.35), filterLow = VOLTS(0.74), envelopeTop = VOLTS(4.44);
static const double center = 2.57, highest = 3.51, lowest = 0.715;
// How loud it is at every tenth of a volt on the envelope's capacitor, in hundredths: above the center and below
static const uint8_t up[46] = { 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 3, 11, 15, 19, 21, 23, 26, 29, 31, 33, 36, 38, 41, 43, 46, 49, 52, 54, 57, 60, 62, 65, 68, 70, 73, 76,
	80, 82, 84, 87, 90, 93, 96, 98, 100, 100 };
static const uint8_t down[46] = { 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 2, 9, 13, 15, 17, 19, 22, 24, 26, 28, 30, 32, 34, 37, 39, 41, 44, 46, 48, 51, 53, 56, 58, 60, 62, 65,
	67, 69, 72, 74, 76, 78, 81, 84, 85, 85 };

static int32_t aStep(double volts, double seconds) {  // so much in that time
	double const step = seconds > 0 ? volts / seconds / SN76477_HERTZ : 6;
	return step < 6 ? VOLTS(step) : VOLTS(6.0);
}

// Through a resistor: without one it stays as it is, without a capacitor it is there at once.
static int32_t aRate(double volts, double ohms, double farads, double seconds) {
	return ohms <= 0 ? 0 : aStep(volts, farads > 0 ? seconds : 0);
}
static int32_t envelopeRate(double ohms, double farads) {  // (whose capacitor's pin needs no resistor to follow at once)
	return farads <= 0 ? aStep(4.44, 0) : aRate(4.44, ohms, farads, ohms * farads);
}

void sn76477Rates(struct Sn76477Rates* r, const struct Sn76477Parts* p) {
	double const swing = p->amplitude > 0 ? 3.818 * p->feedback / p->amplitude + 0.03 : 0;
	double duty = p->vcoVolts > 0 && p->pitchVolts != 5.0 ? 0.5 * p->pitchVolts / p->vcoVolts : 0.5;
	duty = duty < 0.18 ? 0.18 : duty > 0.95 ? 0.95 : duty;
	double const slf = p->slf * p->slfCap, vco = p->vco * p->vcoCap, filter = p->filter * p->filterCap, oneShot = p->oneShot * p->oneShotCap, lean = 2 * (1 - duty);
	*r = (struct Sn76477Rates) {
		.oneShotUp = aRate(2.5, p->oneShot, p->oneShotCap, 0.8024 * oneShot + 0.002079),
		.oneShotDown = aStep(2.5, p->oneShotCap > 0 ? 854.7 * p->oneShotCap + 0.00001795 : 0),
		.slfUp = slf > 0 ? aStep(2.04, 0.5885 * slf + 0.0013) : 0, .slfDown = slf > 0 ? aStep(2.04, 0.5413 * slf + 0.001343) : 0,
		.vcoUp = vco > 0 ? aStep(0.64 * 2 * 2.39 / lean, vco) : 0, .vcoDown = vco > 0 ? aStep(0.64 * 2 * 2.39 * lean, vco) : 0,
		.vcoTop = VOLTS(p->vcoVolts + 0.35),
		.filterUp = aRate(5.0, p->filter, p->filterCap, 0.1571 * filter + 0.0000143), .filterDown = aRate(5.0, p->filter, p->filterCap, 0.1331 * filter + 0.00001734),
		.attack = envelopeRate(p->attack, p->envelopeCap), .decay = envelopeRate(p->decay, p->envelopeCap),
		.swing = VOLTS(swing < 7 ? swing : 7),
		.noise = p->noise >= 10000 && p->noise <= 3300000 ? (uint32_t) (339100000 * pow(p->noise, -0.8849)) : 0,
	};
}

void sn76477Power(struct Sn76477* s) {
	memset(s, 0, sizeof(*s));
	s->slf = s->vco = slfBottom;
}

void sn76477Off(struct Sn76477* s, bool off) {
	if (s->off && !off) {
		s->envelope = 0, s->oneShotRuns = 1;
	}
	s->off = off;
}

static int32_t rise(int32_t volts, int32_t step, int32_t top) {
	return top - volts > step ? volts + step : top;
}

static int32_t fall(int32_t volts, int32_t step, int32_t bottom) {
	return volts - bottom > step ? volts - step : bottom;
}

static int32_t output(const struct Sn76477* s, const struct Sn76477Rates* r) {
	if (s->off || s->vco > vcoTop || s->mixer == 7) {
		// (with all of its mixer off it stays below the center, which is the same silence)
		return 0;
	}
	bool const vco = s->vcoFalls, slf = s->slfFalls, noise = s->loud;
	bool const all[7] = { vco, slf, noise, vco && noise, slf && noise, vco && slf && noise, vco && slf };
	const uint8_t* const how = all[s->mixer] ? up : down;
	int64_t const tenths = (int64_t) s->envelope * 10;
	unsigned const n = (unsigned) (tenths >> 28);
	int64_t const loud = ((int64_t) how[n] << 28) + (tenths & (VOLT - 1)) * (how[n + 1] - how[n]);  // between the measured points along a line
	int64_t volts = (loud >> 14) * (r->swing >> 14) / 100;
	int64_t const most = all[s->mixer] ? VOLTS(highest - center) : VOLTS(center - lowest);
	volts = volts < most ? volts : most;
	return (int32_t) (volts * 32768 / VOLTS(center - lowest)) * (all[s->mixer] ? 1 : -1);
}

static void step(struct Sn76477* s, const struct Sn76477Rates* r) {
	s->oneShot = s->oneShotRuns ? rise(s->oneShot, r->oneShotUp, oneShotTop) : fall(s->oneShot, r->oneShotDown, 0);
	s->oneShotRuns = s->oneShotRuns && s->oneShot < oneShotTop;
	s->slf = s->slfFalls ? fall(s->slf, r->slfDown, slfBottom) : rise(s->slf, r->slfUp, slfTop);
	s->slfFalls = s->slf >= slfTop ? 1 : s->slf <= slfBottom ? 0 : s->slfFalls;
	int32_t const top = s->vcoBySlf ? s->slf + above : r->vcoTop;
	s->vco = s->vcoFalls ? fall(s->vco, r->vcoDown, slfBottom) : s->vco < top ? rise(s->vco, r->vcoUp, top) : top;
	if (s->vco >= top) {
		s->other ^= !s->vcoFalls;
		s->vcoFalls = 1;
	} else if (s->vco <= slfBottom) {
		s->vcoFalls = 0;
	}
	s->noiseLeft -= (int32_t) r->noise;
	while (s->noiseLeft < 0) {
		unsigned const bit = !(s->noise & 0x1000001F) ? 1 : (s->noise >> 28 ^ s->noise) & 1;
		s->noise = s->noise >> 1 | (uint32_t) bit << 30, s->noisy = (uint8_t) bit;
		s->noiseLeft += SN76477_HERTZ;
	}
	s->filter = s->noisy ? rise(s->filter, r->filterUp, filterTop) : fall(s->filter, r->filterDown, 0);
	s->loud = s->filter >= filterHigh ? 0 : s->filter <= filterLow ? 1 : s->loud;
	bool const attack = s->shape == 0 ? s->vcoFalls : s->shape == 1 ? s->oneShotRuns : s->shape == 2 ? true : s->vcoFalls && s->other;
	s->envelope = attack ? rise(s->envelope, r->attack, envelopeTop) : fall(s->envelope, r->decay, 0);
}

void sn76477To(struct Sn76477* s, const struct Sn76477Rates* r, int64_t until, struct ArcStream* to) {
	for (; s->at < until; s->at++) {
		step(s, r);
		s->sum += output(s, r);
		if (++s->have == SN76477_STEPS) {
			int32_t const level = s->sum / SN76477_STEPS;
			arcStreamAdd(to, level, level);
			s->sum = 0, s->have = 0;
		}
	}
}

void sn76477Frame(struct Sn76477* s, int64_t steps) {
	s->at -= steps;
}

static int32_t within(int32_t volts, int32_t bottom, int32_t top) {
	return volts < bottom ? bottom : volts > top ? top : volts;
}

void sn76477Loaded(struct Sn76477* s) {
	s->oneShot = within(s->oneShot, 0, oneShotTop), s->slf = within(s->slf, slfBottom, slfTop), s->vco = within(s->vco, slfBottom, VOLTS(7.0));
	s->filter = within(s->filter, 0, filterTop), s->envelope = within(s->envelope, 0, envelopeTop);
	s->noiseLeft = s->noiseLeft < 0 || s->noiseLeft >= SN76477_HERTZ ? 0 : s->noiseLeft;
	s->off &= 1, s->vcoBySlf &= 1, s->mixer &= 7, s->shape &= 3, s->have %= SN76477_STEPS;
	s->oneShotRuns &= 1, s->slfFalls &= 1, s->vcoFalls &= 1, s->other &= 1, s->noisy &= 1, s->loud &= 1;
}
