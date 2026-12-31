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

// Nothing outside the processor changes while it runs but by what it asks the board: `called` says that it did, so that its lines and its next event only have to
// be looked at again then. And a program that waits goes round a short loop that only reads memory: once a round has left everything as it was, all further
// ones up to the next event do too, and are skipped (as src/cpu68k.c does it for the 68000).
static bool called;
static struct {
	struct Z80 cpu;     // where the loop starts, a round ago,
	int64_t clock;      // when that was,
	uint8_t longer;     // and what the longer fetches had added up to
	uint16_t at;        // where it starts
	bool whole;         // the above are of this loop
	bool busy;          // something was written, or the board called, since
} turn;
enum { NEAR = 64 };     // the longest such loop, in bytes

static inline void board_(void) {  // the board was called
	called = turn.busy = true;
}

static uint8_t otherRead(uint16_t address) {
	uint8_t const data = bus->readOther ? bus->readOther(address) : 0xFF;
	board_();
	return data;
}

static void otherWrite(uint16_t address, uint8_t data) {
	if (bus->writeOther) {
		bus->writeOther(address, data);
	}
	board_();
}

static uint8_t portRead(uint16_t port) {
	uint8_t const data = bus->in ? bus->in(port) : 0xFF;
	board_();
	return data;
}

static void portWrite(uint16_t port, uint8_t data) {
	if (bus->out) {
		bus->out(port, data);
	}
	board_();
}

static inline uint8_t busRead(uint16_t address) {
	const uint8_t* const page = bus->read[address >> 8];
	return page ? page[address & 255] : otherRead(address);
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
		page[address & 255] = data, turn.busy = true;
	} else {
		otherWrite(address, data);
	}
}

#define z80 cpu
#define Z80_STEP(n) (clock_ += (n))
#define Z80_READ(address) busRead((address))
#define Z80_FETCH(address) busFetch((address))
#define Z80_WRITE(address, data) busWrite((address), (data))
#define Z80_IN(address) portRead((address))
#define Z80_OUT(address, data) portWrite((address), (data))
#include "z80.inc"

static void byteAt(void* at, uint32_t address, uint8_t* data, bool write) {
	struct ArcZ80Bus* const b = at;
	uint16_t const place = (uint16_t) address;
	if (write && b->write[place >> 8]) {
		b->write[place >> 8][place & 0xFF] = *data;
	} else if (write && b->writeOther) {
		b->writeOther(place, *data);
	} else if (!write) {
		*data = b->read[place >> 8] ? b->read[place >> 8][place & 0xFF] : b->readOther ? b->readOther(place) : 0xFF;
	}
}

void arcZ80Map(struct ArcZ80Bus* b, uint16_t start, uint16_t end, const void* read, void* write) {
	arcPagesOf(b->write, 8, 256, b, byteAt);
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

static bool isNext(uint8_t first, uint8_t second) {
	uint8_t bytes[2];
	for (unsigned i = 0; i < 2; i++) {
		uint16_t const at = (uint16_t) (cpu.pc + i);
		const uint8_t* const page = bus->fetch[at >> 8] ? bus->fetch[at >> 8] : bus->read[at >> 8];
		bytes[i] = page ? page[at & 255] : 0;
	}
	return bytes[0] == first && bytes[1] == second;
}

static __attribute__((noinline)) void oneMore(void) {
	z80Instruction();
}

// Only R, which counts the instructions, is another after a round of a loop that waits.
static bool isAsBefore(void) {
	struct Z80 before = turn.cpu;
	before.ir.byte.lo = cpu.ir.byte.lo;
	return turn.longer == self->longer && !memcmp(&before, &cpu, sizeof(cpu));
}

static void turnKeep(void) {
	turn.cpu = cpu, turn.clock = clock_, turn.longer = self->longer, turn.whole = true;
}

// The program has gone back a little. end: when the next thing happens that isn't its own doing.
static __attribute__((noinline)) void turnEnds(int64_t end) {
	if (turn.at != cpu.pc || turn.busy) {
		turn.at = cpu.pc, turn.whole = turn.busy = false;
		return;
	}
	if (!turn.whole || !isAsBefore()) {
		turnKeep();
		return;
	}
	if (self->irq || end - clock_ < 3 * (clock_ - turn.clock)) {
		return;
	}
	// One more round, to see that it doesn't look at R
	turnKeep();
	do {
		if (isNext(0xED, 0x5F) || isNext(0xDD, 0xED) || isNext(0xFD, 0xED)) {  // (LD A,R, whatever is put before it)
			turn.whole = false;
			return;
		}
		oneMore();
		if (turn.busy || cpu.halt || clock_ >= end) {
			return;
		}
	} while (cpu.pc != turn.at);
	if (isAsBefore()) {
		int64_t const length = clock_ - turn.clock, rounds = (end - clock_) / length;
		uint8_t const more = (uint8_t) (cpu.ir.byte.lo - turn.cpu.ir.byte.lo);
		cpu.ir.byte.lo = (uint8_t) ((cpu.ir.byte.lo & 0x80) | ((cpu.ir.byte.lo + (uint64_t) rounds * more) & 0x7F));
		clock_ += rounds * length;
	}
	turn.whole = false;
}

// A halted one runs NOPs of four cycles until something happens
static bool sleeps(int64_t end) {
	const uint8_t* const page = bus->fetch[cpu.pc >> 8];
	if (page ? bus->longerOf : !bus->read[cpu.pc >> 8]) {
		busFetch(cpu.pc);              // (it goes on fetching, with whatever holds that up)
		return false;
	}
	if (end <= clock_) {
		return false;
	}
	int64_t const steps = (end - clock_ + 3) / 4;
	cpu.ir.byte.lo = (uint8_t) ((cpu.ir.byte.lo & 0x80) | ((cpu.ir.byte.lo + (uint64_t) steps) & 0x7F));
	cpu.ei = cpu.p = 0;
	clock_ += 4 * steps;
	return true;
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
	turn.whole = false, turn.busy = true;
	while (clock_ < until_) {
		if (clock_ >= p->event) {
			bus->event(clock_);
			turn.busy = true;
		}
		if (p->held) {
			clock_ = p->event < until_ ? (p->event > clock_ ? p->event : clock_ + 1) : until_;
			continue;
		}
		if (p->nmi) {
			p->nmi = 0;
			z80Nmi();
			turn.busy = true;
			continue;
		}
		if (p->irq && z80Irq(p->vector)) {
			if (bus->acknowledge) {
				bus->acknowledge();
			}
			turn.busy = true;
			continue;
		}
		int64_t const end = p->event < until_ ? p->event : until_;
		if (cpu.halt && sleeps(end)) {
			continue;
		}
		if (bus->returned) {               // Zilog's chips watch the bus for a RETI, which is told of here once it is done.
			bool const returns = !cpu.halt && isNext(0xED, 0x4D);
			oneMore();
			if (returns) {
				bus->returned();
				turn.busy = true;
			}
			continue;
		}
		called = false;
		do {
			uint16_t const from = cpu.pc;
			z80Instruction();
			if ((uint16_t) (from - cpu.pc) <= NEAR && !cpu.halt) {
				turnEnds(end);
			}
		} while (clock_ < end && !called && !cpu.halt && !p->irq);
	}
	p->cpu = cpu, p->clock = clock_;
	self = outer;
	if (outer) {
		bus = outerBus, cpu = outerCpu, clock_ = outerClock, until_ = outerUntil;
		board_();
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
