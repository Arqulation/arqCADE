/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// Texas Instruments' SN76477: two oscillators and a noise, each as fast as the resistors and capacitors around it make it, a mixer, and an envelope.

#ifndef ARQCADE_SN76477_H
#define ARQCADE_SN76477_H

#include "board.h"

enum { SN76477_HERTZ = 192000, SN76477_STEPS = 4 };  // the steps it is worked out in, and how many are a sample

struct Sn76477Parts {     // in the order of its pins 4 to 24, in ohms, farads and volts; 0 for what isn't there
	double noise, filter, filterCap, decay, envelopeCap, attack, amplitude, feedback, vcoVolts, vcoCap, vco, pitchVolts, slfCap, slf, oneShotCap, oneShot;
};
struct Sn76477Rates {     // what follows from them
	int32_t oneShotUp, oneShotDown, slfUp, slfDown, vcoUp, vcoDown, vcoTop, filterUp, filterDown, attack, decay, swing;
	uint32_t noise;       // hertz
};
struct Sn76477 {          // part of a board's state
	int32_t oneShot, slf, vco, filter, envelope;  // the voltages on its capacitors
	uint32_t noise;       // the noise's shift register
	int32_t noiseLeft;
	int32_t sum;          // of the sample it is in
	int64_t at;           // how far it has got
	uint8_t off, vcoBySlf, mixer, shape;          // its pins: 9, 22, 25 to 27 (A the lowest bit) and 1 and 28 (1 the lowest)
	uint8_t oneShotRuns, slfFalls, vcoFalls, other, noisy, loud;
	uint8_t have, spare[1];
};

void sn76477Rates(struct Sn76477Rates* r, const struct Sn76477Parts* p);
void sn76477Power(struct Sn76477* s);
void sn76477To(struct Sn76477* s, const struct Sn76477Rates* r, int64_t step, struct ArcStream* to);
void sn76477Off(struct Sn76477* s, bool off);  // its pin 9; after sn76477To, as for the other pins
void sn76477Frame(struct Sn76477* s, int64_t steps);
void sn76477Loaded(struct Sn76477* s);

#endif
