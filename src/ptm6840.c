/* Copyright (c) James Wallace
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's machine/6840ptm.cpp (BSD-3-Clause). */

#include "ptm6840.h"

#include <string.h>

#define NEVER INT64_MAX
enum { HELD = 0x01, PRESCALED = 0x01, FIRST_IS_NEXT = 0x01, OWN_CLOCK = 0x02, BYTES = 0x04, ASKS = 0x40, SHOWS = 0x80 };  // of the control registers

static bool isPulse(const struct Ptm6840* p, unsigned n) {  // its mode is to do it once
	unsigned const mode = p->control[n] >> 3 & 7;
	return mode == 4 || mode == 6;
}

static int64_t cycleOf(const struct Ptm6840* p, unsigned n, int64_t cycle) {
	return n == 2 && p->control[2] & PRESCALED ? 8 * cycle : cycle;
}

static void look(struct Ptm6840* p) {
	bool asks = false;
	for (unsigned n = 0; n < PTM6840_TIMERS; n++) {
		asks |= p->status >> n & 1 && p->control[n] & ASKS;
	}
	if (asks != p->asks) {
		p->asks = asks;
		p->status = (uint8_t) (asks ? p->status | 0x80 : p->status & 0x7F);
	}
}

static unsigned countOf(const struct Ptm6840* p, unsigned n, int64_t cycle, int64_t now) {
	unsigned const low = p->latch[n] & 0xFF, high = p->latch[n] >> 8;
	if (!(p->runs >> n & 1)) {
		return p->count[n];
	}
	if (p->control[0] & HELD) {
		return p->control[n] & BYTES ? high * (low + 1) : p->latch[n];
	}
	int64_t const left = p->at[n] != NEVER ? p->at[n] - now : p->rest[n];
	return left == NEVER ? p->count[n] : (unsigned) ((left < 0 ? 0 : left) / cycleOf(p, n, cycle));
}

static void startAgain(struct Ptm6840* p, unsigned n, int64_t cycle, int64_t now) {
	unsigned const low = p->latch[n] & 0xFF, high = p->latch[n] >> 8;
	bool const isHigh = p->high >> n & 1, pulses = isPulse(p, n);
	p->count[n] = p->latch[n];
	int64_t count = (int64_t) p->count[n] + 1;
	if (p->control[n] & BYTES) {
		count = isHigh ? low + 1 : (low + 1) * high;
	} else if (pulses) {
		count = isHigh ? p->count[n] : 1;
	}
	p->at[n] = NEVER;
	if (!(p->control[n] & OWN_CLOCK)) {
		p->runs &= (uint8_t) ~(1u << n);
		return;
	}
	p->runs |= (uint8_t) (1u << n);
	int64_t const length = count * cycleOf(p, n, cycle);
	if ((!pulses && p->gates >> n & 1) || p->control[0] & HELD) {
		p->rest[n] = length;
	} else {
		p->at[n] = now + length;
	}
}

static void through(struct Ptm6840* p, unsigned n, int64_t cycle, int64_t now) {  // a counter is
	bool const pulses = isPulse(p, n);
	unsigned const bit = 1u << n;
	if ((!(p->control[n] & BYTES) && !pulses) || p->high & bit) {
		p->status |= (uint8_t) bit;
		p->seen &= (uint8_t) ~bit;
		look(p);
	}
	if (pulses || !(p->control[n] >> 3 & 5)) {
		p->high ^= (uint8_t) bit;
		p->fired |= pulses && !(p->high & bit) ? (uint8_t) bit : 0;
	}
	p->runs &= (uint8_t) ~bit;
	startAgain(p, n, cycle, now);
}

static void countDown(struct Ptm6840* p, unsigned n, int64_t cycle, int64_t now) {  // at an edge
	if (!(p->control[n] & BYTES)) {
		p->count[n]--;
		if ((isPulse(p, n) && !(p->high >> n & 1)) || p->count[n] == 0xFFFF) {
			through(p, n, cycle, now);
		}
		return;
	}
	unsigned low = (p->count[n] - 1u) & 0xFF, high = p->count[n] >> 8;
	if (low == 0xFF) {
		low = (p->latch[n] & 0xFF) + 1u;
		high = (high - 1) & 0xFFFF;
		if (high == 0xFFFF) {
			through(p, n, cycle, now);
			return;
		}
		if (!high) {
			high = (p->latch[n] >> 8) + 1u;
			through(p, n, cycle, now);
		}
	}
	p->count[n] = (uint16_t) ((high << 8) + low);
}

void ptm6840Clock(struct Ptm6840* p, unsigned n, bool high, int64_t cycle, int64_t now) {
	unsigned const bit = 1u << n;
	if (high == (p->clocks >> n & 1)) {
		return;
	}
	p->clocks ^= (uint8_t) bit;
	if (high || p->control[n] & OWN_CLOCK || p->control[0] & HELD || (!isPulse(p, n) && p->gates & bit)) {
		return;
	}
	if (n == 2) {
		if (++p->scale < (p->control[2] & PRESCALED ? 8 : 1)) {
			return;
		}
	}
	countDown(p, n, cycle, now);
	p->scale = n == 2 ? 0 : p->scale;
}

void ptm6840Gate(struct Ptm6840* p, unsigned n, bool high, int64_t cycle, int64_t now) {
	unsigned const bit = 1u << n;
	if (!high && p->gates & bit) {
		if (!(p->control[0] & HELD)) {
			p->fired &= (uint8_t) ~bit, p->high &= (uint8_t) ~bit;
			startAgain(p, n, cycle, now);
		}
		if (p->rest[n] != NEVER && p->control[n] & OWN_CLOCK) {
			p->at[n] = now + p->rest[n], p->rest[n] = NEVER;
		}
	} else if (high && !(p->gates & bit) && !isPulse(p, n)) {
		p->rest[n] = p->at[n] == NEVER ? NEVER : p->at[n] - now;
		p->at[n] = NEVER;
	}
	p->gates = (uint8_t) (high ? p->gates | bit : p->gates & ~bit);
}

static void clockChanged(struct Ptm6840* p, unsigned n, int64_t cycle, int64_t now) {  // from its pin to the chip's own, or back
	if (p->control[0] & HELD) {
		return;
	}
	unsigned const count = countOf(p, n, cycle, now);
	if (p->control[n] & OWN_CLOCK) {
		int64_t const length = count * cycleOf(p, n, cycle);
		p->runs |= (uint8_t) (1u << n);
		if (!isPulse(p, n) && p->gates >> n & 1) {
			p->at[n] = NEVER, p->rest[n] = length;
		} else {
			p->at[n] = now + length;
		}
		return;
	}
	p->count[n] = (uint16_t) count;
	if (p->control[n] & BYTES && !(p->high >> n & 1) && p->latch[n] >> 8) {
		unsigned const low = count % (p->latch[n] >> 8);
		p->count[n] = (uint16_t) (((count - low) / ((p->latch[n] & 0xFFu) + 1) & 0xFF) << 8 | (low & 0xFF));
	}
	p->runs &= (uint8_t) ~(1u << n);
	p->at[n] = NEVER;
}

static void controlWrite(struct Ptm6840* p, unsigned n, uint8_t data, int64_t cycle, int64_t now) {
	uint8_t const changes = data ^ p->control[n];
	p->control[n] = data;
	if (changes & ASKS) {
		look(p);
	}
	if (!n && changes & HELD) {
		p->status = p->seen = 0;
		look(p);
		if (!(data & HELD)) {
			p->fired = 0;
		}
		for (unsigned i = 0; i < PTM6840_TIMERS; i++) {
			startAgain(p, i, cycle, now);
			if (data & HELD) {
				p->high &= (uint8_t) ~(1u << i);
			} else if (p->rest[i] != NEVER && p->at[i] == NEVER && p->control[i] & OWN_CLOCK) {
				p->at[i] = now + p->rest[i], p->rest[i] = NEVER;
			}
		}
	}
	if (changes & OWN_CLOCK) {
		clockChanged(p, n, cycle, now);
	}
}

uint8_t ptm6840Read(struct Ptm6840* p, unsigned at, int64_t cycle, int64_t now) {
	at &= 7;
	if (at < 2) {
		p->seen |= at ? p->status & 7 : 0;
		return at ? p->status : 0;
	}
	if (at & 1) {
		return p->low;
	}
	unsigned const n = at / 2 - 1, count = countOf(p, n, cycle, now);
	if (p->seen >> n & 1) {
		p->status &= (uint8_t) ~(1u << n);
		look(p);
	}
	p->low = (uint8_t) count;
	return (uint8_t) (count >> 8);
}

void ptm6840Write(struct Ptm6840* p, unsigned at, uint8_t data, int64_t cycle, int64_t now) {
	at &= 7;
	if (at < 2) {
		controlWrite(p, at ? 1 : p->control[1] & FIRST_IS_NEXT ? 0 : 2, data, cycle, now);
	} else if (!(at & 1)) {
		p->upper = data;
	} else {
		unsigned const n = at / 2 - 1;
		p->latch[n] = (uint16_t) (p->upper << 8 | data);
		p->status &= (uint8_t) ~(1u << n);
		look(p);
		if (!(p->control[n] & 0x10) || p->control[0] & HELD) {
			startAgain(p, n, cycle, now);
		}
	}
}

int64_t ptm6840Next(const struct Ptm6840* p) {
	int64_t next = NEVER;
	for (unsigned n = 0; n < PTM6840_TIMERS; n++) {
		next = p->at[n] < next ? p->at[n] : next;
	}
	return next;
}

void ptm6840To(struct Ptm6840* p, int64_t cycle, int64_t now) {
	for (int64_t next; (next = ptm6840Next(p)) <= now;) {
		for (unsigned n = 0; n < PTM6840_TIMERS; n++) {
			if (p->at[n] == next) {
				through(p, n, cycle, next);
				break;
			}
		}
	}
}

void ptm6840Reset(struct Ptm6840* p) {
	uint8_t const gates = p->gates, low = p->low, upper = p->upper;
	memset(p, 0, sizeof(*p));
	p->gates = gates, p->low = low, p->upper = upper;
	for (unsigned n = 0; n < PTM6840_TIMERS; n++) {
		p->at[n] = p->rest[n] = NEVER;
		p->latch[n] = p->count[n] = 0xFFFF;
	}
	p->control[0] = HELD;
}

bool ptm6840Shows(const struct Ptm6840* p, unsigned n) {
	return p->control[n] & SHOWS && p->high >> n & 1 && !(p->fired >> n & 1);
}

void ptm6840Frame(struct Ptm6840* p, int64_t units) {
	for (unsigned n = 0; n < PTM6840_TIMERS; n++) {
		p->at[n] -= p->at[n] == NEVER ? 0 : units;
	}
}

void ptm6840Loaded(struct Ptm6840* p) {
	for (unsigned n = 0; n < PTM6840_TIMERS; n++) {
		p->at[n] = p->at[n] < 0 ? NEVER : p->at[n];
		p->rest[n] = p->rest[n] < 0 ? NEVER : p->rest[n];
	}
	p->scale &= 7, p->asks &= 1;
}
