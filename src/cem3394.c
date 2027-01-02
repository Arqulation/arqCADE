/* Copyright (c) Aaron Giles, m1macrophage, Olivier Galibert, Dirk Best
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's devices/sound/cem3394.cpp, va_vco.cpp, va_vcf.cpp and mm5837.h (BSD-3-Clause). */

// The oscillator's corners are rounded over the samples beside them (polyBLEP and polyBLAMP), and the filter is the ladder of four stages of
// V. Zavalishin's "The Art of VA Filter Design" (chapters 5.3, 5.4 and 6.6).

#include "cem3394.h"

#include <math.h>
#include <string.h>

#define HIGHEST 16000.0f             // above it the filter's frequency isn't corrected for the samples' rate
#define PI 3.14159265f
enum { NOISE_BITS = 17, MOST_STEP = 2 };

enum { AT_ONCE = 4 };
typedef float V __attribute__((vector_size(16)));
typedef int32_t M __attribute__((vector_size(16)));

static struct {                      // what the voltages come to
	float step[CEM3394_VOICES], width[CEM3394_VOICES], moves[CEM3394_VOICES], cutoff[CEM3394_VOICES], round[CEM3394_VOICES], volume[CEM3394_VOICES];
	float triangle[CEM3394_VOICES], saw[CEM3394_VOICES], pulse[CEM3394_VOICES], noise[CEM3394_VOICES];
	double pitch[CEM3394_VOICES], middle[CEM3394_VOICES];
	struct Cem3394Parts parts;
	float keep, noiseKeep;           // of the two kinds of capacitor, for a sample
	float half, bound, slope;        // of the filter: pi over the rate, the highest corrected angle, and how the frequency goes on above it
	uint32_t noiseStep;
} now;

static V all(float x) {
	return (V) { x, x, x, x };
}

static V load(const float* from) {
	V v;
	memcpy(&v, from, sizeof(v));
	return v;
}

static void store(float* to, V v) {
	memcpy(to, &v, sizeof(v));
}

static V pick(M which, V a, V b) {
	return (V) ((which & (M) a) | (~which & (M) b));
}

static V size(V x) {
	return (V) ((M) x & 0x7FFFFFFF);
}

static V least(V a, V b) {
	return pick(a < b, a, b);
}

static V inTurn(V x) {               // back into 0 to 1, from below 2
	return x - (V) ((x >= 1.0f) & (M) all(1.0f));
}

static V step(V phase, V by) {       // what a step from -0.5 to 0.5 at phase 0 takes off around it
	V const after = phase / by, before = (phase - 1.0f) / by;
	return (V) (((phase < by) & (M) (after - 0.5f * after * after - 0.5f)) | ((phase > 1.0f - by) & (M) (before + 0.5f * before * before + 0.5f)));
}

static V corner(V phase, V by) {     // and a turn there
	V const near = least(phase, 1.0f - phase) / by, u = 2.0f - near, v = 1.0f - near;
	V const u2 = u * u, v2 = v * v;
	return (V) ((near < 1.0f) & (M) ((4.0f * v * v2 * v2 - u * u2 * u2) * by * (1.0f / 15.0f)));
}

static V bent(V x) {                 // the hyperbolic tangent
	x = pick(x > 4.9f, all(4.9f), pick(x < -4.9f, all(-4.9f), x));
	V const s = x * x;
	return x * (135135.0f + s * (17325.0f + s * (378.0f + s))) / (135135.0f + s * (62370.0f + s * (3150.0f + s * 28.0f)));
}

static double volume(double volts) { // 0 is silence, 4 is all
	double const less = volts >= 4 ? 0 : volts <= 0 ? 90 : volts >= 2.5 ? (4 - volts) / 1.5 * 20 : 20 * pow(2, 2.5 - volts);
	return pow(0.891251, less > 90 ? 90 : less);
}

static void weigh(const struct Cem3394s* c, unsigned i) {
	double const pulse = 0.25, saw = pulse * 1.27, triangle = saw * 1.27;
	double const waves = c->volts[CEM3394_WAVES][i], balance = c->volts[CEM3394_BALANCE][i];
	double const own = volume(balance >= 0 ? 3.55 - balance : 3.55 - 0.45 * balance * 0.25);
	double const other = volume(balance >= 0 ? 3.55 + 0.45 * balance * 0.25 : 3.55 + balance);
	now.pulse[i] = (float) (pulse * own);
	now.triangle[i] = waves >= -0.5 && waves < 1.9 ? (float) (triangle * own) : 0;
	now.saw[i] = waves >= 0.35 ? (float) (saw * own) : 0;
	now.noise[i] = (float) (pulse * other);
}

static void work(const struct Cem3394s* c, unsigned i, enum Cem3394Pin pin) {
	double const v = c->volts[pin][i];
	switch (pin) {
	case CEM3394_PITCH:
		now.pitch[i] = now.parts.pitch * pow(2, -v / 0.75);
		now.step[i] = (float) fmin(now.pitch[i] / now.parts.rate, 1.0 / MOST_STEP);
		break;
	case CEM3394_VOLUME: now.volume[i] = (float) volume(v); break;
	case CEM3394_RESONANCE: now.round[i] = v < 0 ? 0 : (float) (4 * v / 2.5); break;
	case CEM3394_CUTOFF:
		now.middle[i] = now.parts.cutoff * pow(2, -v / 0.375);
		now.cutoff[i] = (float) now.middle[i];
		break;
	case CEM3394_MODULATION: now.moves[i] = (float) (v < 0.01 ? 0 : v > 3.5 ? 0.99 : 0.99 * (v - 0.01) / (3.5 - 0.01)); break;
	case CEM3394_WIDTH: now.width[i] = (float) (v < 0 ? 0 : v > 2 ? 1 : 0.5 * v); break;
	default: weigh(c, i); break;
	}
}

void cem3394Set(struct Cem3394s* c, unsigned voice, enum Cem3394Pin pin, double volts) {
	if (c->volts[pin][voice] != volts) {
		c->volts[pin][voice] = volts;
		work(c, voice, pin);
	}
}

double cem3394Pitch(unsigned voice) {
	return now.pitch[voice];
}

double cem3394Cutoff(unsigned voice) {
	return now.middle[voice];
}

double cem3394Resonance(unsigned voice) {
	return now.round[voice];
}

double cem3394Volume(unsigned voice) {
	return now.volume[voice];
}

static float noise(struct Cem3394s* c) {
	uint32_t const at = c->noiseAt + now.noiseStep;
	if (at < c->noiseAt) {
		uint32_t const was = c->noise;
		c->noise = (was << 1 | ((was >> 13 ^ was >> 16 ^ !was) & 1)) & ((1u << NOISE_BITS) - 1);
	}
	c->noiseAt = at;
	float const level = (float) (c->noise >> (NOISE_BITS - 1));
	c->noiseMean += (level - c->noiseMean) * now.noiseKeep;
	return level - c->noiseMean;
}

static float four(struct Cem3394s* c, unsigned first, float hiss, float little) {
	V const phase = load(c->phase + first), by = load(now.step + first), width = load(now.width + first);
	V const ramp = 2.0f * phase - 1.0f;
	V const triangle = 1.0f - 2.0f * size(ramp) - corner(phase, by) + corner(inTurn(phase + 0.5f), by);
	V const saw = ramp - 2.0f * step(phase, by);
	V const up = inTurn(phase + 0.5f * width), down = inTurn(phase + 1.0f - 0.5f * width);
	V const pulse = pick(up < width, all(1.0f), all(-1.0f)) - (2.0f * width - 1.0f) + 2.0f * (step(up, by) - step(down, by));
	store(c->phase + first, inTurn(phase + by));

	V const in = triangle * load(now.triangle + first) + saw * load(now.saw + first) + pulse * load(now.pulse + first) + hiss * load(now.noise + first) + little;

	// The filter
	V const round = load(now.round + first);
	V const angle = load(now.cutoff + first) * (1.0f + load(now.moves + first) * triangle) * now.half, a2 = angle * angle;
	V const g = pick(angle < now.bound, angle * (15.0f - a2) / (15.0f - 6.0f * a2), angle * now.slope);
	V const rest = 1.0f / (1.0f + g), part = g * rest, part2 = part * part;
	V stage[4];
	for (unsigned i = 0; i < 4; i++) {
		stage[i] = load(c->stage[i] + first);
	}
	V const back = (((stage[0] * part + stage[1]) * part + stage[2]) * part + stage[3]) * rest;
	V u = bent((in * (1.0f + 0.2f * round) - round * back) / (1.0f + round * part2 * part2));
	for (unsigned i = 0; i < 4; i++) {
		V const v = (u - stage[i]) * part;
		u = v + stage[i];
		store(c->stage[i] + first, v + u);
	}
	V const mean = load(c->mean + first) + (u - load(c->mean + first)) * now.keep;
	store(c->mean + first, mean);
	V const out = (u - mean) * load(now.volume + first);
	return out[0] + out[1] + out[2] + out[3];
}

float cem3394Next(struct Cem3394s* c) {
	c->tiny = c->tiny * 1664525u + 1013904223u;
	float const hiss = noise(c), little = (float) (int32_t) c->tiny * (0.000001f / 2147483648.0f);
	float sum = 0;
	for (unsigned i = 0; i < CEM3394_VOICES; i += AT_ONCE) {
		sum += four(c, i, hiss, little);
	}
	return sum;
}

static void parts(const struct Cem3394Parts* p) {
	now.parts = *p;
	now.keep = (float) (1 - exp(-1 / (p->couple * p->rate)));
	now.noiseKeep = (float) (1 - exp(-1 / (p->noiseCouple * p->rate)));
	now.half = (float) (PI / p->rate);
	now.bound = HIGHEST * now.half;
	now.slope = tanf(now.bound) / now.bound;
	now.noiseStep = (uint32_t) (p->noiseRate / p->rate * 4294967296.0);
}

static float within(float x, float most, float otherwise) {
	return x >= -most && x <= most ? x : otherwise;
}

void cem3394Loaded(struct Cem3394s* c, const struct Cem3394Parts* p) {
	parts(p);
	for (unsigned i = 0; i < CEM3394_VOICES; i++) {
		c->phase[i] = c->phase[i] >= 0 && c->phase[i] < 1 ? c->phase[i] : 0;
		c->mean[i] = within(c->mean[i], 16, 0);
		for (unsigned s = 0; s < 4; s++) {
			c->stage[s][i] = within(c->stage[s][i], 16, 0);
		}
		for (unsigned pin = 0; pin < CEM3394_PINS; pin++) {
			double* const v = &c->volts[pin][i];
			*v = *v >= -4 && *v <= 4 ? *v : 0;
			work(c, i, pin);
		}
	}
	c->noiseMean = within(c->noiseMean, 1, 0);
}

void cem3394Power(struct Cem3394s* c, const struct Cem3394Parts* p) {
	memset(c, 0, sizeof(*c));
	c->noise = (1u << NOISE_BITS) - 1;
	cem3394Loaded(c, p);
}
