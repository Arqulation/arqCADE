/* Copyright (c) Aaron Giles, Couriersud, Robbbert, Stephane Humbert
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After the circuit in MAME's galaxian/nl_konami.cpp (CC0-1.0) and how galaxian.cpp uses it (BSD-3-Clause). */

#include "konamifilter.h"

#include <string.h>

// An output: 5 V, its own resistance, 1000 ohms, and a node. From there 5000 ohms to the amplifier, whose input stays at 0 V, and for each capacitor
// a switch, of 270 ohms when it is closed. Every step of a PSG is one of the trapezoidal rule for the two capacitors.
enum { ONE = 1 << 30, VOLT = 1 << 24, SUPPLY = 5, SERIES = 1000, TO_AMPLIFIER = 5000, SWITCH = 270, LEVELS = 16 };
static const uint32_t resistance[LEVELS] = {  // of an output, by its level
	557700046, 528196, 376645, 257310, 176856, 119456, 81126, 49128, 40491, 23760, 16396, 12675, 9343, 7052, 5454, 4266,
};
static struct Way {            // by the switches and the level
	int32_t own;               // the node's voltage with empty capacitors
	int32_t share;             // and how much of a capacitor's adds to it, in 2^-30
	int32_t keeps[2][2];       // a step: how much of each capacitor's voltage is in each's next
	int32_t gets[2];           // and what the supply adds
} ways[4][LEVELS];
static int64_t sums[KONAMI_PSGS][ARC_STREAM_MAX];
static unsigned count[KONAMI_PSGS];

static int64_t times(int64_t a, int64_t b) {
	return (a * b + ONE / 2) >> 30;
}

static int64_t over(int64_t a, int64_t b) {
	return a * ONE / b;
}

void konamiFilterLoad(struct KonamiFilter* k) {
	memset(k, 0, sizeof(*k));
	konamiFilterLoaded();
	// A step's time over what a switch and a capacitor make
	int64_t const pace[2] = { (int64_t) 80000000 * ONE / ((int64_t) 178975 * SWITCH * 22), (int64_t) 800000000 * ONE / ((int64_t) 178975 * SWITCH * 47) };
	int64_t const pico = 1000000000000;
	for (unsigned s = 0; s < 4; s++) {
		for (unsigned level = 0; level < LEVELS; level++) {
			struct Way* const w = &ways[s][level];
			int64_t const from = pico / (resistance[level] + SERIES), closed = pico / SWITCH;
			int64_t const all = from + pico / TO_AMPLIFIER + closed * ((s & 1) + (s >> 1));
			int64_t const own = (int64_t) SUPPLY * VOLT * from / all, share = closed * ONE / all;
			int64_t loses[2], lends[2], keeps[2];
			for (unsigned i = 0; i < 2; i++) {
				bool const on = s >> i & 1;
				loses[i] = on ? times(pace[i], ONE - share) / 2 : 0;
				lends[i] = s == 3 ? times(pace[i], share) / 2 : 0;
				keeps[i] = on ? times(pace[i], own) : 0;
			}
			int64_t const both = times(lends[0], lends[1]), scale = times(ONE + loses[0], ONE + loses[1]) - both;
			w->own = (int32_t) own, w->share = (int32_t) share;
			for (unsigned i = 0; i < 2; i++) {
				w->keeps[i][i] = (int32_t) (over(times(ONE + loses[!i], ONE - loses[i]) + both, scale) - (s >> i & 1 ? 0 : 1));
				w->keeps[i][!i] = (int32_t) over(2 * lends[i], scale);
				w->gets[i] = (int32_t) over(times(ONE + loses[!i], keeps[i]) + times(lends[i], keeps[!i]), scale);
			}
		}
	}
}

void konamiFilterLoaded(void) {
	count[0] = count[1] = 0;
}

static struct {
	struct KonamiFilter* filter;
	unsigned n, have;
	int64_t sum;
} now;

static void take(const uint8_t level[3], unsigned steps) {
	unsigned const switches = now.filter->switches[now.n];
	while (steps) {
		unsigned const part = steps < KONAMI_STEPS - now.have ? steps : KONAMI_STEPS - now.have;
		for (unsigned c = 0; c < 3; c++) {
			unsigned const s = switches >> 2 * c & 3;
			const struct Way* const w = &ways[s][level[c] & 15];
			int32_t* const v = now.filter->charge[now.n][c];
			now.sum += (int64_t) w->own * part;
			for (unsigned i = 0; s && i < part; i++) {
				int32_t const big = v[0], small = v[1];
				if (s & 1) {
					v[0] = (int32_t) (times(big, w->keeps[0][0]) + times(small, w->keeps[0][1]) + w->gets[0]);
				}
				if (s & 2) {
					v[1] = (int32_t) (times(small, w->keeps[1][1]) + times(big, w->keeps[1][0]) + w->gets[1]);
				}
				now.sum += times(((s & 1 ? (int64_t) big + v[0] : 0) + (s & 2 ? (int64_t) small + v[1] : 0)) / 2, w->share);
			}
		}
		now.have += part, steps -= part;
		if (now.have == KONAMI_STEPS) {
			if (count[now.n] < ARC_STREAM_MAX) {
				sums[now.n][count[now.n]++] = now.sum / KONAMI_STEPS;
			}
			now.have = 0, now.sum = 0;
		}
	}
}

void konamiFilterTo(struct KonamiFilter* k, struct Psg* p, unsigned n, int64_t step) {
	now.filter = k, now.n = n, now.have = 0, now.sum = 0;
	psgLevels(p, KONAMI_STEPS, step, take);
}

// The amplifier gives 2200 / 5000 of the sum, turned around, and can't go beyond some 4 V. Of that 200 / 4900 goes through .15 microfarads into
// 100 kiloohms, and what is there counts 20 times.
void konamiFilterMix(struct KonamiFilter* k, struct ArcStream* to) {
	enum { MOST = (int) (4 * 5000LL * VOLT / 2200), LOUDNESS = 753254, FINE = 14, LEAK = 19959 };
	unsigned const n = count[0] > count[1] ? count[0] : count[1];
	for (unsigned i = 0; i < n; i++) {
		int64_t sum = (i < count[0] ? sums[0][i] : 0) + (i < count[1] ? sums[1][i] : 0);
		sum = sum < MOST ? sum : MOST;
		k->after += (((sum << FINE) - k->after) * LEAK) >> 24;
		int32_t const out = (int32_t) (-(sum - (k->after >> FINE)) * LOUDNESS >> 30);
		arcStreamAdd(to, out, out);
	}
	count[0] = count[1] = 0;
}
