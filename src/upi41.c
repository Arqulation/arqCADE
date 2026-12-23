/* Copyright (c) Dan Boris, Mirko Buffoni, Aaron Giles, Couriersud
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's devices/cpu/mcs48/mcs48.cpp (BSD-3-Clause), on Arqulators' MCS-48. */

#include "upi41.h"

#include <string.h>

enum { FROM_FULL = 1, TO_FULL = 2, PIN_FROM = 0x10, PIN_TO = 0x20, NOTHING = 0x00, JUMP_ZERO = 0xC6, JUMP_NOT_ZERO = 0x96 };

struct Pins {
	struct Upi41* chip;
	const struct Upi41Bus* bus;
	int given;  // an instruction to do in place of the next that is read, or -1
};

static uint8_t program(struct Pins* p, unsigned at) {
	int const given = p->given;
	p->given = -1;
	return given >= 0 ? (uint8_t) given : p->bus->program[at & 0x7FF];
}

static void out(const struct Upi41* u, const struct Upi41Bus* b, unsigned port, uint8_t data) {
	if (port == 2 && u->flags) {
		data &= (uint8_t) ~((u->status & FROM_FULL ? 0 : PIN_FROM) | (u->status & TO_FULL ? PIN_TO : 0));
	}
	if (port) {
		b->out(port, data);
	}
}

#define MCS48_NAME(x) upi41Cpu##x
#define MCS48_BUS struct Pins
#define MCS48_ROM(m, a) program(m, a)
#define MCS48_XRD(m, a) ((void) (a), 0xFF)
#define MCS48_XWR(m, a, v) ((void) (a), (void) (v))
#define MCS48_IN(m, p) ((p) ? (m)->bus->in(p) : 0xFF)
#define MCS48_OUT(m, p, v) out((m)->chip, (m)->bus, p, v)
#define MCS48_T0(m) (m)->bus->test(0)
#define MCS48_T1(m) (m)->bus->test(1)
#define MCS48_INT(m) (!((m)->chip->status & TO_FULL))
#define MCS48_EXPANDER(m, op, p, v) ((void) (op), (void) (p), (void) (v), 15)
#define MCS48_RAM_MASK 0x7F
#include "mcs48.inc"

static void flagsChanged(const struct Upi41* u, const struct Upi41Bus* b) {
	if (u->flags) {
		out(u, b, 2, u->cpu.p2);
	}
}

// A jump on something the MCS-48 can't see: one on its accumulator, which goes the same way
static int jump(const struct Mcs48* c, bool taken) {
	return (c->a == 0) == taken ? JUMP_ZERO : JUMP_NOT_ZERO;
}

// The next instruction, where it isn't the MCS-48's: it is done here, and one as long takes its place.
static int meaning(struct Upi41* u, const struct Upi41Bus* b) {
	struct Mcs48* const c = &u->cpu;
	int const op = b->program[c->pc & 0x7FF];
	switch (op) {
	case 0x02:  // OUT DBB,A
		u->fromIt = c->a, u->status |= FROM_FULL;
		flagsChanged(u, b);
		return NOTHING;
	case 0x22:  // IN A,DBB
		c->a = u->toIt, u->status &= (uint8_t) ~TO_FULL;
		flagsChanged(u, b);
		return NOTHING;
	case 0x90:  // MOV STS,A
		u->status = (uint8_t) ((u->status & 15) | (c->a & 0xF0));
		return NOTHING;
	case 0xF5:  // EN FLAGS
		u->flags = 1;
		flagsChanged(u, b);
		return NOTHING;
	case 0x86:  // JOBF
		return jump(c, u->status & FROM_FULL);
	case 0xD6:  // JNIBF
		return jump(c, !(u->status & TO_FULL));
	case 0xE5:  // EN DMA (whose pins no board here has wired)
	case 0x08: case 0x75: case 0x80: case 0x81: case 0x88: case 0x91: case 0x98:  // the MCS-48's for a bus that it hasn't
		return NOTHING;
	default:
		return op;
	}
}

void upi41Run(struct Upi41* u, const struct Upi41Bus* b, int64_t until) {
	struct Pins pins = { u, b, -1 };
	const struct Mcs48* const c = &u->cpu;
	while (u->clock < until) {
		bool const called = !c->inInterrupt && ((c->intEnabled && (u->status & TO_FULL)) || (c->timerRequest && !c->timerDelay));
		pins.given = called ? -1 : meaning(u, b);
		u->clock += upi41CpuStep(&pins, &u->cpu);
	}
}

void upi41Reset(struct Upi41* u, const struct Upi41Bus* b) {
	upi41CpuReset(&u->cpu);
	u->status = u->flags = 0, u->fromIt = 0xFF;
	out(u, b, 1, 0xFF);
	out(u, b, 2, 0xFF);
}

void upi41Power(struct Upi41* u, const struct Upi41Bus* b) {
	memset(u, 0, sizeof(*u));
	upi41Reset(u, b);
}

uint8_t upi41Read(struct Upi41* u, const struct Upi41Bus* b, unsigned a0) {
	if (a0) {
		return (uint8_t) ((u->status & 0xF3) | (u->cpu.f1 ? 8 : 0) | (u->cpu.psw & MCS48_F0 ? 4 : 0));
	}
	u->status &= (uint8_t) ~FROM_FULL;
	flagsChanged(u, b);
	return u->fromIt;
}

void upi41Write(struct Upi41* u, const struct Upi41Bus* b, unsigned a0, uint8_t data) {
	u->toIt = data, u->status |= TO_FULL;
	u->cpu.f1 = a0 != 0;
	flagsChanged(u, b);
}

void upi41Loaded(struct Upi41* u) {
	upi41CpuLoaded(&u->cpu);
	u->flags = u->flags != 0;
	u->clock = u->clock < 0 || u->clock > 100000 ? 0 : u->clock;
}
