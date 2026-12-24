/* Copyright (c) Acho A. Tang, R. Belmont, Valley Bell
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's devices/sound/iremga20.cpp (BSD-3-Clause). */

#include "ga20.h"

#include <string.h>

enum { FULL = 256, STEPS = GA20_SAMPLE / GA20_STEP };

void ga20Power(struct Ga20* g) {
	memset(g, 0, sizeof(*g));
	for (unsigned i = 0; i < 4; i++) {
		g->channels[i].left = FULL;
	}
}

// What a channel's level adds up to over so many steps
static int32_t play(struct Ga20Channel* c, unsigned steps, const struct ArcMemory* rom) {
	int32_t sum = 0;
	while (steps && c->plays) {
		uint8_t const data = c->at < rom->size ? rom->data[c->at] : 0;
		if (!data) {
			c->plays = 0;
			break;
		}
		unsigned const left = c->left > c->rate ? (unsigned) (c->left - c->rate) : 1, some = left < steps ? left : steps;
		sum += (data - 128) * (int32_t) (c->volume * 256 / (c->volume + 10)) * (int32_t) some;
		c->left = (uint16_t) (c->left - some);
		if (some == left) {
			c->left = FULL, c->at++;
		}
		steps -= some;
	}
	return sum;
}

void ga20To(struct Ga20* g, int64_t clock, const struct ArcMemory* rom, struct ArcStream* s) {
	while (g->at + GA20_STEP <= clock) {
		int64_t const wanted = (clock - g->at) / GA20_STEP;
		unsigned const rest = STEPS - g->have, steps = wanted < rest ? (unsigned) wanted : rest;
		for (unsigned i = 0; i < 4; i++) {
			g->sum += play(&g->channels[i], steps, rom);
		}
		g->at += steps * GA20_STEP, g->have += steps;
		if (g->have == STEPS) {
			int32_t const level = (int32_t) (g->sum / (STEPS * 4));  // (32768 is as loud as all four can be)
			arcStreamAdd(s, level, level);
			g->sum = 0, g->have = 0;
		}
	}
}

void ga20Write(struct Ga20* g, unsigned at, uint8_t data) {
	struct Ga20Channel* const c = &g->channels[at >> 3 & 3];
	const uint8_t* const own = g->registers + (at & 0x18);
	g->registers[at & 31] = data;
	switch (at & 7) {  // (0 and 1: where the sample begins; 2 and 3: past its end, which the byte of 0 comes before)
	case 4: c->rate = data; break;
	case 5: c->volume = data; break;
	case 6:
		c->plays = data >> 1 & 1;
		if (c->plays) {
			c->at = (uint32_t) (own[0] | own[1] << 8) << 4, c->left = FULL;
		}
		break;
	default: break;
	}
}

uint8_t ga20Read(const struct Ga20* g, unsigned at) {
	return (at & 7) == 7 ? g->channels[at >> 3 & 3].plays : 0;
}

void ga20Frame(struct Ga20* g, int64_t clocks) {
	g->at -= clocks;
}

void ga20Loaded(struct Ga20* g) {
	for (unsigned i = 0; i < 4; i++) {
		struct Ga20Channel* const c = &g->channels[i];
		c->at &= 0x1FFFFF, c->plays &= 1, c->left = c->left && c->left <= FULL ? c->left : FULL;
	}
	g->have %= STEPS;
	g->sum = g->sum > INT32_MAX || g->sum < INT32_MIN ? 0 : g->sum;
	g->at = g->at < -200000 || g->at > 200000 ? 0 : g->at;
}
