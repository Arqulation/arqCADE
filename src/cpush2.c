/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

#include "cpush2.h"

#include "sh2.h"
#include "sh2jit.h"

#include <string.h>

enum { PAGE = 0x10000, NEVER = SH2_TS_DISABLED, FAR = 100000000, PATIENCE = 3 };

struct ArcSh2Hooks arcSh2Hooks;
uint8_t arcSh2Kind[1u << 11];
uintptr_t arcSh2Fetch[1u << 16];

static const struct ArcSh2Bus* bus;
static struct ArcSh2* self;
static uint8_t* writable[1u << 11];  // for each 64 KiB: the RAM there
static uint32_t ramMask;
static uint16_t nothing[PAGE / 2];
static int64_t limit;                // how far this run goes
static int32_t next;                 // and where it has to stop before
static struct {                      // the last longword that the program wrote into a RAM
	uint32_t at, value, step;        // step: by how much it was more than what it had written there before
	int32_t time, length;            // when, and how long after that
	unsigned rounds, patience;       // how often in a row it was as much more after as long a time, and how often it has to be until somebody looks
	bool look;
} turn;

void arcSh2Bytes(struct ArcSh2Bytes* s, bool load, void* data, size_t size) {
	if ((size_t) (s->end - s->at) < size) {
		s->over = true;
		return;
	}
	if (load) {
		memcpy(data, s->at, size);
	} else {
		memcpy(s->at, data, size);
	}
	s->at += size;
}

// --- The bus ---

static inline uint32_t bitsOf(uint32_t at, unsigned size) {
	return (0xFFFFFFFFu >> ((4 - size) * 8)) << (((at & 3) ^ (4 - size)) << 3);
}

// What an access takes, as the SH7604's hardware manual (section 7) has it, in the cycles that a program asks for in the bus controller's registers.

// An access to an area: two cycles, and those in WCR, or in BCR1 where WCR says "long". Where the area's bus is narrower than what is wanted (BCR2;
// area 0's comes from two pins), as many times.
static int32_t cyclesOf(unsigned area, unsigned size) {
	unsigned const waits = CPU[0].BSC.WCR >> (2 * area) & 3, kind = area > 1 ? 4 : area ? 2 : 0;  // (BCR1 has one setting for areas 2 and 3)
	unsigned const width = area ? CPU[0].BSC.BCR2 >> (2 * area) & 3 : 3, times = width == 1 ? size : width == 2 && size == 4 ? 2 : 1;
	return (int32_t) times * (waits < 3 ? 2 + (int32_t) waits : 5 + (int32_t) (CPU[0].BSC.BCR1 >> (kind + 4) & 3));
}

// Area 3 may have a DRAM. Its row takes two cycles, for the precharge and for RAS, each one more with MCR's TRP and RCD; a column the cycles that WCR
// gives CAS, and one more, which is the precharge of the next access as well if that comes at once. In the page mode (MCR's BE) one row serves all
// columns of an access: the two of a longword where the DRAM has 16 bits, and those of the cache's line. (A synchronous DRAM's cycles are the
// core's to count. The refresh, about 1% of the time, isn't counted.)
static int32_t cyclesOfRam(unsigned size, bool along, bool atOnce) {
	unsigned const kind = CPU[0].BSC.BCR1 & 7, mcr = CPU[0].BSC.MCR;
	int32_t const columns = size == 4 && !(mcr & 0x40) ? 2 : 1;
	int32_t const row = 2 + (int32_t) (mcr >> 15 & 1) + (int32_t) (mcr >> 14 & 1), column = 2 + (int32_t) (CPU[0].BSC.WCR >> 6 & 3);
	if (kind == 1 || kind == 5) {
		return 0;
	} else if (kind != 2 && kind != 3) {
		return cyclesOf(3, size);
	} else if (mcr & 0x400) {
		return (along ? 0 : row - atOnce) + columns * column;
	}
	return columns * (row + column - 1) + !(along || atOnce);
}

// The cycles before an access, which keep two memories from driving the bus at once: after a read, where another area is read or anything written,
// those that WCR has for the area of that read, and one before a write in any case; less what has gone by since.
static int32_t idlesBefore(uint32_t at, bool write, int32_t gap) {
	uint32_t const before = CPU[0].BSC.last_mem_addr;
	if (!CPU[0].BSC.last_mem_type || !(write || (before ^ at) & 0x06000000)) {
		return 0;
	}
	int32_t const idles = CPU[0].BSC.WCR >> (8 + 2 * (before >> 25 & 3)) & 3;
	return idles > gap ? idles - gap : write && !gap ? 1 : 0;
}

// (MAME counts nothing, but two cycles for each of the DMA's transfers.)
static void spend(uint32_t at, unsigned size, bool write, int32_t* dma) {
	if (arcMameLike) {
		*(dma ? dma : &SH7095_mem_timestamp) += dma && write ? 2 : 0;
		return;
	}
	bool const along = arcSh2Hooks.burst, own = dma != NULL;
	int32_t const gap = along || own ? 0 : SH7095_mem_timestamp - CPU[0].BSC.last_mem_time;
	int32_t const idles = along ? 0 : idlesBefore(at, write, gap);
	bool const atOnce = !gap && !idles && CPU[0].BSC.last_mem_addr >= 0x06000000;
	int32_t const cycles = idles + (at >= 0x06000000 ? cyclesOfRam(size, along, atOnce) : cyclesOf(at >> 25, size));
	*(own ? dma : &SH7095_mem_timestamp) += cycles;
	if (along && !own) {
		CPU[0].BSC.last_mem_time = SH7095_mem_timestamp;  // (which the core notes for a line's first access only)
	}
}

static inline const void* plain(uint32_t at) {
	return arcSh2Kind[at >> 16] & ARC_SH2_PLAIN ? (const void*) SH7095_FastMap[at >> 16] : NULL;
}

// A write to a RAM: the recompiler hears of it where programs may have been compiled from there
static void ramWrite(uint8_t* to, uint32_t at, uint32_t value, unsigned size, bool byDma) {
	uint32_t const offset = at & ramMask;
	if (!(arcSh2Kind[at >> 16] & ARC_SH2_TOLD)) {
		// (nothing is compiled from there)
	} else if (byDma) {
		sh2CodeWrite(offset, size);
	} else {
		sh2CodeWriteCpu(offset, size);
	}
	if (size == 4) {
		ne16_wbo_be32(to, at & (PAGE - 1), value);
	} else if (size == 2) {
		ne16_wbo_be16(to, at & (PAGE - 1), (uint16_t) value);
	} else {
		ne16_wbo_be8(to, at & (PAGE - 1), (uint8_t) value);
	}
}

static void plan(void) {
	int64_t first = limit;
	first = self->event < first ? self->event : first;
	first = self->dma < first ? self->dma : first;
	first = turn.look && turn.time < first ? turn.time : first;
	next = first < INT32_MIN ? INT32_MIN : (int32_t) first;
}

// Each longword that the program writes into a RAM: is it perhaps counting the rounds of a loop that waits? (See below, "Waiting".)
static void counted(uint32_t at, uint32_t value) {
	int32_t const time = SH7095_mem_timestamp;
	if (at != turn.at) {
		turn.rounds = 0;
	} else {
		uint32_t const step = value - turn.value;
		int32_t const length = time - turn.time;
		turn.rounds = step == turn.step && length == turn.length ? turn.rounds + 1 : 0;
		turn.step = step, turn.length = length;
	}
	turn.at = at, turn.value = value, turn.time = time;
	if (turn.rounds >= turn.patience && (int64_t) next - time > 8 * (int64_t) turn.length) {
		turn.look = true;
		plan();
	}
}

// Area 0, where it has 16 bits of the bus. (The core makes two accesses of one of 32 bits.)
static void low(uint32_t at, uint32_t* data, unsigned size, bool write, int32_t* dma) {
	spend(at, size, write, dma);
	unsigned const up = at & 2 ? 0 : 16;
	uint32_t const mask = (bitsOf(at & 1, size) >> 16) << up;
	const void* const from = plain(at);
	if (!write) {
		*data = (*data & 0xFFFF0000) | (from ? ne16_rbo_be16(from, at & ~1u) : (uint16_t) (bus->read(at & ~3u, mask) >> up));
	} else if (writable[at >> 16]) {
		ramWrite(writable[at >> 16], at, size == 1 && !(at & 1) ? *data >> 8 : *data, size, dma != NULL);
	} else if (!from) {
		bus->write(at & ~3u, *data << up, mask);
	}
}

// And the areas with all 32
static void whole(uint32_t at, uint32_t* data, unsigned size, bool write, int32_t* dma) {
	spend(at, size, write, dma);
	const void* const from = plain(at);
	if (!write) {
		*data = from ? ne16_rbo_be32(from, at & ~3u) : bus->read(at & ~3u, bitsOf(at, size));
	} else if (writable[at >> 16]) {
		ramWrite(writable[at >> 16], at, *data >> (((at & 3) ^ (4 - size)) << 3), size, dma != NULL);
		if (size == 4 && !dma) {
			counted(at, *data);
		}
	} else if (!from) {
		bus->write(at & ~3u, *data, bitsOf(at, size));
	}
}

// --- Loading ---

static uint8_t vector(void) {
	return (uint8_t) (64 + CPU[0].IRL / 2);
}

static void dmaEvent(int32_t at) {
	if (self) {
		self->dma = at;
		plan();
	}
}

void arcSh2Load(const struct ArcSh2Bus* with) {
	bus = with;
	self = NULL;
	arcSh2Hooks = (struct ArcSh2Hooks) { .low = low, .middle = whole, .high = whole, .wide = bus->wide, .dmaEvent = dmaEvent, .ram = nothing, .ramBits = 16, .ramBase = 0x07FF0000 };
	memset(arcSh2Kind, 0, sizeof(arcSh2Kind));
	memset(writable, 0, sizeof(writable));
	ramMask = 0;
	for (uint32_t page = 0; page < 1u << 16; page++) {
		arcSh2Fetch[page] = SH7095_FastMap[page] = (uintptr_t) nothing - (page << 16);
	}
}

void arcSh2Map(uint32_t start, void* words, uint32_t size, enum ArcSh2Memory kind) {
	static const uint8_t kinds[] = { ARC_SH2_PLAIN | ARC_SH2_CODE | ARC_SH2_STILL, ARC_SH2_PLAIN | ARC_SH2_CODE | ARC_SH2_TOLD, ARC_SH2_PLAIN };
	for (uint32_t at = 0; at < size; at += PAGE) {
		for (uint32_t top = 0; top < 0x40000000; top += 0x20000000) {  // through the cache or not
			uint32_t const A = top + start + at;
			arcSh2Fetch[A >> 16] = SH7095_FastMap[A >> 16] = (uintptr_t) words + at - A;
		}
		arcSh2Kind[(start + at) >> 16] = kinds[kind];
		writable[(start + at) >> 16] = kind == ARC_SH2_ROM ? NULL : (uint8_t*) words + at;
	}
	if (kind == ARC_SH2_RAM) {
		ramMask = size - 1;
		arcSh2Hooks.ram = words, arcSh2Hooks.ramBase = start, arcSh2Hooks.ramBits = (unsigned) __builtin_ctz(size);
	}
}

void arcSh2Start(void) {
	memset(&turn, 0, sizeof(turn));
	turn.patience = PATIENCE;
	for (unsigned i = 0; i < 2; i++) {
		sh2Init(&CPU[i], i, i, vector);
		sh2SetMD5(&CPU[i], false);
	}
	sh2JitInit(&next);
	arcSh2Mode();
}

// Exact interprets; the others run compiled code, which does the same step for step.
void arcSh2Mode(void) {
	arcSh2Hooks.timing = arcMameLike ? ARC_SH2_UNTIMED : ARC_SH2_AS_TOLD;
	sh2JitEnable(arcMode != ARC_MODE_EXACT);
}

// --- Waiting ---

// Many programs wait for an interrupt in a loop that counts its rounds in the RAM (Psikyo's take their random numbers from the count). Such a round
// leaves the processor as it was, but for the count and for the time. When it is seen to do that, as many rounds as there is time for before the
// next event are done at once. What comes of it is the same, to the cycle.

enum { STEPS = 40, TRIES = 3 };
struct Step {
	uint16_t word;
	uint32_t at;  // where a load or store goes
};
struct Round {    // the processor where a round begins
	struct Sh2 cpu;
	int32_t busTime;
	uint32_t value;
};

// The times that move on with the processor, and those that may also have stood still, before the round began
static const uint16_t times[] = {
	offsetof(struct Sh2, timestamp), offsetof(struct Sh2, MA_until), offsetof(struct Sh2, MM_until), offsetof(struct Sh2, write_finish_timestamp),
	offsetof(struct Sh2, divide_finish_timestamp), offsetof(struct Sh2, BSC.sdram_finish_time), offsetof(struct Sh2, BSC.last_mem_time),
	offsetof(struct Sh2, WB_until[0]), offsetof(struct Sh2, WB_until[1]), offsetof(struct Sh2, WB_until[2]), offsetof(struct Sh2, WB_until[3]),
	offsetof(struct Sh2, WB_until[4]), offsetof(struct Sh2, WB_until[5]), offsetof(struct Sh2, WB_until[6]), offsetof(struct Sh2, WB_until[7]),
	offsetof(struct Sh2, WB_until[8]), offsetof(struct Sh2, WB_until[9]), offsetof(struct Sh2, WB_until[10]), offsetof(struct Sh2, WB_until[11]),
	offsetof(struct Sh2, WB_until[12]), offsetof(struct Sh2, WB_until[13]), offsetof(struct Sh2, WB_until[14]), offsetof(struct Sh2, WB_until[15]),
};
enum { TIMES = sizeof(times) / sizeof(times[0]) };

static inline int32_t* timeOf(struct Sh2* c, unsigned i) {
	return (int32_t*) ((uint8_t*) c + times[i]);
}

// All of it but the cache's lines, which only an access to the bus would change
static bool sameCpu(const struct Sh2* a, const struct Sh2* b) {
	size_t const first = offsetof(struct Sh2, Cache), then = offsetof(struct Sh2, Cache_LRU);
	return !memcmp(a, b, first) && !memcmp((const uint8_t*) a + then, (const uint8_t*) b + then, offsetof(struct Sh2, which) - then);
}

static void copyCpu(struct Sh2* to, const struct Sh2* from) {
	size_t const first = offsetof(struct Sh2, Cache), then = offsetof(struct Sh2, Cache_LRU);
	memcpy(to, from, first);
	memcpy((uint8_t*) to + then, (const uint8_t*) from + then, offsetof(struct Sh2, which) - then);
	to->park_ops = from->park_ops;
}

// The address of a load or store by registers, of the kinds that such loops are made of
static uint32_t addressOf(uint16_t word, const struct Sh2* c) {
	unsigned const n = word >> 8 & 15, m = word >> 4 & 15, d = word & 15;
	switch (word >> 12) {
	case 0x1: return c->R[n] + 4 * d;                                       // mov.l Rm,@(disp,Rn)
	case 0x2: return c->R[n];                                               // mov.l Rm,@Rn
	case 0x5: return c->R[m] + 4 * d;                                       // mov.l @(disp,Rm),Rn
	case 0x6: return c->R[m];                                               // mov.x @Rm,Rn
	case 0x8: return c->R[m] + (d << (n & 1));                              // mov.b, mov.w @(disp,Rm),R0
	case 0xC: return c->GBR + ((uint32_t) (word & 0xFF) << (n & 3));        // mov.x @(disp,GBR),R0
	default: return 0;
	}
}

// Whether a round that began with the count (or what comes of it by adding) in the registers `held` ends so, too, and does the same whatever the
// count is: nothing is asked of it, it is no address, and it goes where it came from; and whether all else that is read stays as it is.
static bool sameSteps(const struct Step* steps, unsigned count, uint32_t held, bool constant) {
	uint32_t const start = held, place = turn.at;
	unsigned stores = 0;
	for (unsigned i = 0; i < count; i++) {
		uint16_t const w = steps[i].word;
		unsigned const n = w >> 8 & 15, m = w >> 4 & 15, low = w & 15;
		uint32_t const N = 1u << n, M = 1u << m, at = steps[i].at & 0x07FFFFFF;
		unsigned size = 0;       // of a load
		uint32_t to = N, base = M;
		switch (w >> 12) {
		case 0x0:                // nop
			if (w != 0x0009) return false;
			break;
		case 0x1:                // the store
		case 0x2:
			if (w >> 12 == 1 || low == 2) {
				if (at != place || held & N || !(constant || held & M)) return false;
				stores++;
			} else if (low < 8 || low > 11 || held & (N | M)) {  // tst, and, xor, or
				return false;
			}
			break;
		case 0x3:                // cmp
			if (!(low == 0 || low == 2 || low == 3 || low == 6 || low == 7) || held & (N | M)) return false;
			break;
		case 0x4:                // cmp/pz, cmp/pl
			if ((w & 0xFB) != 0x11 || held & N) return false;
			break;
		case 0x5:
			size = 4;
			break;
		case 0x6:
			if (low < 3) {
				size = 1u << low;
			} else if (low == 3) {  // mov Rm,Rn
				held = held & M ? held | N : held & ~N;
			} else if (low < 12 || held & M) {
				return false;
			} else {             // extu, exts
				held &= ~N;
			}
			break;
		case 0x7:                // add #imm,Rn
			break;
		case 0x8:
			if (n == 4 || n == 5) {
				size = 1u << (n & 1), to = 1;
			} else if (!(n == 8 && !(held & 1)) && (n & 9) != 9) {  // cmp/eq #imm,R0; bt, bf, bt/s, bf/s
				return false;
			}
			break;
		case 0xA:                // bra
			break;
		case 0xC:
			if (n >= 4 && n <= 6) {
				size = 1u << (n & 3), to = 1, base = 0;
			} else if (n < 8 || n > 11 || held & 1) {  // tst, and, xor, or #imm,R0
				return false;
			}
			break;
		case 0x9:                // mov.w, mov.l @(disp,PC),Rn; mov #imm,Rn
		case 0xD:
		case 0xE:
			held &= ~N;
			break;
		default:
			return false;
		}
		if (size) {
			if (held & base || steps[i].at >> 30 || !plain(at)) {
				return false;
			} else if (at == place && size == 4) {
				held = constant ? held & ~to : held | to;
			} else if (at + size > place && at < place + 4) {
				return false;
			} else {
				held &= ~to;
			}
		}
	}
	return stores == 1 && held == start;
}

// Whether the processor stands where it stood at `from`, but for the time that has gone by and the count, which some registers may have. What moves: the
// registers, and which of the times.
static bool sameRound(struct Round* from, struct Sh2* c, const struct Step* steps, unsigned count, uint32_t* held, uint32_t* moving) {
	int32_t const length = c->timestamp - from->cpu.timestamp, before = from->cpu.timestamp;
	bool same = length > 0 && c->park_ops - from->cpu.park_ops == 1 && SH7095_mem_timestamp - from->busTime == length &&
	            c->BSC.last_mem_time - from->cpu.BSC.last_mem_time == length && turn.value - from->value == turn.step && !c->EPending &&
	            (c->PC >> 16 & 0x7FF) != turn.at >> 16;
	*held = *moving = 0;
	for (unsigned i = 0; i < TIMES; i++) {
		int32_t* const was = timeOf(&from->cpu, i);
		int32_t const by = *timeOf(c, i) - *was;
		same = same && (by == length || (!by && *was <= before));
		*moving |= (uint32_t) (by == length) << i;
		*was += by;
	}
	for (unsigned i = 0; i < 16; i++) {
		uint32_t const by = c->R[i] - from->cpu.R[i];
		same = same && (!by || by == turn.step);
		*held |= (uint32_t) (by != 0) << i;
		from->cpu.R[i] += by;
	}
	return same && sameCpu(&from->cpu, c) && sameSteps(steps, count, *held, !turn.step);
}

static void skip(struct Sh2* c, int32_t length, uint32_t held, uint32_t moving) {
	int64_t const bound = next < c->FRT_WDT_NextTS ? next : c->FRT_WDT_NextTS, n = (bound - arcSh2Now()) / length - 2;
	if (n < 1) {
		return;
	}
	int32_t const by = (int32_t) n * length;
	uint32_t const more = (uint32_t) n * turn.step;
	for (unsigned i = 0; i < TIMES; i++) {
		*timeOf(c, i) += moving >> i & 1 ? by : 0;
	}
	for (unsigned i = 0; i < 16; i++) {
		c->R[i] += held >> i & 1 ? more : 0;
	}
	SH7095_mem_timestamp += by, turn.time += by;
	SH7095_DB += more, turn.value += more;
	ne16_wbo_be32(writable[turn.at >> 16], turn.at & (PAGE - 1), turn.value);
	c->park_ops++;  // (to the core's own look at waiting loops: this one has been elsewhere)
}

// Goes on step by step, a few times round the loop, to see whether a round is like the one before.
static void wait(void) {
	static struct Round from;
	struct Sh2* const c = &CPU[0];
	uint32_t const place = turn.at;
	turn.look = false, turn.rounds = 0;
	plan();
	sh2JitSettle(c);
	for (unsigned tries = 0; tries < TRIES; tries++) {
		struct Step steps[STEPS];
		unsigned count = 0;
		copyCpu(&from.cpu, c);
		from.busTime = SH7095_mem_timestamp, from.value = turn.value;
		do {
			if (arcSh2Now() >= next) {
				return;
			}
			uint16_t const word = (uint16_t) c->Pipe_ID;
			steps[count++] = (struct Step) { word, addressOf(word, c) };
			sh2StepCpu(c);
		} while (count < STEPS && c->PC != from.cpu.PC);
		uint32_t held, moving;
		int32_t const length = c->timestamp - from.cpu.timestamp;
		if (count < STEPS && turn.at == place && sameRound(&from, c, steps, count, &held, &moving)) {
			skip(c, length, held, moving);
			turn.patience = PATIENCE;
			return;
		}
	}
	turn.patience = turn.patience < 4096 ? 2 * turn.patience : turn.patience;
}

// --- Running ---

static void state(struct ArcSh2* p, bool load) {
	struct ArcSh2Bytes s = { p->cpu, p->cpu + sizeof(p->cpu), false };
	if (load) {
		SH7095_mem_timestamp = p->busTime, SH7095_BusLock = p->busLock, SH7095_DB = p->busData;
	} else {
		p->busTime = SH7095_mem_timestamp, p->busLock = SH7095_BusLock, p->busData = SH7095_DB;
	}
	sh2StateAction(&CPU[0], &s, load);
	p->size = (uint32_t) (s.at - p->cpu);
}

static bool begins = true;  // the next run is a frame's first

void arcSh2Power(struct ArcSh2* p) {
	begins = true;
	memset(p, 0, sizeof(*p));
	self = p;
	p->event = INT64_MAX, p->dma = NEVER;
	limit = 0;
	SH7095_mem_timestamp = 0, SH7095_BusLock = 0, SH7095_DB = 0;
	for (unsigned i = 0; i < 2; i++) {
		CPU[i].timestamp = 0;
		sh2TruePowerOn(&CPU[i]);
	}
	sh2CodeChanged();
	sh2Reset(&CPU[0], true, false);
	sh2SetActive(&CPU[1], false);
	sh2SetIRL(&CPU[0], 0);
	state(p, false);
}

void arcSh2Run(struct ArcSh2* p, int64_t until) {
	self = p;
	limit = until;
	if (begins) {
		sh2FrameStart();
	}
	begins = false;
	plan();
	int32_t time = CPU[0].timestamp;
	while (time < until) {
		time = sh2RunSlice(&next);
		if (turn.look) {
			wait();
			time = (int32_t) arcSh2Now();
		}
		if (time >= p->dma) {
			int32_t const at = p->dma;
			p->dma = NEVER;
			int32_t const again = sh2DmaUpdate(&CPU[0], at);
			p->dma = again < p->dma ? again : p->dma;
		}
		if (time >= p->event) {
			bus->event(time);
		}
		plan();
	}
}

int64_t arcSh2Now(void) {
	return SH7095_mem_timestamp > CPU[0].timestamp ? SH7095_mem_timestamp : CPU[0].timestamp;
}

void arcSh2Event(int64_t at) {
	self->event = at;
	plan();
}

void arcSh2Irq(unsigned level) {
	sh2SetIRL(&CPU[0], level);
}

void arcSh2Frame(struct ArcSh2* p, int64_t cycles) {
	int32_t const past = (int32_t) cycles;
	sh2ParkSync();
	sh2ForceInternalEventUpdates(&CPU[0]);
	SH7095_mem_timestamp -= past;
	sh2AdjustTS(&CPU[0], -past);
	p->event -= p->event == INT64_MAX ? 0 : cycles;
	p->dma -= p->dma == NEVER ? 0 : past;
	limit = 0;
	begins = true;
	state(p, false);
}

// Another RAM than before: what was compiled from it goes, and what came from the ROMs stays.
static void ramLoaded(void) {
	for (uint32_t at = 0; at < sizeof(sh2CodeMap); at += sizeof(uint64_t)) {
		uint64_t some;
		memcpy(&some, sh2CodeMap + at, sizeof(some));
		for (uint32_t i = 0; some && i < sizeof(some); i++) {
			if (sh2CodeMap[at + i]) {
				sh2CodeWritten((at + i) << 1, 2);
			}
		}
	}
}

void arcSh2Loaded(struct ArcSh2* p) {
	begins = true;
	self = p;
	limit = 0;
	p->event = p->event == INT64_MAX || (p->event > -FAR && p->event < FAR) ? p->event : 0;
	p->dma = p->dma < -FAR ? 0 : p->dma;
	p->busTime = p->busTime < -FAR || p->busTime > FAR ? 0 : p->busTime;
	int32_t const dma = p->dma;
	ramLoaded();
	state(p, true);
	p->dma = dma;
	plan();
}
