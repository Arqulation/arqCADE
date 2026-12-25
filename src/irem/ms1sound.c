/* Copyright (c) Luca Elia, David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's jaleco/megasys1.cpp (BSD-3-Clause). */

#include "ms1sound.h"
#include "../msm5205.h"
#include "../ym2151.h"
#include "../ym2203.h"
#include "msm6295.h"

#include <string.h>

enum {
	PROGRAM = 0x20000, RAM = 0x8000, SMALL_PROGRAM = 0x4000, SMALL_RAM = 0x800, NIBBLES_PROGRAM = 0x10000,
	SAMPLE = SSG_SAMPLE / 2,               // clocks of the YM2203 to one of the PSG's samples
	NIBBLES_ASK = 450,                     // clocks of the third processor between its interrupts: 8 kHz
	NIBBLES_STEP = 128,                    // and between two samples of what it hands over
	BANK = 0x20000,
	FROM_CHIP = 4,                         // the level of the YM2151's interrupt, and the YM2203's
};
static struct {
	struct Arc68k cpu;
	struct ArcZ80 z80;                     // the first board's; or the one that hands out the nibbles
	struct ArcClock clock;                 // of whichever processor has the chips; the YMs have half of it
	struct Ym2151 fm;
	struct Ym2203 opn;
	struct Msm6295 oki[2];
	struct Msm5205 nibbles[2];
	uint64_t okiAt, okiRest, mixRest;
	int64_t stepAt, askAt;                 // of the nibbles' processor
	uint16_t ram[RAM], latch, answer;
	uint8_t small[SMALL_RAM];
	uint8_t asks, chipAsks;                // the levels that are asked for, a bit each
	uint8_t bank, third, odd;              // third: what the nibbles' processor is told
	uint8_t stopped[2];                    // the MSM5205s' resets
	uint8_t spare;
} sound;
static struct {
	enum Ms1Voices voices;
	uint32_t base, hertz, okiHertz;
	bool silent, chip, pair;
	const struct ArcMemory* samples[2];
} hw;
static struct Arc68kBus bus;
static struct ArcZ80Bus z80Bus;
static struct ArcStream fm, tones, spoken[2], steps;

static int64_t half(int64_t clock) {
	return (clock + sound.odd) >> 1;
}

static bool opn(void) {
	return hw.voices == MS1_ONE || hw.voices == MS1_NIBBLES || hw.voices == MS1_Z80;
}

static bool word(void) {                   // whether the processor is a 68000
	return hw.voices < MS1_Z80;
}

// --- The MSM6295s ---

static inline uint8_t okiByte(const struct ArcMemory* m, uint32_t at) {
	at = hw.voices == MS1_ALONE && at >= BANK ? at + (sound.bank % 7u) * BANK : at;
	return m && at < m->size ? m->data[at] : 0;
}
#define MSM6295_NAME(x) ms1Oki##x
#define MSM6295_BUS const struct ArcMemory
#define MSM6295_ROM(m, s, a) okiByte((m), (a))
#include "msm6295.inc"

static void okiTo(uint64_t ticks) {
	uint64_t const each = (uint64_t) ms1OkiDivider(&sound.oki[0]) * hw.base;
	sound.okiRest += ticks > sound.okiAt ? (ticks - sound.okiAt) * hw.okiHertz : 0;
	sound.okiAt = ticks > sound.okiAt ? ticks : sound.okiAt;
	for (; sound.okiRest >= each; sound.okiRest -= each) {
		for (unsigned i = 0; i < 2; i++) {
			int32_t level = 0;
			if (hw.samples[i] && !ms1OkiRun(hw.samples[i], &sound.oki[i], &level, 1)) {
				level = 0;
			}
			arcStreamAdd(&spoken[i], level, level);
		}
	}
}

static uint64_t nowTicks(void) {
	return arcTicks(&sound.clock, word() ? arc68kNow() : arcZ80Now());
}

static uint8_t okiRead(unsigned which) {
	okiTo(nowTicks());
	return hw.silent ? 0 : ms1OkiRead(&sound.oki[which]);
}

static void okiWrite(unsigned which, uint8_t data) {
	if (hw.samples[which]) {
		okiTo(nowTicks());
		ms1OkiWrite(hw.samples[which], &sound.oki[which], data);
	}
}

// --- The YMs ---

static void chipTo(int64_t clock) {
	if (opn()) {
		ym2203To(&sound.opn, half(clock), &fm, &tones);
	} else if (hw.chip) {
		ym2151To(&sound.fm, half(clock), &fm);
	}
}

static void askSet(void) {
	int level = 7;
	while (level && !(sound.asks >> level & 1)) {
		level--;
	}
	arc68kIrq(&sound.cpu, level);
}

static int64_t chipNext(void) {
	int64_t const next = opn() ? ym2203Next(&sound.opn) : ym2151Next(&sound.fm);
	return next < INT64_MAX ? next * 2 - sound.odd : next;
}

static void chipLine(int64_t clock) {      // its interrupt's edge is kept until the processor takes it
	bool const on = opn() ? ym2203Irq(&sound.opn) : ym2151Irq(&sound.fm, half(clock));
	if (word()) {
		sound.asks |= on && !sound.chipAsks ? 1 << FROM_CHIP : 0;
		askSet();
	} else {
		sound.z80.irq = on;
		sound.z80.event = chipNext();
	}
	sound.chipAsks = on;
}

static void chipWrite(unsigned port, uint8_t data, int64_t now) {
	chipTo(now);
	if (opn()) {
		ym2203Write(&sound.opn, port, data, half(now));
	} else {
		ym2151Write(&sound.fm, port, data);
	}
	chipLine(now);
	if (word()) {
		arc68kStop();                      // (its timers may ask earlier now)
	}
}

static uint8_t chipRead(unsigned port, int64_t now) {
	chipTo(now);
	uint8_t const data = opn() ? ym2203Read(&sound.opn, port, half(now)) : ym2151Read(&sound.fm, port, half(now));
	chipLine(now);
	return data;
}

// --- The processor that hands out nibbles ---

static void stepsTo(int64_t clock) {
	for (; sound.stepAt + NIBBLES_STEP <= clock; sound.stepAt += NIBBLES_STEP) {
		int32_t const level = sound.nibbles[0].level + sound.nibbles[1].level;
		arcStreamAdd(&steps, level, level);
	}
}

static uint8_t nibblesIn(uint16_t port) {
	return (port & 0xFF) == 1 ? sound.third : 0xFF;
}

static void nibblesOut(uint16_t port, uint8_t data) {
	unsigned const which = port & 0xFF;
	if (which > 1) {
		return;
	}
	stepsTo(arcZ80Now());
	sound.stopped[which] = data >> 7;
	if (data >> 7) {
		msm5205Reset(&sound.nibbles[which]);
	} else {
		msm5205Next(&sound.nibbles[which], data & 15);
	}
}

static void nibblesEvent(int64_t now) {
	(void) now;
	sound.z80.irq = 1;
	sound.askAt += NIBBLES_ASK;
	sound.z80.event = sound.askAt;
}

static void nibblesTaken(void) {
	sound.z80.irq = 0;
}

static void thirdTo(int64_t clock) {       // (it has half of the 68000's clock)
	if (hw.voices == MS1_NIBBLES) {
		arcZ80Run(&sound.z80, &z80Bus, half(clock));
	}
}

// --- The 68000's bus ---

static uint16_t readOther(uint32_t address, uint16_t mask) {
	(void) mask;
	switch (address >> 16 & 0xF) {
	case 0x4: return sound.latch;
	case 0x6: return hw.voices == MS1_CROSSED || hw.voices == MS1_SLOW ? sound.latch : 0;
	case 0x8: return (address & 0xFFFF) < 4 ? chipRead(address >> 1 & 1, arc68kNow()) : 0;
	case 0xA: return (address & 0xFFFF) < 2 && hw.samples[0] ? okiRead(0) : 0;
	case 0xC: return (address & 0xFFFF) < 2 && hw.samples[1] ? okiRead(1) : 0;
	default: return 0;
	}
}

static void writeOther(uint32_t address, uint16_t data, uint16_t mask) {
	bool const crossed = hw.voices == MS1_CROSSED || hw.voices == MS1_SLOW, low = mask & 0x00FF;
	unsigned const at = address & 0xFFFF;
	switch (address >> 16 & 0xF) {
	case 0x4: sound.answer = crossed && at < 2 ? data : sound.answer; break;
	case 0x6: sound.answer = at < 2 ? data : sound.answer; break;
	case 0x8:
		if (at < 4 && low) {
			chipWrite(at >> 1, (uint8_t) data, arc68kNow());
		}
		break;
	case 0xA:                              // (the first boards look at neither strobe: a byte is on both halves of the bus)
		if (at < 4 && (low || hw.voices == MS1_FULL)) {
			okiWrite(0, (uint8_t) data);
		}
		break;
	case 0xC:
		if (hw.voices == MS1_NIBBLES && at < 2 && low) {
			thirdTo(arc68kNow());
			sound.third = (uint8_t) data;
		} else if (at < 4 && (low || hw.voices == MS1_FULL)) {
			okiWrite(1, (uint8_t) data);
		}
		break;
	default: break;
	}
}

static void taken(int level) {
	sound.asks &= (uint8_t) ~(1 << level);
	askSet();
}

// --- The Z80's ---

static uint8_t smallRead(uint16_t address) {
	return address == 0xE000 ? (uint8_t) sound.latch : 0;
}

static void nowhere(uint16_t address, uint8_t data) {
	(void) address, (void) data;
}

static uint8_t smallIn(uint16_t port) {
	return (port & 0xFF) < 2 ? chipRead(port & 1, arcZ80Now()) : 0;
}

static void smallOut(uint16_t port, uint8_t data) {
	if ((port & 0xFF) < 2) {
		chipWrite(port & 1, data, arcZ80Now());
	}
}

static void smallEvent(int64_t now) {
	chipTo(now);
	chipLine(now);
}

// --- What the board calls ---

static void clockSet(void) {
	sound.clock.hertz = hw.hertz, sound.clock.base = hw.base;
	sound.clock.rest %= hw.base;
}

static void loaded(void) {
	clockSet();
	arc68kLoaded(&sound.cpu);
	arcZ80Loaded(&sound.z80);
	ym2151Loaded(&sound.fm);
	ym2203Loaded(&sound.opn);
	sound.odd &= 1, sound.bank &= 7, sound.asks &= 0xFE, sound.chipAsks &= 1;
	uint64_t const each = (uint64_t) 165 * hw.base;
	sound.okiAt = 0, sound.okiRest %= each, sound.mixRest %= 44ull * hw.base;
	for (unsigned i = 0; i < 2; i++) {
		ms1OkiLoaded(&sound.oki[i]);
		msm5205Loaded(&sound.nibbles[i]);
		sound.stopped[i] &= 1;
		arcStreamLoaded(&spoken[i]);
	}
	sound.stepAt = sound.stepAt <= 0 && sound.stepAt > -NIBBLES_STEP ? sound.stepAt : 0;
	sound.askAt = sound.askAt > -ARC_Z80_LATE && sound.askAt <= NIBBLES_ASK ? sound.askAt : NIBBLES_ASK;
	arcStreamLoaded(&fm), arcStreamLoaded(&tones), arcStreamLoaded(&steps);
	if (hw.voices == MS1_NIBBLES) {
		sound.z80.event = sound.askAt;
	} else if (hw.voices == MS1_Z80) {
		sound.z80.event = chipNext();
	}
	askSet();
}

bool ms1SoundLoad(enum Ms1Voices which, uint32_t base, bool silent) {
	const struct ArcMemory* const program = arcMemory("audiocpu");
	memset(&hw, 0, sizeof(hw));
	hw.voices = which, hw.base = base, hw.silent = silent;
	hw.hertz = which == MS1_Z80 ? 3000000 : which == MS1_NIBBLES ? 7200000 : 7000000;
	hw.okiHertz = which == MS1_ALONE || which == MS1_SLOW ? 2000000 : 4000000;
	hw.chip = which < MS1_ALONE;
	if (hw.chip && (!program || program->size < (which == MS1_Z80 ? SMALL_PROGRAM : PROGRAM))) {
		return false;
	}
	hw.samples[0] = which == MS1_Z80 || which == MS1_NIBBLES || which == MS1_NONE ? NULL : arcMemory("oki1");
	hw.samples[1] = which <= MS1_SLOW ? arcMemory("oki2") : NULL;
	memset(&bus, 0, sizeof(bus));
	memset(&z80Bus, 0, sizeof(z80Bus));
	z80Bus.writeOther = nowhere;
	if (word()) {
		arcWordsToHost(program->data, program->size);
		for (uint32_t at = 0; at < 1 << 24; at += 1 << 20) {
			arc68kMap(&bus, at, at + PROGRAM - 1, program->data, NULL);
			arc68kMap(&bus, at + 0xE0000, at + 0xEFFFF, sound.ram, sound.ram);
			arc68kMap(&bus, at + 0xF0000, at + 0xFFFFF, sound.ram, sound.ram);
		}
		bus.readOther = readOther, bus.writeOther = writeOther, bus.acknowledge = taken;
	} else if (which == MS1_Z80) {
		arcZ80Map(&z80Bus, 0x0000, SMALL_PROGRAM - 1, program->data, NULL);
		arcZ80Map(&z80Bus, 0xC000, 0xC000 + SMALL_RAM - 1, sound.small, sound.small);
		z80Bus.readOther = smallRead, z80Bus.in = smallIn, z80Bus.out = smallOut, z80Bus.event = smallEvent;
	}
	if (which == MS1_NIBBLES) {
		const struct ArcMemory* const third = arcMemory("extracpu");
		if (!third || third->size < NIBBLES_PROGRAM) {
			return false;
		}
		arcZ80Map(&z80Bus, 0x0000, NIBBLES_PROGRAM - 1, third->data, NULL);
		z80Bus.in = nibblesIn, z80Bus.out = nibblesOut, z80Bus.event = nibblesEvent, z80Bus.acknowledge = nibblesTaken;
	}
	arcStatePart(&sound, sizeof(sound), loaded);
	arcStreamPart(&fm), arcStreamPart(&tones), arcStreamPart(&spoken[0]), arcStreamPart(&spoken[1]), arcStreamPart(&steps);
	arcOutput.soundRate = hw.chip ? hw.hertz / 2.0 / (opn() ? SAMPLE : YM2151_SAMPLE) : hw.okiHertz / 44.0;
	return true;
}

void ms1SoundPower(void) {
	double const rate = arcOutput.soundRate, clock = hw.hertz / 2.0;
	memset(&sound, 0, sizeof(sound));
	clockSet();
	ym2151Power(&sound.fm);
	ym2203Power(&sound.opn);
	sound.opn.ssg.sample = SAMPLE;
	arcStreamSet(&fm, opn() ? clock / YM2203_FM : clock / YM2151_SAMPLE, rate, hw.voices == MS1_Z80 ? 0.5 : 0.8);
	arcStreamSet(&tones, clock / SAMPLE, rate, hw.voices == MS1_Z80 ? 0.5 : 0.8);
	arcStreamSet(&steps, clock / NIBBLES_STEP, rate, 8);
	for (unsigned i = 0; i < 2; i++) {
		ms1OkiPower(&sound.oki[i], true);
		arcStreamSet(&spoken[i], (double) hw.okiHertz / ms1OkiDivider(&sound.oki[i]), rate, hw.voices == MS1_ALONE ? 16 : 0.3 * 16);
		msm5205Reset(&sound.nibbles[i]);
	}
	sound.askAt = NIBBLES_ASK;
	if (word()) {
		arc68kPower(&sound.cpu, &bus);
	}
	arcZ80Power(&sound.z80);
	if (hw.voices == MS1_NIBBLES) {
		sound.z80.event = sound.askAt;
	} else if (hw.voices == MS1_Z80) {
		chipLine(0);
	}
}

void ms1SoundTo(uint64_t ticks) {
	int64_t const until = arcCycles(&sound.clock, ticks);
	if (hw.voices == MS1_Z80) {
		arcZ80Run(&sound.z80, &z80Bus, until);
	} else if (word()) {
		while (sound.cpu.clock < until) {
			int64_t next = chipNext();
			if (next <= sound.cpu.clock) {
				chipTo(sound.cpu.clock);
				chipLine(sound.cpu.clock);
				next = chipNext();
				next = next > sound.cpu.clock ? next : sound.cpu.clock + 1;
			}
			arc68kRun(&sound.cpu, &bus, next < until ? next : until);
		}
		thirdTo(until);
	}
}

void ms1SoundSend(uint16_t data, int level) {
	sound.latch = data;
	if (word()) {
		sound.asks |= (uint8_t) (1 << level);
		askSet();
	}
}

void ms1SoundHold(bool held) {
	if (!word()) {
		return;
	}
	if (held) {
		int64_t const clock = sound.cpu.clock;
		okiTo(arcTicks(&sound.clock, clock));
		chipTo(clock);
		if (opn()) {
			ym2203Reset(&sound.opn);
		} else {
			ym2151Reset(&sound.fm);
		}
		ms1OkiReset(&sound.oki[0]), ms1OkiReset(&sound.oki[1]);
		sound.chipAsks = 0;
		if (!sound.cpu.held) {
			arc68kReset(&sound.cpu, &bus);
		}
	}
	sound.cpu.held = held;
}

uint16_t ms1SoundAnswer(void) {
	return sound.answer;
}

uint8_t ms1SoundVoices(uint64_t ticks) {
	okiTo(ticks);
	return ms1OkiRead(&sound.oki[0]);
}

void ms1SoundCommand(uint64_t ticks, uint8_t data) {
	okiTo(ticks);
	ms1OkiWrite(hw.samples[0], &sound.oki[0], data);
}

void ms1SoundBank(uint64_t ticks, unsigned bank) {
	okiTo(ticks);
	sound.bank = bank & 7;
}

void ms1SoundFrame(uint32_t length) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	int64_t const end = arcCycles(&sound.clock, length);
	ms1SoundTo(length);
	chipTo(end);
	okiTo(length);
	unsigned n;
	if (hw.chip) {
		n = (opn() ? tones.count : fm.count) - 1;
	} else {                                   // (three of the output's samples to one of the MSM6295's)
		uint64_t const due = (uint64_t) length * hw.okiHertz + sound.mixRest;
		n = (unsigned) (due / (44ull * hw.base));
		sound.mixRest = due % (44ull * hw.base);
	}
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	if (hw.chip) {
		arcStreamMix(&fm, sums, n);
	}
	if (opn()) {
		arcStreamMix(&tones, sums, n);
	}
	for (unsigned i = 0; i < 2; i++) {
		if (hw.samples[i]) {
			arcStreamMix(&spoken[i], sums, n);
		} else {
			spoken[i].count = 1;
		}
	}
	if (hw.voices == MS1_NIBBLES) {
		stepsTo(half(end));
		arcStreamMix(&steps, sums, n);
	}
	arcSoundFinish(sums, n);
	int64_t const passed = arcClockFrame(&sound.clock, length), theirs = half(passed);
	if (word()) {
		arc68kFrame(&sound.cpu, passed);
	}
	if (opn()) {
		ym2203Frame(&sound.opn, theirs);
	} else if (hw.chip) {
		ym2151Frame(&sound.fm, theirs);
	}
	sound.odd = (uint8_t) ((passed + sound.odd) & 1);
	sound.okiAt = 0;
	if (hw.voices == MS1_NIBBLES) {
		arcZ80Frame(&sound.z80, theirs);
		sound.stepAt -= theirs, sound.askAt -= theirs;
		sound.z80.event = sound.askAt;
	} else if (hw.voices == MS1_Z80) {
		arcZ80Frame(&sound.z80, passed);
		sound.z80.event = chipNext();
	}
}
