/* Copyright (c) Wilbert Pol
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After Intel's 8259A data sheet and MAME's machine/pic8259.cpp (BSD-3-Clause). */

#include "pic8259.h"

#include <string.h>

enum { FOURTH = 1, ALONE = 2, LEVELS = 8 };         // the first word's bits
enum { READY, SECOND, THIRD, LAST };                // the words to come
enum { SERVICE = 1, POLL = 4 };

static void resolve(struct Pic8259* p) {
	p->asks = -1;
	for (unsigned i = 0; i < 8 && p->step == READY; i++) {
		unsigned const n = (p->first + i) & 7;
		if (p->service >> n & 1) {
			break;
		}
		if ((p->request & ~p->mask) >> n & 1) {
			p->asks = (int8_t) n;
			break;
		}
	}
}

void pic8259Reset(struct Pic8259* p) {
	memset(p, 0, sizeof(*p));
	p->asks = -1;
}

void pic8259Line(struct Pic8259* p, unsigned n, bool high) {
	uint8_t const bit = (uint8_t) (1u << n);
	if (high != ((p->lines & bit) != 0)) {
		p->lines ^= bit;
		p->request = (uint8_t) (high ? p->request | bit : p->request & ~bit);
		resolve(p);
	}
}

static uint8_t take(struct Pic8259* p) {
	uint8_t const n = (uint8_t) p->asks, bit = (uint8_t) (1u << n);
	p->request &= (uint8_t) (p->mode & LEVELS ? 0xFF : ~bit);
	p->service |= p->automatic ? 0 : bit;
	resolve(p);
	return n;
}

// The one in service that goes before the others is over, or the one named; and the order may go on from it.
static void over(struct Pic8259* p, uint8_t data) {
	unsigned n = data & 7;
	bool const named = data & 0x40, ends = data & 0x20;
	if (ends && !named) {
		unsigned i = 0;
		for (; i < 8 && !(p->service >> ((p->first + i) & 7) & 1); i++) { }
		if (i == 8) {
			return;
		}
		n = (p->first + i) & 7;
	}
	if (ends) {
		p->service &= (uint8_t) ~(1u << n);
	}
	if (data & 0x80 && (ends || named)) {
		p->first = (uint8_t) ((n + 1) & 7);
	}
}

void pic8259Write(struct Pic8259* p, unsigned a0, uint8_t data) {
	if (a0 & 1) {
		switch (p->step) {
		case SECOND:
			p->base = data & 0xF8;
			p->step = !(p->mode & ALONE) ? THIRD : p->mode & FOURTH ? LAST : READY;
			break;
		case THIRD:
			p->step = p->mode & FOURTH ? LAST : READY;
			break;
		case LAST:
			p->automatic = data >> 1 & 1;
			p->step = READY;
			break;
		default:
			p->mask = data;
			break;
		}
	} else if (data & 0x10) {
		uint8_t const lines = p->lines;
		pic8259Reset(p);
		p->lines = lines, p->mode = data & (FOURTH | ALONE | LEVELS);
		p->request = p->mode & LEVELS ? lines : 0;
		p->step = SECOND;
	} else if (data & 0x08) {
		p->shows = (uint8_t) ((data & 2 ? data & SERVICE : p->shows & SERVICE) | (data & POLL));
	} else {
		over(p, data);
	}
	resolve(p);
}

uint8_t pic8259Read(struct Pic8259* p, unsigned a0) {
	if (a0 & 1) {
		return p->mask;
	}
	if (p->shows & POLL) {
		p->shows &= (uint8_t) ~POLL;
		return p->asks < 0 ? 0 : (uint8_t) (0x80 | take(p));
	}
	return p->shows & SERVICE ? p->service : p->request;
}

uint8_t pic8259Acknowledge(struct Pic8259* p) {
	return (uint8_t) (p->base + (p->asks < 0 ? 7 : take(p)));  // (one that is gone again counts as the last)
}

void pic8259Loaded(struct Pic8259* p) {
	p->first &= 7, p->step &= 3, p->mode &= FOURTH | ALONE | LEVELS, p->shows &= SERVICE | POLL, p->automatic &= 1, p->base &= 0xF8;
	resolve(p);
}
