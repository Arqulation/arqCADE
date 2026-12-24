/* Copyright (c) James Wallace
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's machine/6840ptm.cpp (BSD-3-Clause), whose lengths of a period and of a pulse it has. */

#include "ptm6840.h"

#include <string.h>

enum { HELD = 0x01, SELECT = 0x01, EIGHTH = 0x01, INSIDE = 0x02, HALVES = 0x04, KEEPS = 0x10, SINGLE = 0x20, ASKS = 0x40, OUT = 0x80 };  // of the control registers

static bool single(const struct Ptm6840* p, unsigned n) {
	return (p->control[n] & (SINGLE | 0x08)) == SINGLE;
}

static bool turns(const struct Ptm6840* p, unsigned n) {  // (the other modes compare what comes to a gate, and give nothing out)
	return !(p->control[n] & 0x08);
}

static int64_t clocksEach(const struct Ptm6840* p, unsigned n) {
	return n == 2 && p->control[2] & EIGHTH ? 8 : 1;
}

// From its latch, until its output changes
static void start(struct Ptm6840* p, unsigned n, int64_t now) {
	uint32_t const low = p->latch[n] & 0xFF, high = p->latch[n] >> 8;
	int64_t steps = p->latch[n] + 1;
	if (p->control[n] & HALVES) {
		steps = p->high[n] ? low + 1 : (low + 1) * high;
	} else if (single(p, n)) {
		steps = p->high[n] ? p->latch[n] : 1;
	}
	p->count[n] = p->latch[n];
	bool const runs = p->control[n] & INSIDE && !(p->control[0] & HELD);
	p->due[n] = runs ? now + (steps ? steps : 1) * clocksEach(p, n) : INT64_MAX;
}

static void change(struct Ptm6840* p, unsigned n) {
	if (!(p->control[n] & HALVES || single(p, n)) || p->high[n]) {  // a whole period is over
		p->flags |= (uint8_t) (1 << n), p->seen &= (uint8_t) ~(1 << n);
	}
	if (turns(p, n)) {
		p->high[n] ^= 1;
		p->fired[n] |= single(p, n) && !p->high[n];
	}
	start(p, n, p->due[n]);
}

void ptm6840To(struct Ptm6840* p, int64_t clock) {
	for (;;) {
		unsigned first = 0;
		for (unsigned n = 1; n < 3; n++) {
			first = p->due[n] < p->due[first] ? n : first;
		}
		if (p->due[first] > clock) {
			return;
		}
		change(p, first);
	}
}

void ptm6840Write(struct Ptm6840* p, unsigned address, uint8_t data, int64_t now) {
	unsigned const at = address & 7;
	if (at < 2) {
		unsigned const n = at ? 1 : p->control[1] & SELECT ? 0 : 2;
		uint8_t const changed = data ^ p->control[n];
		p->control[n] = data;
		if (!n && changed & HELD) {
			p->flags = 0, p->seen = data & HELD ? 0 : p->seen;
			for (unsigned i = 0; i < 3; i++) {
				p->high[i] = data & HELD ? 0 : p->high[i], p->fired[i] = 0;
				start(p, i, now);
			}
		} else if (changed & INSIDE && !(p->control[0] & HELD)) {
			start(p, n, now);  // (it goes on from its latch, not from where it was: no program here does that)
		}
	} else if (!(at & 1)) {
		p->upper = data;
	} else {
		unsigned const n = (at - 3) / 2;
		p->latch[n] = (uint16_t) (p->upper << 8 | data);
		p->flags &= (uint8_t) ~(1 << n);
		if (!(p->control[n] & KEEPS) || p->control[0] & HELD) {
			start(p, n, now);
		}
	}
}

uint8_t ptm6840Read(struct Ptm6840* p, unsigned address, int64_t now) {
	unsigned const at = address & 7;
	if (at == 0) {
		return 0;
	}
	if (at == 1) {
		p->seen |= p->flags;
		return (uint8_t) (p->flags | (ptm6840Irq(p) ? 0x80 : 0));
	}
	if (at & 1) {
		return p->lower;
	}
	unsigned const n = (at - 2) / 2;
	uint16_t const count = p->due[n] == INT64_MAX ? p->count[n] : (uint16_t) ((p->due[n] - now) / clocksEach(p, n));
	if (p->seen >> n & 1) {
		p->flags &= (uint8_t) ~(1 << n);
	}
	p->lower = (uint8_t) count;
	return (uint8_t) (count >> 8);
}

bool ptm6840Irq(const struct Ptm6840* p) {
	bool asks = false;
	for (unsigned n = 0; n < 3; n++) {
		asks |= p->flags >> n & 1 && p->control[n] & ASKS;
	}
	return asks;
}

uint8_t ptm6840Outputs(const struct Ptm6840* p) {
	unsigned out = 0;
	for (unsigned n = 0; n < 3; n++) {
		out |= p->high[n] && p->control[n] & OUT && !p->fired[n] ? 1u << n : 0;
	}
	return (uint8_t) out;
}

int64_t ptm6840Next(const struct Ptm6840* p) {
	int64_t const first = p->due[0] < p->due[1] ? p->due[0] : p->due[1];
	return first < p->due[2] ? first : p->due[2];
}

void ptm6840Frame(struct Ptm6840* p, int64_t clocks) {
	for (unsigned n = 0; n < 3; n++) {
		p->due[n] -= p->due[n] == INT64_MAX ? 0 : clocks;
	}
}

void ptm6840Reset(struct Ptm6840* p) {
	memset(p, 0, sizeof(*p));
	p->control[0] = HELD;
	for (unsigned n = 0; n < 3; n++) {
		p->latch[n] = p->count[n] = 0xFFFF, p->due[n] = INT64_MAX;
	}
}

void ptm6840Loaded(struct Ptm6840* p) {
	p->flags &= 7, p->seen &= 7;
	for (unsigned n = 0; n < 3; n++) {
		p->high[n] &= 1, p->fired[n] &= 1;
		p->due[n] = p->due[n] == INT64_MAX || (p->due[n] >= -100000 && p->due[n] < 0x1000000) ? p->due[n] : INT64_MAX;
	}
}
