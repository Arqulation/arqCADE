/* Copyright (c) Curt Coder, AJR
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's machine/i8155.cpp (BSD-3-Clause). */

#include "i8155.h"

#include <string.h>

enum { COUNT = 0x3FFF, EVEN = 0x3FFE, AGAIN = 0x4000, PULSE = 0x8000, LEAST = 2 };         // of the timer's 16 bits
enum { OUT_A = 0x01, OUT_B = 0x02, PINS_C = 0x0C, TIMER = 0xC0, STOP = 0x40, STOP_AFTER = 0x80, START = 0xC0 };  // of the command
enum { REACHED = 0x40, SIX = 0x3F };

void i8155Power(struct I8155* c) {
	memset(c, 0, sizeof(*c));
	c->at = c->pulse = INT64_MAX, c->output = 1;
}

static bool isOutput(const struct I8155* c, unsigned port) {
	return port == 0 ? c->command & OUT_A : port == 1 ? c->command & OUT_B : (c->command & PINS_C) == PINS_C;
}

static void level(struct I8155* c, const struct I8155Wiring* w, bool high) {
	if (c->output != high) {
		c->output = high;
		w->timer(high);
	}
}

static uint16_t counted(const struct I8155* c, int64_t now) {
	if (!c->runs) {
		return c->length;
	}
	unsigned const left = ((unsigned) (c->at - now) + 1) * 2, most = c->count & EVEN;
	return (uint16_t) ((c->count & ~COUNT) | (left < most ? left : most) | !c->second);
}

static void stop(struct I8155* c, const struct I8155Wiring* w) {
	c->runs = 0, c->at = c->pulse = INT64_MAX;
	level(c, w, true);
}

// The first half of an odd count takes the clock more.
static void start(struct I8155* c, const struct I8155Wiring* w, int64_t now) {
	c->count = c->length;
	if ((c->length & COUNT) < LEAST) {
		stop(c, w);
		return;
	}
	c->runs = 1, c->second = 0, c->pulse = INT64_MAX;
	c->at = now + (c->length & EVEN) / 2 + (c->length & 1);
	level(c, w, true);
}

static void halfOver(struct I8155* c, const struct I8155Wiring* w) {
	unsigned const half = (c->count & EVEN) / 2;
	if (!c->second) {
		c->second = 1;
		if (c->count & PULSE) {
			c->pulse = c->at + half - 1;
		} else {
			level(c, w, false);
		}
		c->at += half;
		return;
	}
	c->reached = 1;
	if (!(c->count & AGAIN) || (c->command & TIMER) == STOP_AFTER) {
		stop(c, w);
	} else {
		start(c, w, c->at);
	}
}

void i8155To(struct I8155* c, const struct I8155Wiring* w, int64_t now) {
	while (i8155Next(c) <= now) {
		if (c->pulse < c->at) {
			c->pulse = INT64_MAX;
			level(c, w, false);
		} else {
			halfOver(c, w);
		}
	}
}

int64_t i8155Next(const struct I8155* c) {
	return c->pulse < c->at ? c->pulse : c->at;
}

uint8_t i8155Read(struct I8155* c, const struct I8155Wiring* w, unsigned at, int64_t now) {
	enum { UNUSED_C = 0xC0 };
	unsigned const port = (at & 7) - I8155_A;
	uint8_t data = 0;
	switch (at & 7) {
	case I8155_COMMAND:
		data = c->reached ? REACHED : 0;
		c->reached = 0;
		break;
	case I8155_A: case I8155_B: case I8155_C:
		data = isOutput(c, port) ? c->latch[port] : w->in ? w->in(port) : 0xFF;
		data |= (at & 7) == I8155_C ? UNUSED_C : 0;
		break;
	case I8155_LOW: data = (uint8_t) counted(c, now); break;
	case I8155_HIGH: data = (uint8_t) (counted(c, now) >> 8); break;
	default: break;
	}
	return data;
}

static void commandWrite(struct I8155* c, const struct I8155Wiring* w, uint8_t data, int64_t now) {
	bool before[3];
	for (unsigned i = 0; i < 3; i++) {
		before[i] = isOutput(c, i);
	}
	c->command = data;
	for (unsigned i = 0; i < 3; i++) {
		if (!before[i] && isOutput(c, i)) {
			w->out(i, c->latch[i]);
		}
	}
	if ((data & TIMER) == STOP) {
		stop(c, w);
	} else if ((data & TIMER) == START && !c->runs) {  // (one that runs takes its new length when the count is over)
		start(c, w, now);
	}
}

void i8155Write(struct I8155* c, const struct I8155Wiring* w, unsigned at, uint8_t data, int64_t now) {
	unsigned const port = (at & 7) - I8155_A;
	switch (at & 7) {
	case I8155_COMMAND: commandWrite(c, w, data, now); break;
	case I8155_A: case I8155_B: case I8155_C:
		c->latch[port] = (at & 7) == I8155_C ? data & SIX : data;
		if (isOutput(c, port)) {
			w->out(port, c->latch[port]);
		}
		break;
	case I8155_LOW: c->length = (uint16_t) ((c->length & 0xFF00) | data); break;
	case I8155_HIGH: c->length = (uint16_t) ((c->length & 0xFF) | data << 8); break;
	default: break;
	}
}

void i8155Frame(struct I8155* c, int64_t clocks) {
	c->at -= c->at == INT64_MAX ? 0 : clocks, c->pulse -= c->pulse == INT64_MAX ? 0 : clocks;
}

void i8155Loaded(struct I8155* c) {
	c->runs = c->runs != 0, c->second = c->second != 0, c->output = c->output != 0, c->reached = c->reached != 0;
	if (!c->runs || (c->count & COUNT) < LEAST || c->at < -COUNT || c->at > COUNT) {
		c->runs = 0, c->at = c->pulse = INT64_MAX;
	}
	c->pulse = c->pulse < -COUNT ? INT64_MAX : c->pulse;
}
