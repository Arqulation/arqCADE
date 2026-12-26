/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// Random programs for the ES5510, by its recompiler and by the exact processor: the whole chip has to be the same after every sample.
//
// es5510jittest [programs [times]]: with `times`, how long a sample takes either way too

#include "../src/es5510jit.h"

#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static uint64_t seed = 88172645463325252u;
static uint32_t roll(uint32_t n) {
	seed ^= seed << 13, seed ^= seed >> 7, seed ^= seed << 17;
	return (uint32_t) (seed >> 16) % n;
}

static struct Es5510 one, two;
static unsigned rare;                       // how seldom a register is one that changes what compiled code counts on

static void write(unsigned n, uint32_t v) {
	es5510Write(&one, n, (uint8_t) v), es5510Write(&two, n, (uint8_t) v);
}

static uint8_t place(void) {
	unsigned const n = roll(5) ? roll(40) : roll(4) ? 234 + roll(22) : roll(256);
	return (uint8_t) ((n == 244 || n == 249) && roll(rare) ? 255 : n);
}

static void instruction(unsigned at, bool last) {
	unsigned const op = last ? 15 : roll(150) ? roll(15) : 15;
	uint8_t const bytes[6] = { place(), place(), place(), place(), (uint8_t) (op << 4 | roll(16)),
		(uint8_t) ((roll(5) ? 0 : 128) | roll(2) << 6 | (roll(3) ? roll(2) : roll(8)) << 3 | roll(8)) };
	for (unsigned i = 0; i < 6; i++) {
		write(3 + i, bytes[i]);
	}
	write(0xC0, at);
}

static void value(unsigned at, uint32_t v) {
	write(0, v >> 16), write(1, v >> 8), write(2, v), write(0xA0, at);
}

static uint32_t number(void) {
	return roll(3) ? roll(1 << 24) : roll(2) ? roll(4096) : 0xFFFFFF - roll(4096);
}

static double now(void) {
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (double) t.tv_sec + (double) t.tv_nsec / 1e9;
}

int main(int argc, char** argv) {
	unsigned const all = argc > 1 ? (unsigned) atoi(argv[1]) : 600;
	es5510JitAfter = 1;
	es5510Power(&one), es5510Power(&two);
	for (unsigned p = 0; p < all; p++) {
		rare = roll(3) ? 1000 : 2;
		unsigned const steps = roll(3) ? 160 : 1 + roll(160);
		for (unsigned i = 0; i < steps; i++) {
			instruction(i, i == steps - 1 && roll(8));
		}
		for (unsigned i = 0; i < 256; i++) {
			if (roll(3)) {
				value(i, number());
			}
		}
		value(244, roll(3) ? 0x0FFFu >> roll(12) : number());
		for (unsigned k = 0; k < 24; k++) {
			int16_t in[6], a[2], b[2];
			for (unsigned i = 0; i < 6; i++) {
				in[i] = (int16_t) roll(65536);
			}
			if (!roll(6)) {
				value(roll(256), number());
			}
			if (!roll(30)) {
				instruction(roll(steps), false);
			}
			if (!roll(30)) {
				es5510Loaded(&one), es5510Loaded(&two);
			}
			es5510JitOn = true;
			es5510Sample(&one, in, a);
			es5510JitOn = false;
			es5510Sample(&two, in, b);
			if (memcmp(&one, &two, sizeof(one)) || a[0] != b[0] || a[1] != b[1]) {
				size_t i = 0;
				while (i < sizeof(one) && ((const uint8_t*) &one)[i] == ((const uint8_t*) &two)[i]) {
					i++;
				}
				printf("program %u, sample %u: apart from byte %zu on (register %zu; the program is from %zu, the sum from %zu)\n", p, k, i, i / 4, offsetof(struct Es5510, program),
					offsetof(struct Es5510, sum));
				return 1;
			}
		}
	}
	printf("%u programs: passed\n", all);
	if (argc > 2) {
		int16_t const in[6] = { 100, -2000, 3000, 44, 5, -6 };
		int16_t out[2];
		double best[2] = { 1e9, 1e9 };
		rare = 1000;
		for (unsigned i = 0; i < 160; i++) {
			do {
				instruction(i, i == 159);
			} while (i < 159 && (one.program[i] >> 12 & 15) == 15);
		}
		for (unsigned turn = 0; turn < 10; turn++) {
			for (unsigned way = 0; way < 2; way++) {
				es5510JitOn = way;
				double const from = now();
				for (unsigned k = 0; k < 20000; k++) {
					es5510Sample(&one, in, out);
				}
				double const took = now() - from;
				best[way] = took < best[way] ? took : best[way];
			}
		}
		printf("a sample: compiled %.0f ns, exact %.0f ns\n", best[1] / 20000 * 1e9, best[0] / 20000 * 1e9);
	}
	return 0;
}
