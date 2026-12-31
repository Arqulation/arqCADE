/* Copyright (c) Jesus Ramos, R. Belmont
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later */

#include "cpush3.h"
#include "cpush3ops.h"
#include "sh3jit.h"
#include "waits.h"

#include <stddef.h>
#include <string.h>

enum {
	SR_S = 1 << 1, SR_MASK = 0xF << 4, SR_Q = 1 << 8, SR_M = 1 << 9, SR_BL = 1 << 28, SR_RB = 1 << 29, SR_MD = 1 << 30, SR_BITS = 0x700013F2,
	VECTOR_GENERAL = 0x100, VECTOR_INTERRUPT = 0x600,
	EVENT_TRAPA = 0x160, EVENT_ILLEGAL = 0x180, EVENT_SLOT = 0x1A0, EVENT_ADDRESS = 0x0E0,
	PHYSICAL = 0x1FFFFFFF, SDRAM = 0x0C000000, SDRAM_AREA = 3, SDRAM_ROW = 1024,
	VALID = 1, DIRTY = 2,
	FAR = 8,                             // the jumps that such a loop may take to come round
	NEAR = 64,                           // a jump back by no more than this may be a loop that waits
};
// The registers, from FFFFFE00 on
enum {
	TSTR = 0x92, TIMER0 = 0x94, TIMER_BYTES = 12, IPRA = 0xE2, BCR2 = 0x162, WCR1 = 0x164, WCR2 = 0x166, MCR = 0x168, FRQCR = 0x180, WTCNT = 0x184, WTCSR = 0x186,
	TRA = 0x1D0, EXPEVT = 0x1D4, INTEVT = 0x1D8, CCR = 0x1EC, CCR_ON = 1, CCR_FLUSH = 8,
	TIMER_UNDER = 0x100, TIMER_ASKS = 0x20,
};
// And from A4000000 on
enum {
	INTEVT2 = 0x000, IRR0 = 0x004, ICR1 = 0x010, IPRC = 0x016, IPRD = 0x018, IPRE = 0x01A,
	DMA0 = 0x020, DMA_BYTES = 0x10, DMA_SOURCE = 0, DMA_TO = 4, DMA_COUNT = 8, DMA_CONTROL = 12, DMAOR = 0x060,
	DMA_ON = 1, DMA_ENDED = 2, DMA_ASKS = 4, DMA_AUTO = 4,
	PORT_CONTROL = 0x100, PORT_DATA = 0x120, PORTS_END = 0x138, SCSSR2 = 0x158, SCIF_EMPTY = 0x60,
};

static const int64_t NEVER = INT64_MAX;
static struct ArcSh3* self;
static uint8_t noCode[SH3_MAP];
uint8_t* sh3Code = noCode;
bool sh3JitOn = true;
static const struct ArcSh3Bus* bus;
static int64_t now, stopAt;          // the time, while something outside the interpreter runs; when it ends its run
static int64_t steady, answerUntil;  // until when everything that was asked stays as it is, and the last of it
static bool asked;                   // something was asked that may change at any time, or written that isn't memory
static struct {                      // what the bus takes by the program's settings: in its own clocks, two of the core's
	unsigned change[8], wait[8];     // a change to an area, and an access to it
	unsigned line[8];                // the accesses that make up a line of the cache
	unsigned row, precharge, recovery;  // the SDRAM's: from a row's opening to its first word, its closing, and a write before that
	unsigned peripheral;             // the core's clocks in one of the timers'
	bool cached;
} costs;

// --- Bytes of registers, the highest first

static uint32_t get(const uint8_t* at, int size) {
	uint32_t value = 0;
	for (int i = 0; i < size; i++) {
		value = value << 8 | at[i];
	}
	return value;
}

static void put(uint8_t* at, uint32_t value, int size) {
	for (int i = size; i--; value >>= 8) {
		at[i] = (uint8_t) value;
	}
}

// --- The bus

static void costsSet(void) {
	static const uint8_t waits[8] = { 0, 1, 2, 3, 4, 6, 8, 10 }, cores[8] = { 1, 2, 4, 1, 3, 6, 1, 1 };
	uint32_t const width = get(self->low + BCR2, 2), change = get(self->low + WCR1, 2), wait = get(self->low + WCR2, 2), sdram = get(self->low + MCR, 2);
	uint32_t const clocks = get(self->low + FRQCR, 2);
	for (unsigned area = 0; area < 8; area++) {
		bool const there = area != 1 && area < 7;
		unsigned const idle = change >> (area * 2) & 3, wide = width >> (area * 2) & 3;
		costs.change[area] = there ? idle ? idle : 1 : 0;
		costs.line[area] = area == 0 ? 8 : 32u >> wide;  // (area 0's width is on two pins: 16 bits)
		if (area == 2 || area == SDRAM_AREA) {
			unsigned const latency = wait >> (area == 2 ? 3 : 5) & 3;
			costs.wait[area] = latency ? latency : 1;
		} else {
			costs.wait[area] = there ? waits[area ? wait >> (7 + 3 * (area - 4)) & 7 : wait & 7] : 0;
		}
	}
	costs.precharge = (sdram >> 14 & 3) + 1, costs.row = (sdram >> 12 & 3) + 1, costs.recovery = (sdram >> 10 & 3) + 1;
	unsigned const core = cores[(clocks >> 12 & 4) | (clocks >> 2 & 3)], peripheral = cores[(clocks >> 11 & 4) | (clocks & 3)];
	costs.peripheral = peripheral > core ? peripheral / core : 1;
	costs.cached = self->low[CCR + 3] & CCR_ON;
}

enum { ACCESS = 3, BURST_READ = 3, BURST_WRITE = 4 };  // a bus access, and what a line's other words add

// What an access outside the cache takes, or the filling of a line, with another that has to be written back (0 for none)
static int64_t busTakes(uint32_t address, bool line, bool write, uint32_t back, int64_t clock) {
	unsigned const area = (address & PHYSICAL) >> 26;
	bool const sdram = area == SDRAM_AREA;
	uint32_t const row = (address & PHYSICAL) / SDRAM_ROW;
	int64_t takes = line, cycles;
	if (bus->flat) {
		return 0;
	}
	if (sdram) {
		cycles = ACCESS + costs.row + (line ? BURST_READ + costs.wait[area] : write ? costs.recovery : costs.wait[area]);
	} else {
		cycles = (int64_t) (ACCESS + costs.wait[area]) * (line ? costs.line[area] : 1);
	}
	if (area != self->lastArea) {
		cycles += costs.change[area];
		self->lastArea = area;
	}
	if (self->backUntil > clock) {
		takes += self->backUntil - clock;
	} else if (sdram && row == self->lastRow && self->chargedAt > clock) {
		takes += self->chargedAt - clock;
	}
	takes += cycles * 2;
	clock += takes;
	self->backUntil = self->chargedAt = clock;
	if (sdram) {
		self->lastRow = row;
	}
	if (back) {
		uint32_t const backRow = back / SDRAM_ROW;
		int64_t const writes = back >> 26 == SDRAM_AREA ? ACCESS + costs.change[SDRAM_AREA] + BURST_WRITE + costs.row + costs.recovery
			: (int64_t) (ACCESS + costs.wait[back >> 26]) * costs.line[back >> 26] + costs.change[back >> 26];
		self->backUntil += writes * 2 + (row == backRow ? costs.precharge * 2 : 0);
		self->chargedAt = self->backUntil + costs.precharge * 2;
		self->lastRow = backRow;
	} else if (sdram) {
		self->chargedAt += costs.precharge * 2;
	}
	return takes;
}

static inline uint32_t keyOf(uint32_t address) {
	return (address & PHYSICAL) >> 2 & ~3u;
}

// An access in the cache's range that isn't to the line which its set has used last
static __attribute__((noinline)) int64_t cacheTakes(struct ArcSh3* p, uint32_t address, uint32_t dirty, int64_t clock) {
	uint32_t* const set = p->cache[address >> 4 & (ARC_SH3_SETS - 1)];
	uint32_t line = keyOf(address) | VALID | dirty, back = 0;
	int64_t takes = 0;
	unsigned way;
	if (!costs.cached) {
		return busTakes(address, false, dirty, 0, clock);
	}
	for (way = 1; way < ARC_SH3_WAYS && (set[way] | DIRTY) != (line | DIRTY); way++) {
	}
	if (way < ARC_SH3_WAYS) {
		line = set[way] | dirty;
	} else {
		way = ARC_SH3_WAYS - 1;
		back = (set[way] & (VALID | DIRTY)) == (VALID | DIRTY) ? (set[way] & ~3u) << 2 : 0;
		takes = busTakes(address, true, false, back, clock);
	}
	for (; way; way--) {
		set[way] = set[way - 1];
	}
	set[0] = line;
	return takes;
}

static inline void touch(struct ArcSh3* p, uint32_t address, uint32_t dirty, int64_t* clock) {
	if (__builtin_expect(address >> 29 == 5, 0)) {
		*clock += busTakes(address, false, dirty, 0, *clock);
		return;
	}
	uint32_t* const set = p->cache[address >> 4 & (ARC_SH3_SETS - 1)];
	if (__builtin_expect((*set | DIRTY) == (keyOf(address) | VALID | DIRTY), 1)) {
		*set |= dirty;
	} else {
		*clock += cacheTakes(p, address, dirty, *clock);
	}
}

static void prefetch(struct ArcSh3* p, uint32_t address, int64_t clock) {
	if (((address & PHYSICAL) - SDRAM) < bus->ramSize && address >> 29 != 5) {
		touch(p, address, 0, &clock);  // (it goes on beside the program: what it takes isn't waited for)
	}
}

// The lines of the cache, as memory at F0000000: a program writes them all to have what is dirty go back to memory
static int64_t arrayWrite(uint32_t address, uint32_t data) {
	uint32_t* const set = self->cache[address >> 4 & (ARC_SH3_SETS - 1)];
	unsigned way = address >> 12 & (ARC_SH3_WAYS - 1);
	int64_t takes = 0;
	if (address & 8) {  // the way that has this address
		uint32_t const key = (data & PHYSICAL & ~0x3FFu) >> 2 | (address & 0x3F0) >> 2;
		for (way = 0; way < ARC_SH3_WAYS && (set[way] | DIRTY) != (key | VALID | DIRTY); way++) {
		}
		if (way == ARC_SH3_WAYS) {
			return 0;
		}
	}
	if ((set[way] & (VALID | DIRTY)) == (VALID | DIRTY)) {
		uint32_t const back = (set[way] & ~3u) << 2;
		takes = bus->flat ? 0 : (ACCESS + BURST_WRITE + costs.change[back >> 26] + costs.row + costs.recovery) * 2;
		self->lastArea = back >> 26;
	}
	set[way] = data & VALID ? (set[way] & ~3u) | VALID | (data & 2 ? DIRTY : 0) : 0;
	return takes;
}

// --- Interrupts

static inline bool wanted(const struct ArcSh3* p) {
	return p->level > (p->sr >> 4 & 15) && !(p->sr & SR_BL);
}

static void ask(unsigned level, unsigned code) {
	if (level > self->level) {
		self->level = (uint8_t) level, self->code = (uint16_t) code;
	}
}

// What asks, those that come first at the same level first
static void requestsSet(void) {
	const uint8_t *const low = self->low, *const high = self->high;
	uint32_t const sense = get(high + ICR1, 2), c = get(high + IPRC, 2), d = get(high + IPRD, 2);
	uint32_t const levels[6] = { c, c >> 4, c >> 8, c >> 12, d, d >> 4 };
	self->level = 0, self->code = 0;
	for (unsigned n = 0; n < 6; n++) {
		if ((sense >> (2 * n) & 3) == 2 ? self->pinsLow >> n & 1 : high[IRR0] >> n & 1) {
			ask(levels[n] & 15, 0x600 + n * 0x20);
		}
	}
	for (unsigned n = 0; n < ARC_SH3_DMAS; n++) {
		uint32_t const control = get(high + DMA0 + n * DMA_BYTES + DMA_CONTROL, 4);
		if ((control & (DMA_ENDED | DMA_ASKS)) == (DMA_ENDED | DMA_ASKS)) {
			ask(high[IPRE] >> 4, 0x800 + n * 0x20);
		}
	}
	for (unsigned n = 0; n < ARC_SH3_TIMERS; n++) {
		if ((self->timer[n].control & (TIMER_UNDER | TIMER_ASKS)) == (TIMER_UNDER | TIMER_ASKS)) {
			ask(get(low + IPRA, 2) >> (12 - 4 * n) & 15, 0x400 + n * 0x20);
		}
	}
	if (wanted(self)) {
		stopAt = INT64_MIN;
	}
}

static void statusSet(struct ArcSh3* p, uint32_t sr) {
	if (((p->sr & (SR_MD | SR_RB)) == (SR_MD | SR_RB)) != ((sr & (SR_MD | SR_RB)) == (SR_MD | SR_RB))) {
		for (unsigned i = 0; i < 8; i++) {
			uint32_t const kept = p->r[i];
			p->r[i] = p->bank[i], p->bank[i] = kept;
		}
	}
	p->sr = sr & SR_BITS;
	stopAt = wanted(p) || bus->flat ? INT64_MIN : stopAt;  // (an interrupt that waited may be let in)
}

static void enter(struct ArcSh3* p, unsigned vector, uint32_t back) {
	p->ssr = p->sr | p->t, p->spc = back;
	statusSet(p, p->sr | SR_MD | SR_RB | SR_BL);
	p->pc = p->vbr + vector;
}

static void general(struct ArcSh3* p, unsigned event, uint32_t back) {
	put(p->low + EXPEVT, event, 4);
	enter(p, VECTOR_GENERAL, back);
}

static void interrupt(struct ArcSh3* p) {
	put(p->high + INTEVT2, p->code, 4);
	put(p->low + INTEVT, p->code >= 0x600 ? 0x3E0u - p->level * 0x20u : p->code, 4);
	p->sleeping = false;
	enter(p, VECTOR_INTERRUPT, p->pc);
}

// --- The timers

static int64_t timerEach(unsigned n) {
	unsigned const from = self->timer[n].control & 7;
	return self->low[TSTR] >> n & 1 && from < 4 ? (int64_t) costs.peripheral << (2 + 2 * from) : 0;
}

static void timerTo(unsigned n, int64_t clock) {
	struct ArcSh3Timer* const c = &self->timer[n];
	int64_t const each = timerEach(n);
	int64_t counts = each && clock > c->since ? (clock - c->since) / each : 0;
	c->since += counts * each;
	if (counts > c->count) {
		counts = (counts - c->count - 1) % ((int64_t) c->constant + 1);
		c->count = c->constant;
		c->control |= TIMER_UNDER;
	}
	c->count -= (uint32_t) counts;
}

static void eventsSet(void) {
	int64_t next = NEVER;
	for (unsigned n = 0; n < ARC_SH3_TIMERS; n++) {
		const struct ArcSh3Timer* const c = &self->timer[n];
		int64_t const each = timerEach(n);
		if (each && (c->control & (TIMER_ASKS | TIMER_UNDER)) == TIMER_ASKS && c->since + ((int64_t) c->count + 1) * each < next) {
			next = c->since + ((int64_t) c->count + 1) * each;
		}
	}
	for (unsigned n = 0; n < ARC_SH3_DMAS; n++) {
		if (self->dmaBusy >> n & 1 && self->dmaEnd[n] < next) {
			next = self->dmaEnd[n];
		}
	}
	self->event = next;
	if (next < stopAt) {
		stopAt = next;
	}
}

// The timers' registers, as bytes and back
static void timersShow(void) {
	for (unsigned n = 0; n < ARC_SH3_TIMERS; n++) {
		uint8_t* const at = self->low + TIMER0 + n * TIMER_BYTES;
		timerTo(n, now);
		put(at, self->timer[n].constant, 4), put(at + 4, self->timer[n].count, 4), put(at + 8, self->timer[n].control, 2);
	}
}

static void timersTake(unsigned at, int size) {
	for (unsigned n = 0; n < ARC_SH3_TIMERS; n++) {
		struct ArcSh3Timer* const c = &self->timer[n];
		unsigned const first = TIMER0 + n * TIMER_BYTES;
		const uint8_t* const from = self->low + first;
		uint32_t const control = get(from + 8, 2);
		if (at < first + 8 && at + (unsigned) size > first + 4) {
			c->since = now;
		}
		c->constant = get(from, 4), c->count = get(from + 4, 4);
		if (bus->flat && at == first + 8 && timerEach(n) && c->since < now) {
			c->since = now, c->count -= c->count > 0;  // (MAME drops the count that has begun, so that its timers run a little fast)
		}
		c->control = (uint16_t) ((control & 0x3F) | (control & c->control & TIMER_UNDER));  // (the flag can only be taken away)
	}
}

// --- The DMA controller

static uint32_t busRead(uint32_t address, int size) {
	uint32_t const at = address & PHYSICAL;
	unsigned const turn = (4 - (unsigned) size - (at & 3)) * 8;
	uint32_t const mask = size == 4 ? 0xFFFFFFFF : (1u << size * 8) - 1;
	if (at - SDRAM < bus->ramSize) {
		return bus->ram[(at - SDRAM) / 4] >> turn & mask;
	}
	return at >> 26 == 0 ? bus->rom[(at & (bus->romSize - 1)) / 4] >> turn & mask : bus->read(at, size);
}

static inline void written(uint32_t at, unsigned size) {  // (in area 3: was there a program?)
	if (__builtin_expect(sh3Code[sh3CodeAt(at)], 0)) {
		sh3JitWritten(at, size);
	}
}

static void busWrite(uint32_t address, uint32_t data, int size) {
	uint32_t const at = address & PHYSICAL;
	if (at - SDRAM < bus->ramSize) {
		unsigned const turn = (4 - (unsigned) size - (at & 3)) * 8;
		uint32_t const mask = (size == 4 ? 0xFFFFFFFF : (1u << size * 8) - 1) << turn;
		uint32_t* const word = &bus->ram[(at - SDRAM) / 4];
		*word = (*word & ~mask) | (data << turn & mask);
		written((at - SDRAM) & ~3u, 4);
	} else if (at >> 26) {
		bus->write(at, data, size);
	}
}

// A channel that needs no request moves everything at once here, and has its end when the bus could have done it.
static void dmaBegins(unsigned n) {
	static const int8_t ways[4] = { 0, 1, -1, 0 };
	uint8_t* const at = self->high + DMA0 + n * DMA_BYTES;
	uint32_t const control = get(at + DMA_CONTROL, 4);
	if ((control & (DMA_ON | DMA_ENDED)) != DMA_ON || (get(self->high + DMAOR, 2) & 7) != 1 || (control >> 8 & 15) != DMA_AUTO || self->dmaBusy >> n & 1) {
		return;
	}
	unsigned const kind = control >> 3 & 3, unit = kind == 3 ? 16 : 1u << kind, size = unit == 16 ? 4 : unit;
	uint32_t from = get(at + DMA_SOURCE, 4) & ~(size - 1), to = get(at + DMA_TO, 4) & ~(size - 1), count = get(at + DMA_COUNT, 4) & 0xFFFFFF;
	uint32_t const fromStep = (uint32_t) (ways[control >> 12 & 3] * (int) size), toStep = (uint32_t) (ways[control >> 14 & 3] * (int) size);
	count = count ? count : 0x1000000;
	int64_t const each = (2 * ACCESS + costs.wait[(from & PHYSICAL) >> 26] + costs.wait[(to & PHYSICAL) >> 26] + 2 * costs.row) * 2;
	self->dmaEnd[n] = now + (bus->flat ? 2 * (int64_t) count + 1 : each * count * (unit / size));
	for (uint32_t i = count * (unit / size); i; i--, from += fromStep, to += toStep) {
		busWrite(to, busRead(from, (int) size), (int) size);
	}
	put(at + DMA_SOURCE, from, 4), put(at + DMA_TO, to, 4), put(at + DMA_COUNT, 0, 4);
	self->dmaBusy |= (uint8_t) (1u << n);
}

static void eventsTo(int64_t clock) {
	for (unsigned n = 0; n < ARC_SH3_DMAS; n++) {
		if (self->dmaBusy >> n & 1 && self->dmaEnd[n] <= clock) {
			self->high[DMA0 + n * DMA_BYTES + DMA_CONTROL + 3] |= DMA_ENDED;
			self->dmaBusy &= (uint8_t) ~(1u << n);
		}
	}
	for (unsigned n = 0; n < ARC_SH3_TIMERS; n++) {
		timerTo(n, clock);
	}
	requestsSet();
	eventsSet();
}

// --- The registers

static uint32_t lowRead(unsigned at, int size) {
	if (at < TIMER0 + ARC_SH3_TIMERS * TIMER_BYTES && at + (unsigned) size > TIMER0) {
		timersShow();
	}
	return get(self->low + at, size);
}

static void lowWrite(unsigned at, uint32_t data, int size) {
	uint8_t* const low = self->low;
	if (at == WTCNT || at == WTCSR) {  // (a word with a key)
		if (size == 2 && data >> 8 == (at == WTCNT ? 0x5A : 0xA5)) {
			low[at] = (uint8_t) data;
		}
		return;
	}
	if (at < TIMER0 + ARC_SH3_TIMERS * TIMER_BYTES && at + (unsigned) size > TSTR) {
		uint8_t const ran = low[TSTR];
		timersShow();
		put(low + at, data, size);
		timersTake(at, size);
		for (unsigned n = 0; n < ARC_SH3_TIMERS; n++) {
			if (low[TSTR] >> n & ~ran >> n & 1) {
				self->timer[n].since = now;
			}
		}
	} else {
		put(low + at, data, size);
	}
	if (at + (unsigned) size > CCR && at < CCR + 4 && low[CCR + 3] & CCR_FLUSH) {
		memset(self->cache, 0, sizeof(self->cache));
		low[CCR + 3] &= (uint8_t) ~CCR_FLUSH;
	}
	costsSet();
	requestsSet();
	eventsSet();
}

static uint8_t portRead(unsigned port) {
	uint32_t const control = get(self->high + PORT_CONTROL + port * 2, 2);
	uint8_t outputs = 0;
	for (unsigned i = 0; i < 8; i++) {
		outputs |= (uint8_t) (((control >> (2 * i) & 3) == 1) << i);
	}
	return (uint8_t) ((self->latch[port] & outputs) | ((bus->pins ? bus->pins(port) : 0xFF) & ~outputs));
}

static uint32_t highRead(unsigned at, int size) {
	if (at >= PORT_DATA && at < PORTS_END) {
		uint8_t const pins = portRead((at - PORT_DATA) / 2);
		return size == 1 ? pins : (uint32_t) pins << 8;
	}
	answerUntil = NEVER;                       // these change by the program, or when a run is over: an event, or a pin that the board moves
	uint32_t const value = get(self->high + at, size);
	return at == SCSSR2 ? value | SCIF_EMPTY : value;  // (what is sent goes nowhere, at once)
}

static void highWrite(unsigned at, uint32_t data, int size) {
	uint8_t* const high = self->high;
	if (at >= PORT_DATA && at < PORTS_END) {
		unsigned const port = (at - PORT_DATA) / 2;
		self->latch[port] = (uint8_t) (size == 1 ? data : data >> 8);
		if (bus->latch) {
			bus->latch(port, self->latch[port]);
		}
		return;
	}
	if (at == IRR0) {  // (a request can only be taken away)
		high[IRR0] &= (uint8_t) (size == 1 ? data : data >> 8);
	} else if (at >= DMA0 && at < DMA0 + ARC_SH3_DMAS * DMA_BYTES && ((at - DMA0) % DMA_BYTES & ~3u) == DMA_CONTROL) {
		uint8_t* const control = high + DMA0 + ((at - DMA0) & ~(DMA_BYTES - 1u)) + DMA_CONTROL;
		uint8_t const ended = control[3] & DMA_ENDED;
		put(high + at, data, size);
		control[3] = (uint8_t) ((control[3] & ~DMA_ENDED) | (control[3] & ended));
	} else {
		put(high + at, data, size);
	}
	if (at >= DMA0 && at < DMAOR + 2) {
		for (unsigned n = 0; n < ARC_SH3_DMAS; n++) {
			dmaBegins(n);
		}
	}
	requestsSet();
	eventsSet();
}

// --- Everything but the memory in area 3

static __attribute__((noinline)) uint32_t otherRead(uint32_t address, int size) {
	uint32_t const at = address & PHYSICAL;
	address &= ~(uint32_t) (size - 1);
	if (address >= 0xFFFFFE00) {
		asked = true;
		return lowRead(address - 0xFFFFFE00, size);
	}
	if (address >= 0xE0000000) {
		return address >> 24 == 0xF0 ? self->cache[address >> 4 & (ARC_SH3_SETS - 1)][address >> 12 & (ARC_SH3_WAYS - 1)] : 0;
	}
	bool const inside = at - 0x04000000 < ARC_SH3_HIGH;
	if (at >> 26 == 0) {
		touch(self, address, 0, &now);
		return bus->rom[(at & (bus->romSize - 1)) / 4] >> (4 - (unsigned) size - (at & 3 & ~((unsigned) size - 1))) * 8 & (size == 4 ? 0xFFFFFFFF : (1u << size * 8) - 1);
	}
	if (!inside) {
		touch(self, address, 0, &now);
	}
	answerUntil = 0;
	uint32_t const value = inside ? highRead((at - 0x04000000) & ~(uint32_t) (size - 1), size) : bus->read(at & ~(uint32_t) (size - 1), size);
	asked |= answerUntil <= now;
	steady = answerUntil < steady ? answerUntil : steady;
	return value;
}

static __attribute__((noinline)) void otherWrite(uint32_t address, uint32_t data, int size) {
	uint32_t const at = address & PHYSICAL & ~(uint32_t) (size - 1);
	uint32_t const value = size == 4 ? data : data & ((1u << size * 8) - 1);
	asked = true;
	if (address >= 0xFFFFFE00) {
		lowWrite((address - 0xFFFFFE00) & ~(uint32_t) (size - 1), value, size);
	} else if (address >= 0xE0000000) {
		if (address >> 24 == 0xF0) {
			now += arrayWrite(address, value);
		}
	} else if (at - 0x04000000 < ARC_SH3_HIGH) {
		highWrite(at - 0x04000000, value, size);
	} else {
		touch(self, address, DIRTY, &now);
		if (at >> 26) {
			bus->write(at, value, size);
		}
	}
}

// --- The interpreter

static void macLong(struct ArcSh3* p, int64_t product) {
	uint64_t const sum = ((uint64_t) p->mach << 32 | p->macl) + (uint64_t) product;
	int64_t value = (int64_t) sum;
	if (p->sr & SR_S) {  // 48 bits, that stop at their ends
		int64_t const most = ((int64_t) 1 << 47) - 1;
		value = (int64_t) (((uint64_t) p->mach << 48 | (uint64_t) p->macl << 16)) >> 16;
		value += product;
		value = value > most ? most : value < -most - 1 ? -most - 1 : value;
	}
	p->mach = (uint32_t) ((uint64_t) value >> 32), p->macl = (uint32_t) value;
}

static void macWord(struct ArcSh3* p, int32_t product) {
	if (p->sr & SR_S) {  // 32 bits that stop, with a mark in MACH
		int64_t const sum = (int64_t) (int32_t) p->macl + product;
		p->mach |= sum > INT32_MAX || sum < INT32_MIN;
		p->macl = (uint32_t) (sum > INT32_MAX ? INT32_MAX : sum < INT32_MIN ? INT32_MIN : sum);
	} else {
		uint64_t const sum = ((uint64_t) p->mach << 32 | p->macl) + (uint64_t) (int64_t) product;
		p->mach = (uint32_t) (sum >> 32), p->macl = (uint32_t) sum;
	}
}

static uint8_t kinds[0x10000];

static uint8_t kindOf(unsigned op) {
	static const uint8_t move2[16] = { I_MOVB_S, I_MOVW_S, I_MOVL_S, I_ILLEGAL, I_MOVB_M, I_MOVW_M, I_MOVL_M, I_DIV0S, I_TST, I_AND, I_XOR, I_OR, I_CMPSTR, I_XTRCT, I_MULUW, I_MULSW };
	static const uint8_t sums[16] = { I_CMPEQ, I_ILLEGAL, I_CMPHS, I_CMPGE, I_DIV1, I_DMULUL, I_CMPHI, I_CMPGT, I_SUB, I_ILLEGAL, I_SUBC, I_SUBV, I_ADD, I_DMULSL, I_ADDC, I_ADDV };
	static const uint8_t move6[16] = { I_MOVB_L, I_MOVW_L, I_MOVL_L, I_MOV, I_MOVB_P, I_MOVW_P, I_MOVL_P, I_NOT, I_SWAPB, I_SWAPW, I_NEGC, I_NEG, I_EXTUB, I_EXTUW, I_EXTSB, I_EXTSW };
	static const uint8_t with8[16] = { I_MOVB_S4, I_MOVW_S4, I_ILLEGAL, I_ILLEGAL, I_MOVB_L4, I_MOVW_L4, I_ILLEGAL, I_ILLEGAL, I_CMPEQI, I_BT, I_ILLEGAL, I_BF, I_ILLEGAL, I_BTS, I_ILLEGAL, I_BFS };
	static const uint8_t withC[16] = { I_MOVB_SG, I_MOVW_SG, I_MOVL_SG, I_TRAPA, I_MOVB_LG, I_MOVW_LG, I_MOVL_LG, I_MOVA, I_TSTI, I_ANDI, I_XORI, I_ORI, I_TSTB, I_ANDB, I_XORB, I_ORB };
	static const uint16_t few[][2] = {  // those of 0xxx and 4xxx by their lower byte
		{ 0x002, I_STC_SR }, { 0x012, I_STC_GBR }, { 0x022, I_STC_VBR }, { 0x032, I_STC_SSR }, { 0x042, I_STC_SPC }, { 0x003, I_BSRF }, { 0x023, I_BRAF }, { 0x083, I_PREF },
		{ 0x029, I_MOVT }, { 0x00A, I_STS_MACH }, { 0x01A, I_STS_MACL }, { 0x02A, I_STS_PR }, { 0x400, I_SHLL }, { 0x410, I_DT }, { 0x420, I_SHLL }, { 0x401, I_SHLR }, { 0x411, I_CMPPZ },
		{ 0x421, I_SHAR }, { 0x402, I_STSL_MACH }, { 0x412, I_STSL_MACL }, { 0x422, I_STSL_PR }, { 0x403, I_STCL_SR }, { 0x413, I_STCL_GBR }, { 0x423, I_STCL_VBR }, { 0x433, I_STCL_SSR },
		{ 0x443, I_STCL_SPC }, { 0x404, I_ROTL }, { 0x424, I_ROTCL }, { 0x405, I_ROTR }, { 0x415, I_CMPPL }, { 0x425, I_ROTCR }, { 0x406, I_LDSL_MACH }, { 0x416, I_LDSL_MACL },
		{ 0x426, I_LDSL_PR }, { 0x407, I_LDCL_SR }, { 0x417, I_LDCL_GBR }, { 0x427, I_LDCL_VBR }, { 0x437, I_LDCL_SSR }, { 0x447, I_LDCL_SPC }, { 0x408, I_SHLL2 }, { 0x418, I_SHLL8 },
		{ 0x428, I_SHLL16 }, { 0x409, I_SHLR2 }, { 0x419, I_SHLR8 }, { 0x429, I_SHLR16 }, { 0x40A, I_LDS_MACH }, { 0x41A, I_LDS_MACL }, { 0x42A, I_LDS_PR }, { 0x40B, I_JSR }, { 0x41B, I_TAS },
		{ 0x42B, I_JMP }, { 0x40E, I_LDC_SR }, { 0x41E, I_LDC_GBR }, { 0x42E, I_LDC_VBR }, { 0x43E, I_LDC_SSR }, { 0x44E, I_LDC_SPC },
	};
	static const uint16_t whole[][2] = { { 0x0008, I_CLRT }, { 0x0018, I_SETT }, { 0x0028, I_CLRMAC }, { 0x0038, I_NOP }, { 0x0048, I_CLRS }, { 0x0058, I_SETS }, { 0x0009, I_NOP },
		{ 0x0019, I_DIV0U }, { 0x000B, I_RTS }, { 0x001B, I_SLEEP }, { 0x002B, I_RTE } };  // (LDTLB does nothing here)
	unsigned const last = op & 15;
	switch (op >> 12) {
	case 0x0:
		if (last >= 4 && last != 8 && last != 9 && last != 10 && last != 11) {
			static const uint8_t by[16] = { [4] = I_MOVB_S0, [5] = I_MOVW_S0, [6] = I_MOVL_S0, [7] = I_MULL, [12] = I_MOVB_L0, [13] = I_MOVW_L0, [14] = I_MOVL_L0, [15] = I_MACL };
			return by[last];
		}
		for (unsigned i = 0; i < sizeof(whole) / sizeof(*whole); i++) {
			if (op == whole[i][0]) {
				return (uint8_t) whole[i][1];
			}
		}
		if ((op & 0x8F) == 0x82) {
			return I_STC_BANK;
		}
		break;
	case 0x1: return I_MOVL_S4;
	case 0x2: return move2[last];
	case 0x3: return sums[last];
	case 0x4:
		if (last >= 12 && last != 14) {
			return last == 12 ? I_SHAD : last == 13 ? I_SHLD : I_MACW;
		}
		if (op & 0x80 && (last == 3 || last == 7 || last == 14)) {
			return last == 3 ? I_STCL_BANK : last == 7 ? I_LDCL_BANK : I_LDC_BANK;
		}
		break;
	case 0x5: return I_MOVL_L4;
	case 0x6: return move6[last];
	case 0x7: return I_ADDI;
	case 0x8: return with8[op >> 8 & 15];
	case 0x9: return I_MOVW_PC;
	case 0xA: return I_BRA;
	case 0xB: return I_BSR;
	case 0xC: return withC[op >> 8 & 15];
	case 0xD: return I_MOVL_PC;
	case 0xE: return I_MOVI;
	default: return I_ILLEGAL;
	}
	for (unsigned i = 0; i < sizeof(few) / sizeof(*few); i++) {
		if (((op & 0xF000) >> 4 | (op & 0xFF)) == few[i][0]) {
			return (uint8_t) few[i][1];
		}
	}
	return I_ILLEGAL;
}

static inline uint16_t halfAt(const void* memory, uint32_t at) {  // memory: longwords in the host's order
	uint16_t half;
	memcpy(&half, (const uint8_t*) memory + (at ^ 2), 2);
	return half;
}

static inline uint32_t load(struct ArcSh3* p, uint32_t address, int size, uint32_t* ram, uint32_t ramSize, int64_t* clock, uint32_t pc) {
	uint32_t const at = (address & PHYSICAL) - SDRAM;
	if (__builtin_expect(at < ramSize, 1)) {
		touch(p, address, 0, clock);
		return size == 4 ? ram[at / 4] : size == 2 ? halfAt(ram, at & ~1u) : ((const uint8_t*) ram)[at ^ 3];
	}
	now = *clock - bus->flat, p->pc = pc;  // (flat: when the instruction began, as in MAME)
	uint32_t const value = otherRead(address, size);
	*clock = now + bus->flat;
	return value;
}

// (whether it changed anything, or may have)
static inline bool store(struct ArcSh3* p, uint32_t address, uint32_t data, int size, uint32_t* ram, uint32_t ramSize, int64_t* clock, uint32_t pc) {
	uint32_t const at = (address & PHYSICAL) - SDRAM;
	if (__builtin_expect(at < ramSize, 1)) {
		touch(p, address, DIRTY, clock);
		bool changes;
		if (size == 4) {
			changes = ram[at / 4] != data;
			ram[at / 4] = data;
		} else if (size == 2) {
			uint16_t const half = (uint16_t) data;
			changes = halfAt(ram, at & ~1u) != half;
			memcpy((uint8_t*) ram + ((at & ~1u) ^ 2), &half, 2);
		} else {
			changes = ((const uint8_t*) ram)[at ^ 3] != (uint8_t) data;
			((uint8_t*) ram)[at ^ 3] = (uint8_t) data;
		}
		if (changes) {
			written(at & ~3u, 4);
		}
		return changes;
	}
	now = *clock - bus->flat, p->pc = pc;
	otherWrite(address, data, size);
	*clock = now + bus->flat;
	return true;
}

#define RN r[op >> 8 & 15]
#define RM r[op >> 4 & 15]
#define LOAD1(a) load(p, (a), 1, ram, ramSize, &clock, pc)
#define LOAD2(a) load(p, (a), 2, ram, ramSize, &clock, pc)
#define LOAD4(a) load(p, (a), 4, ram, ramSize, &clock, pc)
#define STORE1(a, d) (stored |= store(p, (a), (d), 1, ram, ramSize, &clock, pc))
#define STORE2(a, d) (stored |= store(p, (a), (d), 2, ram, ramSize, &clock, pc))
#define STORE4(a, d) (stored |= store(p, (a), (d), 4, ram, ramSize, &clock, pc))
#define FETCH(a) halfAt(code, (a) - codeFirst)
#define TAKES(more, inMame) (clock += bus->flat ? (inMame) : (more))  // clocks besides an instruction's one: by the manual, and (flat) as MAME has them

// Which register a loop counts down that does nothing else: NOPs, one DT, and BF or BF/S (with a NOP in its slot) back to its start; or -1. pc: behind the
// BF, or where the slot is
static __attribute__((noinline)) int countsDown(const uint32_t* code, uint32_t codeFirst, uint32_t codeSize, uint32_t target, uint32_t pc) {
	int n = -1;
	if (target - codeFirst >= codeSize || pc - codeFirst >= codeSize || pc < target + 2) {
		return -1;
	}
	unsigned const back = halfAt(code, pc - 2 - codeFirst);
	if (back >> 8 != 0x8B && (back >> 8 != 0x8F || halfAt(code, pc - codeFirst) != 0x0009)) {
		return -1;
	}
	for (uint32_t at = target; at < pc - 2; at += 2) {
		unsigned const op = halfAt(code, at - codeFirst);
		if ((op & 0xF0FF) == 0x4010 && n < 0) {
			n = op >> 8 & 15;
		} else if (op != 0x0009) {
			return -1;
		}
	}
	return n;
}

// Runs until stopAt, or something that has to be looked at. It ends only between instructions that lie in different lines of the cache, and at jumps
// (flat: between any two, but for a jump and its slot).
// inside: it goes on within a line, where the recompiler left it
static void execute(struct ArcSh3* p, bool inside) {
	#define LABEL(name) [I_##name] = &&n_##name,
	#define SLOT_LABEL(name) [I_##name] = &&s_##name,
	#define SLOT_JUMP(name) [I_##name] = &&slotIllegal,
	static const void* const rows[I_ALL] = { INSTRUCTIONS(LABEL) JUMPS(LABEL) };
	static const void* const slots[I_ALL] = { INSTRUCTIONS(SLOT_LABEL) JUMPS(SLOT_JUMP) };
	uint32_t* const r = p->r;
	uint32_t* const ram = bus->ram;
	uint32_t const ramSize = bus->ramSize;
	int64_t clock = p->clock;
	uint32_t pc = p->pc, t = p->t, op, target = 0, address;
	const uint32_t* code = NULL;         // what instructions lie in, for addresses from codeFirst on
	uint32_t codeFirst = 0, codeSize = 0, codeLine = 15;  // (codeLine: 0 for uncached code, each of whose instructions is an access of its own)
	bool stored = true;
	uint32_t loop = 1, loopT = 0, loopR[16], loopOthers[17];  // the last short jump back, and what the registers were then, if they are known
	int64_t loopClock = 0, loopOnce = 0;  // when that was, and how long the round before it took
	int64_t loopBack = 0, loopCharged = 0;  // and what the bus was at
	uint32_t loopArea = 0, loopRow = 0;
	bool loopKnown = false;
	bool const compiles = sh3JitOn && sh3JitWorks() && !bus->flat;
	unsigned away = compiles && sh3JitWaits(pc) ? 0 : FAR;  // with a recompiler: the jumps since the start of a loop that may only wait
	asked = true;
	if (inside) {
		uint32_t const at = pc & PHYSICAL;
		bool const isRam = at - SDRAM < ramSize;  // (it is in one of the two)
		codeFirst = isRam ? pc - (at - SDRAM) : pc & ~(bus->romSize - 1), codeSize = isRam ? ramSize : bus->romSize;
		code = isRam ? ram : bus->rom;
		goto fetch;
	}

line:
	if (__builtin_expect(clock >= stopAt, 0)) {
		goto leave;
	}
	if (__builtin_expect(pc - codeFirst >= codeSize, 0)) {
		uint32_t const at = pc & PHYSICAL;
		if (at - SDRAM < ramSize && pc < 0xE0000000) {
			codeFirst = pc - (at - SDRAM), codeSize = ramSize;
			code = ram;
		} else if (at >> 26 == 0 && pc < 0xE0000000) {
			codeFirst = pc & ~(bus->romSize - 1), codeSize = bus->romSize;
			code = bus->rom;
		} else {
			clock++;
			codeSize = 0;
			p->t = t;
			general(p, EVENT_ADDRESS, pc);
			pc = p->pc;
			goto line;
		}
		codeLine = pc >> 29 == 5 || bus->flat ? 0 : 15;
	}
	touch(p, pc, 0, &clock);
fetch:
	op = FETCH(pc);
	pc += 2;
	clock++;
	goto *rows[kinds[op]];

	#define NEXT do { if (__builtin_expect(!(pc & codeLine), 0)) { goto line; } op = FETCH(pc); pc += 2; clock++; goto *rows[kinds[op]]; } while (0)
	#define L(name) n_##name:
	#define PC4 (pc + 2)
	#include "cpush3.inc"
	#undef NEXT
	#undef L
	#undef PC4

	// The jumps. Those with a delay slot have it run with the labels of the slots, and go to target then.
	#define DELAYED(to) do { target = (to); clock++; goto slot; } while (0)
	n_BSRF: address = RN + pc + 2; p->pr = pc + 2; DELAYED(address);
	n_BRAF: DELAYED(RN + pc + 2);
	n_JSR: address = RN; p->pr = pc + 2; DELAYED(address);
	n_JMP: target = RN; TAKES(1, 0); goto slot;
	n_RTS: DELAYED(p->pr);
	n_BRA: DELAYED(pc + 2 + (uint32_t) ((int32_t) (int16_t) (op << 4) >> 3));
	n_BSR: p->pr = pc + 2; DELAYED(pc + 2 + (uint32_t) ((int32_t) (int16_t) (op << 4) >> 3));
	n_RTE:
		target = p->spc;
		statusSet(p, p->ssr);
		t = p->ssr & 1;
		TAKES(3, 1);
		goto slot;
	n_BTS:
		if (t) {
			DELAYED(pc + 2 + (uint32_t) (int8_t) op * 2);
		}
		goto next;
	n_BFS:
		if (!t) {
			DELAYED(pc + 2 + (uint32_t) (int8_t) op * 2);
		}
		goto next;
	n_BT:
		if (t) {
			clock += 2;
			target = pc + 2 + (uint32_t) (int8_t) op * 2;
			goto jump;
		}
		goto next;
	n_BF:
		if (!t) {
			clock += 2;
			target = pc + 2 + (uint32_t) (int8_t) op * 2;
			goto jump;
		}
		goto next;
	n_SLEEP:
		p->sleeping = true;
		TAKES(3, 2);
		stopAt = INT64_MIN;
		goto line;
	n_TRAPA:
		put(p->low + TRA, (op & 0xFF) << 2, 4);
		TAKES(5, 7);
		p->t = t;
		general(p, EVENT_TRAPA, pc);
		pc = p->pc;
		goto line;
	n_ILLEGAL:
		p->t = t;
		general(p, EVENT_ILLEGAL, pc - 2);
		pc = p->pc;
		goto line;

next:
	if (__builtin_expect(!(pc & codeLine), 0)) {
		goto line;
	}
	op = FETCH(pc);
	pc += 2;
	clock++;
	goto *rows[kinds[op]];

slot:
	if (!(pc & codeLine)) {
		touch(p, pc, 0, &clock);
	}
	op = FETCH(pc);
	clock++;
	goto *slots[kinds[op]];

	#define SLOT
	#define NEXT goto jump
	#define L(name) s_##name:
	#define PC4 (target + 2)  // (the manual: what is relative to PC in a slot is so to where the jump goes, and 2)
	#include "cpush3.inc"
	#undef SLOT
	#undef NEXT
	#undef L
	#undef PC4

slotIllegal:
	p->t = t;
	general(p, EVENT_SLOT, pc - 2);
	pc = p->pc;
	goto line;

jump:
	// A short loop that came round with nothing changed in memory, nothing asked of the board that may change, and all registers as they were, will do the
	// same until something happens: as many whole turns of it are passed over as there is time for, once two of them took as long. (A loop that calls a
	// function stores the same on the stack each time.) One that only counts a register down is passed over as far as its last turn.
	if (pc - target <= NEAR) {
		if (target != loop || stored || asked) {
			loop = target, loopKnown = stored = asked = false, loopOnce = 0;
			steady = NEVER;
		} else {
			_Static_assert(offsetof(struct ArcSh3, t) - offsetof(struct ArcSh3, bank) == sizeof(loopOthers), "every register but R0 to R15 and T");
			if (loopKnown && t == loopT && !memcmp(p->bank, loopOthers, sizeof(loopOthers)) && !arcWaitsRun) {
				int64_t const end = steady < stopAt ? steady : stopAt, once = clock - loopClock;
				// (the marks of the bus's timing either move along with each round or stay)
				int64_t const back = p->backUntil - loopBack, charged = p->chargedAt - loopCharged;
				bool const same = once == loopOnce && (!back || back == once) && (!charged || charged == once) && p->lastArea == loopArea && p->lastRow == loopRow;
				int64_t turns = once > 0 && same && end > clock ? (end - clock) / once : 0;
				loopOnce = once;
				if (turns && memcmp(r, loopR, sizeof(loopR))) {
					int const n = countsDown(code, codeFirst, codeSize, target, pc);
					if (n >= 0 && loopR[n] == r[n] + 1) {
						turns = turns < (int64_t) r[n] - 1 ? turns : (int64_t) r[n] - 1;
						r[n] -= (uint32_t) turns;
					} else {
						turns = 0;
					}
				}
				if (turns > 0 && compiles) {
					sh3JitWaited(target);
				}
				clock += turns * once, p->backUntil += turns * back, p->chargedAt += turns * charged;
			}
			memcpy(loopR, r, sizeof(loopR)), memcpy(loopOthers, p->bank, sizeof(loopOthers));
			loopT = t, loopClock = clock, loopKnown = true;
			loopBack = p->backUntil, loopCharged = p->chargedAt, loopArea = p->lastArea, loopRow = p->lastRow;
			steady = NEVER;
		}
	}
	pc = target;
	if (compiles) {  // but for the loops that wait, compiled code goes on from here
		away = sh3JitWaits(pc) ? 0 : away + 1;
		if (away > FAR) {
			goto leave;
		}
	}
	goto line;

leave:
	p->clock = clock, p->pc = pc, p->t = t;
}

// --- For the boards

void arcSh3Power(struct ArcSh3* p, const struct ArcSh3Bus* b) {
	memset(p, 0, sizeof(*p));
	self = p, bus = b;
	for (unsigned op = 0; op < 0x10000; op++) {
		kinds[op] = kindOf(op);
	}
	p->sr = SR_MD | SR_RB | SR_BL | SR_MASK;
	p->pc = 0xA0000000;
	p->event = NEVER;
	p->lastArea = p->lastRow = 0xFFFFFFFF;
	for (unsigned n = 0; n < ARC_SH3_TIMERS; n++) {
		p->timer[n].constant = p->timer[n].count = 0xFFFFFFFF;
	}
	put(p->low + BCR2, 0x3FF0, 2), put(p->low + WCR1, 0x3FF3, 2), put(p->low + WCR2, 0xFFFF, 2), put(p->low + FRQCR, 0x0102, 2);
	put(p->high + ICR1, 0x4000, 2);
	costsSet();
	sh3JitForget();
}

void arcSh3Run(struct ArcSh3* p, const struct ArcSh3Bus* b, int64_t until) {
	if (self != p) {
		self = p, bus = b;
		costsSet();
	}
	bus = b;
	while (p->clock < until) {
		stopAt = until;
		if (p->event <= p->clock) {
			bool const wasWanted = wanted(p);
			eventsTo(p->clock);
			if (bus->flat && !wasWanted && wanted(p) && !p->sleeping) {  // (MAME runs one more instruction before what a timer or a transfer asks for)
				stopAt = p->clock + 1;
				execute(p, false);
				continue;
			}
		}
		if (wanted(p)) {
			interrupt(p);
		}
		stopAt = p->event < until ? p->event : until;
		if (p->sleeping) {
			p->clock = stopAt > p->clock ? stopAt : p->clock;
		} else {
			bool inside = false;
			if (bus->flat || !sh3JitRun(p, bus, &inside)) {
				execute(p, inside);
			}
		}
	}
	now = p->clock;
}

void arcSh3Pin(struct ArcSh3* p, unsigned n, bool low) {
	unsigned const was = p->pinsLow >> n & 1, sense = get(p->high + ICR1, 2) >> (2 * n) & 3;
	struct ArcSh3* const other = self;
	p->pinsLow = (uint8_t) ((p->pinsLow & ~(1u << n)) | (unsigned) low << n);
	if (was != low && sense == (low ? 0 : 1)) {
		p->high[IRR0] |= (uint8_t) (1u << n);
	}
	self = p;
	requestsSet();
	self = other;
}

void arcSh3Frame(struct ArcSh3* p, int64_t clocks) {
	p->clock -= clocks;
	p->backUntil -= clocks, p->chargedAt -= clocks;
	p->event -= p->event == NEVER ? 0 : clocks;
	for (unsigned n = 0; n < ARC_SH3_DMAS; n++) {
		p->dmaEnd[n] = p->dmaBusy >> n & 1 ? p->dmaEnd[n] - clocks : 0;
	}
	for (unsigned n = 0; n < ARC_SH3_TIMERS; n++) {
		p->timer[n].since -= clocks;
	}
}

void arcSh3Loaded(struct ArcSh3* p, const struct ArcSh3Bus* b) {
	self = p, bus = b;
	costsSet();
	sh3JitLoaded();
}

int64_t arcSh3Now(void) {
	return now;
}

uint32_t arcSh3Pc(void) {
	return self->pc;
}

void arcSh3Stop(void) {
	stopAt = INT64_MIN;
}

void arcSh3Steady(int64_t until) {
	answerUntil = until;
}

// --- For the recompiler

uint8_t arcSh3Kind(unsigned op) {
	return kinds[op];
}

int64_t sh3Limit(void) {
	return stopAt;
}

uint32_t sh3Load(struct ArcSh3* p, uint32_t address, int size, uint32_t pc, int64_t* clock) {
	return load(p, address, size, bus->ram, bus->ramSize, clock, pc);
}

void sh3Store(struct ArcSh3* p, uint32_t address, uint32_t data, int size, uint32_t pc, int64_t* clock) {
	store(p, address, data, size, bus->ram, bus->ramSize, clock, pc);
}

bool sh3Status(struct ArcSh3* p, uint32_t sr) {
	if (((p->sr & (SR_MD | SR_RB)) == (SR_MD | SR_RB)) != ((sr & (SR_MD | SR_RB)) == (SR_MD | SR_RB))) {
		return false;
	}
	statusSet(p, sr);
	return true;
}

void sh3Line(struct ArcSh3* p, uint32_t pc, int64_t* clock) {
	touch(p, pc, 0, clock);
}

void sh3Prefetch(struct ArcSh3* p, uint32_t address, int64_t clock) {
	prefetch(p, address, clock);
}
