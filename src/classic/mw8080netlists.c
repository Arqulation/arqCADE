/* Copyright (c) Colin Douglas Howell
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * After MAME's midw8080/nl_gunfight.cpp and nl_280zzzap.cpp (CC0-1.0), which have the schematics. */

// Every part has its number on the schematic beside it. MAME gives these to a solver that takes any circuit. Here each is cut where one stage hardly
// loads the one before it: gunfight's stages are small enough for nodal.c, and those of the two races, whose amplifiers add currents (LM3900), come
// down to a few equations each.
//
// Beside MAME its way to follow a capacitor is taken, too, a step at a time by the current at the step's end. It dampens what rings: the race's skid,
// a filter that lets 40 Hz through at 1 kHz, is duller and quieter there than the parts say.

#include "mw8080netlists.h"
#include "../board.h"
#include "../discrete/node.h"

#include <math.h>
#include <string.h>

#define COUNT(list) (sizeof(list) / sizeof(list[0]))
#define K 1e3
#define M 1e6
#define P 1e-12
#define N 1e-9
#define U 1e-6
#define NEVER 1e9                    // ohms, of a switch that is open
#define FULL (32768.0 * 256)         // what one is in the sums

// The diodes that make the noise do so by breaking down now here, now there. How loud is MAME's guess: 2 mV, spread as chance spreads things.
static uint32_t chance(uint32_t* seed) {
	*seed ^= *seed << 13, *seed ^= *seed >> 17, *seed ^= *seed << 5;
	return *seed;
}

static double spread(uint32_t* seed) {  // of mean 0 and deviation 1: twelve even ones added up
	uint32_t sum = 0;
	for (unsigned i = 0; i < 6; i++) {
		uint32_t const r = chance(seed);
		sum += (r & 0xFFFF) + (r >> 16);
	}
	return sum * (1.0 / 65536) - 6;
}

// --- Gunfight ---

static const double transistor[] = { 1.95e-14, 466, 0.993, 2.42, 1.2 };  // A-138, of which only its high gain is known: BC548C
// D304, a 1N5239 the wrong way round: 20 mA at 9.1 V, and from there by the same curve as any junction (0.020 x e^(-9.1 V / 25.85 mV))
static const double zener[] = { 2.61e-155, 1 };

enum { NOTHING, NOISE_SUPPLY, NOISE_SOURCE, NOISE_B, NOISE_OUT, NOISE_K };
static const struct ArcPart noiseParts[] = {  // (the noise stands in the emitter's way: to the base that is the same as beside the diode)
	{ ARC_OHMS, NOISE_SUPPLY, NOISE_OUT, 0, 6.8 * K, NULL },           // R302
	{ ARC_OHMS, NOISE_OUT, NOISE_K, 0, 6.8 * K, NULL },                // R303
	{ ARC_FARADS, NOISE_K, NOTHING, 0, 10 * U, NULL },                 // C307
	{ ARC_DIODE, NOISE_K, NOISE_B, 0, 0, zener },                      // D304
	{ ARC_NPN, NOISE_OUT, NOISE_B, NOISE_SOURCE, 0, transistor },      // Q302
};

// A bang: the noise through two filters and an amplifier, whose supply is a capacitor that a switch fills, up to its volume control. Behind that is what
// the control sees of the next stage.
enum { BANG_SUPPLY = 1, BANG_IN, BANG_1, BANG_2, BANG_B, BANG_STORE, BANG_C, BANG_E, BANG_OUT, BANG_HALF, BANG_MIX, BANG_LAST };
enum { BANG_SWITCH = 0, BANG_COUNT = 20 };
#define BANG(first, second, store, emitter, bypass, out, down, mix) { \
	{ ARC_OHMS, BANG_SUPPLY, BANG_STORE, 0, 15.1, NULL },              /* R130, and the switch's own 0.1 */ \
	{ ARC_FARADS, BANG_IN, BANG_1, 0, 0.1 * U, NULL },                 /* C303 */ \
	{ ARC_OHMS, BANG_1, BANG_2, 0, 20 * K, NULL },                     /* R129 */ \
	{ ARC_FARADS, BANG_2, NOTHING, 0, first, NULL },                   /* C121 */ \
	{ ARC_OHMS, BANG_2, BANG_B, 0, 30 * K, NULL },                     /* R128 */ \
	{ ARC_FARADS, BANG_B, NOTHING, 0, second, NULL },                  /* C120 */ \
	{ ARC_FARADS, BANG_STORE, NOTHING, 0, store, NULL },               /* C122 */ \
	{ ARC_OHMS, BANG_STORE, BANG_B, 0, 330 * K, NULL },                /* R126 */ \
	{ ARC_OHMS, BANG_B, NOTHING, 0, 30 * K, NULL },                    /* R127 */ \
	{ ARC_OHMS, BANG_STORE, BANG_C, 0, 5.1 * K, NULL },                /* R124 */ \
	{ ARC_NPN, BANG_C, BANG_B, BANG_E, 0, transistor },                /* Q106 */ \
	{ ARC_OHMS, BANG_E, NOTHING, 0, emitter, NULL },                   /* R125 */ \
	{ ARC_FARADS, BANG_E, NOTHING, 0, bypass, NULL },                  /* C113, which only the hits have */ \
	{ ARC_FARADS, BANG_C, BANG_OUT, 0, out, NULL },                    /* C119 */ \
	{ ARC_FARADS, BANG_OUT, NOTHING, 0, down, NULL },                  /* C118 */ \
	{ ARC_OHMS, BANG_OUT, BANG_HALF, 0, 25 * K, NULL },                /* R123, a volume control in the middle */ \
	{ ARC_OHMS, BANG_HALF, NOTHING, 0, 25 * K, NULL }, \
	{ ARC_OHMS, BANG_HALF, BANG_MIX, 0, 30 * K, NULL },                /* R122 */ \
	{ ARC_FARADS, BANG_MIX, BANG_LAST, 0, mix, NULL },                 /* C117 */ \
	{ ARC_OHMS, BANG_LAST, NOTHING, 0, 4.8 * K, NULL },                /* (the next stage) */ \
}
static const struct ArcPart bangParts[GUN_SOUNDS][BANG_COUNT] = {
	BANG(0.015 * U, 0.01 * U, 10 * U, 100, 0.1 * P, 0.047 * U, 0.022 * U, 0.047 * U),
	BANG(0.015 * U, 0.015 * U, 10 * U, 100, 0.1 * P, 0.047 * U, 0.022 * U, 0.047 * U),
	BANG(0.033 * U, 0.1 * U, 20 * U, 1 * K, 50 * U, 0.1 * U, 0.033 * U, 0.1 * U),
	BANG(0.033 * U, 0.047 * U, 20 * U, 1 * K, 50 * U, 0.1 * U, 0.033 * U, 0.1 * U),
};

// A side: its shot and its hit together, amplified
enum { SIDE_SUPPLY = 1, SIDE_SHOT, SIDE_HIT, SIDE_1, SIDE_2, SIDE_3, SIDE_4, SIDE_B, SIDE_C, SIDE_E, SIDE_5, SIDE_OUT };
static const struct ArcPart sideParts[] = {
	{ ARC_OHMS, SIDE_SHOT, SIDE_1, 0, 25 * K, NULL },                  // R123
	{ ARC_OHMS, SIDE_1, NOTHING, 0, 25 * K, NULL },
	{ ARC_OHMS, SIDE_1, SIDE_2, 0, 30 * K, NULL },                     // R122
	{ ARC_FARADS, SIDE_2, SIDE_B, 0, 0.047 * U, NULL },                // C117
	{ ARC_OHMS, SIDE_HIT, SIDE_3, 0, 25 * K, NULL },                   // R110
	{ ARC_OHMS, SIDE_3, NOTHING, 0, 25 * K, NULL },
	{ ARC_OHMS, SIDE_3, SIDE_4, 0, 30 * K, NULL },                     // R109
	{ ARC_FARADS, SIDE_4, SIDE_B, 0, 0.1 * U, NULL },                  // C110
	{ ARC_OHMS, SIDE_SUPPLY, SIDE_B, 0, 150 * K, NULL },               // R107
	{ ARC_OHMS, SIDE_B, NOTHING, 0, 30 * K, NULL },                    // R105
	{ ARC_OHMS, SIDE_SUPPLY, SIDE_C, 0, 5.1 * K, NULL },               // R108
	{ ARC_NPN, SIDE_C, SIDE_B, SIDE_E, 0, transistor },                // Q102
	{ ARC_OHMS, SIDE_E, NOTHING, 0, 1 * K, NULL },                     // R106
	{ ARC_FARADS, SIDE_E, NOTHING, 0, 50 * U, NULL },                  // C109
	{ ARC_FARADS, SIDE_C, SIDE_5, 0, 0.047 * U, NULL },                // C108
	{ ARC_OHMS, SIDE_5, SIDE_OUT, 0, 30 * K, NULL },                   // R104
	{ ARC_FARADS, SIDE_OUT, NOTHING, 0, 0.001 * U, NULL },             // C107
	{ ARC_OHMS, SIDE_OUT, NOTHING, 0, 47 * K, NULL },                  // R103, of which half is taken
};
#define GUN_SUPPLY 16.0
#define GUN_NOISE 0.002
#define GONE 0.02                    // V, of a bang's supply that nothing is heard of any more
#define STILL 1e-4                   // V, of a side
static struct { struct ArcNodal noise, bang[GUN_SOUNDS][2], side; double rate; } gun;

bool gunSoundMake(double rate) {
	bool made = arcNodalMake(&gun.noise, noiseParts, COUNT(noiseParts), 2, (const uint8_t[ARC_NODAL_SEEN]) { NOISE_OUT }, rate)
		&& arcNodalMake(&gun.side, sideParts, COUNT(sideParts), 3, (const uint8_t[ARC_NODAL_SEEN]) { SIDE_OUT }, rate);
	for (unsigned i = 0; i < GUN_SOUNDS; i++) {
		struct ArcPart parts[BANG_COUNT];
		memcpy(parts, bangParts[i], sizeof(parts));
		for (unsigned on = 2; on-- > 0;) {
			parts[BANG_SWITCH].value = on ? parts[BANG_SWITCH].value : NEVER;
			made = made && arcNodalMake(&gun.bang[i][on], parts, COUNT(parts), 2, (const uint8_t[ARC_NODAL_SEEN]) { BANG_OUT, BANG_STORE }, rate);
		}
	}
	gun.rate = rate;
	return made;
}

void gunSoundPower(struct GunSound* s) {
	memset(s, 0, sizeof(*s));
	double const noise[] = { GUN_SUPPLY, 0 }, side[] = { GUN_SUPPLY, 0, 0 };
	arcNodalRest(&s->noise, noiseParts, COUNT(noiseParts), 2, gun.rate, noise);
	arcNodalRest(&s->side[0], sideParts, COUNT(sideParts), 3, gun.rate, side);
	s->side[1] = s->side[0];
	double out[ARC_NODAL_SEEN];
	struct ArcNodalState rests = s->noise;
	arcNodalStep(&gun.noise, &rests, noise, out);
	for (unsigned i = 0; i < GUN_SOUNDS; i++) {
		double const in[] = { 0, out[0] };
		arcNodalRest(&s->bang[i], bangParts[i], BANG_COUNT, 2, gun.rate, in);
	}
	s->random = 1;
}

void gunSoundRun(struct GunSound* s, unsigned samples, int32_t* sums) {
	s->going |= s->switches;
	for (unsigned n = 0; n < samples && s->going; n++) {
		double out[ARC_NODAL_SEEN], loud[GUN_SOUNDS] = { 0 };
		double const noise[] = { GUN_SUPPLY, GUN_NOISE * spread(&s->random) };
		arcNodalStep(&gun.noise, &s->noise, noise, out);
		double const bang[] = { GUN_SUPPLY, out[0] };
		for (unsigned i = 0; i < GUN_SOUNDS; i++) {
			if (s->going >> i & 1) {
				arcNodalStep(&gun.bang[i][s->switches >> i & 1], &s->bang[i], bang, out);
				loud[i] = out[0];
				s->going |= (uint8_t) (0x10 << (i & 1));
				if (!(s->switches >> i & 1) && out[1] < GONE) {
					s->going &= (uint8_t) ~(1 << i);
				}
			}
		}
		for (unsigned side = 0; side < 2; side++) {
			if (s->going >> (4 + side) & 1) {
				double const in[] = { GUN_SUPPLY, loud[side], loud[side + 2] };
				arcNodalStep(&gun.side, &s->side[side], in, out);
				double const is = out[0] / 2;
				if (!(s->going >> side & 5) && fabs(is) < STILL && fabs(is - s->heard[side]) < STILL / 100) {
					s->going &= (uint8_t) ~(0x10 << side);
				}
				s->heard[side] = is;
				double const clipped = is > 3 ? 3 : is < -3 ? -3 : is;
				sums[2 * n + side] += (int32_t) (clipped * (FULL / 3 / 2));  // (MAME's: 3 V are all that there is, and half of that goes to a speaker)
			}
		}
	}
}

void gunSoundLoaded(struct GunSound* s) {
	arcNodalLoaded(&s->noise), arcNodalLoaded(&s->side[0]), arcNodalLoaded(&s->side[1]);
	for (unsigned i = 0; i < GUN_SOUNDS; i++) {
		arcNodalLoaded(&s->bang[i]);
	}
	for (unsigned i = 0; i < 2; i++) {
		s->heard[i] = fabs(s->heard[i]) < 100 ? s->heard[i] : 0;
	}
	s->switches &= 15, s->going &= 0x3F, s->random |= !s->random;
}

// --- The two races ---

// An LM3900 holds both of its inputs a junction's drop above ground, and its output wherever the same current flows into both.
#define SUPPLY 5.0
#define DROP 0.55
#define LEAST 0.03
#define MOST 4.5
#define JUNCTION (1.752 * 0.02585)   // V, a 1N914's
#define LEAKS 2.52e-9                // A

// A stage of up to three capacitors with one input, whose equations are linear: from one sample to the next
struct Stage { unsigned size; double from[3][3], by[3]; };
static void stage(struct Stage* made, unsigned size, const double a[3][3], const double b[3], double step) {
	double m[4][4] = { { 0 } }, r[4][4] = { { 0 } };
	made->size = size;
	if (arcMameLike) {               // (1 - step x a) turned over
		double w[3][6] = { { 0 } };
		for (unsigned i = 0; i < size; i++) {
			for (unsigned k = 0; k < size; k++) {
				w[i][k] = (i == k) - step * a[i][k], w[i][size + k] = i == k;
			}
		}
		for (unsigned i = 0; i < size; i++) {
			double const by = 1 / w[i][i];
			for (unsigned k = 0; k < 2 * size; k++) {
				w[i][k] *= by;
			}
			for (unsigned j = 0; j < size; j++) {
				double const part = w[j][i];
				for (unsigned k = 0; j != i && k < 2 * size; k++) {
					w[j][k] -= part * w[i][k];
				}
			}
		}
		for (unsigned i = 0; i < size; i++) {
			made->by[i] = 0;
			for (unsigned k = 0; k < size; k++) {
				made->from[i][k] = w[i][size + k], made->by[i] += w[i][size + k] * b[k] * step;
			}
		}
		return;
	}
	// e to the matrix with the input as one more row, by its series at a 1024th of the step, squared ten times
	for (unsigned i = 0; i < 4; i++) {
		for (unsigned k = 0; k < size && i < size; k++) {
			m[i][k] = a[i][k] * step / 1024;
		}
		m[i][size] = i < size ? b[i] * step / 1024 : 0;
		r[i][i] = 1;
	}
	double term[4][4];
	memcpy(term, r, sizeof(term));
	for (unsigned n = 1; n < 18 + 10; n++) {
		double next[4][4] = { { 0 } };
		const double(*const left)[4] = n < 18 ? term : r;
		const double(*const right)[4] = n < 18 ? m : r;
		for (unsigned i = 0; i < 4; i++) {
			for (unsigned k = 0; k < 4; k++) {
				for (unsigned j = 0; j < 4; j++) {
					next[i][k] += left[i][j] * right[j][k];
				}
			}
		}
		for (unsigned i = 0; i < 4; i++) {
			for (unsigned k = 0; k < 4; k++) {
				if (n < 18) {
					term[i][k] = next[i][k] / n, r[i][k] += term[i][k];
				} else {
					r[i][k] = next[i][k];
				}
			}
		}
	}
	for (unsigned i = 0; i < size; i++) {
		memcpy(made->from[i], r[i], sizeof(made->from[i]));
		made->by[i] = r[i][size];
	}
}

static inline void through(const struct Stage* s, double* v, double in) {
	double const was[3] = { v[0], v[1], s->size > 2 ? v[2] : 0 };
	for (unsigned i = 0; i < s->size; i++) {
		v[i] = s->from[i][0] * was[0] + s->from[i][1] * was[1] + s->by[i] * in;
		v[i] += s->size > 2 ? s->from[i][2] * was[2] : 0;
	}
}

static struct { struct Stage smooth, skid, crash, boom[2]; double step, c18; double down[3], up[3]; } race;
#define SMOOTH_RESTS 2.07            // V, H4_1's output without noise
#define SKID_RESTS 2.65              // H4_4's
#define BOOM_RESTS 1.90              // H5_1's
#define HALF_NOISE 2.235             // H4_2's output goes from 0.03 to 4.5 V

bool raceSoundMake(double rate, bool isLaguna) {
	race.step = 1 / rate;
	double const h = race.step;
	{   // H4_1: C2's voltage and the output, both from where they rest
		double const c2 = 6800 * P, c3 = 220 * P;
		double const a[3][3] = { { -(1 / (330 * K) + 1 / (10 * K) + 1 / (270 * K)) / c2, 1 / (270 * K) / c2 }, { -1 / (10 * K) / c3, 0 } }, b[3] = { 1 / (330 * K) / c2, 0 };
		stage(&race.smooth, 2, a, b, h);
	}
	{   // H4_3 and H4_4: the voltage of the node before H4_3 (across C7), and C8's
		// (What H4_4 gives back all but makes up for the losses, so that the parts alone would let it ring ten times as long as the 25 periods that it is made
		// for: how much of that is left with real amplifiers is taken from there.)
		double const c = 0.1 * U, back = arcMameLike ? 120.0 / 39 : 1.59;
		double const a[3][3] = { { -1 / (39 * K) / c, -1 / (39 * K) / c },
			{ (-1 / (39 * K) + 1 / (39 * K) + 1 / 62.0 + (back + 1) / (62 * K)) / c, (-1 / (39 * K) + back / (62 * K)) / c } }, b[3] = { 0, -1 / (39 * K) / c };
		stage(&race.skid, 2, a, b, h);
	}
	{   // H5_2: the voltages of C4, of C6 and of the output, the last two from the drop up, and C4's down to there
		double const c4 = 0.022 * U, c6 = 0.01 * U, c9 = 0.001 * U;
		double const a[3][3] = { { -1 / 1.5e3 / c4, -1 / 1.5e3 / c4, 0 }, { -1 / 1.5e3 / c6, -(1 / 1.5e3 + 1 / (15 * K) + 1 / (150 * K)) / c6, 1 / (150 * K) / c6 },
			{ 0, -1 / (15 * K) / c9, 0 } }, b[3] = { 1 / 1.5e3 / c4, 1 / 1.5e3 / c6, 0 };
		stage(&race.crash, 3, a, b, h);
	}
	for (unsigned on = 0; on < 2; on++) {  // H5_1: the node before it (across C10), C11's voltage, and C5's
		double const c = 0.1 * U, c5 = 10 * U, in = on ? 1 / (2.2 * K) : 0;
		double const a[3][3] = { { -1 / (1 * M) / c, -1 / (1 * M) / c, 0 }, { (-1 / (1 * M) + in + 1 / (1 * K)) / c, -1 / (1 * M) / c, in / c },
			{ -in / c5, 0, -(in + 1 / (10 * K)) / c5 } }, b[3] = { 0, -in / c, in / c5 };
		stage(&race.boom[on], 3, a, b, h);
	}
	race.c18 = isLaguna ? 22 * U : 47 * U;
	// R36, R31, R29 and R37, R32, R30 with C17, C15, C14
	double const falls[3] = { 560 * K, 300 * K, 220 * K }, rises[3] = { 270 * K, 150 * K, isLaguna ? 100 * K : 110 * K }, farads[3] = { 0.022 * U, 0.01 * U, 0.01 * U };
	for (unsigned i = 0; i < 3; i++) {
		race.down[i] = h / falls[i] / farads[i], race.up[i] = h / rises[i] / farads[i] - race.down[i];
	}
	return true;
}

void raceSoundPower(struct RaceSound* s) {
	memset(s, 0, sizeof(*s));
	s->c18 = DROP;
	s->wave[0] = s->wave[1] = s->wave[2] = 1.5;
	s->rising = 7;
	s->c13 = 1.5 - 3.85, s->c16 = 1 - 1.6;
	s->c20 = BOOM_RESTS - DROP, s->c21 = 6.6 - DROP, s->c23 = 1.99, s->c24 = 1.99;
	s->random = 1;
}

static inline double between(double v, double least, double most) {
	return v < least ? least : v > most ? most : v;
}

// How fast the engine turns, in volts: H5_3 adds up the pedal's four lines, C18 is the engine's inertia, and H5_4 gives what the oscillators run by
static double speed(struct RaceSound* s) {
	static const double lines[4] = { 2.2 * M, 1 * M, 470 * K, 240 * K };  // R46 to R49
	double pedal = (SUPPLY - DROP) / (470 * K);                        // R51
	for (unsigned i = 0; i < 4; i++) {
		pedal += ((s->drive >> i & 1 ? 4.95 : 0.1) - DROP) / lines[i];
	}
	double const asked = between(DROP + 100 * K * pedal, LEAST, MOST);
	double into = (asked - s->c18) / (47 * K) - (s->c18 - DROP) / (560 * K);  // R53, R54
	into -= s->c18 > asked + 0.45 ? (s->c18 - asked - 0.45) / (10 * K) : 0;     // R52 and D4: it slows down faster than it speeds up
	into -= s->lines & RACE_ENGINE_OFF ? s->c18 / (270 + 200) : 0;              // R56, and the switch
	s->c18 += into * race.step / race.c18;
	double current = (s->c18 - DROP) / (560 * K) + (SUPPLY - DROP) / (4.7 * M) - (SUPPLY - DROP) / (2.7 * M);  // R54, R55, R57
	double const drop = 0.34;                                          // D5's
	double volts;
	if (s->drive & RACE_HIGH) {                                        // C19 takes as much again until it is full
		volts = DROP + (current * (560 * K) + drop + s->c19) / 2;
		s->c19 += (volts - DROP - s->c19) / (560 * K) * race.step / (2.2 * U);
	} else {
		volts = DROP + current * (560 * K) + drop;
	}
	if (s->drive & RACE_LOW) {
		s->c19 -= s->c19 * between(race.step / (10 * K * 2.2 * U), 0, 1);  // R60
	}
	return between(volts, LEAST, MOST);
}

static void waves(struct RaceSound* s, double volts) {
	double const lowest = 1.304, highest = 2.957;  // where the second amplifier of each turns over: R39 and R40 against R38
	double const by = volts > DROP ? volts - DROP : 0;
	for (unsigned i = 0; i < 3; i++) {
		double left = 1;                       // of the step
		for (unsigned turns = 0; turns < 4 && left > 0; turns++) {
			bool const up = s->rising >> i & 1;
			double const by_ = by * (up ? race.up[i] : -race.down[i]), to = s->wave[i] + by_ * left;
			if (up ? to < highest : to > lowest) {
				s->wave[i] = to;
				break;
			}
			double const end = up ? highest : lowest;
			left -= by_ != 0 ? (end - s->wave[i]) / by_ : left;
			s->wave[i] = end, s->rising ^= (uint8_t) (1 << i);
		}
	}
}

// The two slower waves through the attenuator (an MC3340), which the third one opens and shuts
static double engine(struct RaceSound* s) {
	double const a = s->wave[0], b = s->wave[1], more = a > b ? a : b, less = a > b ? b : a;
	double const apart = (more - less) / JUNCTION;
	// D2 and D3 let the higher one through into R41
	double const both = more + (apart < 20 ? JUNCTION * arcLog(1 + arcExp(-apart)) : 0) - JUNCTION * arcLog((more - 0.5) / (10 * K) / LEAKS);
	double const in = both - s->c16 - 1.6;
	s->c16 += in / (17.8 * K) * race.step / (10 * U);
	bool const isOff = s->lines & RACE_ENGINE_OFF;
	double const rests = isOff ? 4.33 : 3.85, ohms = isOff ? 364 : 1623;  // R23 and R25 against what comes out of the pin, and R22 and D1
	double const control = s->wave[2] - s->c13;
	s->c13 += (control - rests) / ohms * race.step / (10 * U);
	// Worked out from the chip's own schematic: a pair of transistors shares the current out
	double const x = (control - 3.122) / 0.1637;
	return 6.6 - (x < 40 ? 4.485 / (1 + arcExp(x)) * in : 0);
}

void raceSoundRun(struct RaceSound* s, unsigned samples, int32_t* sums) {
	for (unsigned n = 0; n < samples; n++) {
		double const motor = engine(s);
		waves(s, speed(s));

		through(&race.smooth, s->smooth, chance(&s->random) >> 31 ? HALF_NOISE : -HALF_NOISE);
		double const noise = SMOOTH_RESTS + s->smooth[1];
		through(&race.skid, s->skid, noise - SMOOTH_RESTS);
		double const skid = between(SKID_RESTS - (s->skid[0] + s->skid[1]) * (120.0 / 39), LEAST, MOST);
		through(&race.crash, s->crash, noise);
		s->crash[2] = between(s->crash[2] + (SUPPLY - DROP) / (2.7 * M) * race.step / (0.001 * U), LEAST - DROP, MOST - DROP);  // R14
		through(&race.boom[s->lines & RACE_BOOM], s->boom, noise);
		double const boom = between(BOOM_RESTS + s->boom[0] + s->boom[1], LEAST, MOST);
		s->boom[1] = boom - BOOM_RESTS - s->boom[0];

		// All of them into J5_3 by C20 and C21, and round by J5_4
		double const at = s->c20 + DROP;
		double const effects = (s->lines & RACE_SKID ? (skid - at) / (12 * K) : 0) + (s->lines & RACE_CRASHED ? (s->crash[2] + DROP - at) / (150 * K) : 0)
			+ (boom - at) / (12 * K);          // R63, R64, R65
		double const runs = (motor - s->c21 - DROP) / (33 * K + 200);  // R66
		s->c20 += effects * race.step / (10 * U), s->c21 += runs * race.step / (10 * U);
		double const bias = (4.92 - DROP) / (220 * K), volume = 5 * K;    // R68, R70 in the middle
		double const first = between(DROP + (bias - effects - runs + s->c23 / volume) / (1 / (100 * K) + 1 / volume), LEAST, MOST);
		s->c23 += (first - DROP - s->c23) / volume * race.step / (10 * U);
		double const over = (first - s->c24 - DROP) / (100 * K);       // R73
		s->c24 += over * race.step / (0.1 * U);
		double const last = between(DROP + 100 * K * (bias - over), LEAST, MOST);
		int32_t const sample = (int32_t) (between((last - DROP - 100 * K * bias) / 1.25, -1, 1) * FULL);  // (MAME's measure)
		sums[2 * n] += sample, sums[2 * n + 1] += sample;
	}
}

void raceSoundLoaded(struct RaceSound* s) {
	double* const all[] = { &s->smooth[0], &s->smooth[1], &s->skid[0], &s->skid[1], &s->crash[0], &s->crash[1], &s->crash[2], &s->boom[0], &s->boom[1], &s->boom[2],
		&s->c13, &s->c16, &s->c18, &s->c19, &s->c20, &s->c21, &s->c23, &s->c24 };
	for (unsigned i = 0; i < COUNT(all); i++) {
		*all[i] = fabs(*all[i]) < 100 ? *all[i] : 0;
	}
	for (unsigned i = 0; i < 3; i++) {
		s->wave[i] = s->wave[i] > 1.3 && s->wave[i] < 2.96 ? s->wave[i] : 1.5;
	}
	s->rising &= 7, s->random |= !s->random;
}
