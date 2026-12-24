/* Copyright (c) Nicola Salmoria, Paul Hampson, Quench
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's technos/chinagat.cpp (BSD-3-Clause). */

#include "msmplayer.h"

#include <string.h>

enum { CRYSTAL = 9263750, CYCLE = 15, T0_CYCLE = 5 };  // the 8748's, in pulses of the crystal and of its T0 pin, which has a third of them
enum { PERIOD = 512, TAKES = 48 };   // of the chip's VCK, in pulses of T0; and how long after a fall of VCK it takes a half byte
enum { UPPER = 4, LOWER = 8, BANK = 0x70, SILENT = 0x80 };  // port 2: the latches' strobes, the ROM's upper address lines, and the chip's reset
enum { FULL = 8 };                   // (the chip's 12 bits to 16 are 16 times, and MAME has it at half of that)

static struct {
	const uint8_t* samples;
	uint32_t mask;
} wires;
static struct ArcStream stream;
static struct MsmPlayer* player;     // the one that runs

static uint8_t in(unsigned port) {
	return port == 0 ? player->command : 0xFF;
}

static void out(unsigned port, uint8_t data) {
	if (port == 1) {
		player->lines = data;
	} else if (port == 2) {
		uint8_t const rises = data & (uint8_t) ~player->strobes;
		player->upper = rises & UPPER ? player->lines : player->upper;
		player->lower = rises & LOWER ? player->lines : player->lower;
		player->strobes = data;
	}
}

static bool test(unsigned pin) {     // T1 is the chip's VCK
	int64_t const left = player->fall - player->cpu.clock * T0_CYCLE;
	return pin && left > 0 && left <= PERIOD / 2;
}

static struct Arc8048Bus bus = { .lines = 0x3FF, .ram = 0x3F, .in = in, .out = out, .test = test };

void msmPlayerLoad(const uint8_t* program, const uint8_t* samples, uint32_t size) {
	bus.program = program, wires.samples = samples, wires.mask = size - 1;
	arcStreamPart(&stream);
}

static void clockSet(struct MsmPlayer* p, uint64_t ticksSecond) {
	p->clock.hertz = CRYSTAL, p->clock.base = ticksSecond * CYCLE;
}

void msmPlayerPower(struct MsmPlayer* p, uint64_t ticksSecond, double gain) {
	memset(p, 0, sizeof(*p));
	clockSet(p, ticksSecond);
	arc8048Power(&p->cpu);
	msm5205Reset(&p->msm);
	p->fall = PERIOD, p->lines = p->strobes = 0xFF;
	arcStreamSet(&stream, (double) CRYSTAL / CYCLE * T0_CYCLE / PERIOD, arcOutput.soundRate, FULL * gain);
}

static void next(struct MsmPlayer* p) {
	int level = 0;
	if (p->strobes & SILENT) {
		msm5205Reset(&p->msm);
	} else {
		uint32_t const at = (uint32_t) (p->strobes & BANK) << 11 | (uint32_t) p->upper << 7 | p->lower >> 1;
		uint8_t const data = wires.samples[at & wires.mask];
		level = msm5205Next(&p->msm, p->lower & 1 ? data >> 4 : data & 15);
	}
	arcStreamAdd(&stream, level, level);
	p->fall += PERIOD;
}

static void playTo(struct MsmPlayer* p, uint64_t ticks) {
	int64_t const until = arcCycles(&p->clock, ticks);
	player = p;
	for (;;) {
		int64_t const takes = (p->fall + TAKES + T0_CYCLE - 1) / T0_CYCLE;
		arc8048Run(&p->cpu, &bus, takes < until ? takes : until);
		if (takes > until) {
			break;
		}
		next(p);
	}
}

void msmPlayerWrite(struct MsmPlayer* p, uint64_t ticks, uint8_t command) {
	playTo(p, ticks);
	p->command = command;
}

void msmPlayerFrame(struct MsmPlayer* p, uint64_t ticks, int32_t* sums, unsigned n) {
	playTo(p, ticks);
	arcStreamMix(&stream, sums, n);
	int64_t const cycles = arcClockFrame(&p->clock, ticks);
	arc8048Frame(&p->cpu, cycles);
	p->fall -= cycles * T0_CYCLE;
}

void msmPlayerLoaded(struct MsmPlayer* p, uint64_t ticksSecond) {
	clockSet(p, ticksSecond);
	p->clock.rest %= p->clock.base;
	arc8048Loaded(&p->cpu);
	msm5205Loaded(&p->msm);
	p->fall = p->fall < -TAKES || p->fall > PERIOD ? 0 : p->fall;
	arcStreamLoaded(&stream);
}
