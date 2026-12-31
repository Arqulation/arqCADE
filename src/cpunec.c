/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// Every board's V series processors: which compiled copy each belongs to, and which of them runs. The copies are cpunec.inc's.

#include "cpunec.h"
#include "board.h"

#include <string.h>

static const struct ArcNecCore* const cores[] = { [ARC_V20] = &arcV20, [ARC_V25] = &arcV25, [ARC_V30] = &arcV30, [ARC_V33] = &arcV33, [ARC_V35] = &arcV35 };
static const struct ArcNecCore* running;  // the innermost, NULL while none runs

static void byteAt(void* at, uint32_t address, uint8_t* data, bool write) {
	struct ArcNecBus* const b = at;
	bool const bytes = b->kind == ARC_V20 || b->kind == ARC_V25, high = !bytes && address & 1;
	uint32_t const page = address >> ARC_NEC_PAGE, inside = address & ((1 << ARC_NEC_PAGE) - 1), asked = bytes ? address : address & ~1u;
	uint16_t const mask = high ? 0xFF00 : 0x00FF;
	if (write && b->write[page]) {
		b->write[page][inside] = *data;
	} else if (write && b->writeOther) {
		b->writeOther(asked, (uint16_t) (*data << 8 | *data), mask);
	} else if (!write) {
		*data = b->read[page] ? b->read[page][inside] : b->readOther ? (uint8_t) (b->readOther(asked, mask) >> (high ? 8 : 0)) : 0xFF;
	}
}

void arcNecMap(struct ArcNecBus* b, uint32_t start, uint32_t end, const void* read, void* write) {
	arcPagesOf(b->write, ARC_NEC_PAGE, ARC_NEC_PAGES, b, byteAt);
	for (uint32_t page = start >> ARC_NEC_PAGE; page <= end >> ARC_NEC_PAGE; page++) {
		size_t const at = (size_t) (page - (start >> ARC_NEC_PAGE)) << ARC_NEC_PAGE;
		b->read[page] = read ? (const uint8_t*) read + at : NULL;
		b->write[page] = write ? (uint8_t*) write + at : NULL;
	}
}

void arcNecPower(struct ArcNec* p, struct ArcNecBus* b) {
	memset(p, 0, sizeof(*p));
	p->event = INT64_MAX;
	p->vector = 0xFF;
	cores[b->kind]->reset(p, b);
}

void arcNecReset(struct ArcNec* p, struct ArcNecBus* b) {
	cores[b->kind]->reset(p, b);
}

void arcNecRun(struct ArcNec* p, struct ArcNecBus* b, int64_t until) {
	if (p->cpu.clock < until) {
		const struct ArcNecCore* const outer = running;
		running = cores[b->kind];
		running->run(p, b, until);
		running = outer;
	}
}

int64_t arcNecNow(void) {
	return running->now();
}

void arcNecStop(void) {
	running->stop();
}

void arcNecPin(struct ArcNec* p, unsigned n, bool line) {
	uint8_t const bit = (uint8_t) (1u << n);
	p->edges |= (uint8_t) (line ? bit & ~p->pins : 0);
	p->pins = (uint8_t) (line ? p->pins | bit : p->pins & ~bit);
}

void arcNecFrame(struct ArcNec* p, struct ArcNecBus* b, int64_t cycles) {
	cores[b->kind]->frame(p, cycles);
	p->event -= p->event == INT64_MAX ? 0 : cycles;
}

void arcNecLoaded(struct ArcNec* p, struct ArcNecBus* b) {
	p->irq = p->irq != 0, p->nmi = p->nmi != 0, p->held = p->held != 0, p->edges &= 7, p->pins &= 7;
	p->cpu.clock = p->cpu.clock < 0 || p->cpu.clock > 1000000 ? 0 : p->cpu.clock;
	cores[b->kind]->loaded(p, b);
}
