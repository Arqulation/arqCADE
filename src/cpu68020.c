/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// Every board's 68EC020, on one compiled copy of Arqulators' (cpu/m68020). The one that runs is kept in `cpu`.

#include "board.h"

#include <string.h>

static struct M68020 cpu;
static struct Arc68020* self;
static struct Arc68020Bus* bus;
static int64_t clock_, until_;

enum { OFFSET = (1 << ARC_68K_PAGE) - 1, BUS_CYCLE = 3 };

// Memory is words in the host's order, as the 68000s' is, so that boards and their chips see the same in either's.
static inline uint32_t wordAt(const uint8_t* page, uint32_t address) {
	uint16_t word;
	memcpy(&word, page + (address & (OFFSET - 1)), 2);
	return word;
}

static inline uint32_t longAt(const uint8_t* page, uint32_t address) {
#if __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
	uint32_t v;
	memcpy(&v, page + (address & OFFSET), 4);
	return v << 16 | v >> 16;
#else
	return wordAt(page, address) << 16 | wordAt(page, address + 2);
#endif
}

static inline void wordTo(uint8_t* page, uint32_t address, uint32_t data) {
	uint16_t const word = (uint16_t) data;
	memcpy(page + (address & (OFFSET - 1)), &word, 2);
}

// What isn't plain memory, a longword of the bus at a time
static uint32_t otherRead(int size, uint32_t address) {
	unsigned const at = address & 3, bits = (unsigned) size * 8;
	uint32_t const mask = size == 4 ? 0xFFFFFFFF : (1u << bits) - 1, all = address & 0xFFFFFC;
	if (at + (unsigned) size <= 4) {
		unsigned const shift = 32 - bits - at * 8;
		return bus->readOther(all, mask << shift) >> shift & mask;
	}
	unsigned const over = (at + (unsigned) size - 4) * 8;  // bits that are in the next longword
	uint32_t const high = bus->readOther(all, mask >> over);
	uint32_t const next = (all + 4) & 0xFFFFFC, low = bus->readOther(next, mask << (32 - over));
	return (high << over | low >> (32 - over)) & mask;
}

static void otherWrite(int size, uint32_t address, uint32_t data) {
	unsigned const at = address & 3, bits = (unsigned) size * 8;
	uint32_t const mask = size == 4 ? 0xFFFFFFFF : (1u << bits) - 1, all = address & 0xFFFFFC;
	data &= mask;
	if (at + (unsigned) size <= 4) {
		unsigned const shift = 32 - bits - at * 8;
		bus->writeOther(all, data << shift, mask << shift);
		return;
	}
	unsigned const over = (at + (unsigned) size - 4) * 8;
	bus->writeOther(all, data >> over, mask >> over);
	bus->writeOther((all + 4) & 0xFFFFFC, data << (32 - over), mask << (32 - over));
}

// One that crosses a page may be in two kinds of memory: a byte at a time (as many clocks as it has bus cycles)
static __attribute__((noinline)) uint32_t crossingRead(int size, uint32_t address) {
	uint32_t v = 0;
	for (int i = 0; i < size; i++) {
		uint32_t const at = (address + (uint32_t) i) & 0xFFFFFF;
		const uint8_t* const page = bus->read[at >> ARC_68K_PAGE];
		v = v << 8 | (page ? wordAt(page, at) >> (at & 1 ? 0 : 8) & 0xFF : otherRead(1, at));
	}
	return v;
}

static inline void byteTo(uint8_t* page, uint32_t address, uint32_t data) {
	uint32_t const word = wordAt(page, address);
	wordTo(page, address, address & 1 ? (word & 0xFF00) | (data & 0xFF) : (word & 0x00FF) | (data & 0xFF) << 8);
}

static __attribute__((noinline)) void crossingWrite(int size, uint32_t address, uint32_t data) {
	for (int i = 0; i < size; i++) {
		uint32_t const at = (address + (uint32_t) i) & 0xFFFFFF, byte = data >> (8 * (size - 1 - i)) & 0xFF;
		uint8_t* const page = bus->write[at >> ARC_68K_PAGE];
		if (page) {
			byteTo(page, at, byte);
		} else {
			otherWrite(1, at, byte);
		}
	}
}

static inline uint32_t busRead(int size, uint32_t address) {
	address &= 0xFFFFFF;
	clock_ += (address & 3) + (unsigned) size > 4 ? 2 * BUS_CYCLE : BUS_CYCLE;
	if (__builtin_expect((address & OFFSET) + (unsigned) size > OFFSET + 1, 0)) {
		return crossingRead(size, address);
	}
	const uint8_t* const page = bus->read[address >> ARC_68K_PAGE];
	if (__builtin_expect(page == NULL, 0)) {
		return otherRead(size, address);
	}
	if (size == 1) {
		return wordAt(page, address) >> (address & 1 ? 0 : 8) & 0xFF;
	}
	if (__builtin_expect(address & 1, 0)) {
		return crossingRead(size, address);
	}
	return size == 2 ? wordAt(page, address) : longAt(page, address);
}

static inline void busWrite(int size, uint32_t address, uint32_t data) {
	address &= 0xFFFFFF;
	clock_ += (address & 3) + (unsigned) size > 4 ? 2 * BUS_CYCLE : BUS_CYCLE;
	if (__builtin_expect((address & OFFSET) + (unsigned) size > OFFSET + 1, 0)) {
		crossingWrite(size, address, data);
		return;
	}
	uint8_t* const page = bus->write[address >> ARC_68K_PAGE];
	if (__builtin_expect(page == NULL, 0)) {
		otherWrite(size, address, data);
	} else if (size == 1) {
		byteTo(page, address, data);
	} else if (__builtin_expect(address & 1, 0)) {
		crossingWrite(size, address, data);
	} else if (size == 2) {
		wordTo(page, address, data);
	} else {
		wordTo(page, address, data >> 16);
		wordTo(page, address + 2, data);
	}
}

static inline uint32_t programRead(uint32_t address) {
	address &= 0xFFFFFC;
	const uint8_t* const page = bus->read[address >> ARC_68K_PAGE];
	return __builtin_expect(page != NULL, 1) ? longAt(page, address) : bus->readOther(address, 0xFFFFFFFF);
}

static unsigned acknowledge(unsigned level) {
	if (bus->acknowledge) {
		bus->acknowledge((int) level);
	}
	return M68020_AUTOVECTOR + level;
}

#define m68020 cpu
#define M68020_IDLE(clocks) ((void) (clock_ += (clocks)))
#define M68020_READ(size, address) busRead((size), (address))
#define M68020_WRITE(size, address, data) busWrite((size), (address), (data))
#define M68020_FETCH(address) programRead(address)
#define M68020_LEVEL() ((unsigned) self->irq)
#define M68020_ACKNOWLEDGE(level) acknowledge(level)
#define M68020_STOPPED() ((void) (clock_ = clock_ > until_ ? clock_ : until_))
#include "m68020.inc"

void arc68020Map(struct Arc68020Bus* b, uint32_t start, uint32_t end, const void* read, void* write) {
	for (uint32_t page = start >> ARC_68K_PAGE; page <= end >> ARC_68K_PAGE; page++) {
		size_t const at = (size_t) (page - (start >> ARC_68K_PAGE)) << ARC_68K_PAGE;
		b->read[page] = read ? (const uint8_t*) read + at : NULL;
		b->write[page] = write ? (uint8_t*) write + at : NULL;
	}
}

static void enter(struct Arc68020* p, struct Arc68020Bus* b) {
	self = p, bus = b;
	cpu = p->cpu, clock_ = p->clock;
}

static void leave(void) {
	self->cpu = cpu, self->clock = clock_;
	self = NULL;
}

void arc68020Power(struct Arc68020* p, struct Arc68020Bus* b) {
	memset(p, 0, sizeof(*p));
	enter(p, b);
	m68020Power();
	leave();
	arc68020Reset(p, b);
}

void arc68020Reset(struct Arc68020* p, struct Arc68020Bus* b) {
	enter(p, b);
	m68020Reset();
	leave();
}

void arc68020Run(struct Arc68020* p, struct Arc68020Bus* b, int64_t until) {
	if (p->clock >= until) {
		return;
	}
	if (p->held) {
		p->clock = until;
		return;
	}
	enter(p, b);
	until_ = until;
	while (clock_ < until_) {
		m68020Instruction();
	}
	leave();
}

int64_t arc68020Now(void) {
	return clock_;
}

void arc68020Stop(void) {
	until_ = clock_;
}

void arc68020Wait(unsigned cycles) {
	clock_ += cycles;
}

void arc68020Frame(struct Arc68020* p, int64_t cycles) {
	p->clock -= cycles;
}

void arc68020Loaded(struct Arc68020* p) {
	cpu = p->cpu;
	m68020Loaded();
	p->cpu = cpu;
	p->irq &= 7;
	p->held &= 1;
	p->clock = p->clock < 0 || p->clock > 100000 ? 0 : p->clock;
}
