/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The V60's recompiler against the processor itself: random programs, with the same registers, flags, memory and clock behind each run, and the board asked
// the same at the same times. v60jittest [ROUNDS [SEED [70]]]

#include "../src/cpuv60.h"
#include "../src/v60jit.h"

#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { CODE = 0x10000, DATA = 0x20000, IO = 0x30000, HIGH = 0x40000, ROM = 0x100000, MIRROR = 0x420000, SIZE = 0x10000, MOST = 160 };

static uint64_t state;
static uint32_t any(uint32_t below) {
	state ^= state << 13, state ^= state >> 7, state ^= state << 17;
	return (uint32_t) (state >> 20) % below;
}

struct Side {
	uint8_t low[SIZE], code[SIZE], data[SIZE], high[SIZE], rom[SIZE];
	struct ArcV60 cpu;
	uint64_t asked;
	uint32_t noise;
	bool line;
} side[3];                   // (the third is recompiled as well: two processors take turns)
static struct Side* now;
static struct ArcV60Bus bus60[3];
static struct ArcV70Bus bus70[3];
static bool wide;

static bool loud;
static void told(uint64_t v) {
	if (loud) {
		printf("  %u at %lld: %llX\n", (unsigned) (now - side), (long long) (wide ? arcV70Now() : arcV60Now()), (unsigned long long) v);
	}
	now->asked = (now->asked ^ v) * 0x100000001B3ull + (uint64_t) (wide ? arcV70Now() : arcV60Now());
	now->noise = now->noise * 1103515245 + 12345;
}

static void ask(bool line) {
	now->line = line;
	(wide ? arcV70Irq : arcV60Irq)(&now->cpu, line);
}

static uint16_t readOther(uint32_t a, uint16_t mask) {
	told((uint64_t) a << 16 | mask);
	return (uint16_t) (now->noise >> 12);
}

static void writeOther(uint32_t a, uint16_t data, uint16_t mask) {
	told(((uint64_t) a << 32 | (uint32_t) data << 16 | mask) ^ 1ull << 63);
	unsigned const what = now->noise >> 16 & 31;
	if (what < 3) {
		(wide ? arcV70Stop : arcV60Stop)();
	} else if (what < 6) {
		ask(true);
	} else if (what < 12) {
		ask(false);
	}
}

static uint8_t vector(void) {
	told(7);
	ask(false);
	return (uint8_t) (now->noise >> 14 & 7);
}

static void map(uint32_t from, uint8_t* memory, bool write, unsigned n) {
	for (uint32_t i = 0; i < SIZE >> ARC_V60_PAGE; i++) {
		uint32_t const page = (from >> ARC_V60_PAGE) + i;
		uint8_t* const at = memory + ((size_t) i << ARC_V60_PAGE);
		bus60[n].read[page] = bus70[n].read[page] = at;
		bus60[n].write[page] = bus70[n].write[page] = write ? at : NULL;
	}
}

// --- Programs ---

static uint8_t* out;
static uint32_t length;
static void put(uint32_t v, unsigned size) {
	memcpy(out + length, &v, 4);
	length += size;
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

static uint32_t place(void) {                // somewhere worth a look
	static const uint32_t at[] = { DATA, DATA, DATA, MIRROR, IO, HIGH, ROM, CODE };
	uint32_t const by = any(12) ? any(0x400) * (any(8) ? 4 : 1) : 0xFF8 + any(16) + any(4) * 0x1000;
	return at[any(8)] + by;
}

static unsigned pointer(void) {
	return 16 + any(8);
}

// An operand: gives its extra bit. kind: 0 anything, 1 no number, 2 only an address
static bool operand(unsigned size, unsigned kind, uint32_t pc) {
	(void) pc;
	switch (any(kind == 0 ? 22 : 19)) {
	case 0: case 1: case 2: case 3: case 4: case 5:
		if (kind < 2) {
			put(0x60 | any(any(4) ? 14 : 32), 1);
			return true;
		}
		// Fall through.
	case 6: case 7: put(0x60 | pointer(), 1); return false;
	case 8: put(0x00 | pointer(), 1), put(any(256), 1); return false;
	case 9: put(0x20 | pointer(), 1), put(any(0x300), 2); return false;
	case 10: put(0x40 | pointer(), 1), put(any(0x1000), 4); return false;
	case 11: put(0x80 | pointer(), 1); return true;
	case 12: put(0xA0 | pointer(), 1); return true;
	case 13: put(0xF3, 1), put(place(), 4); return false;
	case 14: put(0xF1, 1), put(any(0x800), 2); return false;
	case 15: {                                // index
		put(0xC0 | (8 + any(2)), 1);
		unsigned const mode = any(4);
		put(mode << 5 | pointer(), 1);
		if (mode < 3) {
			put(any(0x7F), 1u << mode);
			out[length - (1u << mode)] &= 0x7F;
		}
		return true;
	}
	case 16: put(0xC0 | (8 + any(2)), 1), put(0x13, 1), put(place(), 4); return true;
	case 17: put(0x80 + 0x60 + 0, 1), length--, put(0x80 | pointer(), 1), put(any(64) * 4, 1); return false;  // through a pointer in memory
	case 18: put(any(32) & 0x1F ? 0x00 | pointer() : 0x60, 1), out[length - 1] |= 0; if ((out[length - 1] & 0x60) == 0x60) { return true; } put(any(64) * 4, 1), put(any(256), 1); return true;
	case 19: case 20: put(0xE0 | any(16), 1); return false;
	default: put(0xF4, 1), put(number(), size); return false;
	}
}

static void two(unsigned op, unsigned from, unsigned size, unsigned kindA, unsigned kindB) {
	uint32_t const pc = length;
	put(op, 1);
	uint32_t const how = length++;
	if (any(2) && kindB != 2 && kindA != 2) {
		bool const second = any(2) || kindA == 2;  // the register is the second one
		unsigned const reg = any(any(4) ? 14 : 29);
		bool const more = operand(second ? from : size, second ? kindA : kindB, pc);
		out[how] = (uint8_t) (reg | (second ? 0x20 : 0) | (more ? 0x40 : 0));
	} else {
		bool const a = operand(from, kindA, pc), b = operand(size, kindB, pc);
		out[how] = (uint8_t) (0x80 | (a ? 0x40 : 0) | (b ? 0x20 : 0));
	}
}

static void one(unsigned op, unsigned size, unsigned kind) {
	uint32_t const at = length;
	put(op, 1);
	out[at] |= operand(size, kind, at);
}

static void program(uint8_t* to) {
	static const uint8_t ops[] = { 0x80, 0x82, 0x84, 0x88, 0x8A, 0x8C, 0xA0, 0xA2, 0xA4, 0xA8, 0xAA, 0xAC, 0xB0, 0xB2, 0xB4, 0xB8, 0xBA, 0xBC,
		0x81, 0x83, 0x85, 0x91, 0x93, 0x95, 0x90, 0x92, 0x94, 0x98, 0x9A, 0x9C, 0xB8, 0xBA, 0xBC, 0xA8, 0xAA, 0xAC };
	static const uint8_t moves[][3] = { { 0x09, 1, 1 }, { 0x1B, 2, 2 }, { 0x2D, 4, 4 }, { 0x0A, 1, 2 }, { 0x0B, 1, 2 }, { 0x0C, 1, 4 }, { 0x0D, 1, 4 }, { 0x1C, 2, 4 }, { 0x1D, 2, 4 },
		{ 0x09, 1, 1 }, { 0x1B, 2, 2 }, { 0x2D, 4, 4 }, { 0x38, 1, 1 }, { 0x3A, 2, 2 }, { 0x3C, 4, 4 }, { 0x39, 1, 1 }, { 0x3B, 2, 2 }, { 0x3D, 4, 4 } };
	static const uint8_t bits[] = { 0x87, 0x97, 0xA7, 0xB7, 0x87 };
	uint32_t starts[MOST + 1], jumps[MOST][2], count = 0, jumped = 0, far = 0;
	out = to, length = 0;
	unsigned const most = 8 + any(MOST - 20);
	while (count < most) {
		starts[count++] = length;
		uint32_t const at = length;
		switch (any(24)) {
		case 0: case 1: case 2: case 3: case 4: case 5: {
			unsigned const op = ops[any(sizeof(ops))], size = 1u << (op >> 1 & 3);
			two(op, size, size, 0, op >= 0xB8 ? 0 : 1);
			break;
		}
		case 6: case 7: case 8: case 9: case 10: {
			const uint8_t* const m = moves[any(sizeof(moves) / 3)];
			two(m[0], m[1], m[2], 0, 1);
			break;
		}
		case 11: { unsigned const n = any(3); two(0x40 + 2 * n, 1u << n, 4, 2, 1); break; }
		case 12: {                            // shifts and turns, mostly by a number
			static const uint8_t shifts[] = { 0xA9, 0xAB, 0xAD, 0xB9, 0xBB, 0xBD, 0x89, 0x8B, 0x8D, 0x99, 0x9B, 0x9D };
			unsigned const op = shifts[any(12)], size = 1u << (op >> 1 & 3);
			if (any(5)) {
				put(op, 1);
				uint32_t const how = length++;
				put(0xF4, 1), put(any(12) ? any(2 * 8 * size + 1) - 8 * size : any(256), 1);
				out[how] = (uint8_t) (0x80 | (operand(size, 1, at) ? 0x20 : 0));
			} else {
				two(op, 1, size, 0, 1);
			}
			break;
		}
		case 13: { unsigned const op = bits[any(5)]; two(op, 4, 4, 0, op == 0x87 ? 0 : 1); break; }
		case 14: case 15: { unsigned const n = any(3); one((any(2) ? 0xD0 : 0xD8) + 2 * n, 1u << n, 1); break; }
		case 16: { unsigned const n = any(3); one(0xF0 + 2 * n, 1u << n, 0); break; }
		case 17:
			if (any(2)) {
				one(0xEE, 4, 0);
			} else {
				one(0xE6, 4, 1);
			}
			break;
		case 18:
			if (any(3) == 0) {
				put(any(2) ? 0xEC : 0xE4, 1), put(0xF4, 1), put(any(0x4000), 4);
			} else {
				put(any(2) ? 0xCA : 0xCD, 1);
			}
			break;
		case 19: case 20: case 21:
			jumps[jumped][0] = at, jumps[jumped++][1] = 2;
			put(0x70 | (any(8) ? any(16) == 11 ? 10 : any(10) : any(11)), 1), put(0, 2);
			break;
		case 22:
			jumps[jumped][0] = at, jumps[jumped++][1] = 2;
			if (any(3)) {
				put(any(2) ? 0xC6 : 0xC7, 1), put(any(8) << 5 | any(14), 1), put(0, 2);
			} else {
				put(0x48, 1), put(0, 2);
			}
			break;
		default:
			if (any(2)) {                     // to a place that is known, or by a register
				far++;
				put(any(2) ? 0xD6 : 0xE8, 1), put(0xF3, 1), put(0, 4);
				jumps[jumped][0] = at, jumps[jumped++][1] = 4;
			} else {
				put(any(3) ? 0xCC + 1 : any(256), 1);
			}
			break;
		}
	}
	put(0x7A, 1), put(0u - (length - 1), 2);
	for (unsigned n = 0; n < jumped; n++) {
		uint32_t const from = jumps[n][0], target = starts[any(count)];
		if (jumps[n][1] == 4) {
			uint32_t const whole = (any(2) ? CODE : ROM) + target;
			memcpy(to + from + 2, &whole, 4);
		} else {
			uint16_t const by = (uint16_t) (target - from);
			memcpy(to + from + (to[from] == 0xC6 || to[from] == 0xC7 ? 2 : 1), &by, 2);
		}
	}
}

static uint32_t programs;
static bool differs(uint64_t round, unsigned part) {
	const struct Side* const a = &side[0];
	const struct Side* const b = &side[1];
	bool const cpu = memcmp(&a->cpu, &b->cpu, sizeof(a->cpu)) != 0, asked = a->asked != b->asked || a->noise != b->noise;
	bool const memory = memcmp(a->low, b->low, offsetof(struct Side, cpu)) != 0;
	if (!cpu && !asked && !memory) {
		return false;
	}
	printf("apart in round %llu, part %u:%s%s%s\n", (unsigned long long) round, part, cpu ? " processor" : "", asked ? " what the board was asked" : "", memory ? " memory" : "");
	for (unsigned n = 0; n < V60_REGS; n++) {
		if (a->cpu.cpu.reg[n] != b->cpu.cpu.reg[n]) {
			printf(" r%u: %X, recompiled %X\n", n, a->cpu.cpu.reg[n], b->cpu.cpu.reg[n]);
		}
	}
	for (size_t n = 0, told = 0; n < offsetof(struct Side, cpu) && told < 6; n++) {
		if (a->low[n] != b->low[n]) {
			printf(" memory %zu + %zX: %X, recompiled %X\n", n / SIZE, n % SIZE, a->low[n], b->low[n]);
			told++;
		}
	}
	printf(" flags %d%d%d%d, recompiled %d%d%d%d; clock %lld, %lld; dead %d %d\n", a->cpu.cpu.flags.CY, a->cpu.cpu.flags.OV, a->cpu.cpu.flags.S, a->cpu.cpu.flags.Z,
		b->cpu.cpu.flags.CY, b->cpu.cpu.flags.OV, b->cpu.cpu.flags.S, b->cpu.cpu.flags.Z, (long long) a->cpu.clock, (long long) b->cpu.clock, a->cpu.dead, b->cpu.dead);
	return true;
}

static void run(unsigned n, int64_t until) {
	now = &side[n];
	v60JitOn = n != 0;
	if (wide) {
		arcV70Run(&now->cpu, &bus70[n], until);
	} else {
		arcV60Run(&now->cpu, &bus60[n], until);
	}
}

// The first instruction of a part behind which the two are apart
static struct Side before;
static void search(int64_t until, bool line, uint32_t change, uint32_t to) {
	uint32_t last[4] = { 0 };
	for (int64_t end = loud ? until : before.cpu.clock + 8; end <= until; end += 8) {
		for (unsigned n = 0; n < 2; n++) {
			side[n] = before;
			now = &side[n];
			if (line) {
				ask(true);
			}
			if (change) {
				now->code[change] = (uint8_t) to, now->rom[change] = (uint8_t) to;
			}
			if (n) {
				arcV60Loaded();
			}
			run(n, end);
		}
		if (loud) {
			return;
		} else if (differs(0, 0)) {
			loud = true;
			search(end, line, change, to);
			printf(" from %X (before: %X, %X, %X):", last[0], last[1], last[2], last[3]);
			uint32_t const at = last[0] & 0xFFFFF;
			const uint8_t* const from = (last[0] & 0x1FFFFF) >= ROM && at < SIZE ? side[0].rom + at : side[0].code + (at & 0xFFFF);
			for (unsigned k = 0; k < 60 && (at & 0xFFFF) + k < SIZE; k++) {
				printf(" %02X", from[k]);
			}
			printf("\n");
			return;
		}
		memmove(last + 1, last, sizeof(last) - sizeof(last[0]));
		last[0] = side[0].cpu.cpu.reg[V60_PC];
	}
	printf(" (not when it is run again by itself)\n");
}

int main(int count, char** args) {
	unsigned long const rounds = count > 1 ? strtoul(args[1], NULL, 0) : 3000;
	uint64_t const seed = count > 2 ? strtoull(args[2], NULL, 0) : 1;
	bool const only = count > 3;
	unsigned dead = 0;
	uint64_t clocks = 0;
	for (unsigned n = 0; n < 3; n++) {
		bus60[n].readOther = bus70[n].readOther = readOther, bus60[n].writeOther = bus70[n].writeOther = writeOther, bus60[n].vector = bus70[n].vector = vector;
		map(0, side[n].low, true, n), map(CODE, side[n].code, true, n), map(DATA, side[n].data, true, n), map(HIGH, side[n].high, true, n);
		map(MIRROR, side[n].data, true, n), map(ROM, side[n].rom, false, n);
	}
	for (unsigned long round = 0; round < rounds; round++) {
		state = (seed + round) * 0x9E3779B97F4A7C15ull | 1;
		any(2), any(2);
		wide = only || any(3) == 0;
		struct Side* const s = &side[0];
		memset(s, 0, sizeof(*s));
		program(s->code), program(s->rom);
		programs += 2;
		for (unsigned n = 0; n < SIZE; n += 4) {
			uint32_t const v = any(3) ? place() : number(), handler = HIGH + 0x8000 + (n / 4 & 7) * 16;
			memcpy(s->data + n, &v, 4);
			memcpy(s->low + n, &handler, 4);
		}
		for (unsigned n = 0; n < 8; n++) {   // each interrupt counts, and returns
			static const uint8_t handler[] = { 0xDC, 0xF3, 0, 0, 4, 0, 0xFA, 0xE0, 0xCD };
			memcpy(s->high + 0x8000 + n * 16, handler, sizeof(handler));
		}
		(wide ? arcV70Power : arcV60Power)(&s->cpu, wide);
		for (unsigned n = 0; n < 32; n++) {
			s->cpu.cpu.reg[n] = n >= 16 && n < 24 ? place() : n == 8 || n == 9 ? any(64) : number();
		}
		s->cpu.cpu.reg[V60_SP] = HIGH + 0x4000 + (any(8) ? 0 : any(4));
		s->cpu.cpu.reg[V60_ISP] = HIGH + 0x6000, s->cpu.cpu.reg[V60_L0SP] = HIGH + 0x7000;
		s->cpu.cpu.reg[V60_SBR] = 0;
		s->cpu.cpu.reg[V60_PSW] = any(3) ? 0x10040000 : 0x10000000;
		s->cpu.cpu.reg[V60_PC] = any(2) ? CODE : ROM;
		s->noise = any(1 << 30);
		side[1] = side[2] = side[0];
		unsigned const parts = 4 + any(20);
		int64_t until = 0;
		for (unsigned part = 0; part < parts; part++) {
			until += any(4) ? any(6000) : any(100);
			bool const line = any(6) == 0;
			uint32_t const change = any(16) ? 0 : 1 + any(0x200), to = any(256);
			before = side[0];
			for (unsigned n = 0; n < 3; n++) {
				now = &side[n];
				if (line) {
					ask(true);
				}
				if (change) {                 // as a state that is loaded would
					now->code[change] = (uint8_t) to, now->rom[change] = (uint8_t) to;
					if (n) {
						arcV60Loaded();
					}
				}
				run(n, until);
			}
			if (memcmp(&side[1], &side[2], sizeof(side[1]))) {
				printf("the two that are recompiled are apart in round %lu, part %u\n", round, part);
				return 1;
			}
			if (differs(round, part)) {
				search(until, line, change, to);
				return 1;
			}
			if (side[0].cpu.dead) {
				dead++;
				break;
			}
			for (unsigned n = 16; n < 24; n++) {  // the pointers are lost soon
				if (any(3) == 0) {
					side[0].cpu.cpu.reg[n] = side[1].cpu.cpu.reg[n] = side[2].cpu.cpu.reg[n] = place();
				}
			}
			if (any(3) == 0) {
				side[0].cpu.cpu.reg[V60_PC] = side[1].cpu.cpu.reg[V60_PC] = side[2].cpu.cpu.reg[V60_PC] = any(2) ? CODE : ROM;
				side[0].cpu.cpu.reg[V60_SP] = side[1].cpu.cpu.reg[V60_SP] = side[2].cpu.cpu.reg[V60_SP] = HIGH + 0x4000;
			}
		}
		clocks += (uint64_t) side[0].cpu.clock;
	}
	printf("v60jit: %u programs the same, %llu instructions; %u of them met one that there isn't\n", programs, (unsigned long long) clocks / 8, dead);
	return 0;
}
