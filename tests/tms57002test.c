/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The TMS57002's list, worked out ahead of a program, against its plain run(): random programs, with some made of what real ones use. Both must leave
// the same state and the same memory outside after every sample.

#include "../src/tms57002.c"

#include <stdio.h>
#include <stdlib.h>

enum { MEMORY = 0x40000, SAMPLES = 40 };

static uint32_t rnd(void) {
	static uint64_t x = UINT64_C(88172645463325252);
	x ^= x << 13, x ^= x >> 7, x ^= x << 17;
	return (uint32_t) (x >> 16);
}

static void plain(struct Tms57002* p, uint8_t* memory, unsigned steps, const int32_t in[4]) {  // tms57002Sample() without the list
	for (unsigned i = 0; i < 4; i++) {
		p->in[i] = (uint32_t) in[i] & 0xFFFFFF;
	}
	p->pc = p->ca = p->id = 0;
	if (!(p->st0 & INCS)) {
		p->ba0--, p->ba1++;
	}
	p->xba = (p->xba - 1) & 0x7FFFF;
	p->st1 &= ~(uint32_t) (AOV | MOV);
	p->sti &= ~(uint32_t) IDLE;
	run(p, memory, MEMORY, steps);
}

static uint32_t instruction(unsigned others) {  // one of the list's, or with one chance in others any
	static uint8_t const calculations[] = { 0, 0, 0x21, 0x24, 0x28, 0x29, 0x30, 0x31, 0x33, 0x34, 0x35, 0x38, 0x39 };
	static uint8_t const moves[] = { 0, 3, 5, 6, 7, 0x0F, 0x10, 0x13, 0x20, 0x23, 0x3C, 0x3D, 0x40, 0x41, 0x44, 0x45, 0x48, 0x49, 0x4A, 0x51, 0x55,
		0x58, 0x59, 0x5A, 0x5B, 0x60, 0x61, 0x62, 0x63, 0x68, 0x69, 0x6A, 0x6B, 0x6C };
	if (rnd() % others == 0) {
		return rnd() & 1 ? rnd() & 0xFFFFFF : 0xFC0000 | (rnd() & 0x3FFFF);
	}
	return (uint32_t) calculations[rnd() % sizeof(calculations)] << 18 | (uint32_t) moves[rnd() % sizeof(moves)] << 11 | (rnd() & 0x7FF);
}

int main(int argc, char** argv) {
	static struct Tms57002 a, b;
	static uint8_t ma[MEMORY], mb[MEMORY];
	int const programs = argc > 1 ? atoi(argv[1]) : 1500;
	unsigned long long ahead = 0;
	for (int t = 0; t < programs; t++) {
		unsigned const steps = rnd() % 4 ? 250 : 1 + rnd() % 300, others = rnd() & 1 ? 1000 : 60;
		tms57002Power(&a);
		for (unsigned i = 0; i < 256; i++) {
			a.program[i] = instruction(others);
			a.c[i] = rnd(), a.d0[i] = rnd() & 0xFFFFFF, a.d1[i & 31] = rnd() & 0xFFFFFF;
		}
		a.st0 = rnd() & 1 ? 0x01C6BA : rnd() & 0xFFFFFF, a.st1 = rnd() & 0xFFFFFF;
		a.macc = (int64_t) ((uint64_t) rnd() << 32 | rnd()) >> 12, a.maccWrite = (int64_t) rnd() << 15;
		for (unsigned i = 0; i < MEMORY; i++) {
			ma[i] = (uint8_t) rnd();
		}
		memcpy(mb, ma, MEMORY);
		b = a;
		for (int n = 0; n < SAMPLES; n++) {
			int32_t in[4], out[4];
			for (unsigned i = 0; i < 4; i++) {
				in[i] = (int32_t) rnd() >> 8;
			}
			if (rnd() % 16 == 0) {  // a coefficient changes
				a.updates[a.updateHead] = b.updates[b.updateHead] = rnd();
				a.updateHead = b.updateHead = (uint8_t) ((a.updateHead + 1) % TMS57002_UPDATES);
				a.updateAt = b.updateAt = (uint8_t) rnd();
			}
			if (rnd() % 20 == 0) {  // or the program, as a loaded state may do
				unsigned const at = rnd() & 0xFF;
				a.program[at] = b.program[at] = instruction(others);
				tms57002Loaded(&a), tms57002Loaded(&b);
			}
			tms57002Sample(&a, ma, MEMORY, steps, in, out);
			plain(&b, mb, steps, in);
			ahead += plan.count;
			if (memcmp(&a, &b, sizeof(a)) != 0 || memcmp(ma, mb, MEMORY) != 0) {
				printf("program %d, sample %d: the list (%u of %u instructions) leaves something else\n", t, n, plan.count, steps);
				return 1;
			}
		}
	}
	unsigned const each = programs > 0 ? (unsigned) (ahead / ((unsigned long long) programs * SAMPLES)) : 0;
	printf("%d programs of %d samples, %u instructions ahead on average: all the same\n", programs, SAMPLES, each);
	return each < 50;  // (a list that is never used would pass otherwise)
}
