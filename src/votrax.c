/* Copyright (c) Olivier Galibert
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's sound/votrax.cpp (BSD-3-Clause), which explains how the circuit was read off the die and how its filters follow from it. */

#include "votrax.h"

#include <math.h>
#include <string.h>

#include "discrete/node.h"

#define PI 3.14159265358979323846

enum { PAUSE = 0x03, OTHER_PAUSE = 0x3E, SILENCE = 0x3F, GIVEN = 72, CLOSURE = 7 << 2 };
enum Trait { BREATH, HISS, VOICE, FIRST, SECOND, WIDTH, THIRD };  // how loud, then how much of the noise goes through the second filter; the resonances
enum Point { V1, V2, V3, N1, N2, N3, N4, M1, M2, M3, M4, M5, M6 };  // on the voice's way, the noise's, and that of both

struct Filter { double in[3], out[2]; };  // of the last three inputs and two outputs
static struct { struct Filter first, second, noise, third, fourth, last, shape; } filters;  // follow from the traits in use
static const uint8_t* phonemes;

// --- The filters ---

static double caps(unsigned bits, const double* each, unsigned count) {  // capacitors that the bits switch in
	double sum = 0;
	for (unsigned i = 0; i < count; i++) {
		sum += bits >> i & 1 ? each[i] : 0;
	}
	return sum;
}

static struct Filter scaled(double a0, double a1, double a2, double b0, double b1, double b2) {
	return (struct Filter) { { a0 / b0, a1 / b0, a2 / b0 }, { b1 / b0, b2 / b0 } };
}

// Most of them have this circuit. Resistances are 1 / (capacitance x clock), so in clocks (of which a sample is half of one) the clock itself drops out,
// as do the units of the capacitors: areas on the die.
static struct Filter resonance(double in, double inSwitched, double over, double overSwitched, double between, double second) {
	double const k0 = in / inSwitched, k1 = second * over / (inSwitched * between), k2 = second * overSwitched / (inSwitched * between);
	double const peak = sqrt(fabs(k0 * k1 - k2)) / (2 * PI * k2), warp = 2 * PI * peak / arcTan(PI * peak / 2);  // right at its peak
	double const m0 = warp * k0, m1 = warp * k1, m2 = warp * warp * k2;
	return scaled(1 + m0, 2, 1 - m0, 1 + m1 + m2, 2 - 2 * m2, 1 - m1 + m2);  // (MAME has both sides times 1 + 1/z)
}

static struct Filter noiseShape(double clock) {          // the one whose levels do depend on the clock
	double const c1 = 15500, c2 = 14854, c2Switched = 8450, c3 = 9523, c4 = 14083;
	double const k0 = c2 * c3 * c2Switched / c4, k1 = c2 * (clock * c2Switched), k2 = c1 * c2 * c3 / (clock * c4);
	double const warp = 4 * clock, m0 = warp * k0, m1 = warp * k1, m2 = warp * warp * k2;  // (its peak is so low that nothing is bent there)
	return scaled(m0, 0, -m0, 1 + m1 + m2, 2 - 2 * m2, 1 - m1 + m2);
}

static struct Filter noiseSecond(double switched, double over, double overSwitched, double between) {  // the second one from its noise input
	double const k1 = switched * between / over - over, m = 4 * overSwitched;
	return scaled(over + m, over - m, 0, k1 + m, k1 - m, 0);
}

static void firstSet(const uint8_t* used) {
	static const double each[] = { 2546, 4973, 9861, 19724 };
	filters.first = resonance(11247, 11797, 949, 52067, 2280 + caps(used[FIRST], each, 4), 166272);
}

static void secondSet(const uint8_t* used) {
	static const double widths[] = { 1390, 2965, 5875, 11297 }, each[] = { 833, 1663, 3164, 6327, 12654 };
	double const over = 829 + caps(used[WIDTH], widths, 4), between = 2352 + caps(used[SECOND], each, 5);
	filters.second = resonance(24840, 29154, over, 38180, between, 34270);
	filters.noise = noiseSecond(29154, over, 38180, between);
}

static void thirdSet(const uint8_t* used) {
	static const double each[] = { 2226, 4485, 9056, 18111 };
	filters.third = resonance(0, 17594, 868, 18828, 8480 + caps(used[THIRD], each, 4), 50019);
}

static void allSet(const struct Votrax* v) {
	firstSet(v->used);
	secondSet(v->used);
	thirdSet(v->used);
	filters.fourth = resonance(0, 28810, 1165, 21457, 8558, 7289);
	double const peak = 1122.0 * (4000.0 / 150.0) / (2 * PI * 23131), m = 1 / arcTan(PI * peak / 2);  // (recordings say 4 kHz, the die 150 Hz)
	filters.last = scaled(1, 0, 0, 1 + m, 1 - m, 0);
	filters.shape = noiseShape(v->hertz / 36.0);
}

static void use(struct Votrax* v) {                      // what it has glided to, for the filters
	uint8_t const first = v->now[FIRST] >> 4, second = v->now[SECOND] >> 3, width = v->now[WIDTH] >> 4, third = v->now[THIRD] >> 4;
	bool const isFirst = v->used[FIRST] != first, isSecond = v->used[SECOND] != second || v->used[WIDTH] != width, isThird = v->used[THIRD] != third;
	v->used[BREATH] = v->now[BREATH] >> 4, v->used[HISS] = v->now[HISS] >> 4, v->used[VOICE] = v->now[VOICE] >> 4;
	v->used[FIRST] = first, v->used[SECOND] = second, v->used[WIDTH] = width, v->used[THIRD] = third;
	if (isFirst) {
		firstSet(v->used);
	}
	if (isSecond) {
		secondSet(v->used);
	}
	if (isThird) {
		thirdSet(v->used);
	}
}

static double pass(const struct Filter* f, const double* in, const double* out) {
	return in[0] * f->in[0] + in[1] * f->in[1] + in[2] * f->in[2] - out[0] * f->out[0] - out[1] * f->out[1];
}

static double put(struct Votrax* v, enum Point where, double level) {
	double const most = 1e9;                             // (nothing real comes near this)
	double* const p = v->past[where];
	p[2] = p[1], p[1] = p[0];
	return p[0] = level > most ? most : level < -most ? -most : level;
}

static double sample(struct Votrax* v) {
	static const double pulse[9] = { 0, -4 / 7.0, 1, 6 / 7.0, 5 / 7.0, 4 / 7.0, 3 / 7.0, 2 / 7.0, 1 / 7.0 };
	put(v, V1, v->wave < 9 << 3 ? pulse[v->wave >> 3] * v->used[VOICE] / 15.0 : 0);
	put(v, V2, pass(&filters.first, v->past[V1], v->past[V2]));
	double const voice = put(v, V3, pass(&filters.second, v->past[V2], v->past[V3]));
	put(v, N1, (v->wave & 0x40 && v->hiss ? 1e4 : -1e4) * v->used[BREATH] / 15.0);
	double const noise = put(v, N2, pass(&filters.shape, v->past[N1], v->past[N2]));
	put(v, N3, noise * v->used[HISS] / 15.0);
	put(v, M1, voice + put(v, N4, pass(&filters.noise, v->past[N3], v->past[N4])));
	put(v, M2, pass(&filters.third, v->past[M1], v->past[M2]));
	put(v, M3, v->past[M2][0] + noise * (5 + (15 ^ v->used[HISS])) / 20.0);
	put(v, M4, pass(&filters.fourth, v->past[M3], v->past[M4]));
	put(v, M5, v->past[M4][0] * (7 ^ v->closure >> 2) / 7.0);
	return put(v, M6, pass(&filters.last, v->past[M5], v->past[M6])) * 0.35;
}

// --- The rest of it ---

static uint8_t spread(uint64_t line, unsigned first, unsigned step, unsigned count) {  // a number whose highest bit is at `first`
	uint8_t bits = 0;
	for (unsigned i = 0; i < count; i++) {
		bits = (uint8_t) (bits << 1 | (line >> (first + i * step) & 1));
	}
	return bits;
}

static void take(struct Votrax* v) {                     // the phoneme
	v->count = 0, v->sixteenths = 0;
	for (unsigned i = 0; i < VOTRAX_ROM / 8; i++) {
		uint64_t line = 0;
		for (unsigned k = 8; k-- > 0;) {
			line = line << 8 | phonemes[i * 8 + k];
		}
		if ((line >> 56 & 0x3F) == v->phone) {
			static const uint8_t places[7] = { [FIRST] = 0, [VOICE] = 1, [SECOND] = 2, [HISS] = 3, [WIDTH] = 4, [THIRD] = 5, [BREATH] = 6 };
			for (unsigned k = 0; k < 7; k++) {
				v->target[k] = spread(line, places[k], 7, 4);
			}
			v->closeAt = (uint8_t) ((line >> 34 & 1) << 3 | (line >> 32 & 1) << 2 | (line >> 30 & 1) << 1 | (line >> 28 & 1));
			v->voiceAt = (uint8_t) ((line >> 35 & 1) << 3 | (line >> 33 & 1) << 2 | (line >> 31 & 1) << 1 | (line >> 29 & 1));
			v->closes = line >> 36 & 1;
			v->length = spread(~line, 37, 1, 7);
			v->isPause = v->phone == PAUSE || v->phone == OTHER_PAUSE;
			v->isClosed = v->closeAt ? v->isClosed : v->closes;
			return;
		}
	}
}

static void glide(struct Votrax* v, enum Trait which) {  // an eighth of the way
	v->now[which] = (uint8_t) (v->now[which] - (v->now[which] >> 3) + (v->target[which] << 1));
}

static void tick(struct Votrax* v) {                     // every second sample
	if (v->sixteenths != 16 && ++v->count == (v->length << 2 | 1)) {
		v->count = 0;
		if (++v->sixteenths == v->closeAt) {
			v->isClosed = v->closes;
		}
	}
	v->slow = v->slow == 0x2F ? 0 : v->slow + 1;
	bool const isLoud = v->used[BREATH] || v->used[VOICE];
	if (v->slow == 0x28 && !(v->isPause && isLoud)) {
		// (On the die, two of these signals have changed places)
		glide(v, HISS);
		glide(v, FIRST);
		glide(v, SECOND);
		glide(v, WIDTH);
		glide(v, THIRD);
	}
	if (!(v->slow & 15)) {
		if (v->sixteenths >= v->voiceAt) {
			glide(v, BREATH);
		}
		if (v->sixteenths >= v->closeAt) {
			glide(v, VOICE);
		}
	}
	v->closure = !v->isClosed && isLoud ? 0 : v->closure < CLOSURE ? v->closure + 1 : v->closure;
	v->wave++;
	if (v->wave == (0xE0 ^ v->pitch << 5 ^ v->used[FIRST] << 1) + 2) {
		v->wave = 0;
	}
	if ((v->wave & 0xF9) == 8) {
		use(v);
	}
	v->noise = (uint16_t) ((v->noise << 1 & 0x7FFE) | (v->hiss && v->noise != 0x7FFF));
	v->hiss = !((v->noise >> 14 ^ v->noise >> 13) & 1);
}

static void step(struct Votrax* v, uint64_t base) {      // what waited happens
	if (v->isGiven) {
		take(v);
		v->isGiven = 0;
		v->left = (int64_t) ((16 * (v->length * 4u + 1) * 4 * 9 + 2) * base);
	} else {
		v->asks = 1, v->left = 0;
	}
}

void votraxTo(struct Votrax* v, uint64_t ticks, uint64_t base, struct ArcStream* out) {
	uint64_t const whole = base * VOTRAX_CLOCKS;
	for (uint64_t go = ticks * v->hertz; go;) {
		uint64_t const part = v->left && (uint64_t) v->left < go ? (uint64_t) v->left : go;
		go -= part;
		for (v->rest += part; v->rest >= whole; v->rest -= whole) {
			if (++v->samples & 1) {
				tick(v);
			}
			double const level = sample(v) * 32768;
			int32_t const dot = level > 131071 ? 131071 : level < -131071 ? -131071 : (int32_t) level;
			arcStreamAdd(out, dot, dot);
		}
		if (v->left && !(v->left -= (int64_t) part)) {
			step(v, base);
		}
	}
}

uint64_t votraxNext(const struct Votrax* v, uint64_t base) {
	(void) base;
	return v->left ? ((uint64_t) v->left + v->hertz - 1) / v->hertz : UINT64_MAX;
}

void votraxSay(struct Votrax* v, uint8_t phone, uint64_t base) {
	v->phone = phone & 0x3F, v->asks = 0;
	if (!v->left || !v->isGiven) {
		v->left = (int64_t) (GIVEN * base), v->isGiven = 1;
	}
}

void votraxPitch(struct Votrax* v, uint8_t bits) {
	v->pitch = bits & 3;
}

void votraxClock(struct Votrax* v, uint32_t hertz, uint64_t base) {
	if (hertz != v->hertz) {
		v->left -= (int64_t) ((uint64_t) v->left % base);
		v->hertz = hertz;
		use(v);
		filters.shape = noiseShape(v->hertz / 36.0);
	}
}

void votraxPower(struct Votrax* v, const uint8_t* rom, uint32_t hertz) {
	memset(v, 0, sizeof(*v));
	phonemes = rom;
	v->hertz = hertz, v->phone = SILENCE, v->asks = 1;
	take(v);
	v->isClosed = 1;
	allSet(v);
}

void votraxLoaded(struct Votrax* v, const uint8_t* rom) {
	phonemes = rom;
	for (unsigned i = 0; i < 13; i++) {
		for (unsigned k = 0; k < 3; k++) {
			v->past[i][k] = v->past[i][k] > -1e10 && v->past[i][k] < 1e10 ? v->past[i][k] : 0;  // (and what isn't a number)
		}
	}
	v->hertz = v->hertz < 100000 || v->hertz > 4000000 ? 720000 : v->hertz;
	v->left = v->left < 0 ? 0 : v->left;
	v->slow = v->slow > 0x2F ? 0 : v->slow, v->closure = v->closure > CLOSURE ? CLOSURE : v->closure;
	v->length &= 0x7F, v->count &= 0x3FF, v->sixteenths = v->sixteenths > 16 ? 16 : v->sixteenths;
	v->phone &= 0x3F, v->pitch &= 3, v->hiss &= 1, v->isClosed &= 1, v->closes &= 1, v->noise &= 0x7FFF;
	for (unsigned k = 0; k < 7; k++) {
		v->used[k] &= k == SECOND ? 31 : 15, v->target[k] &= 15;
	}
	allSet(v);
}
