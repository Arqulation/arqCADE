/* Copyright (c) Jonathan Gevaryahu
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's seibu/t5182.cpp (BSD-3-Clause). */

#include "t5182.h"
#include "../ym2151.h"

#include <stdlib.h>
#include <string.h>

enum { OWN = 0x2000, MUSIC = 0x8000 };
static struct {
	struct ArcZ80 cpu;
	struct ArcClock clock;
	struct Ym2151 fm;
	uint8_t ram[0x800], shared[0x100];
	uint8_t line, heard;                       // the YM2151's /IRQ, and that it went down since the program last said that it had seen it
	uint8_t asked;                             // by the main processor
	uint8_t held, busy;                        // who is at the shared RAM
	uint8_t spare[3];
} sound;
static struct {
	uint32_t hertz, base;
	double level;
	const uint32_t* coins;
	uint8_t program[OWN];
} hw;
static struct ArcZ80Bus bus;
static struct ArcStream fm;

static void pins(int64_t now) {
	uint8_t const line = ym2151Irq(&sound.fm, now);
	sound.heard |= line & ~sound.line & 1, sound.line = line;
	sound.cpu.irq = sound.line || sound.heard || sound.asked;
	sound.cpu.event = ym2151Next(&sound.fm);
}

static void event(int64_t now) {
	ym2151ToOne(&sound.fm, now, &fm);
	pins(now);
	sound.cpu.event = sound.cpu.event <= now ? now + 1 : sound.cpu.event;
}

static uint8_t memoryRead(uint16_t at) {
	return at >= 0x4000 && at < 0x8000 ? sound.shared[at & 0xFF] : 0;
}

static void memoryWrite(uint16_t at, uint8_t data) {
	if (at >= 0x4000 && at < 0x8000) {
		sound.shared[at & 0xFF] = data;
	}
}

static uint8_t portRead(uint16_t port) {
	int64_t const now = arcZ80Now();
	switch (port & 0xFF) {
	case 0x00: case 0x01: {
		ym2151ToOne(&sound.fm, now, &fm);
		uint8_t const data = ym2151Read(&sound.fm, port & 1, now);
		pins(now);
		return data;
	}
	case 0x20: return (uint8_t) (sound.held | sound.asked << 1);
	case 0x30: return (uint8_t) (*hw.coins & 3);
	default: return 0;
	}
}

static void portWrite(uint16_t port, uint8_t data) {
	int64_t const now = arcZ80Now();
	switch (port & 0xFF) {
	case 0x00: case 0x01:
		ym2151ToOne(&sound.fm, now, &fm);
		ym2151Write(&sound.fm, port & 1, data);
		break;
	case 0x10: sound.busy = 1; break;
	case 0x11: sound.busy = 0; break;
	case 0x12: sound.heard = 0; break;
	case 0x13: sound.asked = 0; break;
	default: return;                           // (40 is thought to choose a bank, and there is only one; 50 shows what its test found)
	}
	pins(now);
}

static void clockSet(void) {
	sound.clock.hertz = hw.hertz, sound.clock.base = hw.base;
}

static void loaded(void) {
	clockSet();
	sound.clock.rest %= hw.base;
	arcZ80Loaded(&sound.cpu);
	ym2151Loaded(&sound.fm);
	arcStreamLoaded(&fm);
	sound.line &= 1, sound.heard &= 1, sound.asked &= 1, sound.held &= 1, sound.busy &= 1;
}

bool t5182Load(uint32_t hertz, uint32_t base, double level) {
	const struct ArcMemory* const music = arcMemory("t5182:external");
	uint8_t* const own = arcChipFile("t5182", 0xD354C8FC, OWN);
	if (!music || music->size < MUSIC || !own) {
		free(own);
		return false;
	}
	memcpy(hw.program, own, OWN);
	free(own);
	hw.hertz = hertz, hw.base = base, hw.level = level, hw.coins = arcPort("T5182_COIN");
	memset(&bus, 0, sizeof(bus));
	bus.readOther = memoryRead, bus.writeOther = memoryWrite, bus.in = portRead, bus.out = portWrite, bus.event = event;
	arcZ80Map(&bus, 0x0000, OWN - 1, hw.program, NULL);
	for (unsigned at = 0x2000; at < 0x4000; at += sizeof(sound.ram)) {
		arcZ80Map(&bus, (uint16_t) at, (uint16_t) (at + sizeof(sound.ram) - 1), sound.ram, sound.ram);
	}
	arcZ80Map(&bus, 0x8000, 0xFFFF, music->data, NULL);
	arcOutput.soundRate = (double) hertz / YM2151_SAMPLE;
	arcStatePart(&sound, sizeof(sound), loaded);
	arcStreamPart(&fm);
	return true;
}

void t5182Power(void) {
	memset(&sound, 0, sizeof(sound));
	clockSet();
	arcZ80Power(&sound.cpu);
	sound.cpu.vector = 0xFF;
	ym2151Power(&sound.fm);
	arcStreamSet(&fm, arcOutput.soundRate, arcOutput.soundRate, hw.level);
	pins(0);
}

void t5182To(uint64_t ticks) {
	arcZ80Run(&sound.cpu, &bus, arcCycles(&sound.clock, ticks));
}

void t5182Ask(uint64_t ticks) {
	t5182To(ticks);
	sound.asked = 1;
	pins(sound.cpu.clock);
}

void t5182Hold(uint64_t ticks, bool held) {
	t5182To(ticks);
	sound.held = held;
}

bool t5182Busy(uint64_t ticks) {
	t5182To(ticks);
	return sound.busy;
}

uint8_t t5182Read(uint64_t ticks, unsigned at) {
	t5182To(ticks);
	return sound.shared[at & 0xFF];
}

void t5182Write(uint64_t ticks, unsigned at, uint8_t data) {
	t5182To(ticks);
	sound.shared[at & 0xFF] = data;
}

void t5182Frame(uint32_t length) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	t5182To(length);
	ym2151ToOne(&sound.fm, arcCycles(&sound.clock, length), &fm);
	unsigned const n = fm.count - 1;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&fm, sums, n);
	arcSoundFinish(sums, n);
	int64_t const passed = arcClockFrame(&sound.clock, length);
	arcZ80Frame(&sound.cpu, passed);
	ym2151Frame(&sound.fm, passed);
	pins(sound.cpu.clock);
}
