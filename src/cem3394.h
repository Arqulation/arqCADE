/* Copyright (c) Aaron Giles, m1macrophage, Olivier Galibert, Dirk Best
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's devices/sound/cem3394.cpp, va_vco.cpp, va_vcf.cpp and mm5837.h (BSD-3-Clause). */

// Curtis' CEM3394, a whole voice of an analog synthesizer: an oscillator, a mixer, a filter that the oscillator can move, and a volume, each set by
// a voltage. Up to eight are worked out together, as a board has several; the noise that they can have beside their oscillator is one for all.

#ifndef ARQCADE_CEM3394_H
#define ARQCADE_CEM3394_H

#include <stdint.h>

enum { CEM3394_VOICES = 8 };
enum Cem3394Pin { CEM3394_PITCH, CEM3394_VOLUME, CEM3394_RESONANCE, CEM3394_CUTOFF, CEM3394_BALANCE, CEM3394_MODULATION, CEM3394_WIDTH, CEM3394_WAVES, CEM3394_PINS };
struct Cem3394s {                    // part of a board's state
	double volts[CEM3394_PINS][CEM3394_VOICES];
	float phase[CEM3394_VOICES];     // of the oscillators, 0 to 1
	float stage[4][CEM3394_VOICES];  // of the filters
	float mean[CEM3394_VOICES];      // what the capacitor behind each filter keeps back
	float noiseMean;
	uint32_t noise, tiny;            // the shift registers of the noise and of what little there always is
	uint32_t noiseAt;                // in 2^-32 of the noise's samples
};
// What is around them
struct Cem3394Parts {
	double rate;                     // samples a second
	double pitch, cutoff;            // the frequencies at 0 volts
	double couple;                   // seconds: of the capacitor behind each filter
	double noiseRate, noiseCouple;
};

void cem3394Power(struct Cem3394s* c, const struct Cem3394Parts* parts);
void cem3394Loaded(struct Cem3394s* c, const struct Cem3394Parts* parts);
void cem3394Set(struct Cem3394s* c, unsigned voice, enum Cem3394Pin pin, double volts);
double cem3394Pitch(unsigned voice);      // what the voltages come to: the oscillator's frequency,
double cem3394Cutoff(unsigned voice);     // the filter's,
double cem3394Resonance(unsigned voice);  // how much goes round in it (from 4 on it sings by itself)
double cem3394Volume(unsigned voice);     // and the volume, 0 to 1
float cem3394Next(struct Cem3394s* c);    // the next sample of all together, each at most about 1

#endif
