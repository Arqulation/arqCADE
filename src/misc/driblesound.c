/* Copyright (c) Enzo Lombardi
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * After MAME's modelracing/nl_dribling.cpp (CC0-1.0), which has the schematic. */

// The parts have the schematic's numbers beside them. Nothing loads what comes before it much, but for the two kicks' last transistors, whose 10
// kilohms are part of the circuit where all sounds meet. That one, the crowd's filter, the timers and the noise go two steps to a sample, the kicks one.
//
// What MAME has otherwise (and this has too where it is to be like MAME): a kick's last transistor gives it any current, its 556s reach 5 V where a real
// one stops 1.25 V below, and of each kick's two kinds of capacitors one is set twice and the other never, so that both sound lower than they should.

#include "driblesound.h"
#include "../board.h"
#include "../discrete/node.h"
#include "../nodal.h"

#include <math.h>
#include <string.h>

#define COUNT(list) (sizeof(list) / sizeof(list[0]))
#define K 1e3
#define M 1e6
#define P 1e-12
#define N 1e-9
#define U 1e-6
enum { PARTS = 2, STEPS = DRIBLE_SAMPLES * PARTS };
enum Pins { CROWD_B = 0x01, CROWD_M = 0x02, CROWD_A = 0x04, KICK_B = 0x08, WHISTLE = 0x10, KICK_A = 0x20, TACKLE = 0x40, STOPPED = 0x80 };
enum Lines { SAVED = 0x40, SILENCE = 0x10 };
#define SUPPLY_VOLTS 5.0
#define LOW 0.1                      // V, of a TTL output, and with a supply of 5 V
#define HIGH 4.0
static const double transistor[] = { 1.5813e-15, 113.32, 1.0653, 86.718, 1.8047 };  // BC239C

// --- The kicks: a twin T that nearly rings by itself, and an amplifier ---

enum { NOTHING, KICK_IN, KICK_SUPPLY, KICK_1, KICK_2, KICK_B1, KICK_3, KICK_C1, KICK_E1, KICK_4, KICK_B2, KICK_OUT, KICK_E2, KICK_5 };
#define KICK(across, down) { \
	{ ARC_OHMS, KICK_IN, KICK_1, 0, 8.2 * K, NULL },          /* R46 */ \
	{ ARC_FARADS, KICK_2, KICK_1, 0, across, NULL },          /* C33 */ \
	{ ARC_FARADS, KICK_1, KICK_B1, 0, across, NULL },         /* C34 */ \
	{ ARC_OHMS, KICK_2, KICK_3, 0, 56 * K, NULL },            /* R49 */ \
	{ ARC_OHMS, KICK_3, KICK_B1, 0, 56 * K, NULL },           /* R50 */ \
	{ ARC_FARADS, KICK_3, NOTHING, 0, down, NULL },           /* C30 */ \
	{ ARC_FARADS, KICK_C1, KICK_2, 0, 4.2 * U, NULL },        /* C29 */ \
	{ ARC_OHMS, KICK_C1, KICK_B1, 0, 1 * M, NULL },           /* R51 */ \
	{ ARC_OHMS, KICK_C1, KICK_SUPPLY, 0, 68 * K, NULL },      /* R52 */ \
	{ ARC_NPN, KICK_C1, KICK_B1, KICK_E1, 0, transistor },    /* Q8 */ \
	{ ARC_OHMS, KICK_E1, NOTHING, 0, 1.9 * K, NULL },         /* R54, a trimmer */ \
	{ ARC_OHMS, KICK_C1, KICK_4, 0, 82 * K, NULL },           /* R53 */ \
	{ ARC_FARADS, KICK_4, KICK_B2, 0, 150 * N, NULL },        /* C31 */ \
	{ ARC_OHMS, KICK_B2, KICK_SUPPLY, 0, 220 * K, NULL },     /* R48 */ \
	{ ARC_OHMS, KICK_B2, NOTHING, 0, 100 * K, NULL },         /* R56 */ \
	{ ARC_NPN, KICK_OUT, KICK_B2, KICK_E2, 0, transistor },   /* Q9 */ \
	{ ARC_OHMS, KICK_OUT, KICK_SUPPLY, 0, 10 * K, NULL },     /* R55 */ \
	{ ARC_OHMS, KICK_E2, NOTHING, 0, 10 * K, NULL },          /* R57 */ \
	{ ARC_FARADS, KICK_E2, KICK_5, 0, 4.7 * U, NULL },        /* C32 */ \
	{ ARC_OHMS, KICK_5, NOTHING, 0, 3.9 * K, NULL },          /* R58 */ \
}
static const struct ArcPart kickParts[2][2][20] = { { KICK(22 * N, 47 * N), KICK(33 * N, 68 * N) }, { KICK(47 * N, 68 * N), KICK(68 * N, 68 * N) } };  // (as MAME)
#define PUSHED (HIGH * 420 / 550)    // V, with R45's 420 ohms on a TTL output

// --- The crowd: noise through three gates into an amplifier that lets a small band around 590 Hz through; the tackle's edges set it ringing ---

enum { CROWD_1 = 1, CROWD_2, CROWD_3, CROWD_PING, CROWD_BIAS, CROWD_SUM, CROWD_MINUS, CROWD_OUT };
static const struct ArcPart crowdParts[] = {
	{ ARC_OHMS, CROWD_1, CROWD_SUM, 0, 420 * K, NULL },       // R33 (200 kilohms more in each of the three than the schematic, as MAME has them)
	{ ARC_OHMS, CROWD_2, CROWD_SUM, 0, 300 * K, NULL },       // R34
	{ ARC_OHMS, CROWD_3, CROWD_SUM, 0, 256 * K, NULL },       // R36
	{ ARC_OHMS, CROWD_SUM, NOTHING, 0, 1 * K, NULL },         // R35
	{ ARC_FARADS, CROWD_PING, CROWD_SUM, 0, 100 * N, NULL },  // C23
	{ ARC_FARADS, CROWD_SUM, CROWD_MINUS, 0, 22 * N, NULL },  // C22
	{ ARC_FARADS, CROWD_SUM, CROWD_OUT, 0, 10 * N, NULL },    // C21
	{ ARC_OHMS, CROWD_OUT, CROWD_MINUS, 0, 330 * K, NULL },   // R47
	{ ARC_AMPLIFIER, CROWD_OUT, CROWD_BIAS, CROWD_MINUS, 1 * M, NULL },  // C8, an LM324
};

// --- Where all meet, at a transistor that shorts them for silence, and what MAME has put behind it against the tone's frequencies above 12 kHz ---

enum { MIX_TONE = 1, MIX_WHISTLE, MIX_CROWD, MIX_KICKS, MIX_STOPPED = MIX_KICKS + 2, MIX_SAVED, MIX_SILENCE, MIX_BASE, MIX_OUT };
#define COUPLED(from, farads, ohms) { ARC_FARADS, from, MIX_OUT + from, 0, farads, NULL }, { ARC_OHMS, MIX_OUT + from, MIX_OUT, 0, ohms, NULL }
#define MIX(kicks) { \
	COUPLED(MIX_TONE, 100 * N, 220 * K), COUPLED(MIX_WHISTLE, 1 * U, 220 * K), COUPLED(MIX_CROWD, 10 * N, 100 * K), COUPLED(MIX_KICKS, 1 * U, kicks), \
	COUPLED(MIX_KICKS + 1, 1 * U, kicks), COUPLED(MIX_STOPPED, 1 * U, 100 * K), COUPLED(MIX_SAVED, 1 * U, 100 * K), \
	{ ARC_OHMS, MIX_SILENCE, MIX_BASE, 0, 2.2 * K, NULL },    /* R_OUT */ \
	{ ARC_NPN, MIX_OUT, MIX_BASE, NOTHING, 0, transistor },   /* Q_OUT */ \
}
static const struct ArcPart mixParts[2][16] = { MIX(20 * K), MIX(10 * K) };  // (as MAME)

enum { LAST_IN = 1, LAST_1, LAST_2, LAST_3, LAST_OUT };
static const struct ArcPart lastParts[] = {
	{ ARC_OHMS, LAST_IN, LAST_1, 0, 9.1 * K, NULL }, { ARC_FARADS, LAST_1, NOTHING, 0, 1.5 * N, NULL },
	{ ARC_OHMS, LAST_1, LAST_2, 0, 91 * K, NULL }, { ARC_FARADS, LAST_2, LAST_OUT, 0, 680 * P, NULL },
	{ ARC_OHMS, LAST_2, LAST_3, 0, 27 * K, NULL }, { ARC_FARADS, LAST_3, NOTHING, 0, 100 * P, NULL },
	{ ARC_AMPLIFIER, LAST_OUT, LAST_3, LAST_OUT, 1 * M, NULL },
};

enum Circuit { FIRST_KICK, SECOND_KICK, CROWD, MIXER, LAST, CIRCUITS };
struct Timer {                       // half a 556
	double volts;                    // its capacitor's
	uint8_t high;                    // it charges it, and its output is high
	uint8_t spare[7];
};
struct Slide {                       // the circuits of the ball that is stopped or saved, each around a comparator
	double store, swing, edge;       // V: what the pin fills, and what goes up and down between that and `edge`
	uint8_t high;
	uint8_t spare[7];
};
static struct {
	struct ArcNodalState circuit[CIRCUITS];
	struct Timer trill, pitch;       // the whistle's
	struct Timer hold, ping;         // the tackle's
	struct Slide stopped, saved;
	double kick[2], before[2];       // the kicks' voltages in this sample and in the last
	double slow;                     // the output's mean
	double half;                     // of a sample: its first step
	uint32_t toneLeft, noiseLeft;    // until their next clock
	uint32_t still[2];               // samples since a kick's pin moved
	uint16_t noise;                  // the two 74LS164s
	uint8_t count, tone;             // the tone's counters, and its flip-flop
	uint8_t trills;                  // of the whistle, after its pin has fallen: eight, and it is silent
	uint8_t sounds, start, lines;    // the pins
} sound;
static struct ArcNodal made[CIRCUITS];
static struct {
	int64_t frame;                   // ticks
	double step;                     // s
	uint32_t units, toneClock, noiseClock;
	double timerHigh;                // V
	double hum;                      // what the output's mean moves in a sample
	double holds;                    // what the tackle's capacitor keeps of what it lacks to 5 V, in a step
	unsigned at;                     // steps of this frame that are done
	int32_t out[DRIBLE_SAMPLES];
} hw;

// --- The tone, and the crowd's noise ---

enum { UNITS = 161, TICKS_SECOND = 5000000, TONE_HERTZ = 40000 };
#define NOISE_HERTZ 5533.8           // a 7414 with 1 kilohm (R32) and 100 nF (C20) around it: 32.8 us up from 0.9 V to 1.7, 147.9 us down

// Two 74161s count up from what the port has. At 255 they begin again, and turn a flip-flop over.
static double tone(void) {
	uint32_t left = hw.units, high = 0;
	while (left) {
		uint32_t const now = left < sound.toneLeft ? left : sound.toneLeft;
		high += sound.tone ? now : 0;
		left -= now, sound.toneLeft -= now;
		if (!sound.toneLeft) {
			sound.toneLeft = hw.toneClock;
			sound.tone ^= sound.count == 255;
			sound.count = sound.count == 255 ? sound.start : (uint8_t) (sound.count + 1);
		}
	}
	return LOW + (HIGH - LOW) * high / hw.units;
}

static double noise(void) {
	uint32_t left = hw.units, high = 0;
	while (left) {
		uint32_t const now = left < sound.noiseLeft ? left : sound.noiseLeft;
		high += sound.noise >> 15 ? now : 0;
		left -= now, sound.noiseLeft -= now;
		if (!sound.noiseLeft) {
			sound.noiseLeft = hw.noiseClock;
			sound.noise = (uint16_t) (sound.noise << 1 | (~(sound.noise ^ sound.noise >> 14) & 1));
		}
	}
	return LOW + (HIGH - LOW) * high / hw.units;
}

// --- The 556s ---

#define THIRD (SUPPLY_VOLTS / 3)
#define EMPTIES 20.0                 // ohms, of the transistor that empties the capacitor
struct Way {                         // where a capacitor's voltage goes to, and what of the difference is left after a time constant and after a step
	double to, time, keeps;
};
static struct Way trillUp, trillDown, pitchUp, pitchDown, pingUp, pingDown;

static struct Way way(double farads, double siemens, double amperes) {  // of all that goes to the capacitor, with it at 0 V
	double const time = farads / siemens;
	return (struct Way) { amperes / siemens, time, arcExp(-hw.step / time) };
}

// One step of a timer whose two inputs are both at its capacitor: what share of it the output is high. falls counts how often it falls.
static double timerStep(struct Timer* t, const struct Way* up, const struct Way* down, uint8_t* falls) {
	double left = hw.step, high = 0;
	t->high |= t->volts < THIRD;
	for (unsigned turns = 0; turns < 8; turns++) {
		const struct Way* const w = t->high ? up : down;
		double const edge = t->high ? 2 * THIRD : THIRD, from = t->volts - w->to;
		double const then = w->to + from * (left == hw.step ? w->keeps : arcExp(-left / w->time));
		if (t->high ? then < edge : then > edge) {
			t->volts = then;
			high += t->high ? left : 0;
			break;
		}
		double const takes = w->time * arcLog(from / (edge - w->to)), now = takes < 0 ? 0 : takes > left ? left : takes;
		high += t->high ? now : 0;
		*falls = (uint8_t) (*falls + t->high);
		t->volts = edge, t->high ^= 1, left -= now;
	}
	return high / hw.step;
}

static void timerReset(struct Timer* t, const struct Way* down) {
	t->high = 0;
	t->volts = down->to + (t->volts - down->to) * down->keeps;
}

// A timer that goes up and down 47 times a second bends another's pitch between 3 and 5 kHz. Both go on for eight turns after the pin has fallen.
static double whistle(void) {
	sound.trills = sound.sounds & WHISTLE ? 0 : sound.trills;
	pitchUp.to = (SUPPLY_VOLTS / (86 * K) + sound.trill.volts / (100 * K)) * (pitchUp.time / (2.2 * N));
	pitchDown.to = sound.trill.volts / (100 * K) * (pitchDown.time / (2.2 * N));
	if (sound.trills >= 8) {
		timerReset(&sound.trill, &trillDown);
		timerReset(&sound.pitch, &pitchDown);
		return 0;
	}
	uint8_t turns = 0;
	trillUp.to = (SUPPLY_VOLTS / (6.8 * K) + sound.pitch.volts / (100 * K)) * (trillUp.time / (4.2 * U));
	timerStep(&sound.trill, &trillUp, &trillDown, &turns);
	sound.trills = (uint8_t) (sound.trills + turns);
	return hw.timerHigh * timerStep(&sound.pitch, &pitchUp, &pitchDown, &turns);
}

// The pin's fall starts one of 110 ms, and that another, which is high but for a moment every 33 ms.
static double tackle(void) {
	bool const asked = !(sound.sounds & TACKLE);
	sound.hold.high |= asked;
	sound.hold.volts = sound.hold.high ? SUPPLY_VOLTS - (SUPPLY_VOLTS - sound.hold.volts) * hw.holds : 0;
	sound.hold.high = sound.hold.volts < 2 * THIRD ? sound.hold.high : asked;
	if (!sound.hold.high) {
		timerReset(&sound.ping, &pingDown);
		return 0;
	}
	uint8_t turns = 0;
	return hw.timerHigh * timerStep(&sound.ping, &pingUp, &pingDown, &turns);
}

// --- The comparators: an LM339's half with a capacitor that it fills and empties. Its other input is at a second one, which the pin fills through a BC309
// and which leaks: the lower that is, the shorter each turn. A diode holds that input down as long as the output is low. ---

#define FULL (SUPPLY_VOLTS - 0.05)
#define SINKS 0.09                   // V, of an output that is low
#define DIODE_AMPERES 2.52e-9        // 1N914
#define DIODE_VOLTS (1.752 * 0.02585)

// The output's state after the step. leak: from the store to ground, in: from it to the comparator
static bool slideStep(struct Slide* s, bool filled, double farads, double leak, double in, double up, double down) {
	if (filled) {
		s->store = FULL;
	} else if (s->store > 0) {
		s->store -= hw.step / farads * (s->store / leak + (s->high ? 0 : (s->store - s->edge) / in));
		s->store = s->store < 1e-6 ? 0 : s->store;
	}
	if (s->store <= SINKS) {
		s->high = 0, s->edge = s->store;
	} else {
		double const least = in * DIODE_AMPERES, over = s->store - s->edge + least;
		double const far = s->edge - SINKS - DIODE_VOLTS * arcLog(over / least);
		s->edge -= far / (1 + DIODE_VOLTS / over);
		s->edge = s->edge < SINKS ? SINKS : s->edge > s->store ? s->store : s->edge;
	}
	s->swing += hw.step * (s->high ? up : down);
	s->swing = s->swing < 0 ? 0 : s->swing > SUPPLY_VOLTS ? SUPPLY_VOLTS : s->swing;
	s->high = s->high ? s->swing <= s->store : s->swing < s->edge && s->store > SINKS;
	return s->high;
}

static double stopped(void) {        // heard at the comparator's output
	double const volts = sound.stopped.swing;
	bool const high = slideStep(&sound.stopped, !(sound.sounds & STOPPED), 1 * U, 150 * K, 160 * K, (SUPPLY_VOLTS - volts) / (12.2 * K * (1 * U)),
		(SINKS - volts) / (10 * K * (1 * U)));
	return high ? (SUPPLY_VOLTS * 10 + sound.stopped.swing * 2.2) / 12.2 : SINKS;
}

static double saved(void) {          // and at the capacitor, which a 2N3819 fills and empties: with 1 mA to V2 and a threshold of -3 V, as MAME has it
	double const volts = sound.saved.swing, lacks = SUPPLY_VOLTS - volts, over = volts - SINKS > 0 ? volts - SINKS : 0, ohms = 2.2 * K, gain = 1e-3;
	double const middle = 3 + 1 / (ohms * gain), across = sqrt(middle * middle + 2 * lacks / (ohms * gain)) - middle;
	double const out = over > 3 ? gain * 4.5 : gain * over * (3 - over / 2);
	slideStep(&sound.saved, !(sound.lines & SAVED), 2.2 * U, 220 * K, 150 * K, (lacks - across) / ohms / (1 * U), -out / (1 * U));
	return sound.saved.swing;
}

// --- Running ---

enum { AT_REST = 5 * 48000 };        // samples, after which a kick has come to rest

static void kicks(void) {            // for the sample that begins
	for (unsigned i = 0; i < 2; i++) {
		double const in[] = { sound.sounds & (i ? KICK_B : KICK_A) ? PUSHED : LOW, SUPPLY_VOLTS };
		sound.before[i] = sound.kick[i];
		if (sound.still[i] < AT_REST) {
			arcNodalStep(&made[FIRST_KICK + i], &sound.circuit[FIRST_KICK + i], in, &sound.kick[i]);
			sound.still[i]++;
		}
	}
}

static void step(void) {
	bool const second = hw.at % PARTS;
	if (!second) {
		kicks();
	}
	double const hiss = noise(), crowdIn[] = { sound.sounds & CROWD_B ? hiss : LOW, sound.sounds & CROWD_M ? hiss : LOW, sound.sounds & CROWD_A ? hiss : LOW,
		tackle(), SUPPLY_VOLTS };
	double in[MIX_SILENCE], out;
	arcNodalStep(&made[CROWD], &sound.circuit[CROWD], crowdIn, &in[MIX_CROWD - 1]);
	in[MIX_TONE - 1] = tone();
	in[MIX_WHISTLE - 1] = whistle();
	for (unsigned i = 0; i < 2; i++) {
		in[MIX_KICKS - 1 + i] = second ? sound.kick[i] : (sound.before[i] + sound.kick[i]) / 2;
	}
	in[MIX_STOPPED - 1] = stopped();
	in[MIX_SAVED - 1] = saved();
	in[MIX_SILENCE - 1] = sound.lines & SILENCE ? HIGH : LOW;
	arcNodalStep(&made[MIXER], &sound.circuit[MIXER], in, &out);
	arcNodalStep(&made[LAST], &sound.circuit[LAST], &out, &out);
	if (second) {
		double const all = (sound.half + out) / PARTS;
		sound.slow += (all - sound.slow) * hw.hum;
		hw.out[hw.at / PARTS] = (int32_t) floor((all - sound.slow) * 32768 + 0.5);
	}
	sound.half = out;
	hw.at++;
}

void dribleSoundTo(int64_t now) {
	int64_t const to = now * STEPS / hw.frame;
	while (hw.at < STEPS && hw.at < to) {
		step();
	}
}

void dribleSoundPins(uint8_t sounds, uint8_t start, uint8_t lines) {
	uint8_t const moved = sounds ^ sound.sounds;
	sound.still[0] = moved & KICK_A ? 0 : sound.still[0], sound.still[1] = moved & KICK_B ? 0 : sound.still[1];
	sound.sounds = sounds, sound.start = start, sound.lines = lines;
}

void dribleSoundFrame(int32_t* sums) {
	dribleSoundTo(hw.frame);
	for (unsigned i = 0; i < DRIBLE_SAMPLES; i++) {
		sums[2 * i] = sums[2 * i + 1] = hw.out[i] * 256;
	}
	hw.at = 0;
}

// --- Loading ---

static const struct ArcPart* partsOf(enum Circuit which, unsigned* count, unsigned* driven, uint8_t* seen) {
	bool const mame = arcMameLike;
	static const struct {
		uint8_t count, driven, seen;
	} are[CIRCUITS] = {
		{ COUNT(kickParts[0][0]), KICK_SUPPLY, KICK_OUT }, { COUNT(kickParts[0][0]), KICK_SUPPLY, KICK_OUT }, { COUNT(crowdParts), CROWD_BIAS, CROWD_OUT },
		{ COUNT(mixParts[0]), MIX_SILENCE, MIX_OUT }, { COUNT(lastParts), LAST_IN, LAST_OUT },
	};
	*count = are[which].count, *driven = are[which].driven, *seen = are[which].seen;
	return which <= SECOND_KICK ? kickParts[mame][which] : which == CROWD ? crowdParts : which == MIXER ? mixParts[mame] : lastParts;
}

static double rateOf(enum Circuit which) {
	return (which <= SECOND_KICK ? 1.0 : PARTS) / (hw.step * PARTS);
}

static bool make(void) {
	for (unsigned i = 0; i < CIRCUITS; i++) {
		unsigned count, driven;
		uint8_t seen[ARC_NODAL_SEEN] = { 0 };
		const struct ArcPart* const parts = partsOf(i, &count, &driven, &seen[0]);
		if (!arcNodalMake(&made[i], parts, count, driven, seen, rateOf(i))) {
			return false;
		}
	}
	hw.timerHigh = arcMameLike ? SUPPLY_VOLTS : 3.75;
	return true;
}

static double bounded(double v, double most) {  // (false for what isn't a number, too)
	return v >= 0 && v <= most ? v : 0;
}

static void loaded(void) {
	for (unsigned i = 0; i < CIRCUITS; i++) {
		arcNodalLoaded(&sound.circuit[i]);
	}
	struct Timer* const timers[] = { &sound.trill, &sound.pitch, &sound.hold, &sound.ping };
	for (unsigned i = 0; i < COUNT(timers); i++) {
		timers[i]->volts = bounded(timers[i]->volts, SUPPLY_VOLTS), timers[i]->high &= 1;
	}
	struct Slide* const slides[] = { &sound.stopped, &sound.saved };
	for (unsigned i = 0; i < COUNT(slides); i++) {
		struct Slide* const s = slides[i];
		s->store = bounded(s->store, SUPPLY_VOLTS), s->swing = bounded(s->swing, SUPPLY_VOLTS), s->edge = bounded(s->edge, s->store);
		s->high &= 1;
	}
	for (unsigned i = 0; i < 2; i++) {
		sound.kick[i] = fabs(sound.kick[i]) < 100 ? sound.kick[i] : 0, sound.before[i] = fabs(sound.before[i]) < 100 ? sound.before[i] : 0;
		sound.still[i] = sound.still[i] > AT_REST ? AT_REST : sound.still[i];
	}
	sound.slow = fabs(sound.slow) < 100 ? sound.slow : 0, sound.half = fabs(sound.half) < 100 ? sound.half : 0;
	sound.toneLeft = sound.toneLeft && sound.toneLeft <= hw.toneClock ? sound.toneLeft : hw.toneClock;
	sound.noiseLeft = sound.noiseLeft && sound.noiseLeft <= hw.noiseClock ? sound.noiseLeft : hw.noiseClock;
	sound.tone &= 1;
	hw.at = 0;
}

bool dribleSoundLoad(int64_t ticks) {
	memset(&hw, 0, sizeof(hw));
	hw.frame = ticks, hw.step = (double) ticks / TICKS_SECOND / STEPS;
	// (in a unit of which both a step and the tone's clock have a whole number)
	hw.units = (uint32_t) (ticks * UNITS / STEPS), hw.toneClock = TICKS_SECOND / TONE_HERTZ * UNITS, hw.noiseClock = (uint32_t) (TICKS_SECOND * (double) UNITS / NOISE_HERTZ);
	hw.hum = 1 - arcExp(-6.28318530717958647693 * 5 * hw.step * PARTS);
	hw.holds = arcExp(-hw.step / (1 * M * (0.1 * U)));                   // R38, C25
	double const link = 1 / (100 * K);                                   // R3, between the whistle's two
	trillUp = way(4.2 * U, 1 / (6.8 * K) + link, 0), trillDown = way(4.2 * U, 1 / EMPTIES, SUPPLY_VOLTS / (6.8 * K));  // R1, C42
	pitchUp = way(2.2 * N, 1 / (86 * K) + link, 0), pitchDown = way(2.2 * N, 1 / (47 * K + EMPTIES) + link, 0);        // R2 and R4, C2
	pingUp = way(0.47 * U, 1 / (100 * K), SUPPLY_VOLTS / (100 * K)), pingDown = way(0.47 * U, 1 / EMPTIES, 0);          // R39, C26
	arcStatePart(&sound, sizeof(sound), loaded);
	return make();
}

void dribleSoundMode(void) {
	make();
}

void dribleSoundPower(void) {
	memset(&sound, 0, sizeof(sound));
	sound.toneLeft = hw.toneClock, sound.noiseLeft = hw.noiseClock;
	sound.sounds = sound.start = sound.lines = 0xFF;     // (the ports let go of the pins)
	static const double at[CIRCUITS][MIX_SILENCE] = { { PUSHED, SUPPLY_VOLTS }, { PUSHED, SUPPLY_VOLTS }, { LOW, LOW, LOW, 0, SUPPLY_VOLTS } };
	for (unsigned i = 0; i < CROWD + 1; i++) {
		unsigned count, driven;
		uint8_t seen;
		const struct ArcPart* const parts = partsOf(i, &count, &driven, &seen);
		arcNodalRest(&sound.circuit[i], parts, count, driven, rateOf(i), at[i]);
	}
	double rest[MIX_SILENCE] = { LOW, 0, SUPPLY_VOLTS, 0, 0, SINKS, 0, HIGH };
	for (unsigned i = 0; i < 2; i++) {
		arcNodalStep(&made[FIRST_KICK + i], &sound.circuit[FIRST_KICK + i], at[i], &sound.kick[i]);
		rest[MIX_KICKS - 1 + i] = sound.before[i] = sound.kick[i];
	}
	unsigned count, driven;
	uint8_t seen;
	const struct ArcPart* const parts = partsOf(MIXER, &count, &driven, &seen);
	arcNodalRest(&sound.circuit[MIXER], parts, count, driven, rateOf(MIXER), rest);
	hw.at = 0;
}
