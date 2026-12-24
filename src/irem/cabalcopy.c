/* Copyright (c) Carlos A. Lozano
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's seibu/cabal.cpp (BSD-3-Clause). */

#include "cabalcopy.h"
#include "../msm5205.h"
#include "../ym2151.h"

#include <string.h>

enum { HERTZ = 3579545, BEATS = 8000, TALKERS = 2, PROGRAM = 0x10000 };
static struct {
	struct ArcZ80 cpu, talker[TALKERS];
	struct ArcClock clock;                     // the one of all three, and of the YM2151
	struct Ym2151 fm;
	struct Msm5205 voice[TALKERS];
	uint64_t beat;                             // when the talkers' next interrupt comes, in ticks
	uint8_t ram[0x1000];
	uint8_t command[2], answer, said[TALKERS]; // from the 68000, to it, and from the first Z80 to the others
	uint8_t spare[3];
} sound;
static struct {
	uint32_t base, beat;
	const uint32_t* coins;
} hw;
static struct ArcZ80Bus bus, talkBus[TALKERS];
static struct ArcStream music, spoken[TALKERS];

// --- The two that talk ---

static void talk(unsigned i, uint8_t data) {
	if (data & 0x80) {
		msm5205Reset(&sound.voice[i]);
	} else {
		msm5205Next(&sound.voice[i], data & 15);
	}
}

static uint8_t firstIn(uint16_t port) {
	return port & 0xFF ? 0 : sound.said[0];
}

static uint8_t secondIn(uint16_t port) {
	return port & 0xFF ? 0 : sound.said[1];
}

static void firstOut(uint16_t port, uint8_t data) {
	if ((port & 0xFF) == 1) {
		talk(0, data);
	}
}

static void secondOut(uint16_t port, uint8_t data) {
	if ((port & 0xFF) == 1) {
		talk(1, data);
	}
}

static void firstTaken(void) {
	sound.talker[0].irq = 0;
}

static void secondTaken(void) {
	sound.talker[1].irq = 0;
}

static void talkTo(uint64_t ticks) {
	for (; sound.beat <= ticks; sound.beat += hw.beat) {
		for (unsigned i = 0; i < TALKERS; i++) {
			int const level = sound.voice[i].level & ~3;
			arcZ80Run(&sound.talker[i], &talkBus[i], arcCycles(&sound.clock, sound.beat));
			arcStreamAdd(&spoken[i], level, level);
			sound.talker[i].irq = 1;           // (until it is taken)
		}
	}
	for (unsigned i = 0; i < TALKERS; i++) {
		arcZ80Run(&sound.talker[i], &talkBus[i], arcCycles(&sound.clock, ticks));
	}
}

// --- The first Z80 ---

static uint8_t nothing(uint16_t at) {
	(void) at;
	return 0;
}

static void nowhere(uint16_t at, uint8_t data) {
	(void) at, (void) data;
}

static void pins(int64_t now) {
	sound.cpu.irq = ym2151Irq(&sound.fm, now);
	sound.cpu.event = ym2151Next(&sound.fm);
}

static void event(int64_t now) {
	ym2151ToOne(&sound.fm, now, &music);
	pins(now);
	sound.cpu.event = sound.cpu.event <= now ? now + 1 : sound.cpu.event;
}

static uint8_t wired(uint8_t data) {               // (some of the lines between the two processors are crossed)
	return (uint8_t) ((data & 0x8B) | (data & 0x04) << 4 | (data & 0x10) << 1 | (data & 0x20) >> 1 | (data & 0x40) >> 4);
}

static uint8_t memoryRead(uint16_t at) {
	int64_t const now = arcZ80Now();
	switch (at) {
	case 0x4006: return (uint8_t) *hw.coins;
	case 0x4008: return wired(sound.command[1]);
	case 0x400A: return wired(sound.command[0]);
	case 0x400E: case 0x400F:
		ym2151ToOne(&sound.fm, now, &music);
		return ym2151Read(&sound.fm, at & 1, now);
	default: return 0;
	}
}

static void memoryWrite(uint16_t at, uint8_t data) {
	int64_t const now = arcZ80Now();
	switch (at) {
	case 0x4000: case 0x4002:
		talkTo(arcTicks(&sound.clock, now));
		sound.said[at >> 1 & 1] = data;
		break;
	case 0x400C: sound.answer = data; break;
	case 0x400E: case 0x400F:
		ym2151ToOne(&sound.fm, now, &music);
		ym2151Write(&sound.fm, at & 1, data);
		pins(now);
		break;
	default: break;
	}
}

// --- The board's side ---

static void clockSet(void) {
	sound.clock.hertz = HERTZ, sound.clock.base = hw.base;
}

static void loaded(void) {
	clockSet();
	sound.clock.rest %= hw.base;
	sound.beat = sound.beat > 2 * hw.beat ? hw.beat : sound.beat;
	arcZ80Loaded(&sound.cpu);
	ym2151Loaded(&sound.fm);
	arcStreamLoaded(&music);
	for (unsigned i = 0; i < TALKERS; i++) {
		arcZ80Loaded(&sound.talker[i]);
		msm5205Loaded(&sound.voice[i]);
		arcStreamLoaded(&spoken[i]);
	}
}

bool cabalCopyLoad(uint32_t base) {
	const struct ArcMemory *const program = arcMemory("audiocpu"), *const talkers[TALKERS] = { arcMemory("adpcm_1"), arcMemory("adpcm_2") };
	if (!program || program->size < PROGRAM || !talkers[0] || talkers[0]->size < PROGRAM || !talkers[1] || talkers[1]->size < PROGRAM) {
		return false;
	}
	hw.base = base, hw.beat = base / BEATS, hw.coins = arcPort("COIN");
	memset(&bus, 0, sizeof(bus)), memset(talkBus, 0, sizeof(talkBus));
	bus.readOther = memoryRead, bus.writeOther = memoryWrite, bus.event = event;
	arcZ80Map(&bus, 0x0000, 0x1FFF, program->data, NULL);
	arcZ80Map(&bus, 0x2000, 0x2FFF, sound.ram, sound.ram);
	arcZ80Map(&bus, 0x8000, 0xFFFF, program->data + 0x8000, NULL);
	for (unsigned i = 0; i < TALKERS; i++) {
		talkBus[i].readOther = nothing, talkBus[i].writeOther = nowhere;
		arcZ80Map(&talkBus[i], 0x0000, 0xFFFF, talkers[i]->data, NULL);
	}
	talkBus[0].in = firstIn, talkBus[0].out = firstOut, talkBus[0].acknowledge = firstTaken;
	talkBus[1].in = secondIn, talkBus[1].out = secondOut, talkBus[1].acknowledge = secondTaken;
	arcOutput.soundRate = (double) HERTZ / YM2151_SAMPLE;
	arcStatePart(&sound, sizeof(sound), loaded);
	arcStreamPart(&music), arcStreamPart(&spoken[0]), arcStreamPart(&spoken[1]);
	return true;
}

void cabalCopyPower(void) {
	memset(&sound, 0, sizeof(sound));
	clockSet();
	sound.command[0] = sound.command[1] = 0xFF;
	sound.beat = hw.beat;
	arcZ80Power(&sound.cpu);
	sound.cpu.vector = 0xFF;
	ym2151Power(&sound.fm);
	arcStreamSet(&music, arcOutput.soundRate, arcOutput.soundRate, 0.80);
	for (unsigned i = 0; i < TALKERS; i++) {
		arcZ80Power(&sound.talker[i]);
		sound.talker[i].vector = 0xFF;
		msm5205Reset(&sound.voice[i]);
		arcStreamSet(&spoken[i], BEATS, arcOutput.soundRate, 0.60 * 8);
	}
	pins(0);
}

static void to(uint64_t ticks) {
	arcZ80Run(&sound.cpu, &bus, arcCycles(&sound.clock, ticks));
}

uint8_t cabalCopyRead(uint64_t ticks) {
	to(ticks);
	return sound.answer;
}

void cabalCopyWrite(uint64_t ticks, unsigned at, uint8_t data) {
	to(ticks);
	if (at < 2) {
		sound.command[at] = data;
	} else if (at == 4) {
		sound.cpu.nmi |= 1;
	}
}

void cabalCopyFrame(uint32_t length) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	int64_t const end = arcCycles(&sound.clock, length);
	to(length);
	ym2151ToOne(&sound.fm, end, &music);
	talkTo(length);
	unsigned const n = music.count - 1;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&music, sums, n);
	arcStreamMix(&spoken[0], sums, n), arcStreamMix(&spoken[1], sums, n);
	arcSoundFinish(sums, n);
	int64_t const passed = arcClockFrame(&sound.clock, length);
	arcZ80Frame(&sound.cpu, passed);
	arcZ80Frame(&sound.talker[0], passed), arcZ80Frame(&sound.talker[1], passed);
	ym2151Frame(&sound.fm, passed);
	sound.beat -= length;
	pins(sound.cpu.clock);
}
