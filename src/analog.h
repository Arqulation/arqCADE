/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// Capacitors that charge through resistors, and the 555 timers made of them, for the noises that boards made without a sound chip. A board takes
// steps of a rate of its own; voltages are whole numbers, so that every machine gets the same.

#ifndef ARQCADE_ANALOG_H
#define ARQCADE_ANALOG_H

#include <stdbool.h>
#include <stdint.h>

enum { ARC_VOLT = 1 << 24 };
#define ARC_VOLTS(v) ((int32_t) ((v) * ARC_VOLT + 0.5))

// How much of its way a capacitor goes in one step, of 2^30
int32_t arcRcPart(double ohms, double farads, double hertz);
static inline int32_t arcRcStep(int32_t volts, int32_t to, int32_t part) {
	return volts + (int32_t) (((int64_t) to - volts) * part / (1 << 30));
}
// What a capacitor in the way lets through, when a resistor behind it pulls to a level: cap is the voltage across it
static inline int32_t arcThrough(int32_t* cap, int32_t in, int32_t level, int32_t part) {
	int32_t const out = in - *cap;
	*cap = arcRcStep(*cap, in - level, part);
	return out;
}

// A 555 that goes to and fro by itself: its capacitor charges through both resistors and discharges through the second.
struct Arc555 {       // part of a board's state
	int32_t cap;
	uint8_t high;     // its output
	uint8_t spare[3];
};
struct Arc555Parts {
	int32_t up, down, supply;
};
void arc555Set(struct Arc555Parts* p, double first, double second, double farads, double supply, double hertz);
void arc555Power(struct Arc555* t);
// control: the voltage of its pin 5, where nothing is wired to it 2/3 of its supply
static inline bool arc555Step(struct Arc555* t, const struct Arc555Parts* p, int32_t control) {
	t->cap = arcRcStep(t->cap, t->high ? p->supply : 0, t->high ? p->up : p->down);
	t->high = t->cap >= control ? 0 : t->cap <= control / 2 ? 1 : t->high;
	return t->high;
}
void arc555Loaded(struct Arc555* t);

#endif
