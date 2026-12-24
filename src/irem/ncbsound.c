/* Copyright (c) Carlos A. Lozano
 * Copyright (c) Luca Elia, Olivier Galibert
 * Copyright (c) David Haywood, Phil Stroffolino
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's nichibutsu/terracre.cpp, galivan.cpp and armedf.cpp (BSD-3-Clause). */

#include "ncbsound.h"
#include "../dac.h"
#include "../filter.h"
#include "../ym2203.h"
#include "../ym3526.h"
#include "../ym3812.h"

#include <string.h>

enum {
	HERTZ = 4000000,           // the Z80's and the chip's
	PERIOD = 512,              // from one interrupt to the next
	SAMPLE = HERTZ / NCB_SOUND_RATE, FM_SAMPLE = 72, RAM = 0x4000,
};

static struct {
	struct ArcZ80 cpu;
	struct ArcClock clock;
	struct Ym3526 opl;
	struct Ym3812 opl2;
	struct Ym2203 opn;
	struct ArcDac dac[2];
	struct ArcPair fmPair, dacPair[2], tonePair;
	uint8_t latch;
	uint8_t spare[7];
	uint8_t ram[RAM];
} sound;
static struct NcbSoundWires wires;
static uint32_t base;
static struct ArcZ80Bus bus;
static struct ArcStream fm, tones, voices[2];

// The low-passes, all of the second order. The FM's: 4.7 kilohms twice, 3.3 and 1 nF, so 18,641 Hz
static const struct ArcPairOf fmPass = { 137776528, 186601511, 96069144 };
// The DACs': 10 and 4.7 nF, with 22 kilohms (1,055 Hz) or 10 (2,322 Hz)
static const struct ArcPairOf dacPass[2] = { { 703453, -497722684, 232101041 }, { 3140758, -450835380, 194962957 } };
// The YM2203's third PSG channel: 10 kilohms twice, 22 and 10 nF (1,073 Hz)
static const struct ArcPairOf tonePass = { 727351, -497629257, 232103203 };
enum { TONES_AB = 8823, TONE_C = 6258 };  // of 65536: how loud that is and the other two are, behind their amplifiers, which turn them over

static void pass(struct ArcStream* s, unsigned from, struct ArcPair* f, const struct ArcPairOf* c) {
	for (; from < s->count; from++) {
		s->left[from] = s->right[from] = arcPair(f, c, s->left[from]);
	}
}

static void chipTo(int64_t clock) {
	static const uint8_t sides[4][2] = { { 100, 0 }, { 100, 0 }, { 0, 100 }, { 100, 100 } };
	unsigned const had = fm.count;
	if (wires.chip == NCB_YM2203) {
		unsigned from = tones.count;
		ym2203ToLevels(&sound.opn, clock, &fm, &tones, sides);
		for (; from < tones.count; from++) {
			int32_t const c = arcPair(&sound.tonePair, &tonePass, tones.right[from]);
			tones.left[from] = tones.right[from] = -(int32_t) (((int64_t) tones.left[from] * TONES_AB + (int64_t) c * TONE_C) >> 16);
		}
	} else if (wires.chip == NCB_YM3812) {
		ym3812To(&sound.opl2, clock, &fm);
	} else {
		ym3526To(&sound.opl, clock, &fm);
	}
	pass(&fm, had, &sound.fmPair, &fmPass);
}

static void dacTo(unsigned n, int64_t clock) {
	unsigned const had = voices[n].count;
	arcDacTo(&sound.dac[n], SAMPLE, clock, &voices[n]);
	pass(&voices[n], had, &sound.dacPair[n], &dacPass[wires.small]);
}

// --- The Z80's bus ---

static uint8_t nothing(uint16_t at) {
	(void) at;
	return 0;
}

static void nowhere(uint16_t address, uint8_t data) {
	(void) address, (void) data;
}

static uint8_t portIn(uint16_t port) {
	switch (port & 0xFF) {
	case 4:
		sound.latch = 0;
		return 0;
	case 6: return sound.latch;
	default: return 0;
	}
}

static void portOut(uint16_t port, uint8_t data) {
	int64_t const now = arcZ80Now();
	switch (port & 0xFF) {
	case 0: case 1:
		chipTo(now);
		if (wires.chip == NCB_YM2203) {
			ym2203Write(&sound.opn, port & 1, data, now);
		} else if (wires.chip == NCB_YM3812) {
			ym3812Write(&sound.opl2, port & 1, data);
		} else {
			ym3526Write(&sound.opl, port & 1, data);
		}
		break;
	case 2: case 3:
		dacTo(port & 1, now);
		arcDacWrite(&sound.dac[port & 1], data);
		break;
	default: break;
	}
}

static void tick(int64_t now) {
	(void) now;
	sound.cpu.irq = 1;
	sound.cpu.event += PERIOD;
}

static void taken(void) {
	sound.cpu.irq = 0;
}

static void runTo(uint64_t ticks) {
	arcZ80Run(&sound.cpu, &bus, arcCycles(&sound.clock, ticks));
}

// --- What the board does with it ---

static void loaded(void) {
	sound.clock.hertz = HERTZ, sound.clock.base = base, sound.clock.rest %= base;
	arcZ80Loaded(&sound.cpu);
	if (sound.cpu.event < sound.cpu.clock - ARC_Z80_LATE || sound.cpu.event > sound.cpu.clock + PERIOD) {
		sound.cpu.event = sound.cpu.clock + PERIOD;
	}
	ym2203Loaded(&sound.opn), ym3526Loaded(&sound.opl), ym3812Loaded(&sound.opl2);
	arcDacLoaded(&sound.dac[0], SAMPLE), arcDacLoaded(&sound.dac[1], SAMPLE);
	arcStreamLoaded(&fm), arcStreamLoaded(&tones), arcStreamLoaded(&voices[0]), arcStreamLoaded(&voices[1]);
}

bool ncbSoundLoad(const struct NcbSoundWires* w, uint32_t ticks) {
	const struct ArcMemory* const program = arcMemory("audiocpu");
	if (!program || program->size < 0x10000) {
		return false;
	}
	wires = *w, base = ticks;
	memset(&bus, 0, sizeof(bus));
	bus.readOther = nothing, bus.writeOther = nowhere, bus.in = portIn, bus.out = portOut, bus.event = tick, bus.acknowledge = taken;
	arcZ80Map(&bus, 0x0000, (uint16_t) (w->ram - 1), program->data, NULL);
	arcZ80Map(&bus, w->ram, w->ramEnd, sound.ram, sound.ram);
	arcOutput.soundRate = NCB_SOUND_RATE;
	arcStatePart(&sound, sizeof(sound), loaded);
	arcStreamPart(&fm), arcStreamPart(&tones), arcStreamPart(&voices[0]), arcStreamPart(&voices[1]);
	return true;
}

void ncbSoundPower(void) {
	memset(&sound, 0, sizeof(sound));
	sound.clock.hertz = HERTZ, sound.clock.base = base;
	arcZ80Power(&sound.cpu);
	sound.cpu.vector = 0xFF, sound.cpu.event = PERIOD;
	ym3526Power(&sound.opl), ym3812Power(&sound.opl2), ym2203Power(&sound.opn);
	arcStreamSet(&fm, (double) HERTZ / FM_SAMPLE, NCB_SOUND_RATE, wires.fm);
	arcStreamSet(&tones, NCB_SOUND_RATE, NCB_SOUND_RATE, wires.chip == NCB_YM2203 ? 1.0 : 0.0);
	for (unsigned i = 0; i < 2; i++) {
		arcDacPower(&sound.dac[i]);
		arcStreamSet(&voices[i], NCB_SOUND_RATE, NCB_SOUND_RATE, wires.dac[i]);
	}
}

void ncbSoundSend(uint64_t ticks, uint8_t data) {
	runTo(ticks);
	sound.latch = (uint8_t) (data << 1 | 1);
}

void ncbSoundFrame(uint32_t ticks) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	runTo(ticks);
	int64_t const end = arcCycles(&sound.clock, ticks);
	chipTo(end), dacTo(0, end), dacTo(1, end);

	unsigned const n = voices[0].count - 1;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&fm, sums, n), arcStreamMix(&voices[0], sums, n), arcStreamMix(&voices[1], sums, n);
	if (wires.chip == NCB_YM2203) {
		arcStreamMix(&tones, sums, n);
	}
	arcSoundFinish(sums, n);
	int64_t const cycles = arcClockFrame(&sound.clock, ticks);
	arcZ80Frame(&sound.cpu, cycles);
	if (wires.chip == NCB_YM2203) {
		ym2203Frame(&sound.opn, cycles);
	} else if (wires.chip == NCB_YM3812) {
		ym3812Frame(&sound.opl2, cycles);
	} else {
		ym3526Frame(&sound.opl, cycles);
	}
	arcDacFrame(&sound.dac[0], cycles), arcDacFrame(&sound.dac[1], cycles);
}
