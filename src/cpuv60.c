/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The one that runs is kept in `v60`, where the compiler can reach it directly; running another swaps the registers.
// cpuv70.c compiles this file once more, for boards that use more than 24 address lines.

#include "cpuv60.h"
#include "v60code.h"
#include "v60jit.h"

#include <setjmp.h>
#include <stddef.h>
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

// Programs mostly wait for an interrupt, in a loop that only reads memory. One that came back to its start with the same registers, and neither changed any
// memory nor asked the board anything, goes on so until the run's end: whole turns of it are passed over. Some count their turns as well (counts, below).
static struct {
	struct V60 cpu;      // at the loop's start
	uint32_t at;         // where that is
	uint8_t tries;       // turns that weren't like the one before
	uint8_t turns;       // and all since some were passed over
	bool whole;          // cpu is of this loop
	bool busy;           // the board was asked something since
	uint32_t changes;    // and how often memory has changed
	uint32_t known;      // the start of the last one of which turns were passed over
	uint32_t knownLast;  // and its jump back
} turn;
enum { NEAR = 64, KEPT = offsetof(struct V60, irq_line), ENOUGH = 6 };  // the longest way back that is looked at, and the bytes of the registers and flags

enum { PAGE = 1 << ARC_V60_PAGE };

// A load that compiled code has made already, but whose instruction is finished here
static struct {
	bool on;
	uint32_t value;
} made;
static uint32_t taken(void) {
	made.on = false;
	return made.value;
}

static inline uint8_t read8(uint32_t a) {
	a &= REACH;
	const uint8_t* const page = bus->read[a >> ARC_V60_PAGE];
	if (__builtin_expect(page != NULL, 1)) {
		return page[a & (PAGE - 1)];
	}
	turn.busy = true;
	if (__builtin_expect(made.on, 0)) {
		return (uint8_t) taken();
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
	if (__builtin_expect(made.on, 0)) {
		return (uint16_t) taken();
	}
	if (a & 1) {
		uint16_t const low = read8(a);
		return (uint16_t) (low | read8(a + 1) << 8);
	}
	turn.busy = true;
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
	if (__builtin_expect(made.on, 0)) {
		return taken();
	}
	if (a & 1) {
		uint32_t const low = read8(a), middle = read16(a + 1);
		return low | middle << 8 | (uint32_t) read8(a + 3) << 24;
	}
	uint32_t const low = read16(a);
	return low | (uint32_t) read16(a + 2) << 16;
}

static inline void written(const uint8_t* at, unsigned size) {  // was there a program?
	if (__builtin_expect(v60CodeAt(at), 0)) {
		v60JitWritten(at, size);
	}
}

static inline void write8(uint32_t a, uint8_t data) {
	a &= REACH;
	uint8_t* const page = bus->write[a >> ARC_V60_PAGE];
	if (__builtin_expect(page != NULL, 1)) {
		turn.changes += page[a & (PAGE - 1)] != data;
		page[a & (PAGE - 1)] = data;
		written(page + (a & (PAGE - 1)), 1);
	} else {
		turn.busy = true;
		bus->writeOther(a & ~1u, (uint16_t) (data * 0x101), a & 1 ? 0xFF00 : 0x00FF);
	}
}

static inline void write16(uint32_t a, uint16_t data) {
	a &= REACH;
	uint8_t* const page = bus->write[a >> ARC_V60_PAGE];
	if (__builtin_expect(page != NULL && (a & (PAGE - 1)) != PAGE - 1, 1)) {
		turn.changes += memcmp(page + (a & (PAGE - 1)), &data, 2) != 0;
		memcpy(page + (a & (PAGE - 1)), &data, 2);
		written(page + (a & (PAGE - 1)), 2);
	} else if (a & 1) {
		write8(a, (uint8_t) data);
		write8(a + 1, (uint8_t) (data >> 8));
	} else {
		turn.busy = true;
		bus->writeOther(a, data, 0xFFFF);
	}
}

static inline void write32(uint32_t a, uint32_t data) {
	a &= REACH;
	uint8_t* const page = bus->write[a >> ARC_V60_PAGE];
	if (__builtin_expect(page != NULL && (a & (PAGE - 1)) <= PAGE - 4, 1)) {
		turn.changes += memcmp(page + (a & (PAGE - 1)), &data, 4) != 0;
		memcpy(page + (a & (PAGE - 1)), &data, 4);
		written(page + (a & (PAGE - 1)), 4);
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
// Where an operand is whatever the instruction before has left (a reserved mode), it is address 0 here: what that was depends on how that one was run.
#define V60_UB() ((void) (v60.amflag = 0, v60.amout = 0))
#include "v60.inc"

static bool uses(const struct V60Operand* o, unsigned reg) {
	return o->base == reg || o->index == reg;
}

// A loop from `from` to the branch at `last` that would only wait, but for one counter that goes up or down by one each time, in a register or in memory:
// how many more turns are all like the last one, and where the counter is. Nothing else in it may see the counter, so only what counting does to the flags
// could make a difference, and that is always the same between a few values.
static struct {
	uint32_t from, last;
	uint8_t bytes[NEAR + V60_LONGEST];
	struct V60Inst in[8];
	const struct V60Inst* counter;
	unsigned count;
} kept;                                          // (it's the same loop most times)
static uint32_t counts(uint32_t from, uint32_t last, unsigned* reg, uint8_t** memory, unsigned* bytes, bool* up) {
	const uint8_t* const program = bus->read[(from & REACH) >> ARC_V60_PAGE];
	uint32_t const start = from & (PAGE - 1), size = last - from + V60_LONGEST;
	if (!program || start + size > PAGE || size > sizeof(kept.bytes)) {
		return 0;
	}
	struct V60Inst* const in = kept.in;
	const struct V60Inst* counter = NULL;
	unsigned count = 0;
	uint32_t written = 0;
	bool const same = kept.count && kept.from == from && kept.last == last && !memcmp(kept.bytes, program + start, size);
	if (same) {
		counter = kept.counter, count = kept.count;
	}
	kept.count = 0;
	for (uint32_t pc = from; !same; ) {
		uint32_t const at = pc & REACH;
		const uint8_t* const page = bus->read[at >> ARC_V60_PAGE];
		struct V60Inst* const i = &in[count++];
		if (!page || (at & (PAGE - 1)) > PAGE - V60_LONGEST) {
			return 0;
		}
		v60Decode(page + (at & (PAGE - 1)), pc, i);
		if (i->kind == V60_UP || i->kind == V60_DOWN || i->kind == V60_DBCC) {
			if (counter) {
				return 0;
			}
			counter = i;
		}
		if (pc == last) {
			break;
		}
		if (!i->kind || i->kind == V60_STEP || i->kind >= V60_PUSH || count == sizeof(kept.in) / sizeof(kept.in[0])) {
			return 0;
		}
		pc += i->length;
	}
	if (!counter || (in[count - 1].kind != V60_BCC && in[count - 1].kind != V60_DBCC) || in[count - 1].to != from) {
		return 0;
	}
	if (!same) {
		memcpy(kept.bytes, program + start, size);
	}
	kept.from = from, kept.last = last, kept.counter = counter, kept.count = count;
	bool const inReg = counter->a.kind == V60_REG;
	if (!inReg && counter->a.kind != V60_MEM) {
		return 0;
	}
	for (unsigned n = 0; n < count; n++) {
		const struct V60Operand* const o[2] = { &in[n].a, &in[n].b };
		for (unsigned k = 0; k < 2; k++) {
			if (in[n].kind == V60_BCC || (k && (in[n].kind == V60_TEST || &in[n] == counter))) {
				continue;
			} else if (o[k]->kind == V60_IND || o[k]->kind == V60_INC || o[k]->kind == V60_DEC) {
				return 0;
			} else if (o[k]->kind == V60_REG) {
				written |= 1u << o[k]->base;
			}
		}
	}
	const uint8_t* where = NULL;                 // (in the host's memory: a board may have the same at several addresses)
	for (int n = -1; n < (int) count; n++) {     // (the counter first)
		const struct V60Inst* const i = n < 0 ? counter : &in[n];
		if (i->kind == V60_BCC || (n >= 0 && i == counter)) {
			continue;
		}
		for (unsigned k = 0; k < (n < 0 || i->kind == V60_TEST ? 1 : 2); k++) {
			const struct V60Operand* const o = k ? &i->b : &i->a;
			unsigned const size = k ? i->size : i->from;
			if (n >= 0 && inReg && o->kind != V60_IMM && uses(o, counter->a.base)) {
				return 0;
			}
			if (o->kind != V60_MEM) {
				continue;
			}
			if ((o->base != V60_NONE && written >> o->base & 1) || (o->index != V60_NONE && written >> o->index & 1)) {
				return 0;
			}
			uint32_t const at = (o->by + (o->base == V60_NONE ? 0 : v60.reg[o->base]) + (o->index == V60_NONE ? 0 : v60.reg[o->index] * size)) & REACH;
			const uint8_t* const page = bus->read[at >> ARC_V60_PAGE];
			if (!page || (at & (PAGE - 1)) > PAGE - 4) {
				return 0;
			}
			const uint8_t* const here = page + (at & (PAGE - 1));
			if (n < 0) {
				if (bus->write[at >> ARC_V60_PAGE] != page) {
					return 0;
				}
				where = here;
			} else if (!inReg && (uintptr_t) here < (uintptr_t) where + counter->size && (uintptr_t) where < (uintptr_t) here + size) {
				return 0;
			}
		}
	}
	*up = counter->kind == V60_UP;
	uint32_t value;
	if (inReg) {
		*reg = counter->a.base, *memory = NULL, *bytes = counter->size;
		value = v60.reg[*reg];
	} else {
		*memory = (uint8_t*) (uintptr_t) where, *bytes = counter->size;
		memcpy(&value, *memory, 4);
	}
	if (counter->kind == V60_DBCC) {
		*bytes = 4;
		return value - 1;                        // (it ends at 0, which is all it looks at)
	}
	uint32_t const all = 0xFFFFFFFFu >> (32 - 8 * counter->size), half = (all >> 1) + 1;
	value &= all;
	if (*up) {                                   // the flags of 0 and of the first below 0 are others
		return value && value != half ? (value < half ? half - 1 : all) - value : 0;
	}
	return value && value != all && value != half - 1 ? value - (value < half ? 1 : half) : 0;
}

static inline void step(void);

// Runs one turn of the loop that counts() has looked at: was it all of it, from the start to the jump back? (A loop may be left and come into again, so
// two times at its start needn't be a turn apart.)
static bool wholeTurn(uint32_t from) {
	uint32_t pc = from;
	for (unsigned n = 0; n < kept.count; n++) {
		if (PC != pc || v60.icount <= 0) {
			return false;
		}
		pc += kept.in[n].length;
		step();
	}
	return PC == from;
}

// Behind a short jump back
static void turned(void) {
	uint32_t const from = PC, changes = turn.changes;
	bool const busy = turn.busy;
	turn.changes = 0, turn.busy = false;
	turn.turns = turn.at == from ? turn.turns + 1 : 0;
	if (turn.turns > 2 * ENOUGH) {
		v60JitBusy(from);                    // (a loop that does something)
		turn.turns = 0;
	}
	if (turn.at != from || busy || from == 0xFFFFFFFF) {  // (the last is what stands for none)
		turn.at = from, turn.cpu = v60, turn.whole = true, turn.tries = 0;
		return;
	} else if (turn.tries > ENOUGH) {
		return;
	}
	if (turn.whole) {
		int32_t const length = turn.cpu.icount - v60.icount, whole = (v60.icount - 1) / length;
		if (!changes && !memcmp(&turn.cpu, &v60, KEPT)) {
			v60.icount -= whole * length;
			turn.whole = false, turn.turns = 0;
			turn.known = from, turn.knownLast = v60.PPC;
			v60JitWaited(from);
			return;
		}
		unsigned reg = 0, bytes = 4;
		uint8_t* memory = NULL;
		bool up = false;
		uint32_t most;
		if ((++turn.tries == ENOUGH / 2 || from == turn.known) && changes <= 1 && whole > 2 && counts(from, v60.PPC, &reg, &memory, &bytes, &up) > 2) {
			uint32_t const last = v60.PPC;
			int32_t const each = (int32_t) (kept.count * ARC_V60_STEP);
			turn.cpu = v60;
			if (!wholeTurn(from)) {
				turn.at = 0xFFFFFFFF, turn.busy = false, turn.changes = 0;
				return;
			}
			bool const quiet = !turn.busy && turn.changes == (memory != NULL) && v60.icount > each && turn.cpu.icount - v60.icount == each;
			turn.busy = false, turn.changes = 0;
			// All but the counter has to be as it was
			if (!memory) {
				turn.cpu.reg[reg] = v60.reg[reg];
			}
			if (quiet && !memcmp(&turn.cpu, &v60, KEPT) && (most = counts(from, last, &reg, &memory, &bytes, &up)) > 1) {
				uint32_t const left = (uint32_t) ((v60.icount - 1) / each), turns = most - 1 < left ? most - 1 : left;
				uint32_t value = 0;
				memcpy(&value, memory ? memory : (uint8_t*) &v60.reg[reg], bytes);
				value += up ? turns : 0u - turns;
				memcpy(memory ? memory : (uint8_t*) &v60.reg[reg], &value, bytes);
				v60.icount -= (int32_t) turns * each;
				turn.whole = false, turn.tries = turn.turns = 0;
				turn.known = from, turn.knownLast = last;
				v60JitWaited(from);
				return;
			}
		}
	}
	turn.cpu = v60, turn.whole = true;
}

static inline void step(void) {
	v60.PPC = PC;
	v60.icount -= ARC_V60_STEP;
	v60.amout = 0, v60.amflag = 0;               // (an operand that there can't be doesn't get what an instruction before has left)
	uint8_t const op = OpRead8(PC);
	if (op == 0x48) {                            // BSR has its way before it pushes: the stack may be over the instruction itself
		uint32_t const to = PC + (uint32_t) (int16_t) OpRead16(PC + 1);
		SP -= 4;
		write32(SP, PC + 3);
		PC = to;
	} else {
		uint32_t const length = s_OpCodeTable[op]();  // (which may change PC itself)
		PC += length;
	}
	if (v60.irq_line != V60_LINE_CLEAR) {
		v60_try_irq();
	}
}

static void one(void) {
	step();
}

static uint32_t loadFor(uint32_t address, unsigned size) {
	return size == 1 ? read8(address) : size == 2 ? read16(address) : read32(address);
}

static void storeFor(uint32_t address, uint32_t data, unsigned size) {
	if (size == 1) {
		write8(address, (uint8_t) data);
	} else if (size == 2) {
		write16(address, (uint16_t) data);
	} else {
		write32(address, data);
	}
}

static void again(uint32_t value) {
	made.on = true, made.value = value;
}

// v60Run, with an eye on such loops, and with the recompiler for the rest
static void run(void) {
	struct V60Host const host = { &v60, bus->read, bus->write, __builtin_ctz(REACH + 1), self, loadFor, storeFor, again, one };
	enum { NONE = 0xFFFFFFFF, SHORT = 256 };     // (that near to the run's end, what the recompiler has left is done here)
	uint32_t loop = NONE;                        // the start of one that may only wait, while the program is in it
	bool jit = v60JitTurn(&host);
	if (v60.irq_line != V60_LINE_CLEAR) {
		v60_try_irq();
	}
	turn.at = NONE;
	if (jit && PC - turn.known <= turn.knownLast - turn.known && v60JitWaits(turn.known)) {
		loop = turn.known;                       // it waited in the last run already
	}
	while (v60.icount > 0) {
		if (jit && (loop == NONE || PC - loop > NEAR || !v60JitWaits(loop))) {
			if (v60JitRun(&host)) {
				loop = turn.at = NONE;               // (what compiled code did isn't in there)
				if (v60.irq_line != V60_LINE_CLEAR) {
					v60_try_irq();
				}
				continue;
			}
			if (v60.irq_line != V60_LINE_CLEAR) {
				v60_try_irq();
			}
			if (v60.icount <= 0) {
				break;
			}
			loop = v60JitWaits(PC) ? PC : NONE;
			turn.at = NONE, turn.busy = false, turn.changes = turn.turns = 0;
			jit = loop != NONE || v60.icount > (int32_t) SHORT;
		}
		step();
		if (v60.PPC - PC <= NEAR && v60.icount > 0) {
			turned();
		}
	}
}

void NAME(Power)(struct ArcV60* p, bool v70) {
	memset(p, 0, sizeof(*p));
	v60JitForget();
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
		v60.icount = (int32_t) (until - p->clock);
		run();
	} else {
		self->dead = 1;
	}
	self->clock = self->dead ? wanted : end - v60.icount;
	v60.icount = 0;
	v60.PPC = 0;
	NORMALIZEFLAGS();
	memset((uint8_t*) &v60 + offsetof(struct V60, op1), 0, sizeof(v60) - offsetof(struct V60, op1));  // (an instruction's own: it depends on how it was run)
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

void NAME(Loaded)(void) {
	v60JitLoaded();
}
