/* Copyright (c) Carl
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After Intel's manual of the 8086 family, and MAME's cpu/i86/i86.cpp (BSD-3-Clause) for the timing. */

#include "cpu8086.h"
#include "board.h"

#define ARC_CPU Arc8086
#define ARC_BUS Arc8086Bus
#define IS_80186 false
#include "cpu8086.inc"

// --- Memory ---

static inline unsigned load(const struct Arc8086Bus* b, uint32_t at) {
	const uint8_t* const page = b->read[(at & SPACE) >> ARC_8086_PAGE];
	return page ? page[at & WITHIN] : (uint8_t) (b->readOther(at & SPACE & ~1u) >> (at & 1) * 8);
}

static void store(const struct Arc8086Bus* b, uint32_t at, unsigned data) {
	uint8_t* const page = b->write[(at & SPACE) >> ARC_8086_PAGE];
	if (page) {
		page[at & WITHIN] = (uint8_t) data;
	} else {
		b->writeOther(at & SPACE & ~1u, (uint16_t) ((data & 0xFF) << (at & 1) * 8), at & 1 ? 0xFF00 : 0x00FF);
	}
}

static unsigned loads(const struct Arc8086Bus* b, uint32_t at, bool wide) {
	if (!wide || at & 1) {
		unsigned const low = load(b, at);
		return wide ? low | load(b, at + 1) << 8 : low;
	}
	const uint8_t* const page = b->read[(at & SPACE) >> ARC_8086_PAGE];
	return page ? page[at & WITHIN] | (unsigned) page[(at & WITHIN) + 1] << 8 : b->readOther(at & SPACE);
}

static void stores(const struct Arc8086Bus* b, uint32_t at, unsigned data, bool wide) {
	if (!wide || at & 1) {
		store(b, at, data);
		if (wide) {
			store(b, at + 1, data >> 8);
		}
		return;
	}
	uint8_t* const page = b->write[(at & SPACE) >> ARC_8086_PAGE];
	if (page) {
		page[at & WITHIN] = (uint8_t) data, page[(at & WITHIN) + 1] = (uint8_t) (data >> 8);
	} else {
		b->writeOther(at & SPACE, (uint16_t) data, 0xFFFF);
	}
}

static unsigned receive(struct Arc8086* p, const struct Arc8086Bus* b, unsigned port, bool wide) {
	(void) p, (void) b, (void) port;
	return wide ? 0xFFFF : 0xFF;
}

static void send(struct Arc8086* p, const struct Arc8086Bus* b, unsigned port, unsigned data, bool wide) {
	(void) p, (void) b, (void) port, (void) data, (void) wide;
}

static bool escapes(const struct Arc8086* p) {
	(void) p;
	return false;
}

static bool tested(const struct Arc8086* p) {
	return !p->waits;
}

static unsigned vectorOf(struct Arc8086* p, const struct Arc8086Bus* b) {
	return b->acknowledge ? b->acknowledge() : p->vector;
}

// --- Running ---

void arc8086Run(struct Arc8086* p, const struct Arc8086Bus* b, int64_t until) {
	int64_t const outer = limit;
	limit = until;
	bool stopped = false;
	while (p->clock < until && !stopped) {
		if (p->clock >= p->event) {
			b->event(p->clock);
		}
		int64_t const most = p->event < until ? p->event : until;
		limit = most;
		if (p->held) {
			p->clock = most > p->clock ? most : p->clock + 1;
			continue;
		}
		if (p->deaf) {
			p->deaf = 0;
		} else if (p->nmi) {
			p->nmi = p->halted = 0;
			interrupt(p, b, EDGE);
		} else if (p->irq && p->flags & IF) {
			p->halted = 0;
			interrupt(p, b, -1);
		}
		if (p->halted) {
			p->clock = most > p->clock ? most : p->clock + 1;
			continue;
		}
		if (p->trap == 2) {
			p->trap = 0;
			interrupt(p, b, TRAPPED);
		} else if (p->trap) {
			p->trap = 2;
		}
		step(p, b);
		stopped = limit < 0;
	}
	limit = outer;
}

void arc8086Stop(void) {
	limit = -1;
}

void arc8086Map(struct Arc8086Bus* b, uint32_t start, uint32_t end, const void* read, void* write) {
	for (uint32_t page = start >> ARC_8086_PAGE; page <= end >> ARC_8086_PAGE; page++) {
		size_t const at = (size_t) (page - (start >> ARC_8086_PAGE)) << ARC_8086_PAGE;
		b->read[page] = read ? (const uint8_t*) read + at : NULL;
		b->write[page] = write ? (uint8_t*) write + at : NULL;
	}
}

void arc8086Reset(struct Arc8086* p) {
	memset(p->segment, 0, sizeof(p->segment));
	p->segment[CS] = 0xFFFF, p->pc = 0, p->flags = 0;
	p->nmi = p->halted = p->deaf = p->trap = 0;
}

void arc8086Power(struct Arc8086* p) {
	memset(p, 0, sizeof(*p));
	p->event = INT64_MAX;
	arc8086Reset(p);
}

void arc8086Frame(struct Arc8086* p, int64_t cycles) {
	p->clock -= cycles;
	p->event -= p->event == INT64_MAX ? 0 : cycles;
}

void arc8086Loaded(struct Arc8086* p) {
	p->flags &= FLAGS;
	p->waits = p->waits != 0, p->irq = p->irq != 0, p->nmi = p->nmi != 0, p->held = p->held != 0, p->halted = p->halted != 0, p->deaf = p->deaf != 0;
	p->trap = p->trap > 2 ? 0 : p->trap;
	p->clock = p->clock < 0 || p->clock > 1000000 ? 0 : p->clock;
}
