/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// Every board's 68000s, on one compiled copy of Arqulators' (cpu/m68k). The one that runs is kept in `cpu`,
// where the compiler can reach it directly; running another swaps the registers.

#define M68K_FAULTS
#include "board.h"

#include <setjmp.h>
#include <string.h>

static struct M68000 cpu;
static struct Arc68k* self;
static struct Arc68kBus* bus;
static int64_t clock_, until_;
static uint16_t last;  // the last word on the data bus, what a read that nothing answers gives
static jmp_buf fault;

static inline uint16_t busRead(unsigned upper, unsigned lower, uint32_t address) {
	const uint8_t* const page = bus->read[address >> ARC_68K_PAGE];
	uint16_t data;
	if (__builtin_expect(page != NULL, 1)) {
		memcpy(&data, page + (address & ((1 << ARC_68K_PAGE) - 2)), 2);
	} else {
		self->bus = last;
		data = bus->readOther(address & ~1u, (uint16_t) ((upper ? 0xFF00 : 0) | (lower ? 0x00FF : 0)));
	}
	return last = data;
}

static inline void busWrite(unsigned upper, unsigned lower, uint32_t address, uint16_t data) {
	uint8_t* const page = bus->write[address >> ARC_68K_PAGE];
	last = data;
	if (__builtin_expect(page != NULL, 1)) {
		uint8_t* const at = page + (address & ((1 << ARC_68K_PAGE) - 2));
		if (upper & lower) {
			memcpy(at, &data, 2);
		} else {
			uint16_t word;
			memcpy(&word, at, 2);
			word = (uint16_t) (upper ? (word & 0x00FF) | (data & 0xFF00) : (word & 0xFF00) | (data & 0x00FF));
			memcpy(at, &word, 2);
		}
		return;
	}
	bus->writeOther(address & ~1u, data, (uint16_t) ((upper ? 0xFF00 : 0) | (lower ? 0x00FF : 0)));
}

// An autovectored interrupt's acknowledge is a 6800 bus cycle (Motorola's M68000 User's Manual, 5.1.4 and
// appendix B): the 68000 waits for its E clock, which is low for 6 of its cycles and high for 4, to fall, then
// takes a whole period of it.
static inline void acknowledge(int level) {
	unsigned const e = (unsigned) ((clock_ + self->phase) % 10);
	clock_ += (15 - e) % 10 + 10;
	if (bus->acknowledge) {
		bus->acknowledge(level);
	}
}

#define m68k cpu
#define M68K_IDLE(clocks) (clock_ += (clocks))
#define M68K_WAIT(clocks) (clock_ += (clocks))
#define M68K_READ(upper, lower, address, data) busRead((upper), (lower), (address) & 0xFFFFFF)
#define M68K_WRITE(upper, lower, address, data) busWrite((upper), (lower), (address) & 0xFFFFFF, (data))
#define M68K_LOCKABLE 1
#define M68K_ADDRESS_ERROR() longjmp(fault, 1)
#define M68K_SPLIT
#define M68K_IACK(level) acknowledge((int) (level))
#include "m68k.inc"

void arc68kMap(struct Arc68kBus* b, uint32_t start, uint32_t end, const void* read, void* write) {
	for (uint32_t page = start >> ARC_68K_PAGE; page <= end >> ARC_68K_PAGE; page++) {
		size_t const at = (size_t) (page - (start >> ARC_68K_PAGE)) << ARC_68K_PAGE;
		b->read[page] = read ? (const uint8_t*) read + at : NULL;
		b->write[page] = write ? (uint8_t*) write + at : NULL;
	}
}

static void enter(struct Arc68k* p, struct Arc68kBus* b) {
	self = p, bus = b;
	cpu = p->cpu, clock_ = p->clock, last = p->bus;
}

static void leave(void) {
	self->cpu = cpu, self->clock = clock_, self->bus = last;
}

void arc68kPower(struct Arc68k* p, struct Arc68kBus* b) {
	memset(p, 0, sizeof(*p));
	enter(p, b);
	m68kPower();
	leave();
	arc68kReset(p, b);
}

void arc68kReset(struct Arc68k* p, struct Arc68kBus* b) {
	enter(p, b);
	if (!cpu.r.s) {
		uint32_t const user = cpu.r.a[7];
		cpu.r.a[7] = cpu.r.sp;
		cpu.r.sp = user;
	}
	cpu.r.s = 1, cpu.r.t = 0, cpu.r.i = 7;
	cpu.r.stop = cpu.r.reset = cpu.r.fault = cpu.r.faulting = cpu.r.halt = false;
	cpu.r.a[7] = (uint32_t) busRead(1, 1, 0) << 16 | busRead(1, 1, 2);
	cpu.r.pc = (uint32_t) busRead(1, 1, 4) << 16 | busRead(1, 1, 6);
	clock_ += 40;  // (the manual's table 8-14: 40 cycles to the first instruction)
	if (!setjmp(fault)) {
		m_prefetch();
		m_prefetch();
	}
	leave();
}

void arc68kRun(struct Arc68k* p, struct Arc68kBus* b, int64_t until) {
	if (p->clock >= until) {
		return;
	}
	if (p->held) {
		p->clock = until;
		return;
	}
	enter(p, b);
	until_ = until;
	setjmp(fault);  // an address error comes back here, its exception due before the next instruction
	while (clock_ < until_) {
		if (self->irq > cpu.r.i && !cpu.r.halt) {
			int const level = self->irq;
			m68kInterrupt(Vector_Level1 + (uint32_t) level - 1, (uint32_t) level);
			continue;
		}
		if (cpu.r.stop || cpu.r.halt) {
			clock_ = until_;
			break;
		}
		m68kInstruction();
	}
	leave();
	self = NULL;
}

int64_t arc68kNow(void) {
	return clock_;
}

void arc68kStop(void) {
	until_ = clock_;
}

void arc68kIrq(struct Arc68k* p, int level) {
	p->irq = level;
}

void arc68kFrame(struct Arc68k* p, int64_t cycles) {
	p->clock -= cycles;
	p->phase = (uint32_t) ((p->phase + cycles) % 10);
}

void arc68kLoaded(struct Arc68k* p) {
	cpu = p->cpu;
	m68kLoaded();
	p->cpu = cpu;
	p->phase %= 10;
	p->irq &= 7;
	p->clock = p->clock < 0 || p->clock > 100000 ? 0 : p->clock;
}
