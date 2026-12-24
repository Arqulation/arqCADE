/* Copyright (c) Luca Elia
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's seta/ssv.cpp (BSD-3-Clause). */

#include "ssvsub.h"
#include "../board.h"
#include "../v810.h"

#include <string.h>

enum { MEMORY = 0x20000, LATCHES = 4, STATUS = 2, FOR_V60 = 1, FOR_SUB = 2 };
struct Sub {
	struct V810 cpu;
	int64_t clock;                // of the V810's own, which starts from 0 at each run
	uint32_t latch[LATCHES];      // 0: what one says to the other; 2: who hasn't read it yet
	uint8_t spare[8];
};
static struct Sub sub;
static uint8_t memory[3][MEMORY];
static const uint8_t* rom;

// --- Its bus ---

static const uint8_t* seen(uint32_t at) {
	static const uint8_t nothing[4];
	uint32_t const from = at & 0x3FFFFFFF;
	if (at >= 0u - SSV_SUB_ROM) {
		return rom + (at - (0u - SSV_SUB_ROM));
	}
	return from < MEMORY && at >> 30 != 1 ? &memory[at >> 30 ? (at >> 30) - 1 : 0][from] : nothing;
}

static uint8_t* kept(uint32_t at) {
	uint32_t const from = at & 0x3FFFFFFF;
	return from < MEMORY && at >> 30 != 1 ? &memory[at >> 30 ? (at >> 30) - 1 : 0][from] : NULL;
}

static bool isLatch(uint32_t at) {
	return at >> 4 == 0x4000000;
}

static uint32_t read32(uint32_t at) {
	if (isLatch(at)) {
		if (!(at & 12)) {
			sub.latch[STATUS] &= ~(uint32_t) FOR_SUB;
		}
		return sub.latch[at >> 2 & 3];
	}
	uint32_t v;
	memcpy(&v, seen(at), sizeof(v));
	return v;
}

static uint32_t read16(uint32_t at) {
	uint16_t v;
	if (isLatch(at)) {
		return read32(at) >> 8 * (at & 2) & 0xFFFF;
	}
	memcpy(&v, seen(at), sizeof(v));
	return v;
}

static uint32_t read8(uint32_t at) {
	return isLatch(at) ? read32(at) >> 8 * (at & 3) & 0xFF : *seen(at);
}

static void write(uint32_t at, uint32_t data, unsigned size) {
	uint8_t* const to = kept(at);
	if (to) {
		memcpy(to, &data, size);
	} else if (isLatch(at)) {
		unsigned const n = at >> 2 & 3;
		sub.latch[STATUS] |= n ? 0 : FOR_V60;
		memcpy((uint8_t*) &sub.latch[n] + (at & 3), &data, size);
	}
}

#define V810_NAME(x) ssvV810##x
#define V810_BUS struct Sub
#define V810_FETCH(m, c, a) ((void) (m), read16(a))
#define V810_LD8(m, c, a) read8(a)
#define V810_LD16(m, c, a) read16(a)
#define V810_LD32(m, c, a) read32(a)
#define V810_ST8(m, c, a, v) write(a, v, 1)
#define V810_ST16(m, c, a, v) write(a, v, 2)
#define V810_ST32(m, c, a, v) write(a, v, 4)
#define V810_IN8(m, c, a) ((void) (a), 0u)
#define V810_IN16(m, c, a) ((void) (a), 0u)
#define V810_IN32(m, c, a) ((void) (a), 0u)
#define V810_OUT8(m, c, a, v) ((void) (a), (void) (v))
#define V810_OUT16(m, c, a, v) ((void) (a), (void) (v))
#define V810_OUT32(m, c, a, v) ((void) (a), (void) (v))
#define V810_MISS(m, c, a) 3  // (a guess)
#include "../v810.inc"

// --- For the V60 ---

void ssvSubTo(int64_t clock) {
	enum { SLICE = 1 << 24 };
	while (sub.clock < clock && !sub.cpu.halted) {  // (nothing ever interrupts it)
		int32_t const slice = clock - sub.clock < SLICE ? (int32_t) (clock - sub.clock) : SLICE;
		for (sub.cpu.clock = 0; sub.cpu.clock < slice && !sub.cpu.halted;) {
			ssvV810Step(&sub, &sub.cpu);
		}
		sub.clock += sub.cpu.clock;
		sub.cpu.clock = 0;
	}
	sub.clock = sub.clock < clock ? clock : sub.clock;
}

uint16_t ssvSubRead(unsigned latch) {
	sub.latch[STATUS] &= latch ? ~UINT32_C(0) : ~(uint32_t) FOR_V60;
	return (uint16_t) sub.latch[latch % LATCHES];
}

void ssvSubWrite(unsigned latch, uint16_t data) {
	sub.latch[STATUS] |= latch ? 0 : FOR_SUB;
	sub.latch[latch % LATCHES] = data;
}

void ssvSubFrame(int64_t clocks) {
	sub.clock -= clocks;
}

static void loaded(void) {
	ssvV810Loaded(&sub.cpu);
	sub.cpu.clock = 0;
	sub.clock = sub.clock < 0 || sub.clock > SSV_SUB_HERTZ ? 0 : sub.clock;
}

void ssvSubLoad(const uint8_t* from) {
	rom = from;
	arcStatePart(&sub, sizeof(sub), loaded);
	arcStatePart(memory, sizeof(memory), NULL);
}

void ssvSubReset(void) {
	ssvV810Reset(&sub.cpu);
}

void ssvSubPower(void) {
	memset(&sub, 0, sizeof(sub));
	memset(memory, 0, sizeof(memory));
	ssvV810Reset(&sub.cpu);
}
