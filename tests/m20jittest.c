/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The 68020's recompiler against the processor itself: random programs, with the same registers, condition codes, memory and clock behind each run, and the
// board asked the same at the same times. m20jittest [ROUNDS [SEED]]

#include "../src/board.h"
#include "../src/m20code.h"
#include "../src/m20jit.h"

#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { LOW = 0, CODE = 0x10000, DATA = 0x20000, IO = 0x30000, HIGH = 0x40000, ROM = 0x100000, MIRROR = 0x420000, SIZE = 0x10000, MOST = 160 };

static uint64_t state;
static uint32_t any(uint32_t below) {
	state ^= state << 13, state ^= state >> 7, state ^= state << 17;
	return (uint32_t) (state >> 20) % below;
}

static struct Side {
	uint16_t low[SIZE / 2], code[SIZE / 2], data[SIZE / 2], high[SIZE / 2], rom[SIZE / 2];
	struct Arc68020 cpu;
	uint64_t asked;
	uint32_t noise;
} side[3], before;           // (the third is recompiled as well: two processors take turns)
static struct Side* now;
static struct Arc68020Bus bus[3];

static bool loud;
static void told(uint64_t v) {
	if (loud) {
		printf("  %u at %lld: %llX\n", (unsigned) (now - side), (long long) arc68020Now(), (unsigned long long) v);
	}
	now->asked = (now->asked ^ v) * 0x100000001B3ull + (uint64_t) arc68020Now();
	now->noise = now->noise * 1103515245 + 12345;
}

static uint32_t readOther(uint32_t a, uint32_t mask) {
	told((uint64_t) a << 32 | mask);
	if ((now->noise >> 16 & 31) == 9) {
		arc68020Wait(now->noise >> 21 & 15);
	}
	return now->noise << 7 ^ now->noise >> 11;
}

static void writeOther(uint32_t a, uint32_t data, uint32_t mask) {
	told(((uint64_t) a << 32 | (data & mask)) ^ (uint64_t) mask << 20 ^ 1ull << 63);
	unsigned const what = now->noise >> 16 & 31;
	if (what < 3) {
		arc68020Stop();
	} else if (what < 6) {
		now->cpu.irq = (uint8_t) (1 + (now->noise >> 21 & 7) % 6);
	} else if (what < 12) {
		now->cpu.irq = 0;
	}
}

static void acknowledge(int level) {
	told((uint64_t) level);
	now->cpu.irq = 0;
}

// --- Programs ---

static uint16_t* out;
static uint32_t length;                      // in words
static void put(uint32_t v) {
	out[length++] = (uint16_t) v;
}

static uint32_t number(void) {
	switch (any(6)) {
	case 0: return any(4);
	case 1: return 0u - any(4);
	case 2: return 0x7FFFFFFFu + any(3);
	case 3: return 0x8000u - any(3);
	case 4: return 0x80u - any(3);
	default: return any(0x7FFFFFFF) * 2u + any(2);
	}
}

static uint32_t place(void) {
	static const uint32_t at[] = { DATA, DATA, DATA, DATA, MIRROR, IO, HIGH, ROM, CODE };
	uint32_t const by = any(12) ? any(0x400) * (any(8) ? 2 : 1) : 0xFF8 + any(16) + any(4) * 0x1000;
	return at[any(9)] + by + (any(40) ? 0 : 0x5000000);
}

static unsigned mode(bool any_) {            // an addressing mode, its six bits
	switch (any(14)) {
	case 0: case 1: case 2: return any(8);
	case 3: return any_ ? 8 | any(8) : any(8);
	case 4: case 5: return 0x10 | any(7);
	case 6: return 0x18 | any(any(4) ? 7 : 8);
	case 7: return 0x20 | any(any(4) ? 7 : 8);
	case 8: case 9: return 0x28 | any(8);
	case 10: return 0x30 | any(8);
	case 11: return 0x38 | any(2);
	case 12: return any_ ? 0x3A + any(2) : any(8);
	default: return any_ ? 0x3C : 0x10 | any(7);
	}
}

static void farIndex(unsigned n, bool keepsBase) {  // the longer form, most often without the index, as compilers use it for far places
	bool const base = keepsBase || any(4), index = any(4) == 0, wide = any(2);
	put(n << 12 | (any(3) == 0) << 11 | any(4) << 9 | 0x100 | !base << 7 | !index << 6 | (any(12) ? 2 + wide : 1) << 4 | (any(12) ? 0 : any(8)));
	uint32_t const by = base ? any(0x200) * 2 - 0x100 : place();
	if (wide) {
		put(by >> 16);
	}
	put(by);
}

static void behind(unsigned bits, unsigned size) {  // the words that such a mode has
	switch (bits >> 3) {
	case 5: put(any(8) ? any(0x200) * 2 - 0x100 : any(0x400)); break;
	case 6:
		if (any(3) == 0) {
			farIndex(any(16), false);
			break;
		}
		put(any(16) << 12 | (any(3) == 0) << 11 | any(4) << 9 | any(256)); break;
	case 7:
		if (bits == 0x38) {
			put(any(4) ? any(0x1000) * 2 : any(0x7FFF));
		} else if (bits == 0x39) {
			uint32_t const at = place();
			put(at >> 16), put(at);
		} else if (bits == 0x3A) {
			put(any(0x200) * 2);
		} else if (bits == 0x3B && any(3) == 0) {
			farIndex(any(8), true);
		} else if (bits == 0x3B) {
			put(any(8) << 12 | any(128));
		} else if (bits == 0x3C) {
			uint32_t const v = number();
			if (size == 4) {
				put(v >> 16);
			}
			put(v);
		}
	}
}

static void program(uint16_t* to, uint32_t base) {
	uint32_t starts[MOST + 1], jumps[MOST][2], count = 0, jumped = 0;
	unsigned const most = 8 + any(MOST - 20);
	out = to, length = 0;
	while (count < most) {
		static const uint8_t bytes[4] = { 1, 2, 4, 4 };
		starts[count++] = length;
		unsigned const s = any(3), size = bytes[s], r = any(8);
		switch (any(27)) {
		case 0: case 1: case 2: case 3: case 4: case 5: {  // MOVE and MOVEA
			unsigned const from = size == 1 ? mode(true) & ~(0u) : mode(true), into = mode(any(3) == 0) & 0x3F, k = size == 1 ? 1 : size == 2 ? 3 : 2;
			if (into > 0x39) {
				break;
			}
			put(k << 12 | (into & 7) << 9 | (into >> 3) << 6 | from), behind(from, size), behind(into, size);
			break;
		}
		case 6: case 7: case 8: case 9: {     // OR, SUB, CMP and EOR, AND, ADD
			static const uint8_t ops[5] = { 8, 9, 11, 12, 13 };
			unsigned const op = ops[any(5)], back = any(3) == 0, m = mode(!back);
			put(op << 12 | r << 9 | back << 8 | s << 6 | m), behind(m, size);
			break;
		}
		case 10: case 11: {                   // on address registers
			static const uint8_t ops[3] = { 9, 11, 13 };
			unsigned const wide = any(2), m = mode(true);
			put((unsigned) ops[any(3)] << 12 | any(7) << 9 | wide << 8 | 0xC0 | m), behind(m, wide ? 4 : 2);
			break;
		}
		case 12: case 13: {                   // immediates
			static const uint8_t ops[6] = { 0, 2, 4, 6, 10, 12 };
			unsigned const m = mode(false);
			put((unsigned) ops[any(6)] << 8 | s << 6 | m), behind(0x3C, size), behind(m, size);
			break;
		}
		case 14: { unsigned const m = mode(any(4) == 0); if (m < 0x3A) { put(0x5000 | r << 9 | any(2) << 8 | (m >> 3 == 1 && !s ? 1 : s) << 6 | m), behind(m, size); } break; }
		case 15: put(0x7000 | r << 9 | any(256)); break;
		case 16: {                            // one operand
			static const uint8_t ops[5] = { 0x40, 0x42, 0x44, 0x46, 0x4A };
			unsigned const m = mode(false);
			put((unsigned) ops[any(5)] << 8 | s << 6 | m), behind(m, size);
			break;
		}
		case 17: {                            // bits
			unsigned const m = mode(false), n = any(4);
			if (any(2)) {
				put(0x0800 | n << 6 | m), put(any(64));
			} else {
				put(0x0100 | r << 9 | n << 6 | m);
			}
			behind(m, 1);
			break;
		}
		case 18: case 19: put(0xE000 | r << 9 | any(2) << 8 | s << 6 | (any(4) == 0) << 5 | any(4) << 3 | any(8)); break;
		case 20:
			switch (any(8)) {
			case 0: put(0x4840 | r); break;
			case 1: put(0x4880 | any(2) << 6 | r); break;
			case 2: put(0x49C0 | r); break;
			case 3: put((any(2) ? 0xC140 : any(2) ? 0xC148 : 0xC188) | r << 9 | any(7)); break;
			case 4: put((any(2) ? 0xD100 : 0x9100) | r << 9 | s << 6 | any(8)); break;
			case 5: put(0x50C0 | any(16) << 8 | r); break;
			case 6: put(0x4E71); break;
			default: { unsigned const m = mode(true); put((m >> 3 == 1 ? 0xC0C0 : any(2) ? 0xC0C0 : 0xC1C0) | r << 9 | (m >> 3 == 1 ? 0 : m)), behind(m >> 3 == 1 ? 0 : m, 2); break; }
			}
			break;
		case 21: {                            // LEA, PEA
			static const uint8_t modes[] = { 0x10, 0x28, 0x30, 0x38, 0x39, 0x3A, 0x3B };
			unsigned m = modes[any(7)];
			m |= m < 0x38 ? any(8) : 0;
			put(any(3) ? 0x41C0 | any(7) << 9 | m : 0x4840 | m), behind(m, 4);
			break;
		}
		case 22: {                            // MOVEM
			bool const loads = any(2), full = any(2);
			unsigned const n = any(7), m = any(3) ? (loads ? 0x18 : 0x20) | (any(2) ? 7 : n) : any(2) ? 0x10 | n : 0x28 | n;
			put((loads ? 0x4C80 : 0x4880) | full << 6 | m), put(any(0x10000) & (loads ? 0x03FF : 0xFFFF)), behind(m, 4);
			break;
		}
		case 23: case 24: {                   // branches
			static const uint8_t conds[] = { 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 6, 7, 0 };
			jumps[jumped][0] = length, jumps[jumped++][1] = 0;
			put(0x6000 | (unsigned) conds[any(17)] << 8), put(0);
			break;
		}
		case 25:
			jumps[jumped][0] = length, jumps[jumped++][1] = 0;
			if (any(3)) {
				put(0x50C8 | (any(4) ? 1 : any(16)) << 8 | r), put(0);
			} else {
				put(0x6100), put(0);
			}
			break;
		default:
			switch (any(6)) {
			case 0: put(0x4E50 | any(7)), put(0u - any(32) * 2); break;
			case 1: put(0x4E58 | any(7)); break;
			case 2: put(0x4E75); break;
			case 3: jumps[jumped][0] = length, jumps[jumped++][1] = 1; put(any(2) ? 0x4EB9 : 0x4EF9), put(0), put(0); break;
			case 4: put(0x4C00), put(any(8) << 12 | any(2) << 11 | any(2) << 10 | any(8)); break;
			default: put(any(3) ? 0x4E71 : any(0x4000) + 0x4000); break;
			}
		}
	}
	put(0x6000), put(0u - (length - 1) * 2);
	for (unsigned n = 0; n < jumped; n++) {
		uint32_t const from = jumps[n][0], target = starts[any(count)];
		if (jumps[n][1]) {
			uint32_t const whole = base + target * 2;
			to[from + 1] = (uint16_t) (whole >> 16), to[from + 2] = (uint16_t) whole;
		} else {
			to[from + 1] = (uint16_t) ((target - from - 1) * 2);
		}
	}
}

static unsigned codes(const struct M68020* c) {
	return (c->x & 1) << 4 | c->n >> 31 << 3 | (unsigned) !c->z << 2 | c->v >> 31 << 1 | (c->c & 1);
}

static bool differs(unsigned long round, unsigned part) {
	const struct M68020* const a = &side[0].cpu.cpu;
	const struct M68020* const b = &side[1].cpu.cpu;
	bool const cpu = memcmp(a->r, b->r, sizeof(a->r)) || memcmp(a->sp, b->sp, sizeof(a->sp)) || a->pc != b->pc || codes(a) != codes(b) || a->i != b->i || a->s != b->s
		|| a->level != b->level || a->stopped != b->stopped || side[0].cpu.clock != side[1].cpu.clock || side[0].cpu.irq != side[1].cpu.irq;
	bool const asked = side[0].asked != side[1].asked || side[0].noise != side[1].noise, memory = memcmp(&side[0], &side[1], offsetof(struct Side, cpu)) != 0;
	if (!cpu && !asked && !memory) {
		return false;
	}
	printf("apart in round %lu, part %u:%s%s%s\n", round, part, cpu ? " processor" : "", asked ? " what the board was asked" : "", memory ? " memory" : "");
	for (unsigned n = 0; n < 16; n++) {
		if (a->r[n] != b->r[n]) {
			printf(" %c%u: %X, recompiled %X (before %X)\n", n < 8 ? 'd' : 'a', n & 7, a->r[n], b->r[n], before.cpu.cpu.r[n]);
		}
	}
	const uint16_t* const one = (const uint16_t*) (const void*) &side[0];
	const uint16_t* const other = (const uint16_t*) (const void*) &side[1];
	for (size_t n = 0, said = 0; n < offsetof(struct Side, cpu) / 2 && said < 6; n++) {
		if (one[n] != other[n]) {
			printf(" memory %zu + %zX: %X, recompiled %X\n", n / (SIZE / 2), n % (SIZE / 2) * 2, one[n], other[n]);
			said++;
		}
	}
	printf(" pc %X, %X; xnzvc %02X, %02X; clock %lld, %lld; level %u, %u\n", a->pc, b->pc, codes(a), codes(b), (long long) side[0].cpu.clock, (long long) side[1].cpu.clock, a->level, b->level);
	return true;
}

static void run(unsigned n, int64_t until) {
	now = &side[n];
	m20JitOn = n != 0;
	arc68020Run(&now->cpu, &bus[n], until);
}

static void search(int64_t until) {          // the first clocks behind which the two are apart
	uint32_t last[4] = { 0 };
	for (int64_t end = loud ? until : before.cpu.clock + 1; end <= until; end++) {
		for (unsigned n = 0; n < 2; n++) {
			side[n] = before;
			now = &side[n];
			if (n) {
				m20JitLoaded();
			}
			run(n, end);
		}
		if (loud) {
			return;
		} else if (differs(0, 0)) {
			loud = true;
			search(end);
			for (unsigned n = 0; n < 3; n++) {
				uint32_t const at = last[n] & 0xFFFFF;
				const uint16_t* const from = (last[n] & 0x1FFFFF) >= ROM && at < SIZE ? side[0].rom + at / 2 : side[0].code + (at & 0xFFFF) / 2;
				struct M20Inst i;
				m20cDecode((const uint8_t*) from, last[n], &i);
				printf(" %s %X: %04X %04X %04X %04X %04X (kind %u, a length of %u)\n", n ? "before that," : "from", last[n], from[0], from[1], from[2], from[3], from[4], i.kind, i.length);
			}
			return;
		}
		if (last[0] != side[0].cpu.cpu.pc) {
			memmove(last + 1, last, sizeof(last) - sizeof(last[0]));
			last[0] = side[0].cpu.cpu.pc;
		}
	}
	printf(" (not when it is run again by itself)\n");
}

int main(int count, char** args) {
	unsigned long const rounds = count > 1 ? strtoul(args[1], NULL, 0) : 3000;
	uint64_t const seed = count > 2 ? strtoull(args[2], NULL, 0) : 1;
	uint64_t clocks = 0;
	m20Fresh = true;
	unsigned ends = 0;
	for (unsigned n = 0; n < 3; n++) {
		struct Side* const s = &side[n];
		bus[n].readOther = readOther, bus[n].writeOther = writeOther, bus[n].acknowledge = acknowledge;
		arc68020Map(&bus[n], LOW, LOW + SIZE - 1, s->low, s->low), arc68020Map(&bus[n], CODE, CODE + SIZE - 1, s->code, s->code);
		arc68020Map(&bus[n], DATA, DATA + SIZE - 1, s->data, s->data), arc68020Map(&bus[n], HIGH, HIGH + SIZE - 1, s->high, s->high);
		arc68020Map(&bus[n], MIRROR, MIRROR + SIZE - 1, s->data, s->data), arc68020Map(&bus[n], ROM, ROM + SIZE - 1, s->rom, NULL);
	}
	for (unsigned long round = 0; round < rounds; round++) {
		m20PatchAll = round & 1;
		state = (seed + round) * 0x9E3779B97F4A7C15ull | 1;
		any(2), any(2);
		struct Side* const s = &side[0];
		memset(s, 0, sizeof(*s));
		program(s->code, CODE), program(s->rom, ROM);
		for (unsigned n = 0; n < SIZE / 2; n += 2) {
			uint32_t const v = any(3) ? place() : number(), handler = HIGH + 0x8000 + (n / 2 & 7) * 16;
			s->data[n] = (uint16_t) (v >> 16), s->data[n + 1] = (uint16_t) v;
			s->low[n] = (uint16_t) (handler >> 16), s->low[n + 1] = (uint16_t) handler;
		}
		for (unsigned n = 0; n < 8; n++) {    // each interrupt or trap counts, and returns, to somewhere in the program where it came of an instruction
			static const uint16_t handler[] = { 0x52B8, 0x7000, 0x4E73 };
			memcpy(s->high + 0x4000 + n * 8, handler, sizeof(handler));
		}
		arc68020Power(&s->cpu, &bus[0]);
		struct M68020* const c = &s->cpu.cpu;
		for (unsigned n = 0; n < 16; n++) {
			c->r[n] = n >= 8 ? place() : any(3) ? number() : any(64);
		}
		c->r[15] = HIGH + 0x4000 + (any(3) ? 0 : 2), c->sp[0] = HIGH + 0x5000;
		c->i = (uint8_t) any(6), c->pc = any(2) ? CODE : ROM, c->held = 1;
		s->noise = any(1 << 30);
		side[1] = side[0];
		unsigned const parts = 4 + any(20);
		int64_t until = s->cpu.clock;
		for (unsigned part = 0; part < parts; part++) {
			until += any(4) ? any(6000) : any(100);
			before = side[0];
			if (any(6) == 0) {
				before.cpu.irq = (uint8_t) any(7);
			}
			for (unsigned n = 8; n < 15; n++) {   // the pointers are lost soon
				if (any(3) == 0) {
					before.cpu.cpu.r[n] = place();
				}
			}
			uint32_t const pc = before.cpu.cpu.pc & 0xFFFFFF;
			if (any(3) == 0 || pc & 1 || !((pc >= CODE && pc < CODE + 0x1000) || (pc >= ROM && pc < ROM + 0x1000)) || before.cpu.cpu.stopped || before.cpu.cpu.halted) {
				ends++;
				before.cpu.cpu.pc = any(2) ? CODE : ROM, before.cpu.cpu.r[15] = HIGH + 0x4000 + any(2) * 2;
				before.cpu.cpu.stopped = before.cpu.cpu.halted = before.cpu.cpu.slow = before.cpu.cpu.t1 = before.cpu.cpu.t0 = 0;
			}
			before.cpu.cpu.held = 1;
			bool const loaded = any(16) == 0;
			for (unsigned n = 0; n < 3; n++) {
				side[n] = before;
				if (n && loaded) {
					m20JitLoaded();
				}
				run(n, until);
			}
			if (memcmp(&side[1], &side[2], offsetof(struct Side, cpu)) || memcmp(side[1].cpu.cpu.r, side[2].cpu.cpu.r, 64) || side[1].cpu.clock != side[2].cpu.clock) {
				printf("the two that are recompiled are apart in round %lu, part %u\n", round, part);
				return 1;
			}
			if (differs(round, part)) {
				search(until);
				return 1;
			}
		}
		clocks += (uint64_t) side[0].cpu.clock;
	}
	printf("m20jit: %lu programs the same, %llu clocks; put back on the way %u times\n", rounds * 2, (unsigned long long) clocks, ends);
	return 0;
}
