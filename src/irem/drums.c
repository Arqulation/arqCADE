/* Copyright (c) Andrew Gardner, Couriersud
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's irem/nl_kidniki.cpp (BSD-3-Clause), which has the schematic. */

// The parts have the schematic's numbers beside them. It is cut into seven circuits where one hardly loads the next: the noise, the envelope of each
// hat, both hats, the snare, the bass drum, and where they all come together. What a circuit takes from one after it is a sample old.

#include "drums.h"
#include "../board.h"
#include "../discrete/node.h"
#include "../nodal.h"

#include <string.h>

enum { NOTHING, SUPPLY, BIAS };      // ground, 5 V, and 2 V for the amplifiers
enum { BASS, SNARE, OPEN, CLOSED, PINS };
#define COUNT(list) (sizeof(list) / sizeof(list[0]))
#define K 1e3
#define M 1e6
#define N 1e-9
#define U 1e-6
#define P 1e-12
static const double transistor[] = { 3.577e-14, 238.2, 1.01, 12.89, 1.015 }, diode[] = { 2.52e-9, 1.752 };  // 2SC945, 1S1588
#define BANDWIDTH (1 * M)            // of an LM2902's amplifiers, as its data sheet has it

// --- The noise: what six oscillators make together, through an amplifier that rings at 15 kHz ---

enum { METAL_MIX = SUPPLY, METAL_BIAS = BIAS, METAL_A, METAL_B, METAL_IN, METAL_T, METAL_OUT };
static const struct ArcPart metalParts[] = {
	{ ARC_OHMS, METAL_MIX, METAL_A, 0, 1 / (1 / (1 * K) + 6 / (150 * K)), NULL },  // R65, and R96, 97, 101, 102, 106, 107
	{ ARC_FARADS, METAL_A, METAL_B, 0, 1 * N, NULL },         // C63
	{ ARC_OHMS, METAL_B, METAL_IN, 0, 27 * K, NULL },         // R65-1
	{ ARC_OHMS, METAL_IN, METAL_OUT, 0, 100 * K, NULL },      // R44
	{ ARC_FARADS, METAL_IN, METAL_OUT, 0, 12 * P, NULL },     // C40
	{ ARC_FARADS, METAL_IN, METAL_T, 0, 1 * N, NULL },        // C38
	{ ARC_FARADS, METAL_T, METAL_OUT, 0, 1 * N, NULL },       // C39
	{ ARC_OHMS, METAL_T, NOTHING, 0, 820, NULL },             // R38
	{ ARC_AMPLIFIER, METAL_OUT, METAL_BIAS, METAL_IN, BANDWIDTH, NULL },  // XU1.B
};
static const struct { double ohms, farads; } oscillators[] = {  // from an inverter's output to its input, and from there to ground
	{ 330 * K, 10 * N }, { 470 * K, 10 * N }, { 470 * K, 12 * N }, { 560 * K, 12 * N }, { 560 * K, 15 * N }, { 680 * K, 15 * N },
};
#define RISES 2.7                    // V, where an MC14584B's output falls, and where it rises again
#define FALLS 2.1

// --- The hats: a pin's pulse fills a capacitor, and the noise's peaks cut into what comes from there ---

enum { FILL_PIN = 2, FILL_LOAD, FILL_G, FILL_B, FILL_E, FILL_OUT };
#define FILL(farads) { \
	{ ARC_FARADS, FILL_PIN, FILL_G, 0, 22 * N, NULL },        /* C50, C51 */ \
	{ ARC_OHMS, FILL_G, NOTHING, 0, 100 * K, NULL },          /* R67, R68 */ \
	{ ARC_OHMS, FILL_G, FILL_B, 0, 100 * K, NULL },           /* R61, R62 */ \
	{ ARC_NPN, SUPPLY, FILL_B, FILL_E, 0, transistor },       /* Q6, Q5 */ \
	{ ARC_OHMS, FILL_E, FILL_OUT, 0, 560, NULL },             /* R57, R59 */ \
	{ ARC_FARADS, FILL_OUT, NOTHING, 0, farads, NULL },       /* C47, C48 */ \
	{ ARC_OHMS, FILL_OUT, FILL_LOAD, 0, 39 * K, NULL },       /* R58, R60 */ \
}
static const struct ArcPart fillParts[2][7] = { FILL(1 * U), FILL(470 * N) };

enum { HATS_METAL = 3, HATS_OPEN, HATS_CLOSED, HATS_A, HATS_B, HATS_C, HATS_D5, HATS_D4, HATS_J, HATS_Y, HATS_Z, HATS_OUT };
static const struct ArcPart hatsParts[] = {
	{ ARC_OHMS, HATS_METAL, HATS_A, 0, 1 * K, NULL },         // R45
	{ ARC_FARADS, HATS_A, HATS_B, 0, 1 * U, NULL },           // C44
	{ ARC_OHMS, HATS_B, SUPPLY, 0, 1 * M, NULL },             // R66
	{ ARC_NPN, HATS_C, HATS_B, NOTHING, 0, transistor },      // Q4
	{ ARC_DIODE, HATS_D5, HATS_C, 0, 0, diode },              // D5
	{ ARC_DIODE, HATS_D4, HATS_C, 0, 0, diode },              // D4
	{ ARC_OHMS, HATS_OPEN, HATS_D5, 0, 39 * K, NULL },        // R58
	{ ARC_OHMS, HATS_CLOSED, HATS_D4, 0, 39 * K, NULL },      // R60
	{ ARC_FARADS, HATS_D5, HATS_J, 0, 1.2 * N, NULL },        // C42
	{ ARC_FARADS, HATS_D4, HATS_J, 0, 1.2 * N, NULL },        // C43
	{ ARC_OHMS, HATS_J, NOTHING, 0, 12 * K, NULL },           // R46
	{ ARC_FARADS, HATS_J, HATS_Y, 0, 1 * N, NULL },           // C35
	{ ARC_FARADS, HATS_Y, HATS_Z, 0, 1 * N, NULL },           // C34
	{ ARC_OHMS, HATS_Z, BIAS, 0, 10 * K, NULL },              // R41
	{ ARC_OHMS, HATS_Y, HATS_OUT, 0, 22 * K, NULL },          // R39
	{ ARC_AMPLIFIER, HATS_OUT, HATS_Z, HATS_OUT, BANDWIDTH, NULL },  // XU1.A
};

// --- The snare: another such capacitor, which opens an amplifier for the noise (Q7) and sets off a ringing one (Q9, in the last circuit) ---

enum { SNARE_PIN = 2, SNARE_METAL, SNARE_SUM, SNARE_A, SNARE_G, SNARE_B3, SNARE_E, SNARE_P, SNARE_B, SNARE_C, SNARE_E7, SNARE_R };
static const struct ArcPart snareParts[] = {
	{ ARC_FARADS, SNARE_PIN, SNARE_G, 0, 22 * N, NULL },      // C70
	{ ARC_OHMS, SNARE_G, NOTHING, 0, 100 * K, NULL },         // R36
	{ ARC_OHMS, SNARE_G, SNARE_B3, 0, 100 * K, NULL },        // R35
	{ ARC_NPN, SUPPLY, SNARE_B3, SNARE_E, 0, transistor },    // Q3
	{ ARC_FARADS, SNARE_E, NOTHING, 0, 1 * U, NULL },         // C33
	{ ARC_OHMS, SNARE_E, NOTHING, 0, 47 * K, NULL },          // R37
	{ ARC_OHMS, SNARE_E, SNARE_A, 0, 390 * K, NULL },         // R90
	{ ARC_OHMS, SNARE_E, SNARE_B, 0, 510 * K, NULL },         // R55
	{ ARC_OHMS, SNARE_METAL, SNARE_P, 0, 100 * K, NULL },     // R48-2
	{ ARC_OHMS, SNARE_P, NOTHING, 0, 680, NULL },             // R54
	{ ARC_FARADS, SNARE_P, SNARE_B, 0, 22 * N, NULL },        // C45
	{ ARC_NPN, SNARE_C, SNARE_B, SNARE_E7, 0, transistor },   // Q7
	{ ARC_OHMS, SNARE_C, SUPPLY, 0, 10 * K, NULL },           // R70
	{ ARC_OHMS, SNARE_E7, NOTHING, 0, 1 * K, NULL },          // R63
	{ ARC_OHMS, SNARE_C, SNARE_R, 0, 1 * K, NULL },           // R69
	{ ARC_FARADS, SNARE_R, SNARE_SUM, 0, 3.3 * N, NULL },     // C49
};

// --- The bass drum: four pairs of 68 nF and 22 kilohms around a transistor, which would ring by themselves if it amplified more ---

enum { BASS_PIN = 2, BASS_SUM, BASS_G, BASS_D, BASS_KEY, BASS_B, BASS_1, BASS_2, BASS_C, BASS_E, BASS_R };
static const struct ArcPart bassParts[] = {
	{ ARC_FARADS, BASS_PIN, BASS_G, 0, 22 * N, NULL },        // C37
	{ ARC_OHMS, BASS_G, NOTHING, 0, 100 * K, NULL },          // R53
	{ ARC_OHMS, BASS_G, BASS_D, 0, 100 * K, NULL },           // R52
	{ ARC_DIODE, BASS_D, BASS_KEY, 0, 0, diode },             // D3
	{ ARC_OHMS, BASS_KEY, NOTHING, 0, 22 * K, NULL },         // R94
	{ ARC_FARADS, BASS_KEY, BASS_B, 0, 68 * N, NULL },        // C64
	{ ARC_FARADS, BASS_1, BASS_KEY, 0, 68 * N, NULL },        // C65
	{ ARC_OHMS, BASS_1, NOTHING, 0, 22 * K, NULL },           // R119
	{ ARC_FARADS, BASS_2, BASS_1, 0, 68 * N, NULL },          // C66
	{ ARC_OHMS, BASS_2, NOTHING, 0, 22 * K, NULL },           // R104
	{ ARC_FARADS, BASS_C, BASS_2, 0, 68 * N, NULL },          // C76
	{ ARC_OHMS, BASS_C, SUPPLY, 0, 10 * K, NULL },            // R86
	{ ARC_OHMS, BASS_C, BASS_B, 0, 2.2 * M, NULL },           // R85
	{ ARC_NPN, BASS_C, BASS_B, BASS_E, 0, transistor },       // Q10
	{ ARC_OHMS, BASS_E, NOTHING, 0, 1 * K, NULL },            // R93
	{ ARC_OHMS, BASS_C, BASS_R, 0, 68 * K, NULL },            // R87
	{ ARC_FARADS, BASS_R, BASS_SUM, 0, 22 * N, NULL },        // C60
};

// --- Where they meet, with the snare's ringing amplifier, which has three pairs of 6.8 nF and 22 kilohms ---

enum { SUM_SNARE = 3, SUM_NOISE, SUM_BASS, SUM_HATS, SUM_A, SUM_1, SUM_B, SUM_C, SUM_E, SUM_R1, SUM_R2, SUM_R3, SUM_R4, SUM_OUT };
static const struct ArcPart sumParts[] = {
	{ ARC_OHMS, SUM_SNARE, SUM_A, 0, 390 * K, NULL },         // R90
	{ ARC_OHMS, SUM_A, NOTHING, 0, 22 * K, NULL },            // R89
	{ ARC_FARADS, SUM_C, SUM_A, 0, 6.8 * N, NULL },           // C59
	{ ARC_FARADS, SUM_A, SUM_1, 0, 6.8 * N, NULL },           // C57
	{ ARC_OHMS, SUM_1, NOTHING, 0, 22 * K, NULL },            // R92
	{ ARC_FARADS, SUM_1, SUM_B, 0, 6.8 * N, NULL },           // C62
	{ ARC_OHMS, SUM_C, SUM_B, 0, 2.2 * M, NULL },             // R82
	{ ARC_OHMS, SUM_C, SUPPLY, 0, 12 * K, NULL },             // R83
	{ ARC_NPN, SUM_C, SUM_B, SUM_E, 0, transistor },          // Q9
	{ ARC_OHMS, SUM_E, NOTHING, 0, 220, NULL },               // R81
	{ ARC_OHMS, SUM_C, SUM_R1, 0, 1 * K, NULL },              // R84
	{ ARC_FARADS, SUM_R1, SUM_OUT, 0, 22 * N, NULL },         // C61
	{ ARC_OHMS, SUM_NOISE, SUM_R2, 0, 1 * K, NULL },          // R69
	{ ARC_FARADS, SUM_R2, SUM_OUT, 0, 3.3 * N, NULL },        // C49
	{ ARC_OHMS, SUM_BASS, SUM_R3, 0, 68 * K, NULL },          // R87
	{ ARC_FARADS, SUM_R3, SUM_OUT, 0, 22 * N, NULL },         // C60
	{ ARC_OHMS, SUM_HATS, SUM_R4, 0, 4.7 * K, NULL },         // R32
	{ ARC_FARADS, SUM_R4, SUM_OUT, 0, 470 * N, NULL },        // C31
	{ ARC_OHMS, SUM_OUT, BIAS, 0, 10 * K, NULL },             // R40
};

enum Circuit { METAL, FILL_OPEN, FILL_CLOSED, HATS, SNARES, BASSES, SUM, CIRCUITS };
static const struct {
	const struct ArcPart* parts;
	uint8_t count, driven, seen[ARC_NODAL_SEEN];
} circuits[CIRCUITS] = {
	{ metalParts, COUNT(metalParts), METAL_BIAS, { METAL_OUT } }, { fillParts[0], COUNT(fillParts[0]), FILL_LOAD, { FILL_OUT } },
	{ fillParts[1], COUNT(fillParts[1]), FILL_LOAD, { FILL_OUT } }, { hatsParts, COUNT(hatsParts), HATS_CLOSED, { HATS_OUT, HATS_D5, HATS_D4 } },
	{ snareParts, COUNT(snareParts), SNARE_A, { SNARE_E, SNARE_C } }, { bassParts, COUNT(bassParts), BASS_SUM, { BASS_C } },
	{ sumParts, COUNT(sumParts), SUM_HATS, { SUM_OUT, SUM_A } },
};

// What the circuits tell each other
struct Volts {
	double metal, open, closed, hats, openLoad, closedLoad, snare, noise, bass, sum, ring;
};
static struct {
	struct ArcNodalState circuit[CIRCUITS];
	struct Volts at;
	double low;                      // of C28, in the last amplifier's way back to ground
	uint32_t phase[COUNT(oscillators)];
	uint32_t since[PINS];            // samples since a pin moved
	uint8_t pins;
	uint8_t spare[7];
} drums, rested;
static struct ArcNodal made[CIRCUITS];
static struct {
	uint32_t step[COUNT(oscillators)], high;  // of 2^32
	double share[COUNT(oscillators)];
	double low;                      // what a volt across the last amplifier's resistors does to C28 in a sample
	uint32_t second;
} hw;

static double pin(unsigned which) {
	return drums.pins >> which & 1 ? 5.0 : 0.0;
}

// The six outputs' mean during a sample, as they stand at R65
static double metal(void) {
	double sum = 0;
	for (unsigned i = 0; i < COUNT(oscillators); i++) {
		uint64_t const from = drums.phase[i], to = from + hw.step[i], again = UINT64_C(1) << 32;
		uint64_t high = from < hw.high ? (to < hw.high ? to : hw.high) - from : 0;
		high += to > again ? (to - again < hw.high ? to - again : hw.high) : 0;
		sum += (double) high * hw.share[i];
		drums.phase[i] = (uint32_t) to;
	}
	return sum;
}

static void run(enum Circuit which, const double* in, double* out) {
	arcNodalStep(&made[which], &drums.circuit[which], in, out);
}

double drumsNext(void) {
	struct Volts* const v = &drums.at;
	double out[ARC_NODAL_SEEN];
	uint32_t const hats = drums.since[OPEN] < drums.since[CLOSED] ? drums.since[OPEN] : drums.since[CLOSED];
	// (What has died away isn't worked out further.)
	bool const hatsSound = hats < 2 * hw.second, snareSounds = drums.since[SNARE] < hw.second, bassSounds = drums.since[BASS] < hw.second / 2;
	for (unsigned i = 0; i < PINS; i++) {
		drums.since[i] += drums.since[i] < 4 * hw.second;
	}
	if (hatsSound || snareSounds) {
		run(METAL, (const double[]) { metal(), 2.0 }, out), v->metal = out[0];
	}
	if (hatsSound) {
		run(FILL_OPEN, (const double[]) { 5.0, pin(OPEN), v->openLoad }, out), v->open = out[0];
		run(FILL_CLOSED, (const double[]) { 5.0, pin(CLOSED), v->closedLoad }, out), v->closed = out[0];
		run(HATS, (const double[]) { 5.0, 2.0, v->metal, v->open, v->closed }, out);
		v->hats = out[0], v->openLoad = out[1], v->closedLoad = out[2];
	}
	if (snareSounds) {
		run(SNARES, (const double[]) { 5.0, pin(SNARE), v->metal, v->sum, v->ring }, out), v->snare = out[0], v->noise = out[1];
	}
	if (bassSounds) {
		run(BASSES, (const double[]) { 5.0, pin(BASS), v->sum }, out), v->bass = out[0];
	}
	if (hatsSound || snareSounds || bassSounds) {
		run(SUM, (const double[]) { 5.0, 2.0, v->snare, v->noise, v->bass, v->hats }, out), v->sum = out[0], v->ring = out[1];
	}
	// XU1.D gives back what its input has and 150 / 6.8 of what that is above C28, as far as its supply lets it.
	double const highest = 3.5, lowest = 0.02;
	double const wants = v->sum + (v->sum - drums.low) * (150.0 / 6.8), gives = wants > highest ? highest : wants < lowest ? lowest : wants;
	drums.low += (gives - drums.low) * hw.low;
	return gives - 2.0;
}

void drumsPins(uint8_t pins) {
	uint8_t const moved = drums.pins ^ pins;
	for (unsigned i = 0; i < PINS; i++) {
		drums.since[i] = moved >> i & 1 ? 0 : drums.since[i];
	}
	drums.pins = pins;
}

static void loaded(void) {
	double* const v = (double*) &drums.at;
	for (unsigned i = 0; i < CIRCUITS; i++) {
		arcNodalLoaded(&drums.circuit[i]);
	}
	for (unsigned i = 0; i < sizeof(drums.at) / sizeof(double); i++) {
		v[i] = v[i] > -100 && v[i] < 100 ? v[i] : 0;
	}
	drums.low = drums.low > -100 && drums.low < 100 ? drums.low : 0;
}

void drumsLoad(double rate) {
	double const up = arcLog((5 - FALLS) / (5 - RISES)), down = arcLog(RISES / FALLS), all = 1 / (1 / (1 * K) + 6 / (150 * K));
	for (unsigned i = 0; i < CIRCUITS; i++) {
		arcNodalMake(&made[i], circuits[i].parts, circuits[i].count, circuits[i].driven, circuits[i].seen, rate);
	}
	hw.high = (uint32_t) (up / (up + down) * 4294967296.0);
	for (unsigned i = 0; i < COUNT(oscillators); i++) {
		double const period = oscillators[i].ohms * oscillators[i].farads * (up + down);
		hw.step[i] = (uint32_t) (4294967296.0 / (period * rate));
		hw.share[i] = 5.0 / (150 * K) * all / hw.step[i];
	}
	hw.low = 1 / (156.8 * K * 1 * U * rate), hw.second = (uint32_t) rate;

	// Everything at rest, with the pins high as they are while the AY-3-8910's port is an input
	memset(&drums, 0, sizeof(drums));
	struct Volts* const v = &drums.at;
	double out[ARC_NODAL_SEEN];
	drums.pins = (1 << PINS) - 1, drums.low = v->sum = v->hats = v->metal = 2.0;
	for (unsigned i = 0; i < PINS; i++) {
		drums.since[i] = 4 * hw.second;
	}
	const double* const in[CIRCUITS] = {
		(const double[]) { 0.0, 2.0 }, (const double[]) { 5.0, 5.0, 0.0 }, (const double[]) { 5.0, 5.0, 0.0 }, (const double[]) { 5.0, 2.0, 2.0, 0.0, 0.0 },
		(const double[]) { 5.0, 5.0, 2.0, 2.0, 0.0 }, (const double[]) { 5.0, 5.0, 2.0 }, NULL,
	};
	for (unsigned i = 0; i < SUM; i++) {
		arcNodalRest(&drums.circuit[i], circuits[i].parts, circuits[i].count, circuits[i].driven, rate, in[i]);
	}
	run(SNARES, in[SNARES], out), v->snare = out[0], v->noise = out[1];
	run(BASSES, in[BASSES], out), v->bass = out[0];
	arcNodalRest(&drums.circuit[SUM], sumParts, COUNT(sumParts), SUM_HATS, rate, (const double[]) { 5.0, 2.0, v->snare, v->noise, v->bass, v->hats });
	rested = drums;
	arcStatePart(&drums, sizeof(drums), loaded);
}

void drumsPower(void) {
	drums = rested;
}
