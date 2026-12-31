/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

#include "cpu6809.h"
#include "board.h"
#include "waits.h"

#include <string.h>

struct Lines {
	const struct Arc6809Bus* bus;
	const struct Arc6809* chip;
};

static struct ArcWait wait_;

static uint8_t otherRead(const struct Lines* l, uint16_t at) {
	uint8_t const data = l->bus->readOther ? l->bus->readOther(at) : 0xFF;
	wait_.busy = true;
	return data;
}

static inline uint8_t readAt(const struct Lines* l, uint16_t at) {
	const uint8_t* const page = l->bus->read[at >> 8];
	return page ? page[at & 0xFF] : otherRead(l, at);
}

static inline uint8_t opcodeAt(const struct Lines* l, uint16_t at) {
	const uint8_t* const page = l->bus->opcodes[at >> 8];
	return page ? page[at & 0xFF] : readAt(l, at);
}

static inline uint8_t secondAt(const struct Lines* l, uint16_t at) {
	return l->bus->prefixed ? opcodeAt(l, at) : readAt(l, at);
}

static inline void writeAt(const struct Lines* l, uint16_t at, uint8_t data) {
	uint8_t* const page = l->bus->write[at >> 8];
	if (page) {
		page[at & 0xFF] = data;
	} else if (l->bus->writeOther) {
		l->bus->writeOther(at, data);
	}
	wait_.busy = true;
}

#define M6809_NAME(x) arc6809Cpu##x
#define M6809_BUS const struct Lines
#define M6809_READ(m, a) readAt(m, a)
#define M6809_WRITE(m, a, v) writeAt(m, a, v)
#define M6809_OPCODE(m, a) opcodeAt(m, a)
#define M6809_OPCODE2(m, a) secondAt(m, a)
#define M6809_IRQ(m) (m)->chip->irq
#define M6809_FIRQ(m) (m)->chip->firq
#include "m6809.inc"

static void byteAt(void* at, uint32_t address, uint8_t* data, bool write) {
	struct Arc6809Bus* const b = at;
	uint16_t const place = (uint16_t) address;
	if (write && b->write[place >> 8]) {
		b->write[place >> 8][place & 0xFF] = *data;
	} else if (write && b->writeOther) {
		b->writeOther(place, *data);
	} else if (!write) {
		*data = b->read[place >> 8] ? b->read[place >> 8][place & 0xFF] : b->readOther ? b->readOther(place) : 0xFF;
	}
}

void arc6809Map(struct Arc6809Bus* b, unsigned start, unsigned end, const uint8_t* read, uint8_t* write) {
	arcPagesOf(b->write, 8, 256, b, byteAt);
	for (unsigned page = start >> 8; page <= end >> 8 && page < 0x100; page++) {
		b->read[page] = read ? read + ((page << 8) - start) : NULL;
		b->write[page] = write ? write + ((page << 8) - start) : NULL;
	}
}

static int64_t until_;  // where the run that is on ends

void arc6809Run(struct Arc6809* p, const struct Arc6809Bus* b, int64_t until) {
	const struct Lines lines = { b, p };
	int64_t const outer = until_;
	until_ = until;
	arcWaitStart(&wait_);
	while (p->clock < until_ && !p->held) {
		if ((p->cpu.state == M6809_SYNC || p->cpu.state == M6809_CWAI) && !p->irq && !p->firq && !p->cpu.nmi) {
			break;  // (nothing but its lines can wake it, and they are moved between runs)
		}
		unsigned const taken = !(p->irqOnce | p->firqOnce) || p->cpu.state > M6809_CWAI ? ARC_6809_NONE : arc6809Next(p);
		uint16_t const from = p->cpu.pc;
		p->clock += arc6809CpuStep(&lines, &p->cpu);
		arc6809Taken(p, taken);
		if ((uint16_t) (from - p->cpu.pc) <= ARC_WAIT_NEAR) {
			p->clock += arcWaitTurn(&wait_, p->cpu.pc, &p->cpu, sizeof(p->cpu), p->clock, until_);
		}
	}
	p->clock = p->clock < until_ ? until_ : p->clock;
	until_ = outer;
	arcWaitStart(&wait_);
}

void arc6809Stop(void) {
	until_ = INT64_MIN;
}

void arc6809Ask(struct Arc6809* p, uint8_t irq, uint8_t firq) {
	p->irq |= irq, p->irqOnce |= irq;
	p->firq |= firq, p->firqOnce |= firq;
}

void arc6809Nmi(struct Arc6809* p) {
	if (!p->held && p->cpu.nmiArmed) {  // (one that comes before the program has set up its stack isn't recognized, so is lost)
		arc6809CpuNmi(&p->cpu);
	}
}

void arc6809Reset(struct Arc6809* p, const struct Arc6809Bus* b) {
	enum { CYCLES = 4 };  // the vector's two bytes, and a cycle without the bus before and after them
	const struct Lines lines = { b, p };
	arc6809CpuReset(&lines, &p->cpu);
	p->clock += CYCLES;
}

void arc6809Power(struct Arc6809* p, const struct Arc6809Bus* b) {
	memset(p, 0, sizeof(*p));
	arc6809Reset(p, b);
}

void arc6809Loaded(struct Arc6809* p) {
	arc6809CpuLoaded(&p->cpu);
	p->held = p->held != 0;
	p->clock = p->clock < -2 || p->clock > 1000000 ? 0 : p->clock;  // (it may stop two cycles before a frame's end: slices.h)
}

_Static_assert(sizeof(((struct Arc6809*) 0)->cpu) <= ARC_WAIT_CPU, "its registers fit");
