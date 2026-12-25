/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// Every board's Z80s, on one compiled copy of Arqulators' (cpu/z80), as src/cpu68k.c does the 68000s.

#include "board.h"

#include <string.h>

static struct Z80 cpu;
static struct ArcZ80* self;
static struct ArcZ80Bus* bus;
static int64_t clock_, until_;

static inline uint8_t busRead(uint16_t address) {
	const uint8_t* const page = bus->read[address >> 8];
	return page ? page[address & 255] : bus->readOther ? bus->readOther(address) : 0xFF;
}

static inline uint8_t busFetch(uint16_t address) {
	const uint8_t* const page = bus->fetch[address >> 8];
	if (page) {
		if (bus->longerOf) {
			self->longer = (uint8_t) (self->longer + bus->longer);
			while (self->longer >= bus->longerOf) {
				self->longer = (uint8_t) (self->longer - bus->longerOf), clock_++;
			}
		}
		return page[address & 255];
	}
	return busRead(address);
}

static inline void busWrite(uint16_t address, uint8_t data) {
	uint8_t* const page = bus->write[address >> 8];
	if (page) {
		page[address & 255] = data;
	} else if (bus->writeOther) {
		bus->writeOther(address, data);
	}
}

#define z80 cpu
#define Z80_STEP(n) (clock_ += (n))
#define Z80_READ(address) busRead((address))
#define Z80_FETCH(address) busFetch((address))
#define Z80_WRITE(address, data) busWrite((address), (data))
#define Z80_IN(address) (bus->in ? bus->in((address)) : 0xFF)
#define Z80_OUT(address, data) (bus->out ? bus->out((address), (data)) : (void) 0)
#include "z80.inc"

void arcZ80Map(struct ArcZ80Bus* b, uint16_t start, uint16_t end, const void* read, void* write) {
	for (unsigned page = start >> 8; page <= end >> 8; page++) {
		size_t const at = (page - (start >> 8)) << 8;
		b->read[page] = read ? (const uint8_t*) read + at : NULL;
		b->write[page] = write ? (uint8_t*) write + at : NULL;
	}
}

void arcZ80Power(struct ArcZ80* p) {
	memset(p, 0, sizeof(*p));
	z80Power(MOSFET_NMOS);
	// (What IX and IY hold at power isn't defined. MAME's ffff keeps comparisons with it in step.)
	cpu.ix.word = cpu.iy.word = 0xFFFF;
	z80Reset();
	p->cpu = cpu;
	p->event = INT64_MAX;
	p->vector = 0xFF;
}

void arcZ80Reset(struct ArcZ80* p) {
	if (p == self) {               // (it is running, and this is its event's doing: between two of its instructions)
		z80Reset();
		p->nmi = 0;
		return;
	}
	struct Z80 const outer = cpu;  // (which may be one that is running)
	cpu = p->cpu;
	z80Reset();
	p->cpu = cpu;
	p->nmi = 0;
	cpu = outer;
}

// Zilog's chips watch the bus for a RETI, which is told of here once it is done.
static bool returnsNext(void) {
	uint8_t bytes[2];
	for (unsigned i = 0; i < 2; i++) {
		uint16_t const at = (uint16_t) (cpu.pc + i);
		const uint8_t* const page = bus->fetch[at >> 8] ? bus->fetch[at >> 8] : bus->read[at >> 8];
		bytes[i] = page ? page[at & 255] : 0;
	}
	return bytes[0] == 0xED && bytes[1] == 0x4D;
}

void arcZ80Run(struct ArcZ80* p, struct ArcZ80Bus* b, int64_t until) {
	if (p->clock >= until) {
		return;
	}
	// Another may be in the middle of an access that has to see what this one has done by then.
	struct ArcZ80* const outer = self;
	struct ArcZ80Bus* const outerBus = bus;
	struct Z80 const outerCpu = cpu;
	int64_t const outerClock = clock_, outerUntil = until_;
	self = p, bus = b;
	cpu = p->cpu, clock_ = p->clock, until_ = until;
	while (clock_ < until_) {
		if (clock_ >= p->event) {
			bus->event(clock_);
		}
		if (p->held) {
			clock_ = p->event < until_ ? (p->event > clock_ ? p->event : clock_ + 1) : until_;
			continue;
		}
		if (p->nmi) {
			p->nmi = 0;
			z80Nmi();
			continue;
		}
		if (p->irq && z80Irq(p->vector)) {
			if (bus->acknowledge) {
				bus->acknowledge();
			}
			continue;
		}
		if (cpu.halt) {
			busFetch(cpu.pc);          // (a halted one goes on fetching, with whatever holds that up)
		}
		if (bus->returned && returnsNext()) {
			z80Instruction();
			bus->returned();
			continue;
		}
		z80Instruction();
	}
	p->cpu = cpu, p->clock = clock_;
	self = outer;
	if (outer) {
		bus = outerBus, cpu = outerCpu, clock_ = outerClock, until_ = outerUntil;
	}
}

int64_t arcZ80Now(void) {
	return clock_;
}

uint16_t arcZ80Pc(void) {
	return cpu.pc;
}

uint16_t arcZ80Hl(void) {
	return cpu.hl.word;
}

uint16_t arcZ80Bc(void) {
	return cpu.bc.word;
}

void arcZ80Stop(void) {
	until_ = clock_;
}

void arcZ80Wait(int64_t cycles) {
	clock_ += cycles;
}

void arcZ80Frame(struct ArcZ80* p, int64_t cycles) {
	p->clock -= cycles;
	p->event -= p->event == INT64_MAX ? 0 : cycles;
}

void arcZ80Loaded(struct ArcZ80* p) {
	cpu = p->cpu;
	z80Loaded();
	p->cpu = cpu;
	p->irq = p->irq != 0, p->nmi = p->nmi != 0, p->held = p->held != 0;
	p->clock = p->clock < -2 || p->clock > 100000 ? 0 : p->clock;  // (it may stop two cycles before a frame's end: slices.h)
}
