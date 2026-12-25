/* Copyright (c) Peter Trauner, Mathis Rosenhauer
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's machine/6522via.cpp (BSD-3-Clause), and MOS's MCS6522 data sheet. */

#include "via6522.h"

#include <string.h>

#define NEVER INT64_MAX
enum { LATE = 3 };                                   // clocks from a timer's end to its interrupt
enum { ASKS_SHIFT = 4, ASKS_SECOND = 0x20, ASKS_FIRST = 0x40, ASKS_ANY = 0x80 };  // flags; the lines' are below
enum { MODE_HOLDS = 1, MODE_PULSES = 0x20, MODE_ROUND = 0x40, MODE_SEVENTH = 0x80 };
enum { ACROSS = 16 };                                // a frame's worth of a timer that has run out: how far back its end may be, as a power of two

// Each port's lines have four bits of the register: the first line's rising edge counts, then three for the second's way of working
static unsigned edges(const struct Via6522* v, unsigned port) {
	return v->edges >> port * 4 & 15;
}
static uint8_t firstFlag(unsigned port) {
	return port ? 0x10 : 2;
}
static uint8_t secondFlag(unsigned port) {
	return port ? 8 : 1;
}
static uint8_t timerFlag(unsigned timer) {
	return timer ? ASKS_SECOND : ASKS_FIRST;
}
static bool goesOut(const struct Via6522* v, unsigned port) {
	return edges(v, port) & 8;
}

static void lineSet(struct Via6522* v, const struct Via6522Bus* b, unsigned port, bool high) {
	if (v->line[port] != high) {
		v->line[port] = high;
		if (b->line) {
			b->line(port, high);
		}
	}
}

static uint8_t driven(const struct Via6522* v, unsigned port) {
	return (uint8_t) (v->direction[port] | (port && v->mode & MODE_SEVENTH ? 0x80 : 0));
}
static uint8_t putOut(const struct Via6522* v, unsigned port) {
	unsigned const pins = (v->out[port] & v->direction[port]) | (~v->direction[port] & 0xFFu);
	return (uint8_t) (port && v->mode & MODE_SEVENTH ? (pins & 0x7F) | v->seventh << 7 : pins);
}
static void outSet(const struct Via6522* v, const struct Via6522Bus* b, unsigned port) {
	if (b->out) {
		b->out(port, putOut(v, port), driven(v, port));
	}
}
static uint8_t pins(const struct Via6522* v, const struct Via6522Bus* b, unsigned port) {
	unsigned const in = b->in && driven(v, port) != 0xFF ? b->in(port) : 0xFF, own = driven(v, port);
	return (uint8_t) ((in & ~own) | (putOut(v, port) & own));
}

static void portRead(struct Via6522* v, const struct Via6522Bus* b, unsigned port, bool writes) {  // or written: it has the data now
	v->flags &= (uint8_t) ~firstFlag(port);
	if ((edges(v, port) & 0x0A) != 2) {              // (or an edge of the second line counts by itself)
		v->flags &= (uint8_t) ~secondFlag(port);
	}
	if ((edges(v, port) & 0x0C) == 8 && (!port || writes)) {
		lineSet(v, b, port, false);
		if (edges(v, port) & 2) {
			lineSet(v, b, port, true);               // (after a clock, which nobody on these boards could tell)
		}
	}
}

// --- Timers ---

static uint16_t count(const struct Via6522* v, unsigned timer, int64_t now) {
	int64_t const left = v->runsOut[timer] - now;
	return (uint16_t) (v->runs[timer] ? left - (timer ? 0 : LATE) : left - 1);
}

static bool pulses(const struct Via6522* v) {
	return v->mode & MODE_PULSES;
}

void via6522To(struct Via6522* v, const struct Via6522Bus* b, int64_t now) {
	for (unsigned t = 0; t < 2; t++) {
		while (v->runs[t] && !(t && pulses(v)) && v->runsOut[t] <= now) {
			v->flags |= timerFlag(t);
			if (!t && v->mode & MODE_ROUND) {
				v->runsOut[t] += v->start[t] + LATE;
				v->seventh ^= v->start[t] != 0;
			} else {
				v->runs[t] = 0;
				v->seventh = t ? v->seventh : 1;
			}
			if (!t && v->mode & MODE_SEVENTH) {
				outSet(v, b, 1);
			}
		}
	}
}

int64_t via6522Next(const struct Via6522* v) {
	int64_t const first = v->runs[0] ? v->runsOut[0] : NEVER, second = v->runs[1] && !pulses(v) ? v->runsOut[1] : NEVER;
	return first < second ? first : second;
}

void via6522Pulse(struct Via6522* v) {               // (while it counts pulses, the place is how many are left)
	if (pulses(v)) {
		if (!v->runsOut[1]) {
			v->flags |= v->runs[1] ? ASKS_SECOND : 0;
			v->runs[1] = 0;
		}
		v->runsOut[1] = (v->runsOut[1] - 1) & 0xFFFF;
	}
}

static void begins(struct Via6522* v, unsigned timer, int64_t now) {
	v->flags &= (uint8_t) ~timerFlag(timer);
	v->runs[timer] = 1;
	v->runsOut[timer] = timer && pulses(v) ? v->start[1] : now + v->start[timer] + LATE;
}

// --- Its registers ---

uint8_t via6522Read(struct Via6522* v, const struct Via6522Bus* b, unsigned at, int64_t now) {
	via6522To(v, b, now);
	at &= 15;
	switch (at) {
	case 0: case 1: case 15: {
		unsigned const port = !at;
		uint8_t const data = v->mode & MODE_HOLDS << port && v->flags & firstFlag(port) ? v->held[port] : pins(v, b, port);
		if (at != 15) {
			portRead(v, b, port, false);
		}
		return data;
	}
	case 2: case 3: return v->direction[at == 2];
	case 4: case 5: case 8: case 9: {
		unsigned const timer = at >= 8;
		if (!(at & 1)) {
			v->flags &= (uint8_t) ~timerFlag(timer);
		}
		uint16_t const stands = timer && pulses(v) ? (uint16_t) v->runsOut[1] : count(v, timer, now);
		return (uint8_t) (at & 1 ? stands >> 8 : stands);
	}
	case 6: return (uint8_t) v->start[0];
	case 7: return (uint8_t) (v->start[0] >> 8);
	case 10:
		v->flags &= (uint8_t) ~ASKS_SHIFT;
		return v->shift;
	case 11: return v->mode;
	case 12: return v->edges;
	case 13: return (uint8_t) (v->flags | (via6522Asks(v) ? ASKS_ANY : 0));
	default: return v->asks | 0x80;
	}
}

static void modeWrite(struct Via6522* v, const struct Via6522Bus* b, uint8_t data, int64_t now) {
	uint16_t const stands = count(v, 0, now);
	bool const pulsed = pulses(v);
	uint16_t const second = pulsed ? (uint16_t) v->runsOut[1] : count(v, 1, now);
	v->mode = data;
	if (pulsed != pulses(v)) {
		v->runsOut[1] = pulses(v) ? second : now + second + LATE;
	}
	if (data & MODE_ROUND) {
		v->runs[0] = 1, v->runsOut[0] = now + stands + LATE;
	}
	outSet(v, b, 1);
}

void via6522Write(struct Via6522* v, const struct Via6522Bus* b, unsigned at, uint8_t data, int64_t now) {
	via6522To(v, b, now);
	at &= 15;
	switch (at) {
	case 0: case 1: case 15: {
		unsigned const port = !at;
		v->out[port] = data;
		if (v->direction[port]) {
			outSet(v, b, port);
		}
		if (at != 15) {
			portRead(v, b, port, true);
		}
		break;
	}
	case 2: case 3:
		if (v->direction[at == 2] != data) {
			v->direction[at == 2] = data;
			outSet(v, b, at == 2);
		}
		break;
	case 4: case 6: v->start[0] = (uint16_t) ((v->start[0] & 0xFF00) | data); break;
	case 5: case 7:
		v->start[0] = (uint16_t) ((v->start[0] & 0xFF) | data << 8);
		v->flags &= (uint8_t) ~ASKS_FIRST;
		if (at == 5) {
			begins(v, 0, now);
			v->seventh = 0;
			if (v->mode & MODE_SEVENTH) {
				outSet(v, b, 1);
			}
		}
		break;
	case 8: v->start[1] = (uint16_t) ((v->start[1] & 0xFF00) | data); break;
	case 9:
		v->start[1] = (uint16_t) ((v->start[1] & 0xFF) | data << 8);
		begins(v, 1, now);
		break;
	case 10:
		v->shift = data;
		v->flags &= (uint8_t) ~ASKS_SHIFT;
		break;
	case 11: modeWrite(v, b, data, now); break;
	case 12:
		v->edges = data;
		for (unsigned port = 0; port < 2; port++) {
			if ((edges(v, port) & 0x0C) == 0x0C) {
				lineSet(v, b, port, edges(v, port) & 2);
			}
		}
		break;
	case 13: v->flags &= (uint8_t) ~data; break;
	default: v->asks = (uint8_t) (data & 0x80 ? v->asks | (data & 0x7F) : v->asks & ~data); break;
	}
}

// --- Its lines ---

void via6522First(struct Via6522* v, const struct Via6522Bus* b, unsigned port, bool high) {
	if (v->first[port] != high) {
		v->first[port] = high;
		if (high == (edges(v, port) & 1)) {
			v->held[port] = v->flags & firstFlag(port) ? v->held[port] : pins(v, b, port);
			v->flags |= firstFlag(port);
			if (goesOut(v, port) && !(edges(v, port) & 6)) {
				lineSet(v, b, port, true);
			}
		}
	}
}

void via6522Second(struct Via6522* v, unsigned port, bool high) {
	if (v->second[port] != high) {
		v->second[port] = high;
		if (!goesOut(v, port) && high == (edges(v, port) >> 2 & 1)) {
			v->flags |= secondFlag(port);
		}
	}
}

bool via6522Asks(const struct Via6522* v) {
	return v->flags & v->asks & 0x7F;
}

// --- A board's calls ---

void via6522Reset(struct Via6522* v, const struct Via6522Bus* b) {
	for (unsigned port = 0; port < 2; port++) {
		v->out[port] = v->direction[port] = v->held[port] = 0;
		v->runs[port] = 0;
	}
	v->mode = v->edges = v->flags = v->asks = 0;
	v->seventh = 1;
	outSet(v, b, 0);
	outSet(v, b, 1);
	for (unsigned port = 0; port < 2; port++) {
		v->line[port] = 0;
		lineSet(v, b, port, true);
	}
}

void via6522Power(struct Via6522* v) {
	memset(v, 0, sizeof(*v));
	v->start[0] = 0xB5F3, v->start[1] = 0xFFFF;      // (as they were found in one)
	v->line[0] = v->line[1] = 1, v->seventh = 1;
}

void via6522Frame(struct Via6522* v, int64_t clocks) {
	for (unsigned t = 0; t < 2; t++) {
		if (!(t && pulses(v))) {
			v->runsOut[t] -= clocks;
			while (!v->runs[t] && v->runsOut[t] < -(1 << ACROSS)) {
				v->runsOut[t] += 1 << ACROSS;        // (the same count)
			}
		}
	}
}

void via6522Loaded(struct Via6522* v) {
	for (unsigned t = 0; t < 2; t++) {
		if (v->runsOut[t] < -(1 << ACROSS) || v->runsOut[t] > (1 << ACROSS) + LATE) {
			v->runsOut[t] = 0;
		}
		if (t && pulses(v)) {
			v->runsOut[t] &= 0xFFFF;
		}
		v->runs[t] &= 1, v->first[t] &= 1, v->second[t] &= 1, v->line[t] &= 1;
	}
	v->seventh &= 1;
}
