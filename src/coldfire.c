/* Copyright (c) Karl Stenerud, NaokiS
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's devices/cpu/m68000/mcf5206e.cpp (BSD-3-Clause). */

#include "coldfire.h"
#include "m20jit.h"

#include <string.h>

#define NEVER INT64_MAX
enum { OFFSET = (1 << ARC_68K_PAGE) - 1, BUS_CYCLE = 3, NEAR = 64, NOWHERE = 1, IN_REACH = 0x1000000 };
#define RAM_AT 0xFFFFE000u
enum {  // its registers
	ICR = 0x14, IMR = 0x36, TIMER = 0x100, TIMER_SIZE = 0x20, TIMER_MODE = 0, TIMER_LAST = 4, TIMER_COUNT = 0xC, TIMER_EVENT = 0x11, WAYS = 0x1C5, PORT = 0x1C9,
	I2C_CONTROL = 0x1E8, I2C_STATUS = 0x1EC, I2C_DATA = 0x1F0,
};
enum { RUNS = 1, FAST = 2, SLOW = 4, STARTS_OVER = 8, TELLS = 0x10, ENDED = 2 };
enum { SENT = 0x80, BUSY = 0x20, ARBITRATION = 0x10, HAPPENED = 0x02, NO_ANSWER = 0x01, MASTER = 0x20 };
enum { SOURCES = 15, TIMER_SOURCE = 9 };

static struct M68020 cpu;
static struct Coldfire* self;
static struct ColdfireBus* bus;
static int64_t clock_, until_, begun_;       // begun_: when the instruction did
static struct {  // as in cpu68020.c: a loop that only reads memory is gone round without doing it
	struct M68020 cpu;
	int64_t clock;
	uint32_t at;
	bool whole, busy;
} turn;

static struct {  // the pages of all 32 address lines, for compiled code: the board's 16 MiB, and its own memory at the end
	const uint8_t* read[1 << (32 - ARC_68K_PAGE)];
	uint8_t* write[1 << (32 - ARC_68K_PAGE)];
	const struct ColdfireBus* bus;
	const struct Coldfire* chip;
} wide;
static struct {
	bool given;
	uint32_t value;
	bool refused;
} again;         // what compiled code has read already; or refused: that it is to be read by the instruction itself

// --- Interrupts and timers ---

static unsigned numberOf(const struct Coldfire* c, unsigned reg) {
	return (unsigned) c->own[reg] << 8 | c->own[reg + 1];
}
static void choose(struct Coldfire* c) {
	unsigned level = 0;
	for (unsigned source = 1; source <= SOURCES; source++) {
		if (c->asked >> source & 1 && !(numberOf(c, IMR) >> source & 1)) {
			unsigned const its = c->own[ICR + source - 1] >> 2 & 7;
			level = its > level ? its : level;
		}
	}
	c->level = (uint8_t) level;
}
void coldfirePin(struct Coldfire* c, unsigned level, bool on) {
	c->asked = (uint16_t) (on ? c->asked | 1u << level : c->asked & ~(1u << level));
	choose(c);
}
static unsigned acknowledge(unsigned level) {
	turn.busy = true;
	self->asked &= (uint16_t) ~(1u << level);
	choose(self);
	return M68020_AUTOVECTOR + level;
}

static void timerStart(struct Coldfire* c, unsigned n) {
	unsigned const at = TIMER + n * TIMER_SIZE, how = numberOf(c, at + TIMER_MODE);
	c->since[n] = clock_;
	if (!(how & RUNS) || !(how & (FAST | SLOW)) || (how & (FAST | SLOW)) == (FAST | SLOW)) {
		c->due[n] = NEVER;
		return;
	}
	int64_t const each = (int64_t) ((how >> 8) + 1) * (how & SLOW ? 16 : 1), last = numberOf(c, at + TIMER_LAST);
	c->round[n] = (how & STARTS_OVER ? (last ? last : 0x10000) : 0x10000) * each;
	c->due[n] = clock_ + (last ? last : 0x10000) * each;
}
// Does its end change nothing? It has ended before, and the program hasn't taken note: some leave a timer running that ends every few clocks. The
// processor isn't stopped for those, and they are only counted once somebody looks
static bool isQuiet(const struct Coldfire* c, unsigned n) {
	unsigned const at = TIMER + n * TIMER_SIZE;
	return c->own[at + TIMER_EVENT] & ENDED && (!(numberOf(c, at + TIMER_MODE) & TELLS) || c->asked >> (TIMER_SOURCE + n) & 1);
}
static void timerTo(struct Coldfire* c, unsigned n, int64_t now) {
	unsigned const at = TIMER + n * TIMER_SIZE;
	if (c->due[n] > now) {
		return;
	}
	c->own[at + TIMER_EVENT] |= ENDED;
	if (numberOf(c, at + TIMER_MODE) & TELLS) {
		c->asked |= (uint16_t) (1u << (TIMER_SOURCE + n));
	}
	int64_t const last = c->due[n] + (now - c->due[n]) / c->round[n] * c->round[n];
	c->since[n] = numberOf(c, at + TIMER_MODE) & STARTS_OVER ? last : c->since[n];
	c->due[n] = last + c->round[n];
}

// --- Its registers ---

static uint8_t anything(struct Coldfire* c) {
	c->random = 1664525 * c->random + 1013904223;
	return (uint8_t) (c->random >> 16);
}
static uint8_t ownRead(struct Coldfire* c, unsigned reg) {
	unsigned const n = (reg - TIMER) / TIMER_SIZE;
	if (n < COLDFIRE_TIMERS) {
		timerTo(c, n, begun_);
	}
	if (n < COLDFIRE_TIMERS && ((reg - TIMER) % TIMER_SIZE & ~1u) == TIMER_COUNT) {
		unsigned const how = numberOf(c, TIMER + n * TIMER_SIZE);
		int64_t const each = (int64_t) ((how >> 8) + 1) * (how & SLOW ? 16 : 1);
		unsigned const count = how & RUNS ? (unsigned) ((clock_ - c->since[n]) / each) : 0;
		return (uint8_t) (count >> (reg & 1 ? 0 : 8));
	}
	switch (reg) {
	case 0x3A: return (uint8_t) (c->asked >> 8);
	case 0x3B: return (uint8_t) c->asked;
	case PORT: return (uint8_t) ((bus->pins() & ~c->own[WAYS]) | (c->out & c->own[WAYS]));
	case I2C_STATUS: return arcMameLike ? c->own[I2C_STATUS] ^ anything(c) : c->own[I2C_STATUS];  // (random bits, so that MAME's goes on)
	case I2C_DATA:
		if (arcMameLike) {
			return c->own[I2C_DATA] ^ anything(c);
		}
		c->own[I2C_STATUS] |= SENT | HAPPENED;
		return 0xFF;
	}
	return c->own[reg];
}
static void ownWrite(struct Coldfire* c, unsigned reg, uint8_t data) {
	unsigned const n = (reg - TIMER) / TIMER_SIZE;
	if (n < COLDFIRE_TIMERS) {
		unsigned const at = (reg - TIMER) % TIMER_SIZE;
		timerTo(c, n, begun_);
		until_ = clock_;      // (its next end may count now, or be another one)
		if (at == TIMER_EVENT) {
			c->own[reg] &= (uint8_t) ~data;
			c->asked &= (uint16_t) ~(1u << (TIMER_SOURCE + n));
			choose(c);
			return;
		} else if ((at & ~1u) == TIMER_COUNT) {
			c->since[n] = clock_;
			return;
		}
		bool const ran = c->own[TIMER + n * TIMER_SIZE + 1] & RUNS;
		c->own[reg] = data;
		if (at == TIMER_MODE + 1) {
			if (ran && !(data & RUNS)) {
				memset(&c->own[TIMER + n * TIMER_SIZE], 0, TIMER_SIZE);
				c->own[TIMER + n * TIMER_SIZE + TIMER_LAST] = c->own[TIMER + n * TIMER_SIZE + TIMER_LAST + 1] = 0xFF;
				c->asked &= (uint16_t) ~(1u << (TIMER_SOURCE + n));
				choose(c);
			}
			timerStart(c, n);
		}
		return;
	}
	if (reg >= ICR && reg < ICR + SOURCES) {
		unsigned const source = reg - ICR;
		data = source < 7 ? (uint8_t) ((data & 0x83) | (source + 1) << 2) : source == 7 ? (uint8_t) ((data & 3) | 7 << 2)
			: source < 11 ? (uint8_t) ((data & 0x1F) | 0x80) : data & 0x9F;
	}
	switch (reg) {
	case 0x3A: case 0x3B: return;
	case 0x40: c->own[reg] &= (uint8_t) ~data; return;
	case PORT: c->out = data; return;
	case I2C_CONTROL:
		if ((c->own[I2C_CONTROL] ^ data) & MASTER) {
			c->own[I2C_STATUS] = (uint8_t) (data & MASTER ? c->own[I2C_STATUS] | BUSY : c->own[I2C_STATUS] & ~BUSY);
		}
		data &= 0xFC;
		break;
	case I2C_STATUS: data = arcMameLike ? data & 0x14 : (uint8_t) (c->own[reg] & (data | ~(HAPPENED | ARBITRATION))); break;
	case I2C_DATA:  // sent at once, and nobody answers
		c->own[I2C_STATUS] |= arcMameLike ? 0 : SENT | HAPPENED | NO_ANSWER;
		break;
	}
	c->own[reg] = data;
	if ((reg & ~1u) == IMR || (reg >= ICR && reg < ICR + SOURCES)) {
		choose(c);
	}
}

// --- The bus ---

static inline uint32_t wordAt(const uint8_t* page, uint32_t address) {
	uint16_t word;
	memcpy(&word, page + (address & (OFFSET - 1)), 2);
	return word;
}
static inline void wordTo(uint8_t* page, uint32_t address, uint32_t data) {
	uint16_t const word = (uint16_t) data;
	memcpy(page + (address & (OFFSET - 1)), &word, 2);
}
static inline const uint8_t* pageRead(uint32_t address) {
	return address < IN_REACH ? bus->read[address >> ARC_68K_PAGE] : address >= RAM_AT ? (const uint8_t*) self->ram + ((address - RAM_AT) & ~(uint32_t) OFFSET) : NULL;
}
static inline uint8_t* pageWrite(uint32_t address) {
	return address < IN_REACH ? bus->write[address >> ARC_68K_PAGE] : address >= RAM_AT ? (uint8_t*) self->ram + ((address - RAM_AT) & ~(uint32_t) OFFSET) : NULL;
}
static bool isOwn(uint32_t address) {
	return self->base & 1 && address - (self->base & ~(uint32_t) (COLDFIRE_OWN - 1)) < COLDFIRE_OWN;
}

static uint32_t otherRead(int size, uint32_t address) {
	uint32_t v = 0;
	turn.busy = true;
	if (__builtin_expect(again.given, 0)) {
		again.given = false;
		return again.value;
	}
	if (isOwn(address)) {
		for (int i = 0; i < size; i++) {
			v = v << 8 | ownRead(self, (address + (uint32_t) i) & (COLDFIRE_OWN - 1));
		}
		return v;
	}
	for (int left = size; left > 0;) {  // a longword of the bus at a time
		int const at = (int) (address & 3), n = left < 4 - at ? left : 4 - at, shift = 8 * (4 - at - n);
		uint32_t const mask = n == 4 ? UINT32_MAX : (1u << 8 * n) - 1;
		uint32_t const part = address < IN_REACH ? bus->readOther(address & ~3u, mask << shift) >> shift & mask : 0;
		v = n == 4 ? part : v << 8 * n | part;
		address += (uint32_t) n, left -= n;
	}
	return v;
}
static void otherWrite(int size, uint32_t address, uint32_t data) {
	turn.busy = true;
	if (isOwn(address)) {
		for (int i = 0; i < size; i++) {
			ownWrite(self, (address + (uint32_t) i) & (COLDFIRE_OWN - 1), (uint8_t) (data >> 8 * (size - 1 - i)));
		}
		return;
	}
	for (int left = size; left > 0;) {
		int const at = (int) (address & 3), n = left < 4 - at ? left : 4 - at, shift = 8 * (4 - at - n);
		uint32_t const mask = n == 4 ? UINT32_MAX : (1u << 8 * n) - 1;
		if (address < IN_REACH) {
			bus->writeOther(address & ~3u, (data >> 8 * (left - n) & mask) << shift, mask << shift);
		}
		address += (uint32_t) n, left -= n;
	}
}

static inline void programWritten(const uint8_t* page, uint32_t address, unsigned size) {
	const uint8_t* const at = page + (address & OFFSET);
	if (__builtin_expect(m20CodeAt(at), 0)) {
		m20JitWritten(at, size);
	}
}

static uint32_t byteRead(uint32_t at) {
	const uint8_t* const page = pageRead(at);
	return page ? wordAt(page, at) >> (at & 1 ? 0 : 8) & 0xFF : otherRead(1, at);
}
static void byteWrite(uint32_t at, uint32_t data) {
	uint8_t* const page = pageWrite(at);
	if (page) {
		uint32_t const word = wordAt(page, at);
		wordTo(page, at, at & 1 ? (word & 0xFF00) | (data & 0xFF) : (word & 0x00FF) | (data & 0xFF) << 8);
		programWritten(page, at & ~1u, 2);
	} else {
		otherWrite(1, at, data & 0xFF);
	}
}
static inline uint32_t busRead(int size, uint32_t address) {
	clock_ += (address & 3) + (unsigned) size > 4 ? 2 * BUS_CYCLE : BUS_CYCLE;
	if (size == 1) {
		return byteRead(address);
	}
	if (__builtin_expect(address & 1 || (address & OFFSET) + (unsigned) size > OFFSET + 1, 0)) {
		uint32_t v = 0;
		for (int i = 0; i < size; i++) {
			v = v << 8 | byteRead(address + (uint32_t) i);
		}
		return v;
	}
	const uint8_t* const page = pageRead(address);
	return !page ? otherRead(size, address) : size == 2 ? wordAt(page, address) : wordAt(page, address) << 16 | wordAt(page, address + 2);
}
static inline void busWrite(int size, uint32_t address, uint32_t data) {
	turn.busy = true;
	clock_ += (address & 3) + (unsigned) size > 4 ? 2 * BUS_CYCLE : BUS_CYCLE;
	if (size == 1) {
		byteWrite(address, data);
		return;
	}
	if (__builtin_expect(address & 1 || (address & OFFSET) + (unsigned) size > OFFSET + 1, 0)) {
		for (int i = 0; i < size; i++) {
			byteWrite(address + (uint32_t) i, data >> 8 * (size - 1 - i));
		}
		return;
	}
	uint8_t* const page = pageWrite(address);
	if (!page) {
		otherWrite(size, address, data);
	} else if (size == 2) {
		wordTo(page, address, data);
		programWritten(page, address, 2);
	} else {
		wordTo(page, address, data >> 16);
		wordTo(page, address + 2, data);
		programWritten(page, address, 4);
	}
}
static inline uint32_t programRead(uint32_t address) {
	address &= ~3u;
	const uint8_t* const page = pageRead(address);
	return page ? wordAt(page, address) << 16 | wordAt(page, address + 2) : otherRead(4, address);
}

#define m68020 cpu
#define M68020_IDLE(clocks) ((void) (clock_ += (clocks)))
#define M68020_READ(size, address) busRead((size), (address))
#define M68020_WRITE(size, address, data) busWrite((size), (address), (data))
#define M68020_FETCH(address) programRead(address)
#define M68020_LEVEL() ((unsigned) self->level)
#define M68020_ACKNOWLEDGE(level) acknowledge(level)
#define M68020_STOPPED() ((void) (clock_ = clock_ > until_ ? clock_ : until_))
#include "m68020.inc"

// --- Running ---

// MOVEC to one of the registers that a 68020 hasn't
static bool ownMove(void) {
	const uint8_t* const page = pageRead(cpu.pc);
	if (__builtin_expect(!page || wordAt(page, cpu.pc) != 0x4E7B || !cpu.s || (cpu.pc & OFFSET) > OFFSET - 3, 1)) {
		return false;
	}
	uint32_t const what = wordAt(page, cpu.pc + 2);
	switch (what & 0xFFF) {
	case 0xC0F: self->base = cpu.r[what >> 12]; break;
	case 0x004: case 0x005: case 0xC04: break;  // where its cache works, and its memory (which is where the programs put it)
	default: return false;
	}
	cpu.pc += 4;
	clock_ += 12;
	return true;
}

static void turnEnds(void) {
	if (turn.at != cpu.pc || turn.busy) {
		turn.at = cpu.pc, turn.whole = false;
	} else if (turn.whole && !memcmp(&turn.cpu, &cpu, sizeof(cpu))) {
		int64_t const length = clock_ - turn.clock;
		clock_ += (until_ - 1 - clock_) / length * length;
		turn.whole = false;
		m20JitWaited(cpu.pc);
	} else {
		memcpy(&turn.cpu, &cpu, sizeof(cpu));
		turn.clock = clock_, turn.whole = true;
	}
	turn.busy = false;
}

void coldfireMap(struct ColdfireBus* b, uint32_t start, uint32_t end, const void* read, void* write) {
	for (uint32_t page = start >> ARC_68K_PAGE; page <= end >> ARC_68K_PAGE; page++) {
		size_t const at = (size_t) (page - (start >> ARC_68K_PAGE)) << ARC_68K_PAGE;
		b->read[page] = read ? (const uint8_t*) read + at : NULL;
		b->write[page] = write ? (uint8_t*) write + at : NULL;
	}
	wide.bus = NULL;
	m20JitLoaded();
}

static void enter(struct Coldfire* c, struct ColdfireBus* b) {
	self = c, bus = b;
	cpu = c->cpu, clock_ = c->clock;
}
static void leave(void) {
	self->cpu = cpu, self->clock = clock_;
}

void coldfireReset(struct Coldfire* c, struct ColdfireBus* b) {
	static const uint8_t levels[SOURCES] = { 0x04, 0x08, 0x0C, 0x10, 0x14, 0x18, 0x1C, 0x1C, 0x80, 0x80, 0x80 };
	memset(c->own, 0, sizeof(c->own));
	memcpy(&c->own[ICR], levels, sizeof(levels));
	c->own[0x03] = 0xC0, c->own[IMR] = 0x3F, c->own[IMR + 1] = 0xFE, c->own[0x42] = 0x0F;
	c->own[I2C_STATUS] = 0x81;
	for (unsigned n = 0; n < COLDFIRE_TIMERS; n++) {
		c->own[TIMER + n * TIMER_SIZE + TIMER_LAST] = c->own[TIMER + n * TIMER_SIZE + TIMER_LAST + 1] = 0xFF;
		c->due[n] = NEVER, c->since[n] = c->round[n] = 0;
	}
	c->base = 0, c->asked = 0, c->level = 0, c->out = 0;
	enter(c, b);
	m68020Reset();
	leave();
}
void coldfirePower(struct Coldfire* c, struct ColdfireBus* b) {
	memset(c, 0, sizeof(*c));
	m20JitForget();
	c->random = 0x9D14ABD7;
	enter(c, b);
	m68020Power();
	leave();
	coldfireReset(c, b);
}

// --- For compiled code (as in cpu68020.c) ---

static bool isDue(void) {
	return self->level > cpu.i || self->level != cpu.level || cpu.slow;
}
static int32_t leftOf(void) {
	int64_t const left = until_ - clock_;
	return (int32_t) (left < INT32_MIN / 2 ? INT32_MIN / 2 : left);
}
static int32_t step(int32_t room, bool* leaves) {
	clock_ = begun_ = until_ - room;
	if (!ownMove()) {
		m68020Instruction();
	}
	*leaves = isDue();
	return leftOf();
}
static uint32_t load(uint32_t address, unsigned size, int32_t* room, bool* leaves) {
	if (isOwn(address) && (address & (COLDFIRE_OWN - 1)) - TIMER + size <= COLDFIRE_TIMERS * TIMER_SIZE + size - 1) {
		again.refused = *leaves = true;      // (it matters there when the instruction began)
		return 0;
	}
	int64_t const at = clock_ = until_ - *room, end = until_;
	uint32_t const value = otherRead((int) size, address);
	*leaves = isDue() || clock_ != at || until_ != end;
	*room = leftOf();
	return value;
}
static void loadAgain(uint32_t value) {
	again.given = !again.refused, again.value = value, again.refused = false;
}
static void widen(void) {
	if (wide.bus == bus && wide.chip == self) {
		return;
	}
	memcpy(wide.read, bus->read, sizeof(bus->read));
	memcpy(wide.write, bus->write, sizeof(bus->write));
	for (uint32_t at = RAM_AT; at >= RAM_AT; at += OFFSET + 1) {
		wide.read[at >> ARC_68K_PAGE] = pageRead(at), wide.write[at >> ARC_68K_PAGE] = pageWrite(at);
	}
	wide.bus = bus, wide.chip = self;
	m20JitLoaded();
}

void coldfireRun(struct Coldfire* c, struct ColdfireBus* b, int64_t until) {
	enter(c, b);
	widen();
	struct M20Host const host = { .cpu = &cpu, .read = wide.read, .write = wide.write, .reach = 32, .id = c, .step = step, .load = load, .again = loadAgain };
	bool const compiles = m20JitTurn(&host);
	bool jumped = true;
	cpu.held = 1;
	turn.at = NOWHERE;
	while (clock_ < until) {
		until_ = until;
		for (unsigned n = 0; n < COLDFIRE_TIMERS; n++) {
			until_ = c->due[n] < until_ && !isQuiet(c, n) ? c->due[n] : until_;
		}
		while (clock_ < until_) {
			if (compiles && jumped && !isDue() && until_ - clock_ < INT32_MAX) {
				int32_t room = (int32_t) (until_ - clock_);
				int64_t const from = clock_;
				bool const goes = m20JitRun(&host, &room);
				if (until_ - room != from) {
					clock_ = until_ - room;
					turn.at = NOWHERE, turn.busy = false;
				}
				if (goes) {
					continue;
				}
			}
			jumped = false, begun_ = clock_;
			if (ownMove()) {
				continue;
			}
			m68020Instruction();
			jumped = cpu.held == 1;
			if (__builtin_expect(cpu.start - cpu.pc < NEAR, 0) && clock_ < until_) {
				turnEnds();
			}
		}
		timerTo(c, 0, clock_);
		timerTo(c, 1, clock_);
		choose(c);
	}
	leave();
}

int64_t coldfireNow(void) {
	return clock_;
}

void coldfireFrame(struct Coldfire* c, int64_t cycles) {
	c->clock -= cycles;
	for (unsigned n = 0; n < COLDFIRE_TIMERS; n++) {
		c->due[n] -= c->due[n] == NEVER ? 0 : cycles;
		c->since[n] = c->own[TIMER + n * TIMER_SIZE + 1] & RUNS ? c->since[n] - cycles : 0;
	}
}

void coldfireLoaded(struct Coldfire* c) {
	enum { LONGEST = 0x10000 * 256 * 16 };
	m20JitLoaded();
	cpu = c->cpu;
	m68020Loaded();
	c->cpu = cpu;
	c->clock = c->clock < 0 || c->clock > 100000 ? 0 : c->clock;
	for (unsigned n = 0; n < COLDFIRE_TIMERS; n++) {
		bool const good = c->round[n] > 0 && c->round[n] <= LONGEST && c->due[n] >= 0 && c->due[n] <= LONGEST;
		c->due[n] = good ? c->due[n] : NEVER;
		c->since[n] = c->since[n] > c->clock || c->since[n] < -(int64_t) LONGEST ? 0 : c->since[n];
	}
	choose(c);
}
