/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The one that runs is kept in `v60`, where the compiler can reach it directly; running another swaps the registers.
// cpuv70.c compiles this file once more, for boards that use more than 24 address lines.

#include "cpuv60.h"

#include <setjmp.h>
#include <string.h>

#ifdef ARC_V70
#define BUS ArcV70Bus
#define NAME(x) arcV70##x
enum { REACH = (1 << 26) - 1 };
#else
#define BUS ArcV60Bus
#define NAME(x) arcV60##x
enum { REACH = (1 << 24) - 1 };
#endif

static struct V60 v60;
static struct ArcV60* self;  // NULL while none runs
static struct BUS* bus;
static int64_t end;          // where its clock is once v60.icount is used up
static int64_t wanted;       // and where it should run to
static jmp_buf unknown;

enum { PAGE = 1 << ARC_V60_PAGE };

static inline uint8_t read8(uint32_t a) {
	a &= REACH;
	const uint8_t* const page = bus->read[a >> ARC_V60_PAGE];
	if (__builtin_expect(page != NULL, 1)) {
		return page[a & (PAGE - 1)];
	}
	return (uint8_t) (a & 1 ? bus->readOther(a & ~1u, 0xFF00) >> 8 : bus->readOther(a, 0x00FF));
}

static inline uint16_t read16(uint32_t a) {
	a &= REACH;
	const uint8_t* const page = bus->read[a >> ARC_V60_PAGE];
	if (__builtin_expect(page != NULL && (a & (PAGE - 1)) != PAGE - 1, 1)) {
		uint16_t data;
		memcpy(&data, page + (a & (PAGE - 1)), 2);
		return data;
	}
	if (a & 1) {
		uint16_t const low = read8(a);
		return (uint16_t) (low | read8(a + 1) << 8);
	}
	return bus->readOther(a, 0xFFFF);
}

static inline uint32_t read32(uint32_t a) {
	a &= REACH;
	const uint8_t* const page = bus->read[a >> ARC_V60_PAGE];
	if (__builtin_expect(page != NULL && (a & (PAGE - 1)) <= PAGE - 4, 1)) {
		uint32_t data;
		memcpy(&data, page + (a & (PAGE - 1)), 4);
		return data;
	}
	if (a & 1) {
		uint32_t const low = read8(a), middle = read16(a + 1);
		return low | middle << 8 | (uint32_t) read8(a + 3) << 24;
	}
	uint32_t const low = read16(a);
	return low | (uint32_t) read16(a + 2) << 16;
}

static inline void write8(uint32_t a, uint8_t data) {
	a &= REACH;
	uint8_t* const page = bus->write[a >> ARC_V60_PAGE];
	if (__builtin_expect(page != NULL, 1)) {
		page[a & (PAGE - 1)] = data;
	} else {
		bus->writeOther(a & ~1u, (uint16_t) (data * 0x101), a & 1 ? 0xFF00 : 0x00FF);
	}
}

static inline void write16(uint32_t a, uint16_t data) {
	a &= REACH;
	uint8_t* const page = bus->write[a >> ARC_V60_PAGE];
	if (__builtin_expect(page != NULL && (a & (PAGE - 1)) != PAGE - 1, 1)) {
		memcpy(page + (a & (PAGE - 1)), &data, 2);
	} else if (a & 1) {
		write8(a, (uint8_t) data);
		write8(a + 1, (uint8_t) (data >> 8));
	} else {
		bus->writeOther(a, data, 0xFFFF);
	}
}

static inline void write32(uint32_t a, uint32_t data) {
	a &= REACH;
	uint8_t* const page = bus->write[a >> ARC_V60_PAGE];
	if (__builtin_expect(page != NULL && (a & (PAGE - 1)) <= PAGE - 4, 1)) {
		memcpy(page + (a & (PAGE - 1)), &data, 4);
	} else if (a & 1) {
		write8(a, (uint8_t) data);
		write16(a + 1, (uint16_t) (data >> 8));
		write8(a + 3, (uint8_t) (data >> 24));
	} else {
		write16(a, (uint16_t) data);
		write16(a + 2, (uint16_t) (data >> 16));
	}
}

// (Out of line: the jump may not be made from the function that set it.)
__attribute__((noinline, cold, noreturn)) static void stuck(void) {
	longjmp(unknown, 1);
}

#define V60_READ8(a) read8(a)
#define V60_READ16(a) read16(a)
#define V60_READ32(a) read32(a)
#define V60_WRITE8(a, data) write8((a), (uint8_t) (data))
#define V60_WRITE16(a, data) write16((a), (uint16_t) (data))
#define V60_WRITE32(a, data) write32((a), (uint32_t) (data))
// Nothing is on the I/O bus of any board here.
#define V60_IN8(p) ((void) (p), 0xFF)
#define V60_IN16(p) ((void) (p), 0xFFFF)
#define V60_IN32(p) ((void) (p), 0xFFFFFFFF)
#define V60_OUT8(p, data) ((void) (p), (void) (data))
#define V60_OUT16(p, data) ((void) (p), (void) (data))
#define V60_OUT32(p, data) ((void) (p), (void) (data))
#define V60_IRQ_VECTOR() bus->vector()
#define V60_FATAL(...) stuck()
#include "v60.inc"

void NAME(Power)(struct ArcV60* p, bool v70) {
	memset(p, 0, sizeof(*p));
	v60Power();
	v60.reg[45] = v70 ? 0x7000 : 0x6000;  // PIR, which says what it is
	p->cpu = v60;
}

void NAME(Run)(struct ArcV60* p, struct BUS* b, int64_t until) {
	if (p->dead || p->clock >= until) {
		p->clock = p->clock > until ? p->clock : until;
		return;
	}
	self = p, bus = b;
	v60 = p->cpu;
	v60.icount = 0;
	end = wanted = until;
	if (!setjmp(unknown)) {
		v60Run((int32_t) (until - p->clock));
	} else {
		self->dead = 1;
	}
	self->clock = self->dead ? wanted : end - v60.icount;
	v60.icount = 0;
	self->cpu = v60;
	self = NULL;
}

void NAME(Irq)(struct ArcV60* p, bool line) {
	(p == self ? &v60 : &p->cpu)->irq_line = line ? V60_LINE_ASSERT : V60_LINE_CLEAR;
}

int64_t NAME(Now)(void) {
	return end - v60.icount;
}

void NAME(Stop)(void) {
	end -= v60.icount;
	v60.icount = 0;
}
