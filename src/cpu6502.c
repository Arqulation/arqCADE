/* Copyright (c) David Haywood, Olivier Galibert
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * What Data East's logic does to the program: after MAME's dataeast/deco222.cpp, decocpu6.cpp and decocpu7.cpp (David Haywood) and
 * cpu/m6502/odeco16.lst (Olivier Galibert), all BSD-3-Clause. */

#include "cpu6502.h"

#include <string.h>

#include "board.h"
#include "waits.h"

enum { FROM_PORT_0 = 0x67, FROM_PORT_1 = 0x4B, TO_PORT_0 = 0x8F };  // the CPU16's opcodes that do something

struct Lines {
	const struct Arc6502Bus* bus;
	struct Arc6502* chip;
	bool taken;  // the instruction under way is an interrupt
};

static struct ArcWait wait_;

static uint8_t otherRead(struct Lines* l, uint16_t at) {
	uint8_t const data = l->bus->readOther ? l->bus->readOther(at) : 0xFF;
	wait_.busy = true;
	return data;
}

static inline uint8_t readAt(struct Lines* l, uint16_t at) {
	const uint8_t* const page = l->bus->read[at >> 8];
	l->chip->clock++;
	return page ? page[at & 0xFF] : otherRead(l, at);
}

static inline void writeAt(struct Lines* l, uint16_t at, uint8_t data) {
	uint8_t* const page = l->bus->write[at >> 8];
	l->chip->clock++;
	l->chip->wrote = 1;
	if (page) {
		page[at & 0xFF] = data;
	} else if (l->bus->writeOther) {
		l->bus->writeOther(at, data);
	}
	wait_.busy = true;
}

static inline uint8_t opcodeAt(struct Lines* l, uint16_t at) {
	uint8_t const data = readAt(l, at);
	const uint8_t* const page = l->bus->opcodes[at >> 8];
	bool const wrote = l->chip->wrote;
	l->chip->wrote = 0;
	switch (l->bus->kind) {
	case ARC_DECO_222:
		return (uint8_t) ((data & 0x9F) | (data & 0x20) << 1 | (data & 0x40) >> 1);
	case ARC_DECO_CPU6:
		return at & 1 ? (uint8_t) ((data & 0x0F) | (data & 0x40) << 1 | (data & 0x10) << 2 | (data & 0x80) >> 2 | (data & 0x20) >> 1) : data;
	case ARC_DECO_CPU7:
		return wrote && (at & 0x0104) == 0x0104
			? (uint8_t) ((data & 0x13) | (data & 0x64) << 1 | (data & 0x08) << 2 | (data & 0x80) >> 5) : data;
	default:
		return page ? page[at & 0xFF] : data;
	}
}

static inline uint8_t vectorAt(struct Lines* l, uint16_t at) {
	wait_.busy = true;
	if (at == 0xFFFE && l->taken && l->bus->acknowledge) {
		l->bus->acknowledge();
	}
	return readAt(l, l->bus->kind != ARC_DECO_CPU16 ? at : (uint16_t) (0xFFF0 | (at < 0xFFFC ? 4 : 0) | ((at & 3) ^ 1)));
}

#define M6502_NAME(x) arc6502Cpu##x
#define M6502_BUS struct Lines
#define M6502_RD(m, a) readAt(m, a)
#define M6502_WR(m, a, v) writeAt(m, a, v)
#define M6502_OPCODE(m, a) opcodeAt(m, a)
#define M6502_VECTOR(m, a) vectorAt(m, a)
#include "m6502.inc"

#undef M6502_NAME
#undef M6502_CMOS
#define M6502_NAME(x) arc65C02Cpu##x
#define M6502_CMOS 2
#include "m6502.inc"

static void byteAt(void* at, uint32_t address, uint8_t* data, bool write) {
	struct Arc6502Bus* const b = at;
	uint16_t const place = (uint16_t) address;
	if (write && b->write[place >> 8]) {
		b->write[place >> 8][place & 0xFF] = *data;
	} else if (write && b->writeOther) {
		b->writeOther(place, *data);
	} else if (!write) {
		*data = b->read[place >> 8] ? b->read[place >> 8][place & 0xFF] : b->readOther ? b->readOther(place) : 0xFF;
	}
}

void arc6502Map(struct Arc6502Bus* b, unsigned start, unsigned end, const uint8_t* read, uint8_t* write) {
	arcPagesOf(b->write, 8, 256, b, byteAt);
	for (unsigned page = start >> 8; page <= end >> 8; page++) {
		b->read[page] = read ? read + ((page << 8) - start) : NULL;
		b->write[page] = write ? write + ((page << 8) - start) : NULL;
	}
}

// The opcodes that the CPU16's logic takes for itself: two bytes each, and a third cycle for those with a port. The others that a 6502 hasn't got pass in
// one cycle each, as MAME has it (one board's program starts among some). False for one of the 6502's.
static bool own(struct Lines* l) {
	static const uint16_t empty[16] = {  // for each upper half, a bit for each lower one
		0x909C, 0x9C94, 0x8884, 0x1C9C, 0x809C, 0x9C9C, 0x881C, 0x9C9C, 0x0A0D, 0xD88C, 0x8880, 0x808C, 0x888C, 0x9C9C, 0x888C, 0x9C9C,
	};
	struct M6502* const c = &l->chip->cpu;
	const uint8_t* const apart = l->bus->opcodes[c->pc >> 8];
	const uint8_t* const page = apart ? apart : l->bus->read[c->pc >> 8];
	uint8_t const opcode = page ? page[c->pc & 0xFF] : 0xEA;
	switch (opcode) {
	case FROM_PORT_0: case FROM_PORT_1: case TO_PORT_0:
	case 0x0B: case 0x13: case 0x23: case 0x3F: case 0x87: case 0xA3: case 0xBB:
		break;
	default:
		if (empty[opcode >> 4] >> (opcode & 15) & 1) {
			arc6502CpuFetch(l, c, c->pc++);
			return true;
		}
		return false;
	}
	arc6502CpuFetch(l, c, c->pc++);
	uint8_t const operand = arc6502CpuRead(l, c, c->pc++);
	wait_.busy = true;
	if (opcode == TO_PORT_0) {
		if (l->bus->out) {
			l->bus->out(0, operand);
		}
		l->chip->clock++;
	} else if (opcode == FROM_PORT_0 || opcode == FROM_PORT_1) {
		c->a = l->bus->in ? l->bus->in(opcode == FROM_PORT_1) : 0xFF;
		l->chip->clock++;
	}
	return true;
}

static int64_t until_;  // of the one that runs

// An interrupt that comes while an instruction runs is taken after it if that has two cycles to go, and otherwise after the next one. (The core looks
// at its lines in every cycle, but those that change between two instructions changed in the course of the first.) MAME's is taken after it always.
enum { NOTICE = 2 };
static bool isInTime(const struct Arc6502* p, int64_t came) {
	return arcMameLike || p->clock - came >= NOTICE;
}

static void stopped(struct Arc6502* p, bool inTime) {
	p->irq = p->cpu.irq, p->nmi = p->cpu.nmi, p->inTime = inTime;
}

static void goesOn(struct Arc6502* p) {
	struct M6502* const c = &p->cpu;
	if (p->inTime && ((c->nmi && !p->nmi) || (c->irq & ~p->irq && !(c->p & FLAG_I)))) {
		c->intNow = c->intPrev = true;
	}
}

void arc6502Run(struct Arc6502* p, const struct Arc6502Bus* b, int64_t until) {
	struct Lines lines = { b, p, false };
	int64_t const outer = until_;
	until_ = until;
	arcWaitStart(&wait_);
	goesOn(p);
	while (p->clock < until_) {
		if (p->clock >= p->event) {
			stopped(p, isInTime(p, p->event));
			b->event(p->clock);
			goesOn(p);
			wait_.busy = true;
		}
		if (p->held) {
			p->clock = p->event < until ? (p->event > p->clock ? p->event : p->clock + 1) : until;
			continue;
		}
		lines.taken = p->cpu.intPrev && !p->cpu.jammed;
		uint16_t const from = p->cpu.pc;
		if (b->kind == ARC_65C02) {
			arc65C02CpuStep(&lines, &p->cpu);
		} else if (b->kind != ARC_DECO_CPU16 || lines.taken || !own(&lines)) {
			arc6502CpuStep(&lines, &p->cpu);
		}
		if ((uint16_t) (from - p->cpu.pc) <= ARC_WAIT_NEAR) {
			p->clock += arcWaitTurn(&wait_, p->cpu.pc, &p->cpu, sizeof(p->cpu), p->clock, p->event < until_ ? p->event : until_);
		}
	}
	stopped(p, isInTime(p, until));
	until_ = outer;
	arcWaitStart(&wait_);
}

void arc6502Stop(void) {
	until_ = INT64_MIN;
}

void arc6502Reset(struct Arc6502* p, const struct Arc6502Bus* b) {
	struct Lines lines = { b, p, false };
	int64_t const now = p->clock;
	if (b->kind == ARC_65C02) {
		arc65C02CpuReset(&lines, &p->cpu);
	} else {
		arc6502CpuReset(&lines, &p->cpu);
		p->cpu.s += b->kind == ARC_DECO_CPU16 ? 3 : 0;  // (MAME's leaves its stack as it was)
	}
	p->clock = b->kind == ARC_DECO_CPU16 ? now + 2 : p->clock;  // (it takes seven cycles, and that one two, as MAME has it)
	p->wrote = 0;
}

void arc6502Power(struct Arc6502* p, const struct Arc6502Bus* b) {
	memset(p, 0, sizeof(*p));
	p->event = INT64_MAX;
	p->cpu.x = 0x80;  // (What the registers hold at power isn't defined. MAME's keep comparisons with it in step.)
	arc6502Reset(p, b);
}

void arc6502Frame(struct Arc6502* p, int64_t cycles) {
	p->clock -= cycles;
	p->event -= p->event == INT64_MAX ? 0 : cycles;
}

void arc6502Loaded(struct Arc6502* p) {
	arc6502CpuLoaded(&p->cpu);
	p->held = p->held != 0, p->wrote = p->wrote != 0, p->nmi = p->nmi != 0, p->inTime = p->inTime != 0;
	p->clock = p->clock < -2 || p->clock > 100000 ? 0 : p->clock;  // (it may stop two cycles before a frame's end: slices.h)
}
