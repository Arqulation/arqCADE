/* Copyright (c) Couriersud
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * How loud each level is: after MAME's sound/ay8910.cpp (BSD-3-Clause). */

#include "psg.h"

#include <math.h>
#include <string.h>

static const struct PsgWiring* wiring;
static uint8_t pins(unsigned port) {
	return wiring->in ? wiring->in(port) : 0xFF;
}

#define AY8910_NAME(x) psgAy##x
#define AY8910_PORT_IN(s, n) pins(n)
#include "ay8910.inc"

enum { DC = 14, LOAD = 1000 };  // (the resistor that its outputs go through to ground, in ohms, on most boards)
enum { ENVELOPE = 16 };

// Each output is a resistor to the supply that a level makes smaller, and what is there anyway: one to the supply and one to ground. In
// ohms, as measured.
static const struct Kind {
	uint32_t up, down;
	uint32_t level[32];
} kinds[2] = {
	{ 800000, 8000000, { 15950, 15350, 15090, 14760, 14275, 13620, 12890, 11370, 10600, 8590, 7190, 5985, 4820, 3945, 3017, 2345 } },
	{ 630, 801, { 103350, 73770, 52657, 37586, 32125, 27458, 24269, 21451, 18447, 15864, 14009, 12371, 10506, 8922, 7787, 6796,
		5689, 4763, 4095, 3521, 2909, 2403, 2043, 1737, 1397, 1123, 925, 762, 578, 438, 332, 251 } },
};
static int64_t pull[2][32];    // how much each level pulls, in nanosiemens
static struct Curve {          // and how loud it is by itself, with a resistor to ground of so many ohms
	uint32_t ohms;
	int32_t level[2][32];
} usual, other;

static int64_t nano(uint32_t ohms) {
	return (1000000000 + ohms / 2) / ohms;
}

// Where the wire of `outputs` of them is between ground (0) and the supply (2^30), when their levels pull as much as this together
static int64_t wire(unsigned kind, unsigned outputs, int64_t levels, uint32_t ohms) {
	int64_t const up = nano(kinds[kind].up) * outputs + levels;
	return (up << 30) / (up + nano(kinds[kind].down) * outputs + nano(ohms));
}

void psgLevelsAt(int32_t levels[32], bool yamaha, uint32_t ohms) {
	for (unsigned i = 0; i < 32; i++) {
		levels[i] = kinds[yamaha].level[i] ? (int32_t) (wire(yamaha, 1, nano(kinds[yamaha].level[i]), ohms) >> 15) : 0;
	}
}

void psgCurveAt(int32_t levels[32], uint32_t ohms) {
	// In millionths of an ampere for each volt squared, at each level; and by how much the gate is above the threshold
	static double const gains[16] = { 0.00076, 0.80536, 1.13106, 1.65952, 2.42261, 3.60536, 5.34893, 8.96871, 10.97202, 19.32370, 29.01935, 38.82026,
		55.50539, 78.44395, 109.49257, 153.72985 };
	double const gate = 4.9 - 1.465385778, supply = 5;
	for (unsigned i = 0; i < 32; i++) {
		double const half = i < 16 ? 1 / (2 * gains[i] * 1e-6 * ohms) + gate : 0;
		levels[i] = i < 16 ? (int32_t) ((half - sqrt(half * half - gate * gate)) / supply * 32768 + 0.5) : 0;
	}
}

static void curveSet(struct Curve* c, uint32_t ohms) {
	c->ohms = ohms;
	for (unsigned k = 0; k < 2; k++) {
		unsigned const count = k ? 32 : 16;
		int64_t const least = wire(k, 1, pull[k][0], ohms), most = wire(k, 1, pull[k][count - 1], ohms);
		for (unsigned i = 0; i < count; i++) {
			c->level[k][i] = (int32_t) ((wire(k, 1, pull[k][i], ohms) - least) * 32768 / (most - least));
		}
	}
}

void psgPower(struct Psg* p) {
	memset(p, 0, sizeof(*p));
	psgAyPower(&p->chip);
	for (unsigned k = 0; k < 2; k++) {
		unsigned const count = k ? 32 : 16;
		for (unsigned i = 0; i < count; i++) {
			pull[k][i] = nano(kinds[k].level[i]);
		}
	}
	curveSet(&usual, LOAD);
}

// Each output by itself; or the wire that they are tied to, as the first of them
static void loudness(const struct Psg* p, const struct PsgWiring* w, const struct Curve* curve, const uint8_t level[3], int32_t now[3]) {
	unsigned const k = w->yamaha;
	int64_t pulls = 0;
	for (unsigned i = 0; i < 3; i++) {
		unsigned at = level[i];
		if (w->yamaha) {
			// (Of its 32 levels a channel's own 16 are the odd ones; the envelope is at both: each step here is two there.)
			bool const follows = p->chip.regs[8 + i] & ENVELOPE, rising = p->chip.envelopeAttack != 0;
			at = at * 2 + (!follows || (at && (p->chip.envelopeHolding || p->chip.envelopeHalf == rising)));
		}
		pulls += pull[k][at], now[i] = w->levels ? w->levels[at] : curve->level[k][at];
	}
	if (w->tied) {
		now[0] = (int32_t) ((wire(k, 3, pulls, curve->ohms) - wire(k, 3, 3 * pull[k][0], curve->ohms)) >> 15), now[1] = now[2] = 0;
	}
}

void psgToThrough(struct Psg* p, const struct PsgWiring* w, int64_t step, struct ArcStream* s, PsgThrough* through, void* of) {
	int64_t left = (step - p->at) / w->steps * w->steps;
	if (left <= 0) {
		return;
	}
	p->at += left;
	struct Curve* const curve = !w->ohms || w->ohms == LOAD ? &usual : &other;
	if (curve == &other && other.ohms != w->ohms) {
		curveSet(&other, w->ohms);
	}
	int64_t sums[3] = { 0 };
	unsigned have = 0;
	const uint8_t* const r = p->chip.regs;
	bool const halves = w->yamaha && ((r[8] | r[9] | r[10]) & ENVELOPE);
	while (left) {
		uint8_t level[3];
		unsigned most = left < 4096 ? (unsigned) left : 4096;
		if (halves && !p->chip.envelopeHolding) {  // (a YM2149's envelope moves in the middle of one of the part's steps too)
			unsigned const until = psgAyUntilWrap(p->chip.envelopeCount, (unsigned) (r[11] | r[12] << 8)) - 1;
			most = most < until ? most : until;
		}
		psgAyLevels(&p->chip, level);
		unsigned n = most ? psgAySkip(&p->chip, most, 7) : 0;
		if (!n) {
			psgAyStep(&p->chip, level);
			n = 1;
		}
		left -= n;
		int32_t now[3];
		loudness(p, w, curve, level, now);
		while (n) {
			unsigned const part = n < w->steps - have ? n : w->steps - have;
			for (unsigned c = 0; c < 3; c++) {
				sums[c] += (int64_t) now[c] * part;
			}
			have += part, n -= part;
			if (have == w->steps) {
				int32_t const out[3] = { (int32_t) (sums[0] / w->steps), (int32_t) (sums[1] / w->steps), (int32_t) (sums[2] / w->steps) };
				int32_t const all = through ? through(of, out) : (int32_t) ((sums[0] + sums[1] + sums[2]) / w->steps);
				if (s) {
					int32_t const sound = all - (int32_t) (p->rest >> DC);
					p->rest += sound;
					arcStreamAdd(s, sound, sound);
				}
				sums[0] = sums[1] = sums[2] = 0, have = 0;
			}
		}
	}
}

void psgTo(struct Psg* p, const struct PsgWiring* w, int64_t step, struct ArcStream* s) {
	psgToThrough(p, w, step, s, NULL, NULL);
}

void psgLevels(struct Psg* p, unsigned whole, int64_t step, void (*take)(const uint8_t level[3], unsigned steps)) {
	int64_t left = (step - p->at) / whole * whole;
	if (left <= 0) {
		return;
	}
	p->at += left;
	while (left) {
		uint8_t level[3];
		psgAyLevels(&p->chip, level);
		unsigned n = psgAySkip(&p->chip, left < 4096 ? (unsigned) left : 4096, 7);
		if (!n) {
			psgAyStep(&p->chip, level);
			n = 1;
		}
		take(level, n);
		left -= n;
	}
}

void psgAddress(struct Psg* p, uint8_t data) {
	p->chip.address = data;
}

void psgWrite(struct Psg* p, const struct PsgWiring* w, uint8_t data) {
	if (p->chip.address > 15) {  // (it isn't meant)
		return;
	}
	psgAyStore(&p->chip, p->chip.address, data);
	if (w->out && p->chip.address >= 14) {
		w->out(p->chip.address & 1, data);
	}
}

uint8_t psgRead(struct Psg* p, const struct PsgWiring* w) {
	wiring = w;
	unsigned const at = p->chip.address;
	return at > 15 ? 0xFF : at < 14 ? psgAyLoad(&p->chip, (int) at)
		: p->chip.regs[7] >> (at - 8) & 1 ? p->chip.regs[at] & pins(at & 1) : pins(at & 1);  // (it can only pull a pin low)
}

void psgFrame(struct Psg* p, int64_t steps) {
	p->at -= steps;
}

void psgLoaded(struct Psg* p) {
	psgAyLoaded(&p->chip);
	p->chip.toneOut &= 7;
	p->at = p->at < -4096 || p->at > 4096 ? 0 : p->at;
}
