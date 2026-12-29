/* Copyright (c) Luca Elia
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's seta/ssv.cpp (BSD-3-Clause). */

#include "ssvsub.h"
#include "../board.h"
#include "v810jit.h"

#include <string.h>

enum { MEMORY = 0x20000, LATCHES = 4, STATUS = 2, FOR_V60 = 1, FOR_SUB = 2 };
#define PROGRAM 0xC0000000u          // the memory that programs are copied to
struct Sub {
	struct V810 cpu;
	int64_t clock;                // of the V810's own, which starts from 0 at each run
	uint32_t latch[LATCHES];      // 0: what one says to the other; 2: who hasn't read it yet
	uint8_t spare[8];
};
static struct Sub sub;
static uint8_t memory[3][MEMORY];
static const uint8_t* rom;
static struct Jit* jit;
static int32_t end;                   // of the run, in the V810's clocks

#if V810JIT_HERE
bool ssvV810JitInit(struct Sub* s);
void ssvV810JitFree(struct Sub* s);
bool ssvV810JitRun(struct Sub* s);
void ssvV810JitStepped(struct Sub* s, uint32_t from);
void ssvV810JitWritten(struct Sub* s, uint32_t address, unsigned size);
void ssvV810JitStateLoaded(struct Sub* s);
const uint8_t* ssvV810JitMap(const struct Sub* s);
#endif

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
#if V810JIT_HERE
		if (jit && at - PROGRAM < MEMORY && ssvV810JitMap(&sub)[(at - PROGRAM) >> V810JIT_PAGE]) {
			ssvV810JitWritten(&sub, at, size);
		}
#endif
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
#include "v810.inc"

// --- Its recompiler ---

#if V810JIT_HERE
static uint32_t slowLoad(unsigned kind, uint32_t at) {
	switch (kind) {
	case V810JIT_S8: return (uint32_t) (int32_t) (int8_t) read8(at);
	case V810JIT_S16: return (uint32_t) (int32_t) (int16_t) read16(at & ~1u);
	case V810JIT_32: return read32(at & ~3u);
	default: return 0;                // (there are no ports)
	}
}

static void slowStore(unsigned kind, uint32_t at, uint32_t data) {
	switch (kind) {
	case V810JIT_8: write(at, data, 1); break;
	case V810JIT_16: write(at & ~1u, data, 2); break;
	case V810JIT_32: write(at & ~3u, data, 4); break;
	default: break;
	}
}

// Programs run from the ROM and from the one memory. Anywhere else, and at the others of their addresses, without the recompiler
static const uint8_t* source(uint32_t at) {
	return at - PROGRAM < MEMORY ? memory[2] + (at - PROGRAM) : at >= 0u - SSV_SUB_ROM ? rom + (at - (0u - SSV_SUB_ROM)) : NULL;
}

static uint32_t follows(uint32_t at) {
	return at - PROGRAM < MEMORY ? PROGRAM + MEMORY - at : at >= 0u - SSV_SUB_ROM ? 0u - at : 0;
}

#define V810JIT_NAME(x) ssvV810Jit##x
#define V810JIT_BUS struct Sub
#define V810JIT_ENV "ARQCADE_JIT"
#define V810JIT_CPU(m) (&(m)->cpu)
#define V810JIT_SLOT(m) (*((void) (m), &jit))
#define V810JIT_LIMIT(m) ((void) (m), end)
#define V810JIT_RAM(m) ((void) (m), memory[2])
#define V810JIT_RAM_AT PROGRAM
#define V810JIT_RAM_SIZE MEMORY
#define V810JIT_SOURCE(m, a) ((void) (m), source(a))
#define V810JIT_SPACE(m, a) ((void) (m), follows(a))
#define V810JIT_PC_OF(k) (((k) & 0x0FFFFFFF) < MEMORY ? PROGRAM | ((k) & 0x0FFFFFFF) : (k) | 0xF0000000)
#define V810JIT_MISS(m, a) 3
#define V810JIT_LOAD(m, kind, a) ((void) (m), slowLoad(kind, a))
#define V810JIT_STORE(m, kind, a, v) ((void) (m), slowStore(kind, a, v))
#define V810JIT_STEP(m) ssvV810Step(m, &(m)->cpu)
#define V810JIT_WANTED(m) ssvV810Wanted(&(m)->cpu)
#define V810JIT_AGAIN(m, from) ((void) (from))  // (the one game's waiting loops count random numbers on: no round is like another)
#define V810JIT_WROTE(m, w) ((void) (w))
#include "v810jit.inc"
#endif

static void step(void) {
#if V810JIT_HERE
	if (jit) {
		if (!ssvV810JitRun(&sub)) {
			uint32_t const from = sub.cpu.pc;
			ssvV810Step(&sub, &sub.cpu);
			ssvV810JitStepped(&sub, from);
		}
		return;
	}
#endif
	ssvV810Step(&sub, &sub.cpu);
}

static void changed(void) {           // the memories, and not by a program
#if V810JIT_HERE
	if (jit) {
		ssvV810JitStateLoaded(&sub);
	}
#endif
}

// --- For the V60 ---

void ssvSubTo(int64_t clock) {
	enum { SLICE = 1 << 24 };
	while (sub.clock < clock && !sub.cpu.halted) {  // (nothing ever interrupts it)
		int32_t const slice = clock - sub.clock < SLICE ? (int32_t) (clock - sub.clock) : SLICE;
		end = slice;
		for (sub.cpu.clock = 0; sub.cpu.clock < slice && !sub.cpu.halted;) {
			step();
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
	changed();
}

void ssvSubLoad(const uint8_t* from) {
	rom = from;
	arcStatePart(&sub, sizeof(sub), loaded);
	arcStatePart(memory, sizeof(memory), NULL);
#if V810JIT_HERE
	ssvV810JitInit(&sub);
#endif
}

void ssvSubUnload(void) {
#if V810JIT_HERE
	if (jit) {
		ssvV810JitFree(&sub);
	}
	jit = NULL;
#endif
}

void ssvSubReset(void) {
	ssvV810Reset(&sub.cpu);
}

void ssvSubPower(void) {
	memset(&sub, 0, sizeof(sub));
	memset(memory, 0, sizeof(memory));
	ssvV810Reset(&sub.cpu);
	changed();
}
