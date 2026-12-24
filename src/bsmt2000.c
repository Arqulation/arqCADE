/* Copyright (c) Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's sound/bsmt2000.cpp (BSD-3-Clause). */

#include "bsmt2000.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { OWN_WORDS = 0x1000, OWN_CRC = 0xC2A265AF };

static struct {
	const uint8_t* samples;
	uint32_t size;
	uint16_t* own;             // the chip's program
	struct Bsmt2000* b;        // the one that runs
	struct ArcStream* stream;
} hw;

void bsmt2000Hear(struct Bsmt2000* b, struct ArcStream* stream) {
	while (b->heard < b->chip.clock) {
		int64_t const left = b->chip.clock - b->heard, room = BSMT_SAMPLE - b->whole, some = left < room ? left : room;
		b->sums[0] += some * b->left, b->sums[1] += some * b->right;
		b->heard += some, b->whole += (uint32_t) some;
		if (b->whole == BSMT_SAMPLE) {
			arcStreamAdd(stream, (int32_t) (b->sums[0] / BSMT_SAMPLE), (int32_t) (b->sums[1] / BSMT_SAMPLE));
			b->sums[0] = b->sums[1] = 0, b->whole = 0;
		}
	}
}

static uint16_t in(unsigned port) {
	struct Bsmt2000* const b = hw.b;
	switch (port) {
	case 0: return b->select;
	case 1: b->waits = 0; return b->data;
	case 2: {
		uint32_t const at = (uint32_t) b->bank << 16 | b->address;
		return at < hw.size ? (uint16_t) (hw.samples[at] << 8) : 0;
	}
	default: return 0;
	}
}

static void out(unsigned port, uint16_t data) {
	struct Bsmt2000* const b = hw.b;
	switch (port) {
	case 0: b->address = data; break;
	case 1: b->bank = data; break;
	case 3: bsmt2000Hear(b, hw.stream), b->left = (int16_t) data; break;
	case 7: bsmt2000Hear(b, hw.stream), b->right = (int16_t) data; break;
	default: break;
	}
}

static bool bio(void) {
	return hw.b->waits;
}

static struct Tms32010Bus bus = { .mask = OWN_WORDS - 1, .words = 256, .in = in, .out = out, .bio = bio };

bool bsmt2000Load(const uint8_t* samples, uint32_t size, char* problem, size_t problemSize) {
	bsmt2000Unload();
	uint8_t* const own = arcChipFile("bsmt2000", OWN_CRC, 2 * OWN_WORDS);
	hw.own = own ? malloc(OWN_WORDS * sizeof(*hw.own)) : NULL;
	if (!hw.own) {
		free(own);
		snprintf(problem, problemSize, "the BSMT2000 needs its own ROM: bsmt2000.zip, with bsmt2000.bin, beside the set or in the system folder");
		return false;
	}
	for (unsigned i = 0; i < OWN_WORDS; i++) {
		hw.own[i] = (uint16_t) (own[2 * i] << 8 | own[2 * i + 1]);
	}
	free(own);
	hw.samples = samples, hw.size = size, bus.program = hw.own;
	return true;
}

void bsmt2000Unload(void) {
	free(hw.own);
	memset(&hw, 0, sizeof(hw));
}

void bsmt2000Power(struct Bsmt2000* b) {
	memset(b, 0, sizeof(*b));
	tms32010Power(&b->chip);
}

void bsmt2000Reset(struct Bsmt2000* b) {
	tms32010Reset(&b->chip);
}

void bsmt2000Write(struct Bsmt2000* b, uint8_t select, uint16_t data) {
	b->select = select, b->data = data, b->waits = 1;
}

void bsmt2000Run(struct Bsmt2000* b, struct ArcStream* stream, int64_t until) {
	hw.b = b, hw.stream = stream;
	tms32010Run(&b->chip, &bus, until);
}

void bsmt2000Frame(struct Bsmt2000* b, int64_t cycles) {
	b->chip.clock -= cycles, b->heard -= cycles;
}

void bsmt2000Loaded(struct Bsmt2000* b) {
	tms32010Loaded(&b->chip);
	b->heard = b->heard > b->chip.clock || b->heard < b->chip.clock - BSMT_SAMPLE ? b->chip.clock : b->heard;
	b->whole %= BSMT_SAMPLE, b->waits &= 1;
}
