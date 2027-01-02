/* Copyright (c) Carl
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After Intel's manual of the 80186, and MAME's cpu/i86/i186.cpp (BSD-3-Clause). */

#include "cpu80186.h"
#include "board.h"

#define ARC_CPU Arc80186
#define ARC_BUS Arc80186Bus
#define IS_80186 true
#include "cpu8086.inc"

enum { TIMER_CYCLES = 4 };                  // (a timer counts every fourth cycle)
enum Control {                                                // a timer's control register
	GOES_ON = 0x0001, TAKES_TURNS = 0x0002, OUTSIDE_CLOCK = 0x0004, PRESCALED = 0x0008, RETRIGGERS = 0x0010, CAME = 0x0020, SECOND = 0x1000, ASKS = 0x2000,
	INHIBITS = 0x4000, ON = 0x8000,
};
enum DmaControl {
	WORDS = 0x0001, GOES = 0x0002, CHANGES = 0x0004, BY_TIMER = 0x0010, FIRST = 0x0020, SYNCED = 0x00C0, TELLS = 0x0100, ENDS = 0x0200,
	SOURCE_UP = 0x0400, SOURCE_DOWN = 0x0800, SOURCE_MEMORY = 0x1000, TARGET_UP = 0x2000, TARGET_DOWN = 0x4000, TARGET_MEMORY = 0x8000,
};
enum { OFF = 0x08, LEVEL = 0x10, CASCADES = 0x20, NESTS = 0x40 };  // an interrupt's control register, over its priority
enum { SETTLES = 8, DMA_CYCLES = 8, LATE = 1000000 };

// --- Memory and ports ---

static struct Arc80186* running;

static uint16_t ownRead(struct Arc80186* p, unsigned at);
static void ownWrite(struct Arc80186* p, const struct Arc80186Bus* b, unsigned at, uint16_t data);

static inline bool isOwnMemory(uint32_t at) {                 // its own registers can be in its memory instead of among its ports
	return (running->place & 0x1000) && at >> 8 == (running->place & 0xFFFu);
}

static inline unsigned load(const struct Arc80186Bus* b, uint32_t at) {
	at &= SPACE;
	const uint8_t* const page = b->read[at >> ARC_8088_PAGE];
	if (!page && isOwnMemory(at)) {
		return ownRead(running, at >> 1 & 0x7F) >> (at & 1 ? 8 : 0) & 0xFF;
	}
	return page ? page[at & WITHIN] : !b->readOther ? 0 : at & 1 ? b->readOther(at - 1, 0xFF00) >> 8 : b->readOther(at, 0x00FF) & 0xFF;
}

static unsigned loads(const struct Arc80186Bus* b, uint32_t at, bool wide) {
	if (wide && !(at & 1) && !b->read[(at & SPACE) >> ARC_8088_PAGE]) {
		return isOwnMemory(at & SPACE) ? ownRead(running, at >> 1 & 0x7F) : b->readOther ? b->readOther(at & SPACE, 0xFFFF) : 0;
	}
	unsigned const low = load(b, at);
	return wide ? low | load(b, at + 1) << 8 : low;
}

static void store(const struct Arc80186Bus* b, uint32_t at, unsigned data) {
	at &= SPACE;
	uint8_t* const page = b->write[at >> ARC_8088_PAGE];
	if (page) {
		page[at & WITHIN] = (uint8_t) data;
	} else if (isOwnMemory(at)) {
		ownWrite(running, b, at >> 1 & 0x7F, (uint16_t) (at & 1 ? data << 8 : data));
	} else if (b->writeOther) {
		b->writeOther(at & ~1u, (uint16_t) ((data & 0xFF) * 0x101), at & 1 ? 0xFF00 : 0x00FF);
	}
}

static void stores(const struct Arc80186Bus* b, uint32_t at, unsigned data, bool wide) {
	if (wide && !(at & 1) && !b->write[(at & SPACE) >> ARC_8088_PAGE]) {
		if (isOwnMemory(at & SPACE)) {
			ownWrite(running, b, at >> 1 & 0x7F, (uint16_t) data);
		} else if (b->writeOther) {
			b->writeOther(at & SPACE, (uint16_t) data, 0xFFFF);
		}
		return;
	}
	store(b, at, data);
	if (wide) {
		store(b, at + 1, data >> 8);
	}
}

static unsigned fromPort(const struct Arc80186Bus* b, unsigned port, bool wide) {
	port &= 0xFFFF;
	if (!b->in) {
		return 0;
	} else if (wide && !(port & 1)) {
		return b->in((uint16_t) port, 0xFFFF);
	}
	unsigned const low = port & 1 ? b->in((uint16_t) (port - 1), 0xFF00) >> 8 : b->in((uint16_t) port, 0x00FF) & 0xFFu;
	return wide ? low | fromPort(b, port + 1, false) << 8 : low;
}

static void toPort(const struct Arc80186Bus* b, unsigned port, unsigned data, bool wide) {
	port &= 0xFFFF;
	if (!b->out) {
		return;
	} else if (wide && !(port & 1)) {
		b->out((uint16_t) port, (uint16_t) data, 0xFFFF);
		return;
	}
	b->out((uint16_t) (port & ~1u), (uint16_t) ((data & 0xFF) * 0x101), port & 1 ? 0xFF00 : 0x00FF);
	if (wide) {
		toPort(b, port + 1, data >> 8, false);
	}
}

// --- The interrupt controller ---

enum { TIMER_TYPE = 8, DMA_TYPE = 10, OUTSIDE_TYPE = 12, SECOND_TIMER_TYPE = 18, THIRD_TIMER_TYPE = 19, WAITS = 0x8000 };

static void find(struct Arc80186* p) {
	unsigned type = 0;
	for (unsigned priority = 0; priority <= p->mask && !type; priority++) {
		if ((p->timers & 15) == priority) {
			if (p->serves & 1) {                              // nothing more of a priority that is being served, or of a lower one
				break;
			} else if (p->causes & 7) {
				type = p->causes & 1 ? TIMER_TYPE : p->causes & 2 ? SECOND_TIMER_TYPE : THIRD_TIMER_TYPE;
				p->takes = 1;
				break;
			}
		}
		bool served = false;
		for (unsigned i = 0; i < ARC_80186_CHANNELS && !type && !served; i++) {
			if ((p->channels[i] & 15) == priority) {
				served = p->serves & 4 << i;
				if (!served && p->asks & 4 << i) {
					type = DMA_TYPE + i, p->takes = (uint16_t) (4 << i);
				}
			}
		}
		for (unsigned i = 0; i < ARC_80186_OUTSIDE && !type && !served; i++) {
			unsigned const bit = 0x10 << i;
			if ((p->outside[i] & 15) != priority) {
				continue;
			}
			bool const nests = p->outside[i] & NESTS;
			served = p->serves & bit && !nests;
			if (served) {
				break;
			} else if (p->asks & bit) {
				if (i >= 2 && p->outside[i - 2] & CASCADES) {     // the pin is an output then
					p->asks &= (uint16_t) ~bit;
					continue;
				}
				type = OUTSIDE_TYPE + i, p->takes = (uint16_t) bit;
			} else {
				served = p->serves & bit;
			}
		}
		if (served) {
			break;
		}
	}
	p->irq = type != 0;
	p->found = type ? (uint16_t) (WAITS | type) : p->found;
}

static unsigned take(struct Arc80186* p) {                    // its interrupt is acknowledged, or polled
	p->irq = 0;
	unsigned level = 0;
	for (unsigned i = 0; i < ARC_80186_OUTSIDE; i++) {
		level |= p->takes & 0x10 << i && p->outside[i] & LEVEL;
	}
	if (!level) {
		p->asks &= (uint16_t) ~p->takes;
	}
	p->serves |= p->takes;
	unsigned const type = p->found & 0x1F;
	if (p->takes == 1) {
		p->causes &= (uint16_t) ~(type == TIMER_TYPE ? 1 : type == SECOND_TIMER_TYPE ? 2 : 4);
	}
	p->takes = 0, p->found &= (uint16_t) ~WAITS;
	return type;
}

static unsigned vectorOf(struct Arc80186* p, const struct Arc80186Bus* b) {
	(void) b;
	return take(p);
}

static void over(struct Arc80186* p, unsigned data) {         // an end of interrupt
	unsigned const type = data & 0x1F;
	if (!(data & WAITS)) {
		p->serves &= (uint16_t) ~(type == TIMER_TYPE || type == SECOND_TIMER_TYPE || type == THIRD_TIMER_TYPE ? 1
			: type >= DMA_TYPE && type < DMA_TYPE + 6 ? 4 << (type - DMA_TYPE) : 0);
		return;
	}
	for (unsigned priority = 0; priority < 8; priority++) {   // whichever is the highest of those being served
		if ((p->timers & 7) == priority && p->serves & 1) {
			p->serves &= (uint16_t) ~1;
			return;
		}
		for (unsigned i = 0; i < ARC_80186_CHANNELS + ARC_80186_OUTSIDE; i++) {
			unsigned const control = i < ARC_80186_CHANNELS ? p->channels[i] : p->outside[i - ARC_80186_CHANNELS];
			if ((control & 7) == priority && p->serves & 4 << i) {
				p->serves &= (uint16_t) ~(4 << i);
				return;
			}
		}
	}
}

void arc80186Pin(struct Arc80186* p, unsigned n, bool high) {
	if ((p->pins >> n & 1) == high) {
		return;
	}
	unsigned const bit = 0x10 << n;
	p->pins ^= (uint8_t) (1 << n);
	if (high) {
		p->asks |= (uint16_t) bit;
	} else {
		p->asks &= (uint16_t) ~bit, p->takes &= (uint16_t) ~bit;
	}
	find(p);
}

// --- The DMA channels ---

static void transfer(struct Arc80186* p, const struct Arc80186Bus* b, unsigned n) {
	struct Arc80186Dma* const d = &p->dma[n];
	if (!(d->control & GOES)) {
		return;
	}
	bool const wide = d->control & WORDS;
	unsigned const by = wide ? 2 : 1;
	unsigned const data = d->control & SOURCE_MEMORY ? loads(b, d->source, wide) : fromPort(b, d->source, wide);
	if (d->control & TARGET_MEMORY) {
		stores(b, d->target, data, wide);
	} else {
		toPort(b, d->target, data, wide);
	}
	unsigned const target = d->control & (TARGET_UP | TARGET_DOWN), source = d->control & (SOURCE_UP | SOURCE_DOWN);
	d->target = (d->target + (target == TARGET_UP ? by : target == TARGET_DOWN ? -by : 0)) & SPACE;
	d->source = (d->source + (source == SOURCE_UP ? by : source == SOURCE_DOWN ? -by : 0)) & SPACE;
	d->count--;
	if (!d->count && (d->control & ENDS || !(d->control & SYNCED))) {
		d->control &= (uint16_t) ~GOES;
	}
	if (!d->count && d->control & TELLS) {
		p->asks |= (uint16_t) (4 << n);
		find(p);
	}
}

static inline bool asksFor(const struct Arc80186* p, unsigned n) {
	return p->dma[n].asked && p->dma[n].control & GOES;
}

static void channelRun(struct Arc80186* p, const struct Arc80186Bus* b) {  // one of those that are asked for
	bool const both = asksFor(p, 0) && asksFor(p, 1);
	bool const first = p->dma[0].control & FIRST, second = p->dma[1].control & FIRST;
	unsigned n = p->last ? 0 : 1;
	p->last ^= 1;
	n = !both ? asksFor(p, 1) : first != second ? second : n;
	p->clock += arcMameLike ? 1 : DMA_CYCLES;
	transfer(p, b, n);
}

void arc80186Ask(struct Arc80186* p, unsigned channel, bool high) {
	p->dma[channel].asked = high;
}

// --- The timers ---

static void timerEnds(struct Arc80186* p, const struct Arc80186Bus* b, unsigned n, int64_t now);

static int64_t lengthOf(uint32_t counts) {
	return (int64_t) TIMER_CYCLES * (counts ? counts : 0x10000);
}

static unsigned mostOf(const struct Arc80186Timer* t) {
	return t->most[t->control & SECOND ? 1 : 0];
}

static void timerAgain(struct Arc80186* p, unsigned n, int64_t now) {
	const struct Arc80186Timer* const t = &p->timer[n];
	if (!(n != 2 && (t->control & (ON | OUTSIDE_CLOCK | PRESCALED)) == (ON | PRESCALED)) && !(t->control & OUTSIDE_CLOCK)) {
		p->runsOut[n] = now + lengthOf(mostOf(t));
	}
}

static void timerStep(struct Arc80186* p, const struct Arc80186Bus* b, unsigned n, int64_t now) {  // counts one, by timer 2
	struct Arc80186Timer* const t = &p->timer[n];
	t->count++;
	if (t->count == (t->control & TAKES_TURNS ? mostOf(t) : t->most[0])) {
		timerEnds(p, b, n, now);
	}
}

static void timerEnds(struct Arc80186* p, const struct Arc80186Bus* b, unsigned n, int64_t now) {
	struct Arc80186Timer* const t = &p->timer[n];
	t->control |= CAME;
	if (t->control & ASKS) {
		p->causes |= (uint16_t) (1 << n);
		find(p);
	}
	if (n == 2) {
		for (unsigned i = 0; i < ARC_80186_CHANNELS && !p->settles; i++) {
			if ((p->dma[i].control & (BY_TIMER | GOES)) == (BY_TIMER | GOES)) {
				transfer(p, b, i);
			}
		}
		for (unsigned i = 0; i < 2; i++) {
			if ((p->timer[i].control & (ON | PRESCALED | OUTSIDE_CLOCK)) == (ON | PRESCALED)) {
				timerStep(p, b, i, now);
			}
		}
	} else if (b->timerOut) {
		b->timerOut(n, !(t->control & TAKES_TURNS) || t->control & SECOND);
	}
	bool const half = t->control & TAKES_TURNS && !(t->control & SECOND);
	if (t->control & GOES_ON || half) {
		t->control = (uint16_t) (half ? t->control | SECOND : t->control & ~SECOND);
		p->runsOut[n] = INT64_MAX;
		timerAgain(p, n, now);
	} else {
		p->runsOut[n] = INT64_MAX;
		t->control &= (uint16_t) ~(ON | SECOND);
	}
	t->count = 0;
}

static void timerCounts(struct Arc80186* p, unsigned n) {     // what it has counted up to now
	struct Arc80186Timer* const t = &p->timer[n];
	if (t->control & ON && !(t->control & (OUTSIDE_CLOCK | PRESCALED)) && p->runsOut[n] != INT64_MAX) {
		int64_t const left = p->runsOut[n] - p->clock;
		t->count = (uint16_t) (mostOf(t) - (left > 0 ? left : 0) / TIMER_CYCLES);
	}
}

static void timerWrite(struct Arc80186* p, unsigned n, unsigned at, uint16_t data) {
	struct Arc80186Timer* const t = &p->timer[n];
	bool const on = t->control & ON;
	bool again = on;
	if (at == 0) {
		timerCounts(p, n);
		t->count = data;
	} else if (at < 3) {
		again = on && t->most[at - 1] != data;
		if (again) {
			timerCounts(p, n);
		}
		t->most[at - 1] = data;
	} else {
		uint16_t const stays = n == 2 ? 0x1FDE : 0x1FC0;
		unsigned control = (data & ~stays & 0xFFFF) | (t->control & stays);
		control = (control & INHIBITS ? control : (control & ~ON) | (t->control & ON)) & ~INHIBITS;
		unsigned const change = control ^ t->control;
		again = change & ON ? !(control & ON) || !(control & (OUTSIDE_CLOCK | PRESCALED)) : change & ASKS;
		if (again && !(change & ON && control & ON)) {
			timerCounts(p, n);
		}
		t->control = (uint16_t) (control & TAKES_TURNS ? control : control & ~SECOND);
	}
	if (again) {
		if ((t->control & (ON | OUTSIDE_CLOCK)) == ON && (!(t->control & RETRIGGERS) || p->runsOut[n] != INT64_MAX)) {
			int const left = (int) mostOf(t) - t->count;
			p->runsOut[n] = p->clock + (int64_t) TIMER_CYCLES * (left <= 0 ? left + 0x10000 : left);
		} else {
			p->runsOut[n] = INT64_MAX;
		}
	}
}

// --- Its own ports ---

static uint16_t ownRead(struct Arc80186* p, unsigned at) {
	switch (at) {
	case 0x12:
		if (p->found & WAITS) {
			take(p);
		}
		return p->found;
	case 0x13: return p->found;
	case 0x14: {
		unsigned masks = p->timers >> 3 & 1;
		for (unsigned i = 0; i < ARC_80186_CHANNELS; i++) {
			masks |= (p->channels[i] >> 3 & 1u) << (2 + i);
		}
		for (unsigned i = 0; i < ARC_80186_OUTSIDE; i++) {
			masks |= (p->outside[i] >> 3 & 1u) << (4 + i);
		}
		return (uint16_t) masks;
	}
	case 0x15: return p->mask;
	case 0x16: return p->serves;
	case 0x17: return (uint16_t) ((p->asks & ~1) | (p->causes & 7 ? 1 : 0));
	case 0x18: return p->causes;
	case 0x19: return p->timers;
	case 0x1A: case 0x1B: return p->channels[at - 0x1A];
	case 0x1C: case 0x1D: case 0x1E: case 0x1F: return p->outside[at - 0x1C];
	case 0x7F: return p->place;
	default: break;
	}
	if (at >= 0x28 && at < 0x34) {
		unsigned const n = (at - 0x28) / 4;
		if (!(at & 3)) {
			timerCounts(p, n);
		}
		return at == 0x32 ? 0 : !(at & 3) ? p->timer[n].count : (at & 3) < 3 ? p->timer[n].most[(at & 3) - 1] : p->timer[n].control;
	} else if (at >= 0x50 && at < 0x55) {
		return p->selects[at - 0x50];
	} else if (at >= 0x60 && at < 0x70) {
		const struct Arc80186Dma* const d = &p->dma[at >> 3 & 1];
		uint16_t const have[8] = {
			(uint16_t) d->source, (uint16_t) (d->source >> 16), (uint16_t) d->target, (uint16_t) (d->target >> 16), d->count, d->control,
		};
		return have[at & 7];
	}
	return 0;
}

static void dmaWrite(struct Arc80186* p, const struct Arc80186Bus* b, unsigned n, unsigned at, uint16_t data) {
	struct Arc80186Dma* const d = &p->dma[n];
	p->settles = at < 5 ? SETTLES : p->settles;
	switch (at) {
	case 0: d->source = (d->source & 0xF0000) | data; break;
	case 1: d->source = (d->source & 0x0FFFF) | (data & 15u) << 16; break;
	case 2: d->target = (d->target & 0xF0000) | data; break;
	case 3: d->target = (d->target & 0x0FFFF) | (data & 15u) << 16; break;
	case 4: d->count = data; break;
	case 5:
		d->control = (uint16_t) ((data & CHANGES ? data : (data & ~GOES) | (d->control & GOES)) & ~CHANGES);
		while ((d->control & (SYNCED | GOES | BY_TIMER)) == GOES) {  // nothing that it waits for: all of it at once
			p->clock += arcMameLike ? 0 : DMA_CYCLES;
			transfer(p, b, n);
		}
		break;
	}
}

static void masksWrite(struct Arc80186* p, unsigned data) {
	p->timers = (uint8_t) ((p->timers & ~OFF) | (data << 3 & OFF));
	for (unsigned i = 0; i < ARC_80186_CHANNELS; i++) {
		p->channels[i] = (uint8_t) ((p->channels[i] & ~OFF) | (data >> (2 + i) << 3 & OFF));
	}
	for (unsigned i = 0; i < ARC_80186_OUTSIDE; i++) {
		p->outside[i] = (uint8_t) ((p->outside[i] & ~OFF) | (data >> (4 + i) << 3 & OFF));
	}
}

static void ownWrite(struct Arc80186* p, const struct Arc80186Bus* b, unsigned at, uint16_t data) {
	if (at >= 0x28 && at < 0x34) {
		if (at != 0x32) {
			timerWrite(p, (at - 0x28) / 4, at & 3, data);
		}
		return;
	} else if (at >= 0x60 && at < 0x70) {
		dmaWrite(p, b, at >> 3 & 1, at & 7, data);
		return;
	} else if (at >= 0x50 && at < 0x55) {
		static uint16_t const ones[5] = { 0xC038, 0x0038, 0x0038, 0x01F8, 0x8038 };
		p->selects[at - 0x50] = (uint16_t) ((at == 0x51 ? data & 0x3FFF : data) | ones[at - 0x50]);
		if (b->selected) {
			b->selected(at - 0x50, p->selects[at - 0x50]);
		}
		return;
	} else if (at == 0x7F) {
		p->place = data;
		if (b->selected) {
			b->selected(5, data);
		}
		return;
	}
	switch (at) {
	case 0x11: over(p, data); break;
	case 0x14: masksWrite(p, data); break;
	case 0x15: p->mask = data & 7; break;
	case 0x16: p->serves = data & 0xFF; break;
	case 0x17: p->asks = (uint16_t) ((p->asks & ~0x0C) | (data & 0x0C)); break;
	case 0x18: p->causes = (uint16_t) ((p->causes & ~0x8007) | (data & 0x8007)); break;
	case 0x19: p->timers = data & 15; break;
	case 0x1A: case 0x1B: p->channels[at - 0x1A] = data & 15; break;
	case 0x1C: case 0x1D: p->outside[at - 0x1C] = data & 0x7F; break;
	case 0x1E: case 0x1F: p->outside[at - 0x1C] = data & 0x1F; break;
	default: return;
	}
	find(p);
}

static inline bool isOwn(const struct Arc80186* p, unsigned port) {
	return !(p->place & 0x1000) && (port >> 8 & 0xFF) == (p->place & 0xFF);
}

static unsigned receive(struct Arc80186* p, const struct Arc80186Bus* b, unsigned port, bool wide) {
	if (!isOwn(p, port)) {
		return fromPort(b, port, wide);
	}
	unsigned const data = ownRead(p, port >> 1 & 0x7F), turned = (data >> 8 | data << 8) & 0xFFFF;  // (at an odd address the bytes change places)
	return (port & 1 ? turned : data) & (wide ? 0xFFFF : 0xFF);
}

static void send(struct Arc80186* p, const struct Arc80186Bus* b, unsigned port, unsigned data, bool wide) {
	if (!isOwn(p, port)) {
		toPort(b, port, data, wide);
	} else {                                                  // (it gets AX whole from a write of AL too)
		ownWrite(p, b, port >> 1 & 0x7F, (uint16_t) (port & 1 ? data >> 8 | data << 8 : data));
	}
}

static bool escapes(const struct Arc80186* p) {
	return p->place & WAITS;
}

static bool tested(const struct Arc80186* p) {
	return p->test;
}

// --- Running ---

static int64_t sooner(int64_t a, int64_t b) {
	return a < b ? a : b;
}

static void due(struct Arc80186* p, const struct Arc80186Bus* b) {  // what has its time by now, in its order
	for (;;) {
		int64_t at = p->event;
		unsigned which = ARC_80186_TIMERS;
		for (unsigned i = 0; i < ARC_80186_TIMERS; i++) {
			if (p->runsOut[i] <= at && p->runsOut[i] != INT64_MAX) {
				at = p->runsOut[i], which = i;
			}
		}
		if (at > p->clock || at == INT64_MAX) {
			return;
		} else if (which < ARC_80186_TIMERS) {
			timerEnds(p, b, which, at);
		} else {
			b->event(p->clock);
		}
	}
}

static int64_t nextOf(const struct Arc80186* p) {
	return sooner(p->event, sooner(p->runsOut[0], sooner(p->runsOut[1], p->runsOut[2])));
}

void arc80186Run(struct Arc80186* p, const struct Arc80186Bus* b, int64_t until) {
	int64_t const outer = limit;
	struct Arc80186* const before = running;
	limit = until, running = p;
	bool stopped = false;
	while (p->clock < until && !stopped) {
		if (p->clock >= nextOf(p)) {
			due(p, b);
		}
		limit = sooner(nextOf(p), until);
		if (p->held) {
			p->clock = limit > p->clock ? limit : p->clock + 1;
			continue;
		}
		if (!p->settles && (asksFor(p, 0) || asksFor(p, 1))) {
			channelRun(p, b);
			continue;
		}
		p->settles -= p->settles != 0;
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
			p->clock = limit > p->clock ? limit : p->clock + 1;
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
	limit = outer, running = before;
}

int64_t arc80186Now(void) {
	return running->clock;
}

void arc80186Stop(void) {
	limit = -1;
}

void arc80186Map(struct Arc80186Bus* b, uint32_t start, uint32_t end, const void* read, void* write) {
	for (uint32_t page = start >> ARC_8088_PAGE; page <= end >> ARC_8088_PAGE; page++) {
		size_t const at = (size_t) (page - (start >> ARC_8088_PAGE)) << ARC_8088_PAGE;
		b->read[page] = read ? (const uint8_t*) read + at : NULL;
		b->write[page] = write ? (uint8_t*) write + at : NULL;
	}
}

void arc80186Reset(struct Arc80186* p) {
	memset(p->segment, 0, sizeof(p->segment));
	p->segment[CS] = 0xFFFF, p->pc = 0, p->flags = 0;
	p->nmi = p->halted = p->deaf = p->trap = 0;
	p->mask = 7, p->timers = 15;
	memset(p->channels, 15, sizeof(p->channels));
	memset(p->outside, 15, sizeof(p->outside));
	p->serves = p->asks = p->causes = p->found = p->takes = 0;
	p->pins = p->irq = 0;
	p->place = 0x20FF, p->selects[0] = 0xFFFB;
	for (unsigned i = 0; i < ARC_80186_CHANNELS; i++) {
		p->dma[i].asked = 0, p->dma[i].control = 0;
	}
	for (unsigned i = 0; i < ARC_80186_TIMERS; i++) {
		memset(&p->timer[i], 0, sizeof(p->timer[i]));
		p->runsOut[i] = arcMameLike ? p->runsOut[i] : INT64_MAX;  // (MAME's are let run to their end)
	}
}

void arc80186Power(struct Arc80186* p) {
	memset(p, 0, sizeof(*p));
	p->event = INT64_MAX;
	for (unsigned i = 0; i < ARC_80186_TIMERS; i++) {
		p->runsOut[i] = INT64_MAX;
	}
	arc80186Reset(p);
}

void arc80186Frame(struct Arc80186* p, int64_t cycles) {
	p->clock -= cycles;
	p->event -= p->event == INT64_MAX ? 0 : cycles;
	for (unsigned i = 0; i < ARC_80186_TIMERS; i++) {
		p->runsOut[i] -= p->runsOut[i] == INT64_MAX ? 0 : cycles;
	}
}

void arc80186Loaded(struct Arc80186* p) {
	p->flags &= FLAGS;
	p->irq = p->irq != 0, p->nmi = p->nmi != 0, p->test = p->test != 0, p->held = p->held != 0, p->halted = p->halted != 0, p->deaf = p->deaf != 0;
	p->trap = p->trap > 2 ? 0 : p->trap;
	p->mask &= 7, p->last &= 1, p->pins &= 15;
	p->clock = p->clock < 0 || p->clock > LATE ? 0 : p->clock;
	for (unsigned i = 0; i < ARC_80186_CHANNELS; i++) {
		p->dma[i].source &= SPACE, p->dma[i].target &= SPACE, p->dma[i].asked = p->dma[i].asked != 0;
		if ((p->dma[i].control & (SYNCED | GOES | BY_TIMER)) == GOES) {
			p->dma[i].control &= (uint16_t) ~GOES;
		}
	}
	for (unsigned i = 0; i < ARC_80186_TIMERS; i++) {
		p->runsOut[i] = p->runsOut[i] < -LATE ? INT64_MAX : p->runsOut[i];
	}
}
