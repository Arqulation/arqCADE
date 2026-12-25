/* Copyright (c) Curt Coder
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's machine/mos6530.cpp (BSD-3-Clause), and MOS's MCS6532 data sheet. */

#include "riot.h"

#include <string.h>

enum { TURN = 256 };  // counts from one time that the timer is at zero to the next

static void asks(const struct RiotBus* b) {
	if (b->asks) {
		b->asks();
	}
}

static void put(const struct Riot* r, const struct RiotBus* b, unsigned port) {
	if (b->out) {
		b->out(port, (uint8_t) (r->out[port] | ~r->direction[port]));
	}
}

static uint8_t seen(const struct Riot* r, unsigned port, uint8_t outside) {
	return (r->out[port] & r->direction[port]) | (outside & ~r->direction[port]);
}

static void edge(struct Riot* r, const struct RiotBus* b) {
	uint8_t const now = seen(r, 0, r->pins[0]) >> 7;
	if (now != r->last && now == r->rising && !r->edge) {
		r->edge = 1;
		asks(b);
	}
	r->last = now;
}

void riotTo(struct Riot* r, const struct RiotBus* b, int64_t now) {
	if (now < r->ends) {
		return;
	}
	if (!r->past) {
		r->past = 1, r->timer = 1;
		r->ended = r->ends;
		asks(b);
	}
	r->ends += ((now - r->ends) / TURN + 1) * TURN;
}

int64_t riotNext(const struct Riot* r) {
	return r->past ? INT64_MAX : r->ends;
}

static void start(struct Riot* r, uint8_t count, int64_t now) {
	r->past = 0;
	r->ends = now + 1 + ((int64_t) count << r->shift);
}

uint8_t riotRead(struct Riot* r, const struct RiotBus* b, unsigned at, int64_t now) {
	riotTo(r, b, now);
	if (!(at & 4)) {
		unsigned const port = at >> 1 & 1;
		return at & 1 ? r->direction[port] : seen(r, port, b->in ? b->in(port) : r->pins[port]);
	} else if (at & 1) {
		uint8_t const flags = (uint8_t) (r->timer << 7 | r->edge << 6);
		if (r->edge) {
			r->edge = 0;
			asks(b);
		}
		return flags;
	}
	int64_t const left = r->ends - now;
	unsigned const shift = r->past ? 0 : r->shift;
	uint8_t const count = (uint8_t) ((left >> shift) - (left & ((1 << shift) - 1) ? 0 : 1));
	if (r->ended < now) {
		r->timer = 0;
		if (r->past) {
			start(r, count, now);
		}
	}
	r->timerAsks = at >> 3 & 1;
	asks(b);
	return count;
}

void riotWrite(struct Riot* r, const struct RiotBus* b, unsigned at, uint8_t data, int64_t now) {
	static const uint8_t shifts[4] = { 0, 3, 6, 10 };
	riotTo(r, b, now);
	if (!(at & 4)) {
		unsigned const port = at >> 1 & 1;
		*(at & 1 ? &r->direction[port] : &r->out[port]) = data;
		put(r, b, port);
		if (!port) {
			edge(r, b);
		}
	} else if (at & 0x10) {
		r->shift = shifts[at & 3];
		start(r, data, now);
		r->timer = 0;
		r->timerAsks = at >> 3 & 1;
		asks(b);
	} else {
		r->rising = at & 1;
		r->edgeAsks = at >> 1 & 1;
		asks(b);
	}
}

void riotPins(struct Riot* r, const struct RiotBus* b, unsigned port, uint8_t data) {
	r->pins[port] = data;
	if (!port) {
		edge(r, b);
	}
}

bool riotAsks(const struct Riot* r) {
	return (r->timer && r->timerAsks) || (r->edge && r->edgeAsks);
}

void riotReset(struct Riot* r, const struct RiotBus* b) {
	memset(r->out, 0, sizeof(r->out));
	memset(r->direction, 0, sizeof(r->direction));
	r->timerAsks = r->edgeAsks = r->edge = r->rising = 0;
	put(r, b, 0);
	put(r, b, 1);
	asks(b);
	edge(r, b);
}

void riotPower(struct Riot* r) {
	memset(r, 0, sizeof(*r));
	r->pins[0] = r->pins[1] = 0xFF;
	r->last = 1;
	r->shift = 10;
	r->ends = (int64_t) TURN << 10;
	r->ended = -1;
}

void riotFrame(struct Riot* r, int64_t clocks) {
	riotTo(r, &(struct RiotBus) { 0 }, clocks - 1);
	r->ends -= clocks;
	r->ended = r->ended < clocks ? -1 : r->ended - clocks;
}

void riotLoaded(struct Riot* r) {
	r->shift = r->shift == 0 || r->shift == 3 || r->shift == 6 ? r->shift : 10;
	uint8_t* const flags[] = { &r->past, &r->timer, &r->edge, &r->timerAsks, &r->edgeAsks, &r->rising, &r->last };
	for (unsigned i = 0; i < sizeof(flags) / sizeof(flags[0]); i++) {
		*flags[i] &= 1;
	}
	int64_t const most = ((int64_t) TURN << 10) + 1;
	r->ends = r->ends < 0 ? 0 : r->ends > most ? most : r->ends;
	r->ended = r->ended < -1 ? -1 : r->ended > most ? most : r->ended;
}
