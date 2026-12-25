/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

#include "pcmz80.h"
#include "../dac.h"

#include <string.h>

enum { BANK = 0x10000, STEPS = 64, BANK_PORT = 3, MIDDLE = 8, HEIGHT = 1024, PARTS = 4 };  // (a DAC is a quarter of a side's range, so that four fit)

static struct {
	struct Unit {
		struct ArcZ80 z80;
		struct ArcClock clock;
		struct ArcDac dac;
		uint8_t level[4];    // of each DAC
		uint8_t command, waits, bank;
		uint8_t spare;
	} unit[PCM_Z80S];
} pcm;
static struct ArcZ80Bus buses[PCM_Z80S];
static struct ArcStream streams[PCM_Z80S];
static struct PcmZ80 with[PCM_Z80S];
static const uint8_t* roms[PCM_Z80S];
static unsigned count, runs;     // how many there are, and which is at work
static uint32_t second;

static void bankSet(unsigned n) {
	const uint8_t* const bank = roms[n] + pcm.unit[n].bank * BANK;
	arcZ80Map(&buses[n], 0x0000, 0xFFFF, bank, NULL);
	if (with[n].fixed) {
		arcZ80Map(&buses[n], 0x0000, (uint16_t) (with[n].fixed - 1), roms[n], NULL);
	}
}

static void levelsSet(unsigned n) {
	const uint8_t* const l = pcm.unit[n].level;
	int const left = with[n].dacs == 4 ? l[0] + l[2] - 2 * MIDDLE : l[0] - MIDDLE, right = with[n].dacs == 4 ? l[1] + l[3] - 2 * MIDDLE : l[1] - MIDDLE;
	if (with[n].dacs == 1) {
		int16_t const level = (int16_t) (with[n].bits == 8 ? (l[0] - 128) * (HEIGHT / 16) : (l[0] - MIDDLE) * HEIGHT);
		arcDacLevels(&pcm.unit[n].dac, level, level);
	} else {
		arcDacLevels(&pcm.unit[n].dac, (int16_t) ((with[n].mono ? left + right : left) * HEIGHT), (int16_t) ((with[n].mono ? left + right : right) * HEIGHT));
	}
}

static uint8_t in(uint16_t port) {
	struct Unit* const u = &pcm.unit[runs];
	if (port & 0xFF) {
		return 0;
	}
	u->waits = u->z80.irq = 0;
	return u->command;
}

static void out(uint16_t port, uint8_t data) {
	struct Unit* const u = &pcm.unit[runs];
	unsigned const at = port & 0xFF;
	if (at < with[runs].dacs) {
		arcDacTo(&u->dac, STEPS, arcZ80Now(), &streams[runs]);
		u->level[at] = with[runs].bits == 8 ? data : data & 15;
		levelsSet(runs);
	} else if (at == BANK_PORT && with[runs].banks) {
		u->bank = data % with[runs].banks;
		bankSet(runs);
	}
}

static uint8_t nothing(uint16_t address) {
	(void) address;
	return 0;
}

static void nowhere(uint16_t address, uint8_t data) {
	(void) address, (void) data;
}

static void unitTo(unsigned n, uint64_t ticks) {
	runs = n;
	arcZ80Run(&pcm.unit[n].z80, &buses[n], arcCycles(&pcm.unit[n].clock, ticks));
}

void pcmCommand(uint64_t ticks, unsigned n, uint8_t data) {
	struct Unit* const u = &pcm.unit[n];
	unitTo(n, ticks);
	u->command = data, u->waits = 1;
	u->z80.irq = with[n].asks;
}

void pcmMix(uint32_t ticks, int32_t* sums, unsigned n) {
	for (unsigned i = 0; i < count; i++) {
		struct Unit* const u = &pcm.unit[i];
		unitTo(i, ticks);
		int64_t const cycles = arcClockFrame(&u->clock, ticks);
		arcDacTo(&u->dac, STEPS, cycles, &streams[i]);
		arcDacFrame(&u->dac, cycles);
		arcZ80Frame(&u->z80, cycles);
		arcStreamMix(&streams[i], sums, n);
	}
}

static void clocksSet(void) {
	for (unsigned i = 0; i < count; i++) {
		pcm.unit[i].clock.hertz = with[i].hertz, pcm.unit[i].clock.base = second;
	}
}

bool pcmLoad(const struct PcmZ80* z80s, unsigned number, uint32_t ticks) {
	count = number, second = ticks;
	for (unsigned i = 0; i < count; i++) {
		const struct ArcMemory* const rom = arcMemory(z80s[i].tag);
		with[i] = z80s[i];
		if (!rom || rom->size < (with[i].banks ? with[i].banks : 1u) * BANK) {
			return false;
		}
		roms[i] = rom->data;
		memset(&buses[i], 0, sizeof(buses[i]));
		buses[i].readOther = nothing, buses[i].writeOther = nowhere, buses[i].in = in, buses[i].out = out;
		arcStreamPart(&streams[i]);
	}
	arcStatePart(&pcm, sizeof(pcm), NULL);
	return true;
}

void pcmPower(void) {
	memset(&pcm, 0, sizeof(pcm));
	clocksSet();
	for (unsigned i = 0; i < count; i++) {
		struct Unit* const u = &pcm.unit[i];
		arcZ80Power(&u->z80);
		arcDacPower(&u->dac);
		memset(u->level, with[i].bits == 8 ? 128 : MIDDLE, sizeof(u->level));
		levelsSet(i);
		bankSet(i);
		arcStreamSet(&streams[i], (double) with[i].hertz / STEPS, arcOutput.soundRate, with[i].gain * PARTS);
	}
}

void pcmLoaded(void) {
	for (unsigned i = 0; i < count; i++) {
		struct Unit* const u = &pcm.unit[i];
		u->clock.rest %= second, u->bank = with[i].banks ? u->bank % with[i].banks : 0;
		arcZ80Loaded(&u->z80);
		arcDacLoaded(&u->dac, STEPS);
		arcStreamLoaded(&streams[i]);
		bankSet(i);
	}
	clocksSet();
}
