/* Copyright (c) Pierpaolo Prazzoli
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's devices/cpu/e132xs/e132xs.cpp, e132xs.h, e132xsop.hxx and e1defs.h (BSD-3-Clause), and Hyperstone's E1-32/E1-16 user's manual of 1996. */

#include "e132.h"
#include "board.h"
#include "e132jit.h"

#include <string.h>

enum { PC, SR, SP = 18, UB, BCR, TPR, TCR, TR, WCR, ISR, FCR, MCR };  // the global registers with a meaning of their own
#define C 0x00000001u
#define Z 0x00000002u
#define N 0x00000004u
#define V 0x00000008u
#define M 0x00000010u       // cache mode: nothing here
#define H 0x00000020u       // the next MOV or MOVI means the upper sixteen global registers
#define I 0x00000080u
#define L 0x00008000u       // no interrupts
#define T 0x00010000u       // a trap after each instruction
#define P 0x00020000u
#define S 0x00040000u       // supervisor
#define LENGTH_SHIFT 19     // of the last instruction, in halfwords
#define TAIL 0x001A0000u    // the length and P, which nearly every instruction sets
#define WRITE_ONLY (1u << BCR | 1u << TPR | 1u << FCR | 1u << MCR)
enum { TRAP_IO2 = 48, TRAP_IO1, TRAP_INT4, TRAP_INT3, TRAP_INT2, TRAP_INT1, TRAP_IO3, TRAP_TIMER, TRAP_TRACE = 57, TRAP_ERROR = 60, TRAP_RESET = 62 };
#define NEVER INT64_MAX

// Cycles, where MAME's differ from the manual's: a call; what a taken trap takes more; a delayed branch taken; a frame; a return; and the products of small and large numbers
enum { CALL, TRAP, DELAYED, FRAME, RETURN, SMALL, LARGE, SMALL_LONG, COSTS };
static const uint8_t costs[2][COSTS] = { { 2, 1, 1, 3, 4, 4, 5, 5 }, { 1, 2, 2, 1, 2, 3, 5, 4 } };

static struct E132* self;
static struct E132Bus* bus;
static const uint8_t* cost;
static int64_t stop, until_;    // when the loop has to look around it; when the run ends
static bool ends, steady;
static uint32_t inner, ports;   // the size of the memory inside less 1; the ports' numbers

// A loop that waits: the same short way back is taken again and again, and nothing was written or asked outside of the memories
static struct {
	uint32_t at;
	int count;
	bool quiet;
	int64_t clock;
	uint32_t global[32], local[64];
} loop;

static uint8_t noCode[E132_MAP];
uint8_t* e132Code = noCode;
bool e132JitOn = true;

// The program in the memory may have changed there
static inline void changed(const uint16_t* at, unsigned size) {
	if (__builtin_expect(e132Code[e132CodeAt(at)], 0)) {
		e132JitWritten(at, size);
	}
}

// --- The timer ---

static int64_t tickOf(const struct E132* p) {
	return (int64_t) p->tick << p->scale;
}

static uint32_t timerNow(const struct E132* p) {
	return p->timerWas + (uint32_t) ((p->clock - p->timerFrom) / tickOf(p));
}

static void timerSet(struct E132* p) {
	int64_t const tick = tickOf(p), since = p->clock - p->timerFrom;
	uint32_t const ahead = p->global[TCR] - timerNow(p);
	stop = INT64_MIN;
	p->rescales = p->global[TPR] >> 31;
	if (arcMameLike) {                  // it counts whole steps from now on, and what has passed of a clock; and only while the interrupt is allowed
		int64_t const part = since & ((1 << p->scale) - 1), more = part ? part : 1 << p->scale;
		if (p->rescales) {
			p->timerDue = p->clock + tick - (since >> p->scale) % p->tick * (1 << p->scale) + more + 1;
		} else if (p->global[FCR] & 0x00800000) {
			p->timerDue = NEVER;
		} else if (ahead <= 0x80000000u) {
			p->timerDue = p->clock + ahead * tick + more;
		} else if (!p->timerAsks) {
			p->timerDue = p->clock;
		}
	} else if (p->rescales) {
		p->timerDue = p->timerFrom + (since / tick + 1) * tick;
	} else {
		p->timerAsks = !ahead || ahead > 0x80000000u;
		p->timerDue = p->timerAsks ? NEVER : p->timerFrom + (since / tick + ahead) * tick;
	}
}

static void timerScale(struct E132* p) {
	static const uint8_t scales[] = { [E132_16T] = 0, [E132_32T] = 0, [E132_16X] = 3, [E132_32X] = 3, [E132_16XS] = 7, [E132_32XS] = 7 };
	p->timerWas = timerNow(p), p->timerFrom = p->clock;
	p->global[TPR] &= 0x7FFFFFFF;
	p->scale = p->global[TPR] >> 26 & scales[bus->kind];
	p->tick = (uint16_t) ((p->global[TPR] >> 16 & 0xFF) + 2);
}

static void timerReached(struct E132* p) {
	if (p->rescales) {
		timerScale(p);
		p->timerDue = NEVER;
		if (!arcMameLike || p->global[TCR] - timerNow(p) - 1 < 0x80000000u) {
			timerSet(p);
			return;
		}
	}
	p->timerDue = NEVER, p->timerAsks = 1;
}

// --- The registers behind the H flag ---

static uint32_t highRead(struct E132* p, unsigned n) {
	if (n == TR) {
		loop.quiet = false;
		if (arcMameLike && until_ - p->clock > p->tick / 2) {
			p->clock += p->tick / 2;    // (MAME lets time pass, as programs wait for the timer in a loop)
		}
		return timerNow(p);
	}
	return n < 32 && WRITE_ONLY >> n & 1 ? 0 : p->global[n];
}

static void highWrite(struct E132* p, unsigned n, uint32_t data) {
	static const uint32_t entries[8] = { 0x00000000, 0x40000000, 0x80000000, 0xC0000000, 0, 0, 0, 0xFFFFFF00 };
	uint32_t const old = p->global[n];
	loop.quiet = false;
	if (n == ISR) {
		return;
	}
	if (n == FCR && arcMameLike && (old ^ data) & 0x00800000) {
		timerSet(p);                    // (by what stood there before: a program has to write the TCR after it)
	}
	p->global[n] = n == SP || n == UB ? data & ~3u : data;
	if (n == TPR) {
		if (!(data >> 31)) {
			timerScale(p);
		}
		timerSet(p);
	} else if (n == TR) {
		p->timerWas = data, p->timerFrom = p->clock;
		timerSet(p);
	} else if (n == TCR && (old != data || !arcMameLike)) {
		timerSet(p);
	} else if (n == FCR) {
		stop = INT64_MIN;
	} else if (n == MCR) {
		p->trapEntry = entries[data >> 12 & 7];
		if (bus->kind < E132_16XS) {
			p->down |= p->downArmed && !(data >> 22 & 1), p->downArmed = data >> 22 & 1;
			stop = INT64_MIN;
		}
	}
}

// --- Traps, exceptions and interrupts ---

static uint32_t entryOf(const struct E132* p, unsigned trap) {
	return p->trapEntry | (p->trapEntry == 0xFFFFFF00 ? trap : 63 - trap) * 4;
}

// A new frame behind the one that there is, with the old PC and SR in its registers from `first` on
static void enter(struct E132* p, uint32_t pc, uint32_t to, unsigned first, unsigned frame, uint32_t set) {
	uint32_t const sr = p->global[SR], length = sr >> 21 & 15 ? sr >> 21 & 15 : 16, at = (sr >> 25) + length;
	p->local[(at + first) & 63] = (pc & ~1u) | (sr & S ? 1 : 0);
	p->local[(at + first + 1) & 63] = sr;
	p->global[SR] = (sr & ~(M | T | 0xFFE00000u)) | at << 25 | frame << 21 | L | set;
	p->global[PC] = to;
}

static void lengthSet(struct E132* p, unsigned length) {
	p->global[SR] = (p->global[SR] & ~(3u << LENGTH_SHIFT)) | length << LENGTH_SHIFT;
}

static void interrupt(struct E132* p, unsigned trap) {
	enter(p, p->global[PC], entryOf(p, trap), 0, 2, S | I);
	p->clock += 2 << p->scale;
}

// Taken where an instruction ends in an error: it is the one that the saved PC and length point behind
static void exception(struct E132* p, unsigned trap, unsigned length, bool wasSlot, bool returned) {
	uint32_t pc = p->global[PC];
	if (wasSlot) {
		pc = p->delayed - length;
	} else {
		lengthSet(p, length);
	}
	p->global[SR] |= returned ? 0 : P;
	enter(p, pc, entryOf(p, trap), 0, 2, S);
	p->clock += 2 << p->scale;
}

// The floating point instructions, which a program does for them
static void software(struct E132* p, unsigned op) {
	uint32_t const sr = p->global[SR], base = sr >> 25, at = base + (sr >> 21 & 15 ? sr >> 21 & 15 : 16), n = op >> 8 & 15;
	uint32_t const source = p->local[(base + (op & 15)) & 63], low = p->local[(base + (op & 15) + 1) & 63];
	lengthSet(p, 1);
	p->local[at & 63] = (p->global[SP] & ~0xFFu) + 0x100 + ((base + (op >> 4 & 15)) & 63) * 4;
	p->local[(at + 1) & 63] = source, p->local[(at + 2) & 63] = low;
	enter(p, p->global[PC], p->trapEntry == 0xFFFFFF00 ? 0xFFFFFE00 | n << 4 : p->trapEntry | (0x10C + ((15 - n) << 4)), 3, 6, 0);
	p->clock += 6 << p->scale;
}

static bool lineWakes(const struct E132* p) {
	uint32_t const lines = p->global[ISR], f = p->global[FCR];
	return (lines & 15 & ~(f >> 28)) || (lines & 0x40 && (f & 0x500) == 0x400) || (lines & 0x10 && (f & 5) == 4) || (lines & 0x20 && (f & 0x50) == 0x40);
}

static bool timerWakes(const struct E132* p) {
	return p->timerAsks && !(p->global[FCR] & 0x00800000);
}

static void interruptTake(struct E132* p) {
	uint32_t const lines = p->global[ISR], f = p->global[FCR];
	int const timer = timerWakes(p) ? (int) (f >> 20 & 3) : -1;  // before which of the four lines it comes: 3 for INT1
	int line = -1;
	if (lines & 0x40 && (f & 0x500) == 0x400) {
		line = E132_IO3;
	}
	for (int n = 0; line < 0 && n < 4; n++) {
		if (timer == 3 - n) {
			p->timerAsks = !arcMameLike;
			interrupt(p, TRAP_TIMER);
			return;
		}
		line = lines & ~(f >> 28) & 15 & 1 << n ? n : -1;
	}
	if (line < 0) {
		line = lines & 0x10 && (f & 5) == 4 ? E132_IO1 : lines & 0x20 && (f & 0x50) == 0x40 ? E132_IO2 : -1;
	}
	if (line >= 0) {
		static const uint8_t traps[E132_LINES] = { TRAP_INT1, TRAP_INT2, TRAP_INT3, TRAP_INT4, TRAP_IO1, TRAP_IO2, TRAP_IO3 };
		if (bus->acknowledge) {
			bus->acknowledge((unsigned) line);
		}
		interrupt(p, traps[line]);
	}
}

// Before an instruction, when the time has come or something has changed. False when the run ends
static bool lookAround(struct E132* p) {
	for (;;) {
		if (ends || p->clock >= until_) {
			return false;
		}
		while (p->clock >= p->timerDue) {
			timerReached(p);
		}
		if (p->down && (lineWakes(p) || timerWakes(p))) {
			p->down = 0;
		}
		if (!p->down) {
			break;
		}
		p->clock = p->timerDue < until_ ? p->timerDue : until_;
	}
	uint32_t const sr = p->global[SR];
	loop.quiet = false;
	if (sr & T && sr & P && !p->slot) {
		exception(p, TRAP_TRACE, sr >> LENGTH_SHIFT & 3, false, false);
	}
	bool const asks = lineWakes(p) || timerWakes(p);
	if (asks && !p->blocked && !(p->global[SR] & L)) {
		interruptTake(p);
	}
	stop = (asks && p->blocked) || p->global[SR] & T ? INT64_MIN : p->timerDue < until_ ? p->timerDue : until_;
	return true;
}

// The same place in a short loop was reached for some time. Where all registers are as they were one round before, all further rounds are the same
// until something from outside happens: as many as there is time for are left out
static int64_t waiting(const struct E132* p, int64_t clock, uint32_t pc, uint32_t sr) {
	enum { FIRST = 16, TIRED = -240 };
	if (loop.count == FIRST) {
		memcpy(loop.global, p->global, sizeof(loop.global));
		memcpy(loop.local, p->local, sizeof(loop.local));
		loop.global[PC] = pc, loop.global[SR] = sr, loop.clock = clock;
	} else if (loop.count > FIRST) {
		bool const same = loop.global[SR] == sr && !memcmp(loop.global + 2, p->global + 2, sizeof(loop.global) - 8) && !memcmp(loop.local, p->local, sizeof(loop.local));
		int64_t const round = clock - loop.clock;
		loop.count = same ? 0 : TIRED;
		if (same && round > 0 && stop > clock) {
			clock += (stop - 1 - clock) / round * round;  // (this instruction is still reached before)
		}
	}
	return clock;
}

// --- Memory and ports ---

static uint32_t two(const uint16_t* w) {
	return (uint32_t) w[0] << 16 | w[1];
}

static __attribute__((noinline)) uint32_t outside16(struct E132* p, uint32_t pc, uint32_t at, uint16_t mask) {
	if (at >> 29 == 6) {
		return p->inner[(at & inner) / 2];
	}
	bool const quiet = loop.quiet;
	p->global[PC] = pc;
	loop.quiet = steady = false;
	uint32_t const data = bus->readOther ? bus->readOther(at & ~1u, mask) : 0;
	loop.quiet = quiet && steady;
	return data;
}

static __attribute__((noinline)) uint32_t outside32(struct E132* p, uint32_t pc, uint32_t at) {
	uint32_t const high = outside16(p, pc, at, 0xFFFF);
	return high << 16 | outside16(p, pc, at + 2, 0xFFFF);
}

static __attribute__((noinline)) void outsideWrite(struct E132* p, uint32_t pc, uint32_t at, uint16_t data, uint16_t mask) {
	if (at >> 29 == 6) {
		uint16_t* const to = &p->inner[(at & inner) / 2];
		*to = (uint16_t) ((*to & ~mask) | (data & mask));
		changed(to, 2);
		return;
	}
	p->global[PC] = pc;
	if (bus->writeOther) {
		bus->writeOther(at & ~1u, data, mask);
	}
}

static uint32_t portRead(struct E132* p, uint32_t pc, uint32_t at) {
	bool const quiet = loop.quiet;
	p->global[PC] = pc;
	loop.quiet = steady = false;
	uint32_t const data = (at >> 27 & 1 && bus->kind >= E132_16X) || !bus->in ? 0 : bus->in(at >> 13 & ports);
	loop.quiet = quiet && steady;
	return data;
}

static void portWrite(struct E132* p, uint32_t pc, uint32_t at, uint32_t data) {
	p->global[PC] = pc;
	loop.quiet = false;
	if (at >> 27 & 1 && bus->kind >= E132_16X) {
		if ((at >> 13 & 0x1E00) == 0x1C00) {
			p->down = 1, stop = INT64_MIN;
		}
	} else if (bus->out) {
		bus->out(at >> 13 & ports, data);
	}
}

// --- The program ---

static int32_t upper(uint32_t x) {
	return (int16_t) (x >> 16);
}

static int32_t lower(uint32_t x) {
	return (int16_t) x;
}

// The instructions for a program that is to work with sums and products: the result is in G14 and G15
static void extended(struct E132* p, unsigned kind, uint32_t s, uint32_t d) {
	uint32_t *const high = &p->global[14], *const low = &p->global[15];
	uint64_t const pair = (uint64_t) *high << 32 | *low, product = (uint64_t) ((int64_t) (int32_t) s * (int32_t) d);
	uint64_t wide = pair;
	uint32_t const a = *high, b = *low;
	switch (kind) {
	case 0x100: case 0x102: *low = s * d; return;                                               // EMUL
	case 0x104: wide = (uint64_t) s * d; break;                                                 // EMULU
	case 0x106: wide = product; break;                                                          // EMULS
	case 0x10A: *low += s * d; return;                                                          // EMAC
	case 0x10E: wide += product; break;                                                         // EMACD
	case 0x11A: *low -= s * d; return;                                                          // EMSUB
	case 0x11E: wide -= product; break;                                                         // EMSUBD
	case 0x02A: *low += (uint32_t) (upper(d) * upper(s)) + (uint32_t) (lower(d) * lower(s)); return;                       // EHMAC
	case 0x02E: wide += (uint64_t) ((int64_t) (upper(d) * upper(s)) + lower(d) * lower(s)); break;                         // EHMACD
	case 0x046: *high = *low = 0;                                                               // EHCMULD
		// fall through
	case 0x04E:                                                                                 // EHCMACD
		*high += (uint32_t) (upper(d) * upper(s)) - (uint32_t) (lower(d) * lower(s));
		*low += (uint32_t) (upper(d) * lower(s)) + (uint32_t) (lower(d) * upper(s));
		return;
	case 0x086:                                                                                 // EHCSUMD
		*high = ((s >> 16) + a) << 16 | ((s + b) & 0xFFFF);
		*low = ((s >> 16) - a) << 16 | ((s - b) & 0xFFFF);
		return;
	case 0x096:                                                                                 // EHCFFTD
		*high = ((s >> 16) + (a >> 15)) << 16 | (((s & 0xFFFF) + (b >> 15)) & 0xFFFF);
		*low = ((s >> 16) - (a >> 15)) << 16 | (((s & 0xFFFF) - (b >> 15)) & 0xFFFF);
		return;
	case 0x296:                                                                                 // EHCFFTSD
		*high = ((s >> 16) + (a >> 15)) >> 1 << 16 | (((s & 0xFFFF) + (b >> 15)) >> 1 & 0xFFFF);
		*low = ((s >> 16) - (a >> 15)) >> 1 << 16 | (((s & 0xFFFF) - (b >> 15)) >> 1 & 0xFFFF);
		return;
	default: return;
	}
	*high = (uint32_t) (wide >> 32), *low = (uint32_t) wide;
}

// The conditions, by the lower bits of an instruction's number: V, Z, C, C or Z, N, N or Z; and by the numbers that SETxx and TRAPxx have
static const uint8_t branches[6] = { V, Z, C, C | Z, N, N | Z };
static const uint8_t conditions[16] = { 0, 0, 0, 0, N | Z, N | Z, N, N, C | Z, C | Z, C, C, Z, Z, V, V };
#define HOLDS(flags, n) ((sr & (flags) ? 0u : 1u) == ((n) & 1))     // (the odd numbers ask for the opposite)

#define SAVE() (p->global[PC] = pc, p->global[SR] = sr | tail, p->clock = clock, p->slot = slot, p->blocked = blocked)
#define LOAD() (pc = p->global[PC], sr = p->global[SR] & ~TAIL, tail = p->global[SR] & TAIL, clock = p->clock, slot = p->slot, blocked = p->blocked)
#define TAKES(n) (clock += (int64_t) (n) << p->scale)
#define RAISE(trap) do { SAVE(); exception(p, trap, length, wasSlot, returned); LOAD(); } while (0)

#define FETCH(to) do { \
		const uint16_t* const page_ = b->read[pc >> 16]; \
		if (page_) { \
			(to) = page_[(pc & 0xFFFF) / 2]; \
		} else { \
			p->clock = clock, (to) = outside16(p, pc, pc, 0xFFFF), clock = p->clock; \
		} \
		pc += 2; \
	} while (0)
#define CONSTANT(to) do { \
		uint32_t first_, second_; \
		FETCH(first_); \
		if (first_ & 0x8000) { \
			FETCH(second_); \
			length = 3, (to) = (first_ & 0x3FFF) << 16 | second_ | (first_ & 0x4000 ? 0xC0000000 : 0); \
		} else { \
			length = 2, (to) = (first_ & 0x3FFF) | (first_ & 0x4000 ? 0xFFFFC000 : 0); \
		} \
	} while (0)
#define DISPLACEMENT(to) do { \
		uint32_t second_; \
		FETCH(next); \
		if (next & 0x8000) { \
			FETCH(second_); \
			length = 3, (to) = (next & 0xFFF) << 16 | second_ | (next & 0x4000 ? 0xF0000000 : 0); \
		} else { \
			length = 2, (to) = (next & 0xFFF) | (next & 0x4000 ? 0xFFFFF000 : 0); \
		} \
	} while (0)
#define IMMEDIATE(to) do { \
		uint32_t first_, second_; \
		switch (op & 15) { \
		case 1: FETCH(first_); FETCH(second_); length = 3, (to) = first_ << 16 | second_; break; \
		case 2: FETCH(first_); length = 2, (to) = first_; break; \
		case 3: FETCH(first_); length = 2, (to) = 0xFFFF0000 | first_; break; \
		default: (to) = numbers[op & 15]; break; \
		} \
	} while (0)
#define DISTANCE(to) do { \
		uint32_t next_; \
		if (op & 0x80) { \
			FETCH(next_); \
			length = 2, (to) = (op & 0x7F) << 16 | (next_ & 0xFFFE) | (next_ & 1 ? 0xFF800000 : 0); \
		} else { \
			(to) = (op & 0x7E) | (op & 1 ? 0xFFFFFF80 : 0); \
		} \
	} while (0)
// Behind a delayed branch: once all of the instruction is there, the PC is where the branch goes
#define SLOT() do { \
		wasSlot = slot; \
		if (slot) { \
			uint32_t const behind_ = pc; \
			pc = p->delayed, p->delayed = behind_, slot = false; \
		} \
	} while (0)

#define DST (op >> 4 & 15)
#define SRC (op & 15)
#define LOCAL(n) p->local[((sr >> 25) + (n)) & 63]
#define GLOBAL(n) ((n) > 1 ? p->global[n] : (n) ? sr | tail : pc)
#define FROM(global, n) ((global) ? GLOBAL(n) : LOCAL(n))
#define TO(is_global, n, value) do { \
		uint32_t const to_ = (value); \
		if (!(is_global)) { \
			LOCAL(n) = to_; \
		} else if ((n) > 1) { \
			p->global[n] = to_; \
		} else if (!(n)) { \
			pc = to_ & ~1u; \
		} else { \
			bool const bad_ = !(sr & (S | L)) && to_ & L; \
			stop = sr & L && !(to_ & L) ? INT64_MIN : stop; \
			sr = (sr & 0xFFFF0000) | (to_ & 0xFFBF); \
			if (bad_) { \
				RAISE(TRAP_ERROR); \
			} \
		} \
	} while (0)
#define SET_Z(x) (sr = (sr & ~Z) | ((x) ? 0 : Z))
#define SET_NZ(x) (sr = (sr & ~(N | Z)) | ((x) ? 0 : Z) | (x) >> 31 << 2)
#define SET_NZ64(x) (sr = (sr & ~(N | Z)) | ((x) ? 0 : Z) | (uint32_t) ((x) >> 63) << 2)

#define WORD(to, address) do { \
		uint32_t const at_ = (address) & ~3u; \
		const uint16_t* const page_ = b->read[at_ >> 16]; \
		if (page_) { \
			(to) = two(page_ + (at_ & 0xFFFF) / 2); \
		} else if (at_ >> 29 == 6) { \
			(to) = two(p->inner + (at_ & inner) / 2); \
		} else { \
			p->clock = clock, (to) = outside32(p, pc, at_), clock = p->clock; \
		} \
	} while (0)
#define HALF(to, address) do { \
		uint32_t const at_ = (address) & ~1u; \
		const uint16_t* const page_ = b->read[at_ >> 16]; \
		if (page_) { \
			(to) = page_[(at_ & 0xFFFF) / 2]; \
		} else { \
			p->clock = clock, (to) = outside16(p, pc, at_, 0xFFFF) & 0xFFFF, clock = p->clock; \
		} \
	} while (0)
#define BYTE(to, address) do { \
		uint32_t const at_ = (address); \
		const uint16_t* const page_ = b->read[at_ >> 16]; \
		if (page_) { \
			(to) = page_[(at_ & 0xFFFF) / 2]; \
		} else { \
			p->clock = clock, (to) = outside16(p, pc, at_, at_ & 1 ? 0x00FF : 0xFF00), clock = p->clock; \
		} \
		(to) = at_ & 1 ? (to) & 0xFF : (to) >> 8 & 0xFF; \
	} while (0)
#define STORE(address, data) do { \
		uint32_t const at_ = (address) & ~3u, data_ = (data); \
		uint16_t* const page_ = b->write[at_ >> 16]; \
		loop.quiet = false; \
		if (page_) { \
			page_[(at_ & 0xFFFF) / 2] = (uint16_t) (data_ >> 16), page_[(at_ & 0xFFFF) / 2 + 1] = (uint16_t) data_; \
			changed(page_ + (at_ & 0xFFFF) / 2, 4); \
		} else if (at_ >> 29 == 6) { \
			p->inner[(at_ & inner) / 2] = (uint16_t) (data_ >> 16), p->inner[(at_ & inner) / 2 + 1] = (uint16_t) data_; \
			changed(p->inner + (at_ & inner) / 2, 4); \
		} else { \
			p->clock = clock; \
			outsideWrite(p, pc, at_, (uint16_t) (data_ >> 16), 0xFFFF), outsideWrite(p, pc, at_ + 2, (uint16_t) data_, 0xFFFF); \
			clock = p->clock; \
		} \
	} while (0)
#define STORE_HALF(address, data) do { \
		uint32_t const at_ = (address) & ~1u, data_ = (data); \
		uint16_t* const page_ = b->write[at_ >> 16]; \
		loop.quiet = false; \
		if (page_) { \
			page_[(at_ & 0xFFFF) / 2] = (uint16_t) data_; \
			changed(page_ + (at_ & 0xFFFF) / 2, 2); \
		} else { \
			p->clock = clock, outsideWrite(p, pc, at_, (uint16_t) data_, 0xFFFF), clock = p->clock; \
		} \
	} while (0)
#define STORE_BYTE(address, data) do { \
		uint32_t const at_ = (address), data_ = (data) & 0xFF, mask_ = at_ & 1 ? 0x00FF : 0xFF00; \
		uint16_t* const page_ = b->write[at_ >> 16]; \
		loop.quiet = false; \
		if (page_) { \
			uint16_t* const cell_ = &page_[(at_ & 0xFFFF) / 2]; \
			*cell_ = (uint16_t) ((*cell_ & ~mask_) | (data_ * 0x101 & mask_)); \
			changed(cell_, 2); \
		} else { \
			p->clock = clock, outsideWrite(p, pc, at_, (uint16_t) (data_ * 0x101), (uint16_t) mask_), clock = p->clock; \
		} \
	} while (0)
#define PORT_READ(to, address) (p->clock = clock, (to) = portRead(p, pc, address), clock = p->clock)
#define PORT_WRITE(address, data) (p->clock = clock, portWrite(p, pc, address, data), clock = p->clock)

// An instruction for each of the four pairs of register banks: is the destination a global register, and is the source
#define FOUR(number, BODY) \
	case (number): BODY(true, true); break; \
	case (number) + 1: BODY(true, false); break; \
	case (number) + 2: BODY(false, true); break; \
	case (number) + 3: BODY(false, false); break;
// For a global or local destination, with a number from 0 to 15 or with one of the others
#define FOUR_NUMBERS(number, BODY) \
	case (number): BODY(true, false); break; \
	case (number) + 1: BODY(true, true); break; \
	case (number) + 2: BODY(false, false); break; \
	case (number) + 3: BODY(false, true); break;
#define VALUE_OR_CARRY(sg) ((sg) && SRC == SR ? sr & C : FROM(sg, SRC))

#define CHK(dg, sg) \
	SLOT(); \
	d = FROM(dg, DST), s = (sg) && SRC == SR ? 0 : FROM(sg, SRC); \
	TAKES(1); \
	if ((sg) && SRC == SR ? !d : (sg) && SRC == PC ? d >= s : d > s) { \
		RAISE(TRAP_ERROR); \
	}
#define MOVD(dg, sg) \
	SLOT(); \
	if ((dg) && DST == PC) { \
		if ((sg) && SRC < 2) { \
			TAKES(1); \
			break; \
		} \
		returned = true; \
		goto returns; \
	} \
	s = FROM(sg, SRC), d = (sg) ? GLOBAL(SRC + 1) : LOCAL(SRC + 1); \
	if ((sg) && SRC == SR) { \
		s = d = 0; \
	} \
	sr = (sr & ~(N | Z)) | (s | d ? 0 : Z) | s >> 31 << 2; \
	TO(dg, DST, s); \
	TO(dg, DST + 1, d); \
	TAKES(2);
#define DIVIDE(dg, sg, SIGNED) \
	SLOT(); \
	TAKES(36); \
	if (((dg) == (sg) && (SRC == DST || SRC == DST + 1)) || ((sg) && SRC < 2) || ((dg) && DST < 2)) { \
		break; \
	} \
	s = FROM(sg, SRC), wide = (uint64_t) FROM(dg, DST) << 32 | ((dg) ? GLOBAL(DST + 1) : LOCAL(DST + 1)); \
	if (!s || ((SIGNED) && wide >> 63)) { \
		sr |= V; \
		RAISE(TRAP_ERROR); \
	} else { \
		uint32_t const quotient_ = (SIGNED) ? (uint32_t) ((int64_t) wide / (int32_t) s) : (uint32_t) (wide / s); \
		uint32_t const rest_ = (SIGNED) ? (uint32_t) ((int64_t) wide % (int32_t) s) : (uint32_t) (wide % s); \
		sr &= ~V; \
		SET_NZ(quotient_); \
		TO(dg, DST, rest_); \
		TO(dg, DST + 1, quotient_); \
	}
#define DIVU(dg, sg) DIVIDE(dg, sg, false)
#define DIVS(dg, sg) DIVIDE(dg, sg, true)
#define XM(dg, sg) \
	FETCH(next); \
	length = 2, x = next & 0xFFF; \
	if (next & 0x8000) { \
		FETCH(d); \
		length = 3, x = x << 16 | d; \
	} \
	SLOT(); \
	TAKES(1); \
	if (((sg) && SRC == SR) || ((dg) && DST < 2)) { \
		break; \
	} \
	s = FROM(sg, SRC); \
	TO(dg, DST, s << (next >> 12 & 3)); \
	if (!(next & 0x4000) && ((sg) && SRC == PC ? s >= x : s > x)) { \
		RAISE(TRAP_ERROR); \
	}
#define MASK(dg, sg) \
	CONSTANT(x); \
	SLOT(); \
	d = FROM(sg, SRC) & x; \
	SET_Z(d); \
	TO(dg, DST, d); \
	TAKES(1);
#define ADDS_FLAGS(a, b) (sr = (sr & ~(V | N | Z)) | (r ? 0 : Z) | r >> 31 << 2 | (((a) ^ r) >> 31 & ((b) ^ r) >> 31) << 3)
#define ADD_FLAGS(a, b) (sr = (sr & ~(C | V | N | Z)) | (r < (a)) | (r ? 0 : Z) | r >> 31 << 2 | (((a) ^ r) >> 31 & ((b) ^ r) >> 31) << 3)
#define SUB_FLAGS(a, b) (sr = (sr & ~(C | V | N | Z)) | ((a) < (b)) | (r ? 0 : Z) | r >> 31 << 2 | (((a) ^ (b)) >> 31 & ((a) ^ r) >> 31) << 3)
#define SUM(dg, sg) \
	CONSTANT(x); \
	SLOT(); \
	s = VALUE_OR_CARRY(sg), r = s + x; \
	ADD_FLAGS(s, x); \
	TO(dg, DST, r); \
	TAKES(1);
#define SUMS(dg, sg) \
	CONSTANT(x); \
	SLOT(); \
	s = VALUE_OR_CARRY(sg), r = s + x; \
	ADDS_FLAGS(s, x); \
	TO(dg, DST, r); \
	TAKES(1); \
	if (sr & V && !((sg) && SRC == SR)) { \
		RAISE(TRAP_ERROR); \
	}
#define COMPARE(a, b) \
	r = (a) - (b); \
	sr = (sr & ~(C | V | N | Z)) | ((a) < (b)) | (r ? 0 : Z) | ((int32_t) (a) < (int32_t) (b) ? N : 0) | (((a) ^ (b)) >> 31 & ((a) ^ r) >> 31) << 3; \
	TAKES(1);
#define CMP(dg, sg) \
	SLOT(); \
	s = VALUE_OR_CARRY(sg), d = FROM(dg, DST); \
	COMPARE(d, s)
#define MOV(dg, sg) \
	SLOT(); \
	TAKES(1); \
	if (sr & H && ((dg) || (sg))) { \
		goto movesHigh; \
	} \
	sr &= ~H, s = FROM(sg, SRC); \
	SET_NZ(s); \
	TO(dg, DST, s); \
	JUMPED(dg)
#define ADD(dg, sg) \
	SLOT(); \
	s = VALUE_OR_CARRY(sg), d = FROM(dg, DST), r = d + s; \
	ADD_FLAGS(d, s); \
	TO(dg, DST, r); \
	JUMPED(dg) \
	TAKES(1);
#define ADDS(dg, sg) \
	SLOT(); \
	s = VALUE_OR_CARRY(sg), d = FROM(dg, DST), r = d + s; \
	ADDS_FLAGS(d, s); \
	TO(dg, DST, r); \
	TAKES(1); \
	if (sr & V) { \
		RAISE(TRAP_ERROR); \
	}
#define JUMPED(dg) sr &= (dg) && DST == PC ? ~M : ~0u;
#define CMPB(dg, sg) \
	SLOT(); \
	d = FROM(dg, DST) & FROM(sg, SRC); \
	SET_Z(d); \
	TAKES(1);
#define LOGIC(dg, sg, OPERATION) \
	SLOT(); \
	s = FROM(sg, SRC), d = FROM(dg, DST), r = OPERATION; \
	SET_Z(r); \
	TO(dg, DST, r); \
	TAKES(1);
#define ANDN(dg, sg) LOGIC(dg, sg, d & ~s)
#define OR(dg, sg) LOGIC(dg, sg, d | s)
#define XOR(dg, sg) LOGIC(dg, sg, d ^ s)
#define NOT(dg, sg) LOGIC(dg, sg, ~s)
#define AND(dg, sg) LOGIC(dg, sg, d & s)
#define SUBC(dg, sg) \
	SLOT(); \
	s = (sg) && SRC == SR ? 0 : FROM(sg, SRC), d = FROM(dg, DST); \
	wide = (uint64_t) d - s - (sr & C), r = (uint32_t) wide; \
	sr = (sr & ~(C | V | N | (r ? Z : 0))) | (wide >> 32 & 1) | r >> 31 << 2 | ((d ^ s) >> 31 & (d ^ r) >> 31) << 3; \
	TO(dg, DST, r); \
	TAKES(1);
#define SUB(dg, sg) \
	SLOT(); \
	s = VALUE_OR_CARRY(sg), d = FROM(dg, DST), r = d - s; \
	SUB_FLAGS(d, s); \
	TO(dg, DST, r); \
	JUMPED(dg) \
	TAKES(1);
#define SUBS(dg, sg) \
	SLOT(); \
	s = VALUE_OR_CARRY(sg), d = FROM(dg, DST), r = d - s; \
	sr = (sr & ~(V | N | Z)) | (r ? 0 : Z) | r >> 31 << 2 | ((d ^ s) >> 31 & (d ^ r) >> 31) << 3; \
	TO(dg, DST, r); \
	TAKES(1); \
	if (sr & V) { \
		RAISE(TRAP_ERROR); \
	}
#define ADDC(dg, sg) \
	SLOT(); \
	s = (sg) && SRC == SR ? 0 : FROM(sg, SRC), d = FROM(dg, DST); \
	wide = (uint64_t) d + s + (sr & C), r = (uint32_t) wide; \
	sr = (sr & ~(C | V | N | (r ? Z : 0))) | (uint32_t) (wide >> 32) | r >> 31 << 2 | ((d ^ r) >> 31 & (s ^ r) >> 31) << 3; \
	TO(dg, DST, r); \
	TAKES(1);
#define NEG(dg, sg) \
	SLOT(); \
	s = VALUE_OR_CARRY(sg), r = 0 - s; \
	sr = (sr & ~(C | V | N | Z)) | (s ? C : Z) | r >> 31 << 2 | (r & s) >> 31 << 3; \
	TO(dg, DST, r); \
	TAKES(1);
#define NEGS(dg, sg) \
	SLOT(); \
	s = VALUE_OR_CARRY(sg), r = 0 - s; \
	sr = (sr & ~(V | N | Z)) | (r ? 0 : Z) | r >> 31 << 2 | (r & s) >> 31 << 3; \
	TO(dg, DST, r); \
	TAKES(1); \
	if (sr & V) { \
		RAISE(TRAP_ERROR); \
	}

// With a number in place of the source: `big` for one of the last sixteen, of which three are followed by it
#define NUMBER(big) \
	if (big) { \
		IMMEDIATE(x); \
	} else { \
		x = op & 15; \
	} \
	SLOT();
#define CMPI(dg, big) \
	NUMBER(big) \
	d = FROM(dg, DST); \
	COMPARE(d, x)
#define MOVI(dg, big) \
	NUMBER(big) \
	TAKES(1); \
	if ((dg) && sr & H) { \
		s = x; \
		goto movesNumberHigh; \
	} \
	sr &= ~(H | V); \
	SET_NZ(x); \
	TO(dg, DST, x); \
	JUMPED(dg)
#define ROUNDING(big) (!(big) && !(op & 15) ? sr & C & ((sr & Z ? 0 : 1) | d) : x)  // 0 stands for the carry, but half of the way only to an even number
#define ADDI(dg, big) \
	NUMBER(big) \
	d = FROM(dg, DST), x = ROUNDING(big), r = d + x; \
	ADD_FLAGS(d, x); \
	TO(dg, DST, r); \
	JUMPED(dg) \
	TAKES(1);
#define ADDSI(dg, big) \
	NUMBER(big) \
	d = FROM(dg, DST), x = ROUNDING(big), r = d + x; \
	ADDS_FLAGS(d, x); \
	TO(dg, DST, r); \
	TAKES(1); \
	if (sr & V) { \
		RAISE(TRAP_ERROR); \
	}
#define NOT_NEGATIVE(big) ((big) && (op & 15) == 15 ? 0x7FFFFFFF : x)
#define CMPBI(dg, big) \
	NUMBER(big) \
	d = FROM(dg, DST), x = NOT_NEGATIVE(big); \
	if (!(big) && !(op & 15)) { \
		x = d >> 24 && d >> 16 & 0xFF && d >> 8 & 0xFF && d & 0xFF;   /* CMPBI ..., ANYBZ: is any of the bytes zero */ \
	} else { \
		x &= d; \
	} \
	SET_Z(x); \
	TAKES(1);
#define LOGIC_NUMBER(dg, big, OPERATION) \
	NUMBER(big) \
	d = FROM(dg, DST), r = OPERATION; \
	SET_Z(r); \
	TO(dg, DST, r); \
	TAKES(1);
#define ANDNI(dg, big) LOGIC_NUMBER(dg, big, d & ~NOT_NEGATIVE(big))
#define ORI(dg, big) LOGIC_NUMBER(dg, big, d | x)
#define XORI(dg, big) LOGIC_NUMBER(dg, big, d ^ x)

// Shifts: of a local register pair or of a register, by a number or by a local register
#define PAIR (wide = (uint64_t) LOCAL(DST) << 32 | LOCAL(DST + 1))
#define PAIR_TO(x) (LOCAL(DST) = (uint32_t) ((x) >> 32), LOCAL(DST + 1) = (uint32_t) (x))
#define SHIFT_PAIR(OPERATION) \
	PAIR; \
	sr = (sr & ~C) | (n ? (uint32_t) (wide >> (n - 1)) & 1 : 0); \
	wide = OPERATION; \
	SET_NZ64(wide); \
	PAIR_TO(wide); \
	TAKES(2);
#define SHIFT_PAIR_LEFT() \
	PAIR; \
	s = LOCAL(DST), d = s << n, x = (uint32_t) (0xFFFFFFFF00000000u >> n); \
	sr = (sr & ~(C | V)) | (n ? (uint32_t) (wide >> (64 - n)) & 1 : 0) | (d >> 31 ? (s & x) != x : (s & x) != 0) << 3; \
	wide <<= n; \
	SET_NZ64(wide); \
	PAIR_TO(wide); \
	TAKES(2);
#define SHIFT_RIGHT(d_, OPERATION) \
	d = d_, r = OPERATION; \
	sr = (sr & ~C) | (n ? d >> (n - 1) & 1 : 0); \
	SET_NZ(r); \
	TAKES(1);
#define SHIFT_LEFT(d_) \
	d = d_, r = d << n, x = n ? 0xFFFFFFFFu << (32 - n) : 0; \
	sr = (sr & ~(C | V)) | (n ? d >> (32 - n) & 1 : 0) | (r >> 31 ? (d & x) != x : (d & x) != 0) << 3; \
	SET_NZ(r); \
	TAKES(1);
#define SHRI(dg, big) SLOT(); n = (big) * 16 + (op & 15); SHIFT_RIGHT(FROM(dg, DST), d >> n) TO(dg, DST, r);
#define SARI(dg, big) SLOT(); n = (big) * 16 + (op & 15); SHIFT_RIGHT(FROM(dg, DST), (uint32_t) ((int32_t) d >> n)) TO(dg, DST, r);
#define SHLI(dg, big) SLOT(); n = (big) * 16 + (op & 15); SHIFT_LEFT(FROM(dg, DST)) TO(dg, DST, r);

// Loads and stores with a displacement: `beside` the address in the register, or behind the access, to it
#define REGISTER_TO(sg, plus, value) TO(sg, SRC + (plus), value)
#define ADDRESS_ERROR() do { RAISE(TRAP_ERROR); } while (0)
#define LDX(dg, sg, beside) \
	DISPLACEMENT(x); \
	SLOT(); \
	d = (dg) && DST == SR ? 0 : FROM(dg, DST); \
	n = next >> 12 & 3; \
	TAKES(1); \
	if (!(beside)) { \
		if ((dg) && DST < 2) { \
			break; \
		} \
		/* (a register that is loaded isn't moved on; where the address is 0, it is) */ \
		if (!d || !((dg) == (sg) && (SRC == DST || (n == 3 && (x & 3) == 1 && SRC + 1 == DST))) ) { \
			if (n != 3 || (x & 3) != 2) { \
				TO(dg, DST, d + (n < 2 ? x : n == 2 ? x & ~1u : x & ~3u)); \
			} \
		} \
	} \
	if (!d && !((beside) && (dg) && DST == SR)) { \
		clock -= (int64_t) 1 << p->scale; \
		ADDRESS_ERROR(); \
		break; \
	} \
	r = d + ((beside) ? n < 2 ? x : n == 2 ? x & ~1u : x & ~3u : 0); \
	if (n == 0) { \
		BYTE(s, r); \
		REGISTER_TO(sg, 0, (uint32_t) (int32_t) (int8_t) s); \
	} else if (n == 1) { \
		BYTE(s, r); \
		REGISTER_TO(sg, 0, s); \
	} else if (n == 2) { \
		HALF(s, r); \
		REGISTER_TO(sg, 0, x & 1 ? (uint32_t) (int32_t) (int16_t) s : s); \
	} else if ((x & 3) == 0) { \
		WORD(s, r); \
		REGISTER_TO(sg, 0, s); \
	} else if ((x & 3) == 1) { \
		WORD(s, r); \
		WORD(d, r + 4); \
		REGISTER_TO(sg, 0, s); \
		REGISTER_TO(sg, 1, d); \
		TAKES(1); \
	} else if (beside) { \
		PORT_READ(s, r); \
		REGISTER_TO(sg, 0, s); \
		if (x & 1) { \
			PORT_READ(s, r + (1 << 13)); \
			REGISTER_TO(sg, 1, s); \
			TAKES(1); \
		} \
	} else if (x & 1) {                  /* within the stack, of which the top is in the registers */ \
		if (r < p->global[SP]) { \
			WORD(s, r); \
		} else { \
			s = p->local[r >> 2 & 63]; \
		} \
		REGISTER_TO(sg, 0, s); \
		TAKES(2); \
	}
#define LD_BESIDE(dg, sg) LDX(dg, sg, true)
#define LD_BEHIND(dg, sg) LDX(dg, sg, false)
#define STX(dg, sg, beside) \
	DISPLACEMENT(x); \
	SLOT(); \
	d = (dg) && DST == SR ? 0 : FROM(dg, DST), s = (sg) && SRC == SR ? 0 : FROM(sg, SRC); \
	n = next >> 12 & 3; \
	TAKES(1); \
	if (!(beside)) { \
		if ((dg) && DST < 2) { \
			break; \
		} \
		if (n != 3 || (x & 3) != 2) { \
			TO(dg, DST, d + (n < 2 ? x : n == 2 ? x & ~1u : x & ~3u)); \
		} \
	} \
	if (!d && !((beside) && (dg) && DST == SR)) { \
		clock -= (int64_t) 1 << p->scale; \
		ADDRESS_ERROR(); \
		break; \
	} \
	r = d + ((beside) ? n < 2 ? x : n == 2 ? x & ~1u : x & ~3u : 0); \
	if (n < 2) { \
		STORE_BYTE(r, s); \
		if (!n && s != (uint8_t) s && s != (uint32_t) (int32_t) (int8_t) s) { \
			RAISE(TRAP_ERROR); \
		} \
	} else if (n == 2) { \
		STORE_HALF(r, s); \
		if (x & 1 && s != (uint16_t) s && s != (uint32_t) (int32_t) (int16_t) s) { \
			RAISE(TRAP_ERROR); \
		} \
	} else if ((x & 3) < 2) { \
		STORE(r, s); \
		if (x & 1) { \
			STORE(r + 4, (sg) && SRC == SR ? 0 : (sg) ? GLOBAL(SRC + 1) : LOCAL(SRC + 1)); \
			TAKES(1); \
		} \
	} else if (beside) { \
		PORT_WRITE(r, s); \
		if (x & 1) { \
			PORT_WRITE(r + (1 << 13), (sg) && SRC == SR ? 0 : (sg) ? GLOBAL(SRC + 1) : LOCAL(SRC + 1)); \
			TAKES(1); \
		} \
	} else if (x & 1) { \
		if (r < p->global[SP]) { \
			STORE(r, s); \
		} else { \
			p->local[r >> 2 & 63] = s; \
		} \
		TAKES(2); \
	}
#define ST_BESIDE(dg, sg) STX(dg, sg, true)
#define ST_BEHIND(dg, sg) STX(dg, sg, false)

#define MULTIPLY(dg, sg, SIGNED) \
	SLOT(); \
	if (((sg) && SRC < 2) || ((dg) && DST < 2)) { \
		TAKES(1); \
		break; \
	} \
	s = FROM(sg, SRC), d = FROM(dg, DST); \
	wide = (SIGNED) ? (uint64_t) ((int64_t) (int32_t) s * (int32_t) d) : (uint64_t) s * d; \
	SET_NZ64(wide); \
	TO(dg, DST, (uint32_t) (wide >> 32)); \
	TO(dg, DST + 1, (uint32_t) wide); \
	TAKES((SIGNED) ? (SMALL_NUMBER(s) && SMALL_NUMBER(d) ? cost[SMALL_LONG] : 6) : (s | d) >> 16 ? 6 : 4);
#define SMALL_NUMBER(x) ((x) + 0x8000u <= 0xFFFFu)
#define MULU(dg, sg) MULTIPLY(dg, sg, false)
#define MULS(dg, sg) MULTIPLY(dg, sg, true)
#define MUL(dg, sg) \
	SLOT(); \
	if (((sg) && SRC < 2) || ((dg) && DST < 2)) { \
		TAKES(1); \
		break; \
	} \
	s = FROM(sg, SRC), d = FROM(dg, DST), r = s * d; \
	SET_NZ(r); \
	TO(dg, DST, r); \
	TAKES(SMALL_NUMBER(s) && SMALL_NUMBER(d) ? cost[SMALL] : cost[LARGE]);
#define SET(dg, big) \
	SLOT(); \
	TAKES(1); \
	if (!((dg) && DST < 2)) { \
		n = op & 15; \
		if (!n && !(big)) {              /* where the local registers would lie in the memory of the stack */ \
			x = p->global[SP]; \
			TO(dg, DST, ((x & ~0x1FFu) | sr >> 25 << 2) + (x & 0x100 && !(sr >> 31) ? arcMameLike ? 1 : 0x200 : 0)); \
		} else if (n == 2 || n > 3 || (n == 3 && !(big))) { \
			bool const is_ = n < 4 ? n == 2 : HOLDS(conditions[n], n); \
			TO(dg, DST, is_ ? (big) ? 0xFFFFFFFF : 1 : 0); \
		} \
	}

// The address in a local register, which may be moved on
#define SHORT_ADDRESS(plus) \
	d = LOCAL(DST); \
	if (!d) { \
		if (plus) { \
			LOCAL(DST) = (plus); \
		} \
		ADDRESS_ERROR(); \
		break; \
	}
#define LDW(sg, plus) \
	SLOT(); \
	SHORT_ADDRESS(plus) \
	WORD(s, d); \
	if (plus) { \
		LOCAL(DST) = d + 4; \
	} \
	TO(sg, SRC, s); \
	TAKES(1);
#define LDD(sg, plus) \
	SLOT(); \
	SHORT_ADDRESS(plus) \
	WORD(s, d); \
	WORD(x, d + 4); \
	if (plus) { \
		LOCAL(DST) = d + 8; \
	} \
	TO(sg, SRC, s); \
	TO(sg, SRC + 1, x); \
	TAKES(2);
#define STW(sg, plus) \
	SLOT(); \
	s = (sg) && SRC == SR ? 0 : FROM(sg, SRC); \
	SHORT_ADDRESS(plus) \
	if (plus) { \
		LOCAL(DST) = d + 4; \
	} \
	STORE(d, s); \
	TAKES(1);
#define STD(sg, plus) \
	SLOT(); \
	s = (sg) && SRC == SR ? 0 : FROM(sg, SRC); \
	SHORT_ADDRESS(plus) \
	if (plus) { \
		LOCAL(DST) = d + 8; \
	} \
	STORE(d, s); \
	STORE(d + 4, (sg) && SRC == SR ? 0 : (sg) ? GLOBAL(SRC + 1) : LOCAL(SRC + 1)); \
	TAKES(2);

// A short way back is taken: does the program only wait there?
#define GOES_BACK(distance) \
	if ((distance) >= (uint32_t) -96) { \
		if (loop.at == pc && loop.quiet) { \
			if (++loop.count >= 16) { \
				clock = waiting(p, clock, pc, sr); \
			} \
		} else { \
			loop.at = pc, loop.count = 0; \
		} \
		loop.quiet = true; \
	}

#define BACK(distance) do { \
		uint32_t const flags_ = sr; \
		sr |= tail; \
		GOES_BACK(distance) \
		sr = flags_; \
	} while (0);

// Its instructions from here on: all until it has to look around, or up to the first branch that is taken, or one
enum Until { ALL, BRANCH, ONE };
static void exact(struct E132* p, struct E132Bus* b, enum Until how) {
	static const uint32_t numbers[16] = { 16, 0, 0, 0, 32, 64, 128, 0x80000000, -8, -7, -6, -5, -4, -3, -2, -1 };
	uint32_t pc, sr, tail;
	int64_t clock;
	bool slot, blocked;
	LOAD();
	for (;;) {
		uint32_t const from = pc, high = sr & H;
		blocked = false;
		uint32_t op, next, s, d, x, r;
		uint64_t wide;
		unsigned length = 1, n;
		bool wasSlot, returned = false;
		FETCH(op);
		switch (op >> 8) {
		FOUR(0x00, CHK)
		FOUR(0x04, MOVD)
		FOUR(0x08, DIVU)
		FOUR(0x0C, DIVS)
		FOUR(0x10, XM)
		FOUR(0x14, MASK)
		FOUR(0x18, SUM)
		FOUR(0x1C, SUMS)
		FOUR(0x20, CMP)
		FOUR(0x24, MOV)
		FOUR(0x28, ADD)
		FOUR(0x2C, ADDS)
		FOUR(0x30, CMPB)
		FOUR(0x34, ANDN)
		FOUR(0x38, OR)
		FOUR(0x3C, XOR)
		FOUR(0x40, SUBC)
		FOUR(0x44, NOT)
		FOUR(0x48, SUB)
		FOUR(0x4C, SUBS)
		FOUR(0x50, ADDC)
		FOUR(0x54, AND)
		FOUR(0x58, NEG)
		FOUR(0x5C, NEGS)
		FOUR_NUMBERS(0x60, CMPI)
		FOUR_NUMBERS(0x64, MOVI)
		FOUR_NUMBERS(0x68, ADDI)
		FOUR_NUMBERS(0x6C, ADDSI)
		FOUR_NUMBERS(0x70, CMPBI)
		FOUR_NUMBERS(0x74, ANDNI)
		FOUR_NUMBERS(0x78, ORI)
		FOUR_NUMBERS(0x7C, XORI)
		case 0x80: case 0x81: SLOT(); n = (op >> 4 & 16) | SRC; SHIFT_PAIR(wide >> n) break;
		case 0x84: case 0x85: SLOT(); n = (op >> 4 & 16) | SRC; SHIFT_PAIR((uint64_t) ((int64_t) wide >> n)) break;
		case 0x88: case 0x89: SLOT(); n = (op >> 4 & 16) | SRC; SHIFT_PAIR_LEFT() break;
		case 0x82: case 0x86: case 0x8A:
			SLOT();
			if (SRC == DST || SRC == DST + 1) {
				TAKES(2);
				break;
			}
			n = LOCAL(SRC) & 31;
			if (op >> 8 == 0x82) {
				SHIFT_PAIR(wide >> n)
			} else if (op >> 8 == 0x86) {
				SHIFT_PAIR((uint64_t) ((int64_t) wide >> n))
			} else {
				SHIFT_PAIR_LEFT()
			}
			break;
		case 0x83: SLOT(); n = LOCAL(SRC) & 31; SHIFT_RIGHT(LOCAL(DST), d >> n) LOCAL(DST) = r; break;
		case 0x87: SLOT(); n = LOCAL(SRC) & 31; SHIFT_RIGHT(LOCAL(DST), (uint32_t) ((int32_t) d >> n)) LOCAL(DST) = r; break;
		case 0x8B: SLOT(); n = LOCAL(SRC) & 31; SHIFT_LEFT(LOCAL(DST)) LOCAL(DST) = r; break;
		case 0x8E:                       // TESTLZ
			SLOT();
			s = LOCAL(SRC);
			LOCAL(DST) = s ? (uint32_t) __builtin_clz(s) : 32;
			TAKES(2);
			break;
		case 0x8F:                       // ROL
			SLOT();
			n = LOCAL(SRC) & 31, d = LOCAL(DST), r = n ? d << n | d >> (32 - n) : d, x = n ? 0xFFFFFFFFu >> (32 - n) : 0;
			sr = (sr & ~(C | V)) | (n ? r & 1 : 0) | (r >> 31 ? (r & x) != x : (r & x) != 0) << 3;
			SET_NZ(r);
			LOCAL(DST) = r;
			TAKES(1);
			break;
		FOUR(0x90, LD_BESIDE)
		FOUR(0x94, LD_BEHIND)
		FOUR(0x98, ST_BESIDE)
		FOUR(0x9C, ST_BEHIND)
		FOUR_NUMBERS(0xA0, SHRI)
		FOUR_NUMBERS(0xA4, SARI)
		FOUR_NUMBERS(0xA8, SHLI)
		FOUR(0xB0, MULU)
		FOUR(0xB4, MULS)
		FOUR_NUMBERS(0xB8, SET)
		FOUR(0xBC, MUL)
		case 0xC0: case 0xC1: case 0xC2: case 0xC3: case 0xC4: case 0xC5: case 0xC6: case 0xC7:
		case 0xC8: case 0xC9: case 0xCA: case 0xCB: case 0xCC: case 0xCD: case 0xCF:
			SLOT();
			SAVE();
			software(p, op);
			LOAD();
			break;
		case 0xCE:
			FETCH(next);
			length = 2;
			SLOT();
			extended(p, next, LOCAL(SRC), LOCAL(DST));
			TAKES(1);
			break;
		case 0xD0: LDW(true, 0) break;
		case 0xD1: LDW(false, 0) break;
		case 0xD2: LDD(true, 0) break;
		case 0xD3: LDD(false, 0) break;
		case 0xD4: LDW(true, 4) break;
		case 0xD5: LDW(false, 4) break;
		case 0xD6: LDD(true, 8) break;
		case 0xD7: LDD(false, 8) break;
		case 0xD8: STW(true, 0) break;
		case 0xD9: STW(false, 0) break;
		case 0xDA: STD(true, 0) break;
		case 0xDB: STD(false, 0) break;
		case 0xDC: STW(true, 4) break;
		case 0xDD: STW(false, 4) break;
		case 0xDE: STD(true, 8) break;
		case 0xDF: STD(false, 8) break;
		case 0xE0: case 0xE1: case 0xE2: case 0xE3: case 0xE4: case 0xE5: case 0xE6: case 0xE7: case 0xE8: case 0xE9: case 0xEA: case 0xEB: case 0xEC: {
			n = op >> 8 & 15;            // a delayed branch
			bool const taken = n == 12 || HOLDS(branches[n >> 1], n);
			DISTANCE(x);
			wasSlot = slot;
			if (!slot) {
				if (taken) {
					BACK(x)
					p->delayed = pc + x, slot = blocked = true;
				}
			} else {
				pc = p->delayed + (taken ? x : 0), slot = false;
				sr &= taken ? ~M : ~0u;
			}
			TAKES(taken ? cost[DELAYED] : 1);
			break;
		}
		case 0xED: {                     // FRAME
			SLOT();
			x = (sr >> 25) - SRC;
			sr = (sr & ~(M | 0xFFE00000u)) | x << 25 | DST << 21;
			int left = (int) (((p->global[SP] >> 2 & 0x7F) + (64 - 10) - ((x & 0x7F) + (DST ? DST : 16))) & 0x7F);
			TAKES(cost[FRAME]);
			if (left & 0x40) {
				bool const over = p->global[SP] >= p->global[UB];
				for (left -= 128; left < 0; left++, p->global[SP] += 4) {
					STORE(p->global[SP], p->local[p->global[SP] >> 2 & 63]);
					TAKES(!arcMameLike);
				}
				if (over) {
					RAISE(TRAP_ERROR);
				}
			}
			break;
		}
		case 0xEE: case 0xEF:            // CALL
			CONSTANT(x);
			SLOT();
			s = op & 0x100 ? LOCAL(SRC) : SRC == SR ? 0 : GLOBAL(SRC);
			n = DST ? DST : 16;
			tail = (tail & P) | length << LENGTH_SHIFT;
			LOCAL(n) = (pc & ~1u) | (sr & S ? 1 : 0);
			LOCAL(n + 1) = sr | tail;
			sr = (sr & ~(M | 0xFFE00000u)) | ((sr >> 25) + n) << 25 | 6 << 21;
			pc = (x & ~1u) + s;
			blocked = true;
			TAKES(cost[CALL]);
			break;
		case 0xF0: case 0xF1: case 0xF2: case 0xF3: case 0xF4: case 0xF5: case 0xF6: case 0xF7: case 0xF8: case 0xF9: case 0xFA: case 0xFB: case 0xFC:
			n = op >> 8 & 15;
			DISTANCE(x);
			if (n == 12 || HOLDS(branches[n >> 1], n)) {
				if (!slot) {
					BACK(x)
				}
				SLOT();
				pc += x, sr &= ~M;
				TAKES(2);
			} else {
				SLOT();
				TAKES(1);
			}
			break;
		case 0xFD: case 0xFE: case 0xFF:
			SLOT();
			TAKES(1);
			n = (op >> 8 & 3) << 2 | (op & 3);
			if (n == 15 || HOLDS(conditions[n], n)) {
				SAVE();
				lengthSet(p, 1);
				enter(p, pc, entryOf(p, op >> 2 & 63), 0, 6, S);
				p->clock += cost[TRAP] << p->scale;
				LOAD();
			}
			break;
		default:                         // not in use
			TAKES(1);
			break;
		returns: {                       // RET PC, Rs
			s = op & 0x100 ? LOCAL(SRC) : GLOBAL(SRC), d = op & 0x100 ? LOCAL(SRC + 1) : GLOBAL(SRC + 1);
			uint32_t const old = sr;
			pc = s & ~1u;
			sr = (d & ~(TAIL | S)) | (s & 1 ? S : 0), tail = d & P;
			stop = (old & L && !(sr & L)) || sr & T ? INT64_MIN : stop;
			if ((!(old & S) && sr & S) || (!(sr & S) && !(old & L) && sr & L)) {
				RAISE(TRAP_ERROR);
			}
			TAKES(cost[RETURN]);
			for (int left = (int) (((sr >> 25) - (p->global[SP] >> 2)) & 0x7F); left & 0x40 && left < 128; left++) {
				p->global[SP] -= 4;
				WORD(x, p->global[SP]);
				p->local[p->global[SP] >> 2 & 63] = x;
				TAKES(!arcMameLike);
			}
			break;
		}
		movesHigh:                       // MOV with one or two of the upper global registers
			if (!(op & 0x200) && !(sr & S)) {
				sr &= ~H;
				RAISE(TRAP_ERROR);
				break;
			}
			SAVE();
			s = op & 0x100 ? LOCAL(SRC) : highRead(p, SRC + 16);
			clock = p->clock;
			// fall through
		movesNumberHigh:                 // MOVI to one
			sr &= ~(op & 0x4000 ? H | V : H);
			if (op & 0x4000 && !(sr & S)) {
				RAISE(TRAP_ERROR);
				break;
			}
			SET_NZ(s);
			if (op & 0x200) {
				LOCAL(DST) = s;
			} else {
				SAVE();
				highWrite(p, DST + 16, s);
				LOAD();
			}
			break;
		}
		tail = returned ? tail : length << LENGTH_SHIFT | P;
		if (how != ALL) {
			bool const on = pc == from + 2 * length && !(high && !(sr & H));  // (behind a MOV with the upper registers compiled code may go on)
			if (how == ONE || !on || clock >= stop) {
				if (how == BRANCH) {
					e132JitNext(on ? pc : 1);
				}
				break;
			}
		} else if (clock >= stop) {
			break;
		}
	}
	SAVE();
}

void e132Run(struct E132* p, struct E132Bus* b, int64_t until) {
	static const uint32_t sizes[] = { [E132_16T] = 0xFFF, [E132_32T] = 0xFFF, [E132_16X] = 0x1FFF, [E132_32X] = 0x1FFF, [E132_16XS] = 0x3FFF, [E132_32XS] = 0x3FFF };
	self = p, bus = b, until_ = until, stop = INT64_MIN, ends = false, inner = sizes[b->kind], ports = b->kind & 1 ? 0x1FFF : 0x1FF, cost = costs[arcMameLike];
	loop.at = 1, loop.quiet = false;
	for (;;) {
		if (p->clock >= stop && !lookAround(p)) {
			break;
		}
		if (E132_JIT && e132JitOn) {
			if (!e132JitRun(p, b)) {
				exact(p, b, BRANCH);
			}
		} else {
			exact(p, b, ALL);
		}
	}
	p->delayed = p->slot ? p->delayed : 0;       // (so that what is left of one long done isn't in the state)
	self = NULL;
}

int64_t e132Limit(void) {
	return stop;
}

void e132One(struct E132* p, struct E132Bus* b) {
	exact(p, b, ONE);
}

// Outside of what is mapped, for compiled code: p->clock is right, and pc is behind the instruction
uint32_t e132ReadOutside(struct E132* p, uint32_t pc, uint32_t at, unsigned size) {
	if (size == 4) {
		const uint16_t* const page = bus->read[at >> 16];
		return page ? two(page + (at & 0xFFFC) / 2) : outside32(p, pc, at & ~3u);
	}
	uint32_t const both = outside16(p, pc, at & ~1u, size == 2 ? 0xFFFF : at & 1 ? 0x00FF : 0xFF00);
	return size == 2 ? both : at & 1 ? both & 0xFF : both >> 8;
}

bool e132WriteOver(uint32_t at, const uint32_t data[2], unsigned size) {
	uint32_t const from = at - bus->over.from;
	if (from >= bus->over.size || bus->over.size - from < size) {
		return false;
	}
	loop.quiet = false;
	uint16_t* const to = &bus->over.to[(size > 2 ? from & ~3u : from) / 2];
	uint16_t const clear = bus->over.clear;
	for (unsigned i = 0; i < size / 2; i++) {
		uint16_t const half = (uint16_t) (size == 2 || i & 1 ? data[i / 2] : data[i / 2] >> 16);
		to[i] = half & clear ? to[i] : half;
	}
	return true;
}

void e132WriteOutside(struct E132* p, uint32_t pc, uint32_t at, uint32_t data, unsigned size) {
	loop.quiet = false;
	uint16_t* const page = size == 4 ? bus->write[at >> 16] : NULL;  // (what a pair's first word did may have put memory there)
	if (page) {
		page[(at & 0xFFFC) / 2] = (uint16_t) (data >> 16), page[(at & 0xFFFC) / 2 + 1] = (uint16_t) data;
		changed(page + (at & 0xFFFC) / 2, 4);
	} else if (size == 4) {
		outsideWrite(p, pc, at & ~3u, (uint16_t) (data >> 16), 0xFFFF), outsideWrite(p, pc, (at & ~3u) + 2, (uint16_t) data, 0xFFFF);
	} else if (size == 2) {
		outsideWrite(p, pc, at & ~1u, (uint16_t) data, 0xFFFF);
	} else {
		outsideWrite(p, pc, at, (uint16_t) ((data & 0xFF) * 0x101), at & 1 ? 0x00FF : 0xFF00);
	}
}

void e132Wrote(void) {
	loop.quiet = false;
}

void e132Again(struct E132* p, uint32_t pc, uint32_t sr) {
	int64_t clock = p->clock;
	GOES_BACK(UINT32_MAX)
	p->clock = clock;
}

void e132Map(struct E132Bus* b, uint32_t start, uint32_t end, const void* read, void* write) {
	for (uint32_t page = start >> 16; page <= end >> 16; page++) {
		size_t const at = ((size_t) (page - (start >> 16)) << 16) / 2;
		if (b->read[page] != (read ? (const uint16_t*) read + at : NULL)) {
			e132JitMapped(page);
		}
		b->read[page] = read ? (const uint16_t*) read + at : NULL;
		b->write[page] = write ? (uint16_t*) write + at : NULL;
	}
}

void e132Power(struct E132* p, struct E132Bus* b) {
	int64_t const clock = p->clock;
	e132JitForget();
	memset(p, 0, sizeof(*p));
	bus = b;
	p->clock = p->timerFrom = clock, p->timerDue = NEVER, p->tick = 2;
	p->global[BCR] = p->global[FCR] = 0xFFFFFFFF, p->global[TPR] = 0x0C000000;
	highWrite(p, MCR, 0xFFFFFFFF);
	timerScale(p);
	p->global[PC] = entryOf(p, TRAP_RESET);
	p->global[SR] = 2 << 21 | 1 << LENGTH_SHIFT | L | S;
	p->local[0] = p->global[PC] | 1, p->local[1] = p->global[SR];
	p->clock += 2 << p->scale;
	bus = NULL;
}

void e132Line(struct E132* p, unsigned line, bool on) {
	uint32_t const bit = 1u << line;
	p->global[ISR] = (p->global[ISR] & ~bit) | (on ? bit : 0);
	if (on && self == p) {
		stop = INT64_MIN;
	}
}

int64_t e132Now(void) {
	return self->clock;
}

uint32_t e132Pc(void) {
	return self->global[PC];
}

void e132Stop(void) {
	ends = true, stop = INT64_MIN;
}

void e132Wait(unsigned cycles) {
	self->clock += cycles;
}

void e132Steady(void) {
	steady = true;
}

void e132Frame(struct E132* p, int64_t cycles) {
	// The timer's start is brought near, by whole steps, so that the numbers stay small
	int64_t const steps = p->clock > p->timerFrom ? (p->clock - p->timerFrom) / tickOf(p) : 0;
	p->timerWas += (uint32_t) steps, p->timerFrom += steps * tickOf(p) - cycles;
	p->clock -= cycles;
	p->timerDue -= p->timerDue == NEVER ? 0 : cycles;
}

void e132Loaded(struct E132* p) {
	p->global[PC] &= ~1u, p->global[SP] &= ~3u, p->global[UB] &= ~3u;
	p->scale &= 7, p->tick = p->tick < 2 ? 2 : p->tick;
	p->slot &= 1, p->blocked &= 1, p->timerAsks &= 1, p->rescales &= 1, p->down &= 1, p->downArmed &= 1;
	if (p->timerFrom > p->clock) {
		p->timerFrom = p->clock;
	}
	e132JitLoaded();
}
