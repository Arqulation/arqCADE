/* Copyright (c) Jarek Parchanski
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's seibu/toki.cpp (BSD-3-Clause). */

#include "datsu.h"
#include "../msm5205.h"
#include "../ym3812.h"

#include <string.h>

enum { HERTZ = 4000000, FM_HERTZ = 3579545, TALK_HERTZ = 384000, TALK_BEAT = 96, TALK_TAKEN = 6, FIXED = 0x8000, BANK = 0x4000 };
static struct {
	struct ArcZ80 cpu;
	struct ArcClock clock, fmClock, talkClock;
	struct Ym3812 fm;
	struct Msm5205 voice;
	int64_t talkAt;                    // when the MSM5205 takes its next nibble, in its clocks
	uint8_t ram[0x800];
	uint8_t latch, byte, silent;       // what was sent; what is left of the MSM5205's byte; and whether it is held in reset
	uint8_t second, bank, spare[3];    // every second beat asks for a byte
} sound;
static struct {
	uint32_t base;
	const uint8_t* program;
} hw;
static struct ArcZ80Bus bus;
static struct ArcStream notes, spoken;

static uint64_t nowTicks(void) {
	return arcTicks(&sound.clock, arcZ80Now());
}

static void fmTo(uint64_t ticks) {
	ym3812To(&sound.fm, arcCycles(&sound.fmClock, ticks), &notes);
}

static void beatPlan(int64_t now) {
	int64_t const at = arcCycles(&sound.clock, arcTicks(&sound.talkClock, sound.talkAt));
	sound.cpu.event = at <= now ? now + 1 : at;
}

static void beat(int64_t now) {
	if (sound.silent) {
		msm5205Reset(&sound.voice);
	} else {
		msm5205Next(&sound.voice, sound.byte & 15);
	}
	int const level = sound.voice.level & ~3;
	arcStreamAdd(&spoken, level, level);
	sound.byte >>= 4;
	sound.second ^= 1;
	sound.cpu.nmi |= sound.second;
	sound.talkAt += TALK_BEAT;
	beatPlan(now);
}

static uint8_t readOther(uint16_t at) {
	if ((at & 0xFFF6) == 0xEC00) {
		fmTo(nowTicks());
		return ym3812Read(&sound.fm, at & 1);
	}
	if (at == 0xF800) {
		sound.cpu.irq = 0;
		return sound.latch;
	}
	return 0;
}

static void bankSet(void) {
	arcZ80Map(&bus, 0x8000, 0xBFFF, hw.program + FIXED + sound.bank * BANK, NULL);
}

static void writeOther(uint16_t at, uint8_t data) {
	if ((at & 0xFFF6) == 0xEC00) {
		fmTo(nowTicks());
		ym3812Write(&sound.fm, at & 1, data);
	} else if (at == 0xE000) {
		sound.bank = data & 1, sound.silent = data >> 3 & 1;
		bankSet();
	} else if (at == 0xE400) {
		sound.byte = data;
	}
}

// --- The board's side ---

static void clocksSet(void) {
	sound.clock.hertz = HERTZ, sound.fmClock.hertz = FM_HERTZ, sound.talkClock.hertz = TALK_HERTZ;
	sound.clock.base = sound.fmClock.base = sound.talkClock.base = hw.base;
}

static void loaded(void) {
	clocksSet();
	sound.clock.rest %= hw.base, sound.fmClock.rest %= hw.base, sound.talkClock.rest %= hw.base;
	arcZ80Loaded(&sound.cpu);
	ym3812Loaded(&sound.fm), msm5205Loaded(&sound.voice);
	arcStreamLoaded(&notes), arcStreamLoaded(&spoken);
	sound.talkAt = sound.talkAt < 0 || sound.talkAt > 2 * TALK_BEAT ? TALK_BEAT : sound.talkAt;
	sound.silent &= 1, sound.second &= 1, sound.bank &= 1;
	bankSet();
}

bool datsuLoad(uint32_t base) {
	const struct ArcMemory* const program = arcMemory("audiocpu");
	if (!program || program->size < FIXED + 2 * BANK) {
		return false;
	}
	hw.base = base, hw.program = program->data;
	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.event = beat;
	arcZ80Map(&bus, 0x0000, FIXED - 1, hw.program, NULL);
	arcZ80Map(&bus, 0xF000, 0xF7FF, sound.ram, sound.ram);
	bankSet();
	arcOutput.soundRate = (double) FM_HERTZ / YM3812_SAMPLE;
	arcStatePart(&sound, sizeof(sound), loaded);
	arcStreamPart(&notes), arcStreamPart(&spoken);
	return true;
}

void datsuPower(void) {
	memset(&sound, 0, sizeof(sound));
	clocksSet();
	arcZ80Power(&sound.cpu);
	sound.cpu.vector = 0xFF;
	ym3812Power(&sound.fm);
	msm5205Reset(&sound.voice);
	arcStreamSet(&notes, arcOutput.soundRate, arcOutput.soundRate, 1.0);
	arcStreamSet(&spoken, (double) TALK_HERTZ / TALK_BEAT, arcOutput.soundRate, 0.60 * 8);
	sound.talkAt = TALK_BEAT + TALK_TAKEN;
	bankSet();
	beatPlan(0);
}

void datsuTo(uint64_t ticks) {
	arcZ80Run(&sound.cpu, &bus, arcCycles(&sound.clock, ticks));
}

void datsuSend(uint64_t ticks, uint8_t data) {
	datsuTo(ticks);
	sound.latch = data, sound.cpu.irq = 1;     // (until it is read)
}

void datsuFrame(uint32_t length) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	datsuTo(length);
	fmTo(length);
	unsigned const n = notes.count - 1;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&notes, sums, n), arcStreamMix(&spoken, sums, n);
	arcSoundFinish(sums, n);
	arcZ80Frame(&sound.cpu, arcClockFrame(&sound.clock, length));
	ym3812Frame(&sound.fm, arcClockFrame(&sound.fmClock, length));
	sound.talkAt -= arcClockFrame(&sound.talkClock, length);
	beatPlan(sound.cpu.clock);
}
