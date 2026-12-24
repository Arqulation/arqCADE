/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

#include "cpu6280.h"

#include <stddef.h>
#include <string.h>

struct Lines {
	const struct Arc6280Bus* bus;
	struct Arc6280* chip;
};
enum { CHIP = 0xFF, CHIP_START = 0x800, CHIP_END = 0x1800 };  // where the registers on the chip are: its last bank

static uint8_t arc6280CpuHardwareRead(struct Lines* l, struct HuC6280* c, uint32_t at);
static void arc6280CpuHardwareWrite(struct Lines* l, struct HuC6280* c, uint32_t at, uint8_t data);

static inline uint8_t readAt(struct Lines* l, unsigned bank, unsigned at) {
	const uint8_t* const page = l->bus->read[bank];
	if (page) {
		return page[at];
	}
	return bank == CHIP && at >= CHIP_START && at < CHIP_END ? arc6280CpuHardwareRead(l, &l->chip->cpu, at) : l->bus->readOther ? l->bus->readOther(bank << 13 | at) : 0xFF;
}

static inline void writeAt(struct Lines* l, unsigned bank, unsigned at, uint8_t data) {
	uint8_t* const page = l->bus->write[bank];
	if (page) {
		page[at] = data;
	} else if (bank == CHIP && at >= CHIP_START && at < CHIP_END) {
		arc6280CpuHardwareWrite(l, &l->chip->cpu, at, data);
	} else if (l->bus->writeOther) {
		l->bus->writeOther(bank << 13 | at, data);
	}
}

static inline void storeAt(struct Lines* l, unsigned n, uint8_t data) {
	if (l->bus->store) {
		l->bus->store(n, data);
	}
}

static inline void taken(struct Lines* l, unsigned vector) {
	if (l->bus->acknowledge && (vector == 0xFFF6 || vector == 0xFFF8)) {
		l->bus->acknowledge(vector == 0xFFF6 ? HUC6280_IRQ2 : HUC6280_IRQ1);
	}
}

static inline uint8_t portIn(const struct Lines* l) {
	return l->bus->in ? l->bus->in() : 0xFF;
}

static inline void portOut(const struct Lines* l, uint8_t data) {
	if (l->bus->out) {
		l->bus->out(data);
	}
}

#define HUC6280_NAME(x) arc6280Cpu##x
#define HUC6280_BUS struct Lines
#define HUC6280_RD(m, c, b, a) readAt(m, b, a)
#define HUC6280_WR(m, c, b, a, v) writeAt(m, b, a, v)
#define HUC6280_ST(m, c, n, v) storeAt(m, n, v)
#define HUC6280_TAKEN(m, c, a) taken(m, a)
#define HUC6280_IN(m, c) portIn(m)
#define HUC6280_OUT(m, c, b, v) portOut(m, v)
#define HUC6280_TIMER_STEP (3 * 1024 * ((const struct Arc6280*) (const void*) ((const char*) c - offsetof(struct Arc6280, cpu)))->slow)
#include "huc6280.inc"

void arc6280Map(struct Arc6280Bus* b, unsigned start, unsigned end, const uint8_t* read, uint8_t* write) {
	for (unsigned bank = start >> 13; bank <= end >> 13; bank++) {
		b->read[bank] = read ? read + ((bank << 13) - start) : NULL;
		b->write[bank] = write ? write + ((bank << 13) - start) : NULL;
	}
}

void arc6280Run(struct Arc6280* p, const struct Arc6280Bus* b, int64_t until) {
	struct Lines lines = { b, p };
	while (p->cpu.clock < until) {
		if (p->cpu.clock >= p->event) {
			b->event(p->cpu.clock);
		}
		if (p->cpu.clock >= p->cpu.timerAt) {
			arc6280CpuTimer(&p->cpu);
		}
		if (p->held) {
			p->cpu.clock = (int32_t) (p->event < until ? (p->event > p->cpu.clock ? p->event : p->cpu.clock + 1) : until);
			continue;
		}
		arc6280CpuStep(&lines, &p->cpu);
	}
}

void arc6280Line(struct Arc6280* p, unsigned line, bool active) {
	arc6280CpuLine(&p->cpu, line, active, p->cpu.clock - p->cpu.cycle);  // (so that the next instruction sees it)
}

void arc6280Reset(struct Arc6280* p, const struct Arc6280Bus* b) {
	struct Lines lines = { b, p };
	int32_t const now = p->cpu.clock;
	arc6280CpuReset(&lines, &p->cpu);
	p->cpu.clock = now;
}

void arc6280Power(struct Arc6280* p, const struct Arc6280Bus* b) {
	memset(p, 0, sizeof(*p));
	p->event = INT64_MAX;
	p->slow = 1;
	p->cpu.s = 0xFF;  // (As MAME's. What the registers hold at power isn't defined.)
	arc6280Reset(p, b);
}

void arc6280Frame(struct Arc6280* p, int64_t ticks) {
	arc6280CpuRebase(&p->cpu, (int32_t) ticks);
	p->event -= p->event == INT64_MAX ? 0 : ticks;
}

void arc6280Loaded(struct Arc6280* p) {
	p->cpu.clock = p->cpu.clock < 0 || p->cpu.clock > 10000000 ? 0 : p->cpu.clock;
	p->held = p->held != 0, p->slow = p->slow == 2 ? 2 : 1;
	uint8_t const changed = p->cpu.changed & 7;
	arc6280CpuLoaded(&p->cpu);
	p->cpu.changed = changed;  // (nothing has to be looked at again, and a state saved again is the same)
}
