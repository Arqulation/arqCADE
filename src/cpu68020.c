/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// Every board's 68EC020, on one compiled copy of Arqulators' (cpu/m68020). The one that runs is kept in `cpu`.

#include "board.h"
#include "m20jit.h"

#include <string.h>

static struct M68020 cpu;
static struct Arc68020* self;
static struct Arc68020Bus* bus;
static int64_t clock_, until_;

enum { OFFSET = (1 << ARC_68K_PAGE) - 1, BUS_CYCLE = 3 };

// A program that waits goes round a short loop. Nothing else runs while a processor does, so that once a round has left everything as it was, without
// asking the board for anything but what it says is still (Arc68020Bus's still), all further ones up to the end of the run do too: they are skipped. A
// write of what is there already changes nothing. Many programs count the rounds, which has to be all that a round changes: see counts.
static struct {
	struct M68020 cpu;  // at the loop's start, a round ago,
	int64_t clock;      // and when that was
	uint32_t at;        // where the loop starts
	uint32_t changes;   // the writes since then that changed something,
	uint32_t where;     // the last one's address
	int size;           // and size
	bool whole;         // cpu and clock are of this loop
	bool asked;         // the board was, since then
} turn;
enum { NOWHERE = 1, NEAR = 64 };
static struct {
	const uint8_t* page;  // the page that the count is in, while a round is looked at: its reads come to otherRead. NULL: none is
	uint32_t number;      // which that is
	uint32_t at;          // the count's address
	int size;
	bool touched;         // it was read
} watch;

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
static struct {
	bool given;
	uint32_t value;
} again;                                     // what compiled code has read already

static uint32_t otherRead(int size, uint32_t address) {
	if (__builtin_expect(again.given, 0)) {
		again.given = false;
		return again.value;
	}
	if (__builtin_expect(watch.page && address >> ARC_68K_PAGE == watch.number, 0)) {
		uint32_t v = 0;
		for (unsigned i = 0; i < (unsigned) size; i++) {
			v = v << 8 | (wordAt(watch.page, address + i) >> ((address + i) & 1 ? 0 : 8) & 0xFF);
		}
		watch.touched |= address < watch.at + (unsigned) watch.size && watch.at < address + (unsigned) size;
		return v;
	}
	unsigned const at = address & 3, bits = (unsigned) size * 8;
	uint32_t const mask = size == 4 ? 0xFFFFFFFF : (1u << bits) - 1, all = address & 0xFFFFFC;
	if (at + (unsigned) size <= 4) {
		unsigned const shift = 32 - bits - at * 8;
		turn.asked |= !bus->still || !bus->still(all, false);
		return bus->readOther(all, mask << shift) >> shift & mask;
	}
	turn.asked = true;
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
		turn.asked |= !bus->still || !bus->still(all, true);
		bus->writeOther(all, data << shift, mask << shift);
		return;
	}
	turn.asked = true;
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

static inline void programWritten(const uint8_t* page, uint32_t address, int size) {
	const uint8_t* const at = page + (address & OFFSET);
	if (__builtin_expect(m20CodeAt(at), 0)) {
		m20JitWritten(at, (unsigned) size);
	}
}

static __attribute__((noinline)) void crossingWrite(int size, uint32_t address, uint32_t data) {
	turn.changes += 2;                       // (more than a loop that is skipped may have)
	for (int i = 0; i < size; i++) {
		uint32_t const at = (address + (uint32_t) i) & 0xFFFFFF, byte = data >> (8 * (size - 1 - i)) & 0xFF;
		uint8_t* const page = bus->write[at >> ARC_68K_PAGE];
		if (page) {
			byteTo(page, at, byte);
			programWritten(page, at & ~1u, 2);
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

static inline void changed(uint32_t address, int size, bool really) {
	turn.changes += really;
	turn.where = really ? address : turn.where, turn.size = really ? size : turn.size;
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
		uint32_t const old = wordAt(page, address);
		byteTo(page, address, data);
		turn.changes += 2 * (wordAt(page, address) != old);
		programWritten(page, address & ~1u, 2);
	} else if (__builtin_expect(address & 1, 0)) {
		crossingWrite(size, address, data);
	} else if (size == 2) {
		changed(address, 2, wordAt(page, address) != (data & 0xFFFF));
		wordTo(page, address, data);
		programWritten(page, address, 2);
	} else {
		changed(address, 4, longAt(page, address) != data);
		wordTo(page, address, data >> 16);
		wordTo(page, address + 2, data);
		programWritten(page, address, 4);
	}
}

static inline uint32_t programRead(uint32_t address) {
	address &= 0xFFFFFC;
	const uint8_t* const page = bus->read[address >> ARC_68K_PAGE];
	if (__builtin_expect(page != NULL, 1)) {
		return longAt(page, address);
	}
	if (watch.page && address >> ARC_68K_PAGE == watch.number) {
		return longAt(watch.page, address);  // (a program that is in the count's page)
	}
	turn.asked = true;
	return bus->readOther(address, 0xFFFFFFFF);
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

static inline uint32_t wordHere(uint32_t address) {
	const uint8_t* const page = bus->read[address >> ARC_68K_PAGE & (ARC_68K_PAGES - 1)];
	return page ? wordAt(page, address) : 0;
}

static inline uint32_t valueAt(uint32_t address, int size) {
	const uint8_t* const page = bus->write[address >> ARC_68K_PAGE];
	return size == 2 ? wordAt(page, address) : longAt(page, address);
}

static void valueTo(uint32_t address, int size, uint32_t v) {
	uint8_t* const page = bus->write[address >> ARC_68K_PAGE];
	if (size == 4) {
		wordTo(page, address, v >> 16);
	}
	wordTo(page, address + (unsigned) size - 2, v);
}

// Whether an instruction leaves N, Z, V and C alone and doesn't look at them either; or sets all of them, without a look
static bool isBlind(uint32_t op) {
	return (op & 0xFE00) == 0x6000 || (op & 0xFF80) == 0x4E80 || op == 0x4E75 || op == 0x4E71 || ((op & 0xF1C0) == 0x41C0 && op & 0x38) ||  // bra and bsr, jsr and jmp, rts, nop, lea,
		((op & 0xFB80) == 0x4880 && op & 0x38) || ((op & 0xC1C0) == 0x0040 && op & 0x3000 && (op & 0x3000) != 0x1000);                      // movem (not ext), movea
}
static bool isSetter(uint32_t op) {
	unsigned const size = op >> 6 & 3;
	return ((op & 0xFF00) == 0x4A00 && size < 3) || ((op & 0xFF00) == 0x4200 && size < 3) || ((op & 0xFF00) == 0x0C00 && size < 3) || (op & 0xF100) == 0x7000 ||  // tst, clr, cmpi, moveq,
		(!(op & 0xC000) && op & 0x3000 && (op & 0x01C0) != 0x0040);                                                                                      // move
}

// A loop whose only change is a count in memory: it goes round once more, an instruction at a time, to see that the count is only added to, once, and
// compared at most with numbers that it hasn't reached. So the rounds after it are the same but for the count and what adding and comparing leave in the
// flags, which nothing looks at but the branch behind a comparison. As many of them are skipped as leave all its comparisons as they are.
// False: it isn't such a loop.
static bool counts(void) {
	enum { CLEAN, ADDED, COMPARED, MOST = 64 };
	uint32_t const at = turn.where, page = at >> ARC_68K_PAGE, start = cpu.pc;
	int const size = turn.size;
	if (at & 1 || (at & OFFSET) + (unsigned) size > OFFSET + 1 || bus->read[page] != bus->write[page]) {
		return clock_ >= until_;
	}
	struct M68020 const before = cpu;
	int64_t const from = clock_;
	uint32_t const all = size == 2 ? UINT16_MAX : UINT32_MAX, first = valueAt(at, size);
	uint32_t step = 0, limit = 0, compared = 0, most = UINT32_MAX;  // (most: the rounds that no comparison notices)
	int flags = CLEAN;
	bool good = true, branch = false;
	turn.asked = false, turn.changes = 0;
	watch.page = bus->read[page], watch.number = page, watch.at = at, watch.size = size;
	bus->read[page] = NULL;
	for (unsigned n = 0; good && (n == 0 || cpu.pc != start); n++) {
		if (n == MOST || clock_ >= until_) {
			good = false;
			break;
		}
		uint32_t const pc = cpu.pc & 0xFFFFFF, op = pc >> ARC_68K_PAGE == page ? wordAt(watch.page, pc) : wordHere(pc), changes = turn.changes;
		uint32_t const value = valueAt(at, size);
		watch.touched = false;
		m68020Instruction();
		bool const isBranch = (op & 0xF000) == 0x6000 && (op & 0x0F00) >= 0x0200 && (op & 0x0F00) <= 0x0700;  // hi, ls, cc, cs, ne, eq
		if (watch.touched || turn.changes != changes) {
			unsigned const kind = op & 0xFFC0, memory = op >> 3 & 7;
			if ((op & 0xF1C0) == (size == 2 ? 0x5040 : 0x5080) && memory > 1 && memory != 3 && memory != 4 && !step && watch.touched && turn.changes == changes + 1 && turn.where == at && turn.size == size) {
				step = (((op >> 9) - 1) & 7) + 1, flags = ADDED;
				good = valueAt(at, size) == value + step;
			} else if (kind == (size == 2 ? 0x0C40 : 0x0C80) && memory > 1 && memory != 3 && memory != 4 && turn.changes == changes) {
				uint32_t const next = (pc + 2) & 0xFFFFFF;
				const uint8_t* const code = next >> ARC_68K_PAGE == page ? watch.page : bus->read[next >> ARC_68K_PAGE];
				good = code && (next & OFFSET) + (unsigned) size <= OFFSET + 1;
				limit = !good ? 0 : size == 2 ? wordAt(code, next) : longAt(code, next);
				compared = value, flags = COMPARED;
				good = good && value < limit;
				uint32_t const left = good ? limit - 1 - value : 0;
				most = left < most ? left : most;  // (over the step: below)
			} else {
				good = false;
			}
			branch = flags == COMPARED;
			continue;
		}
		if (flags != CLEAN) {
			if (isSetter(op)) {
				flags = CLEAN;
			} else if (!isBlind(op) && !(isBranch && branch && flags == COMPARED)) {
				good = false;
			}
		}
	}
	bus->read[page] = watch.page, watch.page = NULL;
	if (!good || !step || turn.asked || turn.changes != 1 || clock_ >= until_) {
		return clock_ >= until_;
	}
	struct M68020 now = cpu;
	if (flags != CLEAN) {
		now.n = before.n, now.z = before.z, now.v = before.v, now.c = before.c;
	}
	if (memcmp(&now, &before, sizeof(now))) {
		return clock_ >= until_;
	}
	int64_t rounds = (until_ - 1 - clock_) / (clock_ - from);
	uint32_t const left = all - (first + step);  // (what it carries over would show)
	rounds = rounds < left / step ? rounds : left / step;
	rounds = rounds < most / step ? rounds : most / step;
	uint32_t const more = (uint32_t) rounds * step, last = first + step + more;
	valueTo(at, size, last);
	clock_ += rounds * (clock_ - from);
	if (flags == ADDED) {
		(void) m20_add(size, step, last - step);
	} else if (flags == COMPARED) {
		(void) m20_compare(size, limit, compared + more);
	}
	return true;
}

// The loops that count in a register: dbf Dn to itself, and addq.w #1,Dn; cmpi.w #N,Dn; bls. Their rounds after the first are as long as each other
static bool registerCounts(void) {
	uint32_t const at = cpu.pc, op = wordHere(at), next = wordHere(at + 2);
	bool const down = (op & 0xFFF8) == 0x51C8 && next == 0xFFFE;
	bool const up = (op & 0xFFF8) == 0x5240 && next == (0x0C40 | (op & 7)) && wordHere(at + 6) == 0x63F8;
	if (!down && !up) {
		return false;
	}
	uint32_t* const d = &cpu.r[op & 7];
	uint32_t const limit = wordHere(at + 4), value = *d & 0xFFFF;
	if (turn.at == at && turn.whole && !turn.asked && !turn.changes) {
		struct M68020 was = turn.cpu;
		was.r[op & 7] = down ? (was.r[op & 7] & 0xFFFF0000) | ((was.r[op & 7] - 1) & 0xFFFF) : was.r[op & 7] + 1;
		if (up) {
			was.n = cpu.n, was.z = cpu.z, was.v = cpu.v;
		}
		uint32_t const left = down ? value : value < limit ? limit - value : 0;
		if (left && !memcmp(&was, &cpu, sizeof(cpu))) {
			int64_t const length = clock_ - turn.clock, fit = (until_ - 1 - clock_) / length, rounds = fit < left ? fit : left;
			*d = (*d & 0xFFFF0000) | ((down ? value - (uint32_t) rounds : value + (uint32_t) rounds) & 0xFFFF);
			clock_ += rounds * length;
			m20JitWaited(at);
			if (up) {
				(void) m20_compare(2, limit, *d & 0xFFFF);
			}
		}
	}
	turn.at = at, turn.cpu = cpu, turn.clock = clock_, turn.whole = true, turn.asked = false, turn.changes = 0;
	return true;
}

// Most short loops don't wait. One that has failed to be the same again a few times isn't looked at for some rounds.
static struct {
	uint32_t at;
	unsigned misses, rest;
} tired;
static void missed(void) {
	enum { TRIES = 4, REST = 32 };
	if (tired.at != cpu.pc) {
		tired.at = cpu.pc, tired.misses = tired.rest = 0;
	}
	if (++tired.misses == TRIES) {
		tired.misses = 0, tired.rest = REST;
	}
}

// The loop that each processor last waited in. In its next run one round is enough to know that it still does: where that starts is known.
static struct Known {
	const struct Arc68020* who;
	uint32_t at;
	unsigned changes;   // the counts it has,
	uint32_t where;     // where that is,
	int size;           // and its size
} known[8];
static inline struct Known* knownOf(const struct Arc68020* p) {
	return &known[((uintptr_t) p >> 5 ^ (uintptr_t) p >> 9) & 7];
}

static void waited(uint32_t at, unsigned changes, uint32_t where, int size) {
	m20JitWaited(at);
	*knownOf(self) = (struct Known) { self, at, changes, where, size };
	tired.at = NOWHERE;
}

// Called at a loop's start, behind a branch back
static void turnEnds(void) {
	if (tired.at == cpu.pc && tired.rest) {
		tired.rest--, turn.at = NOWHERE;
		return;
	}
	if (registerCounts()) {
		return;
	}
	if (turn.at != cpu.pc || turn.asked || turn.changes > 1) {
		if (turn.at == cpu.pc) {
			missed();
		}
		turn.at = cpu.pc, turn.whole = false;
	} else if (!turn.whole) {
		struct Known* const k = knownOf(self);
		if (k->who == self && k->at == cpu.pc && k->changes) {
			turn.changes = k->changes, turn.where = k->where, turn.size = k->size;
			if (!counts()) {
				k->at = NOWHERE;             // (from the start, then)
			}
			turn.at = NOWHERE;
		} else {
			turn.cpu = cpu, turn.clock = clock_, turn.whole = true;
		}
	} else if (turn.changes) {
		struct M68020 now = cpu;
		now.n = turn.cpu.n, now.z = turn.cpu.z, now.v = turn.cpu.v, now.c = turn.cpu.c;
		if (!memcmp(&turn.cpu, &now, sizeof(now))) {
			uint32_t const at = cpu.pc, where = turn.where;
			int const size = turn.size;
			if (counts()) {
				waited(at, 1, where, size);
			} else {
				missed();
			}
			turn.at = NOWHERE, turn.whole = false;
		} else {
			missed();
			turn.cpu = cpu, turn.clock = clock_;
		}
	} else if (!memcmp(&turn.cpu, &cpu, sizeof(cpu))) {
		int64_t const length = clock_ - turn.clock;
		clock_ += (until_ - 1 - clock_) / length * length;
		turn.whole = false;
		waited(cpu.pc, 0, 0, 0);
	} else {
		missed();
		turn.cpu = cpu, turn.clock = clock_;
	}
	turn.asked = false, turn.changes = 0;
}

static void byteAt(void* at, uint32_t address, uint8_t* data, bool write) {
	struct Arc68020Bus* const b = at;
	uint32_t const page = address >> ARC_68K_PAGE, inside = (address & ((1 << ARC_68K_PAGE) - 1)) ^ 1, shift = 24 - (address & 3) * 8;
	if (write && b->write[page]) {
		b->write[page][inside] = *data;
	} else if (write && b->writeOther) {
		b->writeOther(address & ~3u, (uint32_t) *data << shift, 0xFFu << shift);
	} else if (!write) {
		*data = b->read[page] ? b->read[page][inside] : b->readOther ? (uint8_t) (b->readOther(address & ~3u, 0xFFu << shift) >> shift) : 0xFF;
	}
}

void arc68020Map(struct Arc68020Bus* b, uint32_t start, uint32_t end, const void* read, void* write) {
	arcPagesOf(b->write, ARC_68K_PAGE, ARC_68K_PAGES, b, byteAt);
	bool another = false;
	for (uint32_t page = start >> ARC_68K_PAGE; page <= end >> ARC_68K_PAGE; page++) {
		size_t const at = (size_t) (page - (start >> ARC_68K_PAGE)) << ARC_68K_PAGE;
		const uint8_t* const from = read ? (const uint8_t*) read + at : NULL;
		uint8_t* const to = write ? (uint8_t*) write + at : NULL;
		another |= b->read[page] != from || b->write[page] != to;
		b->read[page] = from, b->write[page] = to;
	}
	if (another) {                           // (some boards map all of it again when another processor's bank changes)
		m20JitLoaded();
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
	m20JitForget();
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

static bool isDue(void) {
	return self->irq > cpu.i || self->irq != cpu.level || cpu.slow;
}

static int32_t step(int32_t room, bool* leaves) {
	clock_ = until_ - room;
	m68020Instruction();
	*leaves = isDue();
	int64_t const left = until_ - clock_;
	return (int32_t) (left < INT32_MIN / 2 ? INT32_MIN / 2 : left);
}

static uint32_t load(uint32_t address, unsigned size, int32_t* room, bool* leaves) {
	int64_t const at = clock_ = until_ - *room, end = until_;
	uint32_t const value = otherRead((int) size, address & 0xFFFFFF);
	*leaves = isDue() || clock_ != at || until_ != end;
	*room = (int32_t) (until_ - clock_);
	return value;
}

static void loadAgain(uint32_t value) {
	again.given = true, again.value = value;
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
	turn.at = knownOf(p)->who == p ? knownOf(p)->at : NOWHERE, turn.whole = turn.asked = false, turn.changes = 0;
	struct M20Host const host = { .cpu = &cpu, .read = b->read, .write = b->write, .reach = 24, .id = p, .step = step, .load = load, .again = loadAgain };
	bool const compiles = m20JitTurn(&host);
	cpu.held = 1;
	bool jumped = true;                      // (the program is looked for among what is compiled then)
	while (clock_ < until_) {
		if (compiles && jumped && !isDue() && until_ - clock_ < INT32_MAX) {
			int32_t room = (int32_t) (until_ - clock_);
			int64_t const from = clock_;
			bool const goes = m20JitRun(&host, &room);
			if (until_ - room != from) {     // (it may have come some way before it left the rest to the processor itself)
				clock_ = until_ - room;
				turn.at = NOWHERE, turn.whole = turn.asked = false, turn.changes = 0;
			}
			if (goes) {
				continue;
			}
		}
		m68020Instruction();
		jumped = cpu.held == 1;
		if (__builtin_expect(m20Fresh, 0)) {
			cpu.held = 1;
		}
		if (__builtin_expect(cpu.start - cpu.pc < NEAR, 0) && clock_ < until_) {
			turnEnds();
		}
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
	m20JitLoaded();
	cpu = p->cpu;
	m68020Loaded();
	p->cpu = cpu;
	p->irq &= 7;
	p->held &= 1;
	p->clock = p->clock < 0 || p->clock > 100000 ? 0 : p->clock;
}
