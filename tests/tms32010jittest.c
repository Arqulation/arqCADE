/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// Random programs for the TMS32010, by its recompiler and by the exact processor: the whole chip and what its board has seen have to be the same after
// every stretch.
//
// tms32010jittest [programs [times]]: with `times`, how long both take too

#include "../src/tms32010jit.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static uint64_t seed = 88172645463325252u;
static uint32_t roll(uint32_t n) {
	seed ^= seed << 13, seed ^= seed >> 7, seed ^= seed << 17;
	return (uint32_t) (seed >> 16) % n;
}

static struct Tms32010 chips[2];
static struct Board {
	uint32_t asked, told;
	uint64_t when;
} boards[2];
static unsigned now;                        // which of them runs
static unsigned rare;                       // how seldom the board interferes

static void meddle(struct Board* b) {
	b->when = b->when * 31 + (uint64_t) chips[now].clock;
	if (rare && b->asked % rare == 0) {
		b->asked & 1024 ? tms32010Stop(&chips[now]) : tms32010Interrupt(&chips[now]);
	}
}

static uint16_t in(unsigned port) {
	struct Board* const b = &boards[now];
	b->asked++;
	meddle(b);
	return (uint16_t) (b->asked * 40503u + port);
}

static void out(unsigned port, uint16_t data) {
	struct Board* const b = &boards[now];
	b->asked++, b->told = b->told * 31 + port * 65536 + data;
	meddle(b);
}

static bool bio(void) {
	struct Board* const b = &boards[now];
	b->asked++;
	meddle(b);
	return b->asked * 2654435761u >> 31;
}

static uint16_t word(void) {
	static const uint8_t common[] = { 0x00, 0x05, 0x10, 0x20, 0x2F, 0x30, 0x31, 0x38, 0x39, 0x41, 0x4B, 0x50, 0x58, 0x5C, 0x60, 0x61, 0x62, 0x63, 0x65, 0x66, 0x68,
		0x69, 0x6A, 0x6B, 0x6C, 0x6D, 0x6E, 0x70, 0x71, 0x78, 0x79, 0x7A, 0x7E, 0x7F, 0x7F, 0x7F, 0x80, 0x9F };
	return (uint16_t) (roll(12) ? common[roll(sizeof(common))] << 8 | roll(256) : roll(65536));
}

static double seconds(void) {
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (double) t.tv_sec + (double) t.tv_nsec / 1e9;
}

int main(int argc, char** argv) {
	unsigned const all = argc > 1 ? (unsigned) atoi(argv[1]) : 1500;
	static uint16_t program[4096];
	double took[2] = { 0 };
	for (unsigned n = 0; n < all; n++) {
		unsigned const used = roll(3) ? 64 + roll(400) : 4096;
		for (unsigned i = 0; i < 4096; i++) {
			program[i] = word();
		}
		for (unsigned i = 4 + roll(12); i < used; i += 2 + roll(24)) {     // branches, mostly to where there is something
			program[i] = (uint16_t) ((0xF4 + roll(12)) << 8), program[(i + 1) & 4095] = (uint16_t) (roll(60) ? roll(used) : roll(65536));
		}
		struct Tms32010Bus const bus = { .program = program, .mask = 4095, .words = roll(3) ? 256 : 144, .in = roll(20) ? in : NULL, .out = roll(20) ? out : NULL, .bio = bio };
		tms32010Power(&chips[0]);
		for (unsigned i = 0; i < 256; i++) {
			chips[0].ram[i] = (uint16_t) (roll(4) ? roll(65536) : roll(2) ? 0x8000 : 0x7FFF);
		}
		chips[0].held = 0, chips[0].acc = (uint32_t) seed, rare = roll(3) ? 0 : 50 + roll(200);
		chips[1] = chips[0], boards[1] = boards[0];
		for (unsigned part = 0; part < 120; part++) {
			int64_t const until = chips[0].clock + (roll(3) ? roll(60) : roll(5000));
			for (now = 0; now < 2; now++) {
				tms32010JitOn = now;
				double const from = seconds();
				tms32010Run(&chips[now], &bus, until);
				took[now] += seconds() - from;
			}
			if (memcmp(&chips[0], &chips[1], sizeof(chips[0])) || memcmp(&boards[0], &boards[1], sizeof(boards[0]))) {
				const struct Tms32010 *const a = &chips[0], *const b = &chips[1];
				printf("program %u, stretch %u: they differ. pc %X %X, clock %lld %lld, acc %X %X, product %X %X, status %X %X, ar %X %X and %X %X, puts %d %d, ram %s\n", n, part, a->pc,
					b->pc, (long long) a->clock, (long long) b->clock, a->acc, b->acc, a->product, b->product, a->status, b->status, a->ar[0], b->ar[0], a->ar[1], b->ar[1],
					a->puts, b->puts, memcmp(a->ram, b->ram, sizeof(a->ram)) ? "differs" : "same");
				return 1;
			}
			if (roll(3) == 0) {
				chips[0].asks = chips[1].asks = 0;
			}
		}
	}
	printf("%u programs: passed\n", all);
	if (argc > 2) {
		printf("exact %.3f s, compiled %.3f s\n", took[0], took[1]);
	}
	return 0;
}
