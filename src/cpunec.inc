/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// One kind of NEC's V series as a processor for boards (cpunec.h). The file that includes this defines NEC_KIND, and CORE, the name of
// its struct ArcNecCore. The one that runs is kept in `cpu`, where the compiler can reach it directly.

#include "cpunec.h"
#include "waits.h"

#include "board.h"

#include <string.h>

#define WIDE (NEC_KIND != NEC_V20 && NEC_KIND != NEC_V25)
#define ON_CHIP (NEC_KIND == NEC_V25 || NEC_KIND == NEC_V35)

static struct Nec cpu;
static struct ArcNec* self;  // NULL while none of this kind runs
static struct ArcNecBus* bus;
static int64_t wanted;       // the time it is to run to
static void lines(void);
static uint8_t loud;         // something was written, or the board asked: nec.inc skips the rounds of loops that wait, where nothing was

enum { PAGE = 1 << ARC_NEC_PAGE };

__attribute__((noinline)) static uint16_t otherRead(uint32_t a, uint16_t mask) {
	uint16_t const data = bus->readOther ? bus->readOther(a, mask) : 0xFFFF;
	lines();
	return data;
}

__attribute__((noinline)) static void otherWrite(uint32_t a, uint16_t data, uint16_t mask) {
	if (bus->writeOther) {
		bus->writeOther(a, data, mask);
	}
	lines();
}

static inline uint8_t* loudNow(void) {  // (always, for tests: arcWaitsRun)
	loud |= arcWaitsRun;
	return &loud;
}

static inline uint8_t read8(uint32_t a) {
	const uint8_t* const page = bus->read[a >> ARC_NEC_PAGE];
	if (__builtin_expect(page != NULL, 1)) {
		return page[a & (PAGE - 1)];
	}
	return (uint8_t) (!WIDE ? otherRead(a, 0x00FF) : a & 1 ? otherRead(a & ~1u, 0xFF00) >> 8 : otherRead(a, 0x00FF));
}

static inline void write8(uint32_t a, uint8_t data) {
	uint8_t* const page = bus->write[a >> ARC_NEC_PAGE];
	if (__builtin_expect(page != NULL, 1)) {
		page[a & (PAGE - 1)] = data, loud = 1;
	} else {
		otherWrite(WIDE ? a & ~1u : a, (uint16_t) (data * 0x101), WIDE && (a & 1) ? 0xFF00 : 0x00FF);
	}
}

static inline uint16_t read16(uint32_t a) {
	const uint8_t* const page = bus->read[a >> ARC_NEC_PAGE];
	if (__builtin_expect(page != NULL && (a & (PAGE - 1)) != PAGE - 1, 1)) {
		return (uint16_t) (page[a & (PAGE - 1)] | page[(a & (PAGE - 1)) + 1] << 8);
	}
	if (WIDE && !(a & 1)) {
		return otherRead(a, 0xFFFF);
	}
	uint8_t const low = read8(a);
	return (uint16_t) (low | read8((a + 1) & 0xFFFFF) << 8);
}

static inline void write16(uint32_t a, uint16_t data) {
	uint8_t* const page = bus->write[a >> ARC_NEC_PAGE];
	if (__builtin_expect(page != NULL && (a & (PAGE - 1)) != PAGE - 1, 1)) {
		page[a & (PAGE - 1)] = (uint8_t) data;
		page[(a & (PAGE - 1)) + 1] = (uint8_t) (data >> 8), loud = 1;
	} else if (WIDE && !(a & 1)) {
		otherWrite(a, data, 0xFFFF);
	} else {
		write8(a, (uint8_t) data);
		write8((a + 1) & 0xFFFFF, (uint8_t) (data >> 8));
	}
}

static uint16_t portRead(uint16_t port, uint16_t mask) {
	uint16_t const data = bus->in ? bus->in(port, mask) : 0xFFFF;
	lines();
	return data;
}

static void portWrite(uint16_t port, uint16_t data, uint16_t mask) {
	if (bus->out) {
		bus->out(port, data, mask);
	}
	lines();
}

static uint8_t in8(uint16_t port) {
	return (uint8_t) (!WIDE ? portRead(port, 0x00FF) : port & 1 ? portRead((uint16_t) (port - 1), 0xFF00) >> 8 : portRead(port, 0x00FF));
}

static void out8(uint16_t port, uint8_t data) {
	portWrite((uint16_t) (WIDE ? port & ~1u : port), (uint16_t) (data * 0x101), WIDE && (port & 1) ? 0xFF00 : 0x00FF);
}

static uint16_t in16(uint16_t port) {
	if (WIDE && !(port & 1)) {
		return portRead(port, 0xFFFF);
	}
	uint8_t const low = in8(port);
	return (uint16_t) (low | in8((uint16_t) (port + 1)) << 8);
}

static void out16(uint16_t port, uint16_t data) {
	if (WIDE && !(port & 1)) {
		portWrite(port, data, 0xFFFF);
	} else {
		out8(port, (uint8_t) data);
		out8((uint16_t) (port + 1), (uint8_t) (data >> 8));
	}
}

static uint8_t onChipIn(unsigned n) {
	uint8_t const data = bus->portIn ? bus->portIn(n) : 0xFF;
	lines();
	return data;
}

static void onChipOut(unsigned n, uint8_t data) {
	if (bus->portOut) {
		bus->portOut(n, data);
	}
	lines();
}

static uint8_t taken(void) {
	uint8_t const vector = bus->vector ? bus->vector() : self->vector;
	lines();
	return vector;
}

#define nec cpu
#define NEC_READ(a) read8(a)
#define NEC_WRITE(a, data) write8((a), (uint8_t) (data))
#define NEC_READ16(a) read16(a)
#define NEC_FETCH16(a) read16(a)
#define NEC_WRITE16(a, data) write16((a), (uint16_t) (data))
#define NEC_IN(port) in8((uint16_t) (port))
#define NEC_OUT(port, data) out8((uint16_t) (port), (uint8_t) (data))
#define NEC_IN16(port) in16(port)
#define NEC_OUT16(port, data) out16((port), (data))
#define NEC_VECTOR() taken()
#define NEC_PORT_IN(n) onChipIn(n)
#define NEC_PORT_OUT(n, data) onChipOut((n), (uint8_t) (data))
#define NEC_RESUMED (arcMameLike ? 2 : 0)
#define NEC_LOUD (*loudNow())
#if NEC_KIND == NEC_V25 || NEC_KIND == NEC_V35
#define NEC_OPCODES bus->opcodes
#define NEC_SECURE (bus->opcodes != NULL)
#endif
#include "nec.inc"
#undef nec

// MAME (its libretro core) looks after the sound a frame rate's square times a second, from its first 50th on, and every processor's turn ends
// there. That is only seen where a repeated instruction is cut short: it takes two cycles more to go on. True to MAME, not to a board.
static int64_t untilCut(struct ArcNec* p, int64_t until) {
	while (p->gap && p->cut >> 16 <= cpu.clock) {
		p->cut += p->gap;
	}
	return p->gap && p->cut >> 16 < until ? p->cut >> 16 : until;
}

static void cutsFrame(struct ArcNec* p, int64_t cycles) {
	int64_t const length = cycles << 16;
	p->cut = (p->gap ? p->cut : (int64_t) ((double) length * arcOutput.frameRate / 50)) - length;
	p->gap = (int64_t) ((double) length / arcOutput.frameRate);
}

// The board's functions may have changed the lines, the event or the time to stop at.
static void lines(void) {
	struct ArcNec* const p = self;
	loud = 1;
	necIrq(p->irq);
	cpu.poll = !p->polls;
	if (p->nmi) {
		p->nmi = 0;
		necNmi(true), necNmi(false);
	}
	#if NEC_KIND == NEC_V25 || NEC_KIND == NEC_V35
	for (unsigned n = 0; p->edges; n++, p->edges >>= 1) {
		if (p->edges & 1) {
			necInterrupt(n, false), necInterrupt(n, true);
		}
	}
	for (unsigned n = 0; n < 3; n++) {
		cpu.intp[n] = p->pins >> n & 1;
	}
	#endif
	int64_t const until = p->event < wanted ? p->event : wanted;
	necUntil = p->held ? INT64_MIN : arcMameLike ? untilCut(p, until) : until;
}

static void reset(struct ArcNec* p, struct ArcNecBus* b) {
	p->nmi = 0, p->edges = 0;
	if (p == self) {
		necReset();
		return;
	}
	struct Nec const outer = cpu;  // (which may be another that is running)
	struct ArcNecBus* const outerBus = bus;
	cpu = p->cpu, bus = b;
	necReset();
	p->cpu = cpu;
	cpu = outer, bus = outerBus;
}

static void run(struct ArcNec* p, struct ArcNecBus* b, int64_t until) {
	// Another may be in the middle of an access that has to see what this one has done by then.
	struct ArcNec* const outer = self;
	struct ArcNecBus* const outerBus = bus;
	int64_t const outerWanted = wanted, outerUntil = necUntil;
	uint32_t const outerCycles = necCycles, outerSpent = necSpent;
	if (outer) {
		outer->cpu = cpu;
	}
	self = p, bus = b, wanted = until;
	cpu = p->cpu;
	while (cpu.clock < wanted) {
		if (cpu.clock >= p->event) {
			bus->event(cpu.clock);
		}
		lines();
		if (p->held) {
			cpu.clock = p->event < wanted ? (p->event > cpu.clock ? p->event : cpu.clock + 1) : wanted;
		} else {
			necRun(necUntil);
		}
	}
	p->cpu = cpu;
	self = outer;
	if (outer) {
		bus = outerBus, cpu = outer->cpu, wanted = outerWanted, necUntil = outerUntil;
		necCycles = outerCycles, necSpent = outerSpent;
	}
}

static int64_t now(void) {
	return cpu.clock + (int64_t) necCycles * (ON_CHIP ? cpu.divider : 1);
}

static void stop(void) {
	wanted = cpu.clock;
}

enum { LONG_AGO = -1000000 };

static void frame(struct ArcNec* p, int64_t cycles) {
	p->cpu.clock -= cycles;
	for (unsigned i = 0; ON_CHIP && i < NEC_TIMERS; i++) {
		int64_t const at = p->cpu.at[i] == INT64_MAX ? INT64_MAX : p->cpu.at[i] - cycles;
		p->cpu.at[i] = at < LONG_AGO ? LONG_AGO : at;  // (as long ago as that only on a chip that is held)
	}
	if (arcMameLike) {
		cutsFrame(p, cycles);
	}
}

static void loaded(struct ArcNec* p, struct ArcNecBus* b) {
	bus = b;
	cpu = p->cpu;
	necLoaded();
	for (unsigned i = 0; ON_CHIP && i < NEC_TIMERS; i++) {  // (one that was due as the frame ended asks in the next)
		cpu.at[i] = p->cpu.at[i] < LONG_AGO ? 0 : p->cpu.at[i];
	}
	p->cpu = cpu;
	p->gap = p->gap < 0x10000 || p->gap >> 40 || (p->cut >> 40 && p->cut >> 40 != -1) ? 0 : p->gap;
}

const struct ArcNecCore CORE = { reset, run, now, stop, frame, loaded };
