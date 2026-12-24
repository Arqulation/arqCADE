/* Copyright (c) Aaron Giles, Nathan Woods
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's machine/6821pia.cpp (BSD-3-Clause), and Motorola's MC6821 data sheet. */

#include "pia.h"

#include <string.h>

// The control registers
enum {
	FIRST_ASKS = 0x01, FIRST_RISES = 0x02, DATA = 0x04,
	SECOND_ASKS = 0x08, SECOND_RISES = 0x10,                  // while the second line comes in
	LEVEL = 0x08, BY_HAND = 0x10,                             // while it goes out: as the program has it here, or else
	PULSE = 0x08,                                             // low for the hand shake, for one cycle or until the first line's edge
	OUT = 0x20, OF_PROGRAM = 0x3F, SECOND_FLAG = 0x40, FIRST_FLAG = 0x80,
};

bool piaLine(const struct Pia* p, unsigned port) {
	return !(p->control[port] & OUT) || p->out[port];
}

bool piaAsks(const struct Pia* p, unsigned port) {
	uint8_t const c = p->control[port], flags = p->flags[port];
	return (flags & FIRST_FLAG && c & FIRST_ASKS) || (flags & SECOND_FLAG && (c & (OUT | SECOND_ASKS)) == SECOND_ASKS);
}

uint8_t piaPins(const struct Pia* p, unsigned port) {
	return p->latch[port] | (uint8_t) ~p->direction[port];
}

static void asks(const struct PiaBus* b) {
	if (b->asks) {
		b->asks();
	}
}

static void level(struct Pia* p, const struct PiaBus* b, unsigned port, uint8_t control, bool high) {
	bool const was = piaLine(p, port);
	p->control[port] = control, p->out[port] = high;
	if (piaLine(p, port) != was && b->line) {
		b->line(port, !was);
	}
}

static bool shakes(const struct Pia* p, unsigned port) {
	return (p->control[port] & (OUT | BY_HAND)) == OUT;
}

static void shake(struct Pia* p, const struct PiaBus* b, unsigned port) {
	if (shakes(p, port)) {
		level(p, b, port, p->control[port], false);
		if (p->control[port] & PULSE) {
			level(p, b, port, p->control[port], true);
		}
	}
}

static void put(const struct Pia* p, const struct PiaBus* b, unsigned port) {
	if (b->out) {
		b->out(port, piaPins(p, port), p->direction[port]);
	}
}

uint8_t piaRead(struct Pia* p, const struct PiaBus* b, unsigned at) {
	unsigned const port = at >> 1 & 1;
	if (at & 1) {
		return p->control[port] | (p->flags[port] & (p->control[port] & OUT ? (uint8_t) ~SECOND_FLAG : 0xFF));
	} else if (!(p->control[port] & DATA)) {
		return p->direction[port];
	}
	uint8_t const driven = !port && b->open ? 0 : p->direction[port];
	uint8_t const data = (uint8_t) ((p->latch[port] & driven) | ((driven != 0xFF && b->in ? b->in(port) : 0xFF) & ~driven));
	if (p->flags[port]) {
		p->flags[port] = 0;
		asks(b);
	}
	if (!port) {
		shake(p, b, 0);
	}
	return data;
}

void piaWrite(struct Pia* p, const struct PiaBus* b, unsigned at, uint8_t data) {
	unsigned const port = at >> 1 & 1;
	if (at & 1) {
		uint8_t const c = data & OF_PROGRAM;
		level(p, b, port, c, !(c & BY_HAND) || c & LEVEL);
		asks(b);
	} else if (p->control[port] & DATA) {
		p->latch[port] = data;
		put(p, b, port);
		if (port) {
			shake(p, b, 1);
		}
	} else if (p->direction[port] != data) {
		p->direction[port] = data;
		put(p, b, port);
	}
}

void piaFirst(struct Pia* p, const struct PiaBus* b, unsigned port, bool high) {
	if (p->first[port] == high) {
		return;
	}
	p->first[port] = high;
	if (high == !!(p->control[port] & FIRST_RISES)) {
		p->flags[port] |= FIRST_FLAG;
		if (shakes(p, port) && !(p->control[port] & PULSE)) {
			level(p, b, port, p->control[port], true);
		}
		asks(b);
	}
}

void piaSecond(struct Pia* p, const struct PiaBus* b, unsigned port, bool high) {
	bool const edge = p->second[port] != high && high == !!(p->control[port] & SECOND_RISES) && !(p->control[port] & OUT);
	p->second[port] = high;
	if (edge) {
		p->flags[port] |= SECOND_FLAG;
		asks(b);
	}
}

void piaReset(struct Pia* p, const struct PiaBus* b) {
	for (unsigned port = 0; port < 2; port++) {
		p->latch[port] = p->direction[port] = p->flags[port] = 0;
		level(p, b, port, 0, true);
		put(p, b, port);
	}
	asks(b);
}

void piaPower(struct Pia* p) {
	memset(p, 0, sizeof(*p));
	p->first[0] = p->second[0] = 1, p->out[0] = p->out[1] = 1;  // (port A's pull themselves up)
}

void piaLoaded(struct Pia* p) {
	for (unsigned port = 0; port < 2; port++) {
		p->control[port] &= OF_PROGRAM, p->flags[port] &= FIRST_FLAG | SECOND_FLAG;
		p->first[port] &= 1, p->second[port] &= 1, p->out[port] &= 1;
	}
}
