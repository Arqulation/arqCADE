/* Copyright (c) Bryan McPhail
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's irem/m92.cpp and m107.cpp (BSD-3-Clause). */

#include "v35sound.h"
#include "../cpunec.h"
#include "../ym2151.h"
#include "ga20.h"

#include <string.h>

enum { RAM = 0x4000, PROGRAM = 0x20000, RAM_AT = 0xA0000, CHIPS_AT = 0xA8000 };
enum { FROM_CHIP, FROM_MAIN };  // INTP0 and INTP1
static struct {
	struct ArcNec cpu;
	struct Ym2151 fm;
	struct Ga20 samples;
	uint8_t ram[RAM];
	uint8_t sent, answer, answers;
	uint8_t stereo;
	uint8_t spare[4];
} part;
static struct ArcNecBus bus;
static const struct ArcMemory* rom;
static struct ArcStream fm, spoken;

static int64_t now(void) {
	return arcNecNow() / V35SOUND_DIVIDER;
}

static void chipTo(int64_t clock) {
	if (part.stereo) {
		ym2151To(&part.fm, clock, &fm);
	} else {
		ym2151ToOne(&part.fm, clock, &fm);
	}
}

static void pins(void) {
	arcNecPin(&part.cpu, FROM_CHIP, ym2151Irq(&part.fm, part.fm.at));
	int64_t const next = ym2151Next(&part.fm);
	part.cpu.event = next == INT64_MAX ? INT64_MAX : next * V35SOUND_DIVIDER;
}

static void event(int64_t clock) {
	chipTo((clock + V35SOUND_DIVIDER - 1) / V35SOUND_DIVIDER);
	pins();
}

static uint16_t readOther(uint32_t address, uint16_t mask) {
	unsigned const at = address - CHIPS_AT;
	if (!(mask & 0x00FF) || at >= 0x48) {
		return 0;
	}
	if (at < 0x40) {
		ga20To(&part.samples, now(), rom, &spoken);
		return ga20Read(&part.samples, at >> 1);
	}
	if (at < 0x44) {
		chipTo(now());
		uint8_t const data = ym2151Read(&part.fm, at >> 1 & 1, now());
		pins();
		return data;
	}
	return at == 0x44 ? part.sent : 0;
}

static void writeOther(uint32_t address, uint16_t data, uint16_t mask) {
	unsigned const at = address - CHIPS_AT;
	if (!(mask & 0x00FF) || at >= 0x48) {
		return;
	}
	if (at < 0x40) {
		ga20To(&part.samples, now(), rom, &spoken);
		ga20Write(&part.samples, at >> 1, (uint8_t) data);
	} else if (at < 0x44) {
		chipTo(now());
		ym2151Write(&part.fm, at >> 1 & 1, (uint8_t) data);
		pins();
	} else if (at == 0x44) {  // what was sent is acknowledged
		arcNecPin(&part.cpu, FROM_MAIN, false);
	} else {
		part.answer = (uint8_t) data, part.answers = 1;
	}
}

static void loaded(void) {
	arcNecLoaded(&part.cpu, &bus);
	ym2151Loaded(&part.fm);
	ga20Loaded(&part.samples);
	arcStreamLoaded(&fm);
	arcStreamLoaded(&spoken);
	part.answers &= 1, part.stereo &= 1;
}

bool v35SoundLoad(enum IremCipher which) {
	const struct ArcMemory* const program = arcMemory("soundcpu");
	rom = arcMemory("irem");
	if (!program || program->size < PROGRAM || !rom) {
		return false;
	}
	memset(&bus, 0, sizeof(bus));
	bus.kind = ARC_V35, bus.opcodes = iremOpcodes[which];
	bus.readOther = readOther, bus.writeOther = writeOther, bus.event = event;
	arcNecMap(&bus, 0x00000, PROGRAM - 1, program->data, NULL);
	arcNecMap(&bus, 0xFFC00, 0xFFFFF, program->data + PROGRAM - 0x400, NULL);
	arcNecMap(&bus, RAM_AT, RAM_AT + RAM - 1, part.ram, part.ram);
	arcStatePart(&part, sizeof(part), loaded);
	arcStreamPart(&fm);
	arcStreamPart(&spoken);
	return true;
}

void v35SoundPower(bool stereo) {
	memset(&part, 0, sizeof(part));
	part.stereo = stereo;
	ym2151Power(&part.fm);
	ga20Power(&part.samples);
	double const rate = arcOutput.soundRate;
	arcStreamSet(&fm, V35SOUND_RATE, rate, 0.4);
	arcStreamSet(&spoken, V35SOUND_RATE, rate, stereo ? 1.0 : 2.0);  // (it has two outputs with the same on both)
	arcNecPower(&part.cpu, &bus);
	pins();
}

void v35SoundTo(int64_t clock) {
	arcNecRun(&part.cpu, &bus, clock * V35SOUND_DIVIDER);
}

void v35SoundReset(int64_t clock, bool held) {
	v35SoundTo(clock);
	if (held && !part.cpu.held) {
		arcNecReset(&part.cpu, &bus);
	}
	part.cpu.held = held;
}

void v35SoundSend(int64_t clock, uint8_t data) {
	v35SoundTo(clock);
	part.sent = data;
	arcNecPin(&part.cpu, FROM_MAIN, true);
}

uint8_t v35SoundAnswer(int64_t clock) {
	v35SoundTo(clock);
	part.answers = 0;
	return part.answer;
}

bool v35SoundAnswers(void) {
	return part.answers;
}

void v35SoundFrame(int64_t clock, int64_t passed) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	v35SoundTo(clock);
	chipTo(clock);
	ga20To(&part.samples, clock, rom, &spoken);
	unsigned const n = (fm.count < spoken.count ? fm.count : spoken.count) - 1;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&fm, sums, n);
	arcStreamMix(&spoken, sums, n);
	arcSoundFinish(sums, n);
	arcNecFrame(&part.cpu, &bus, passed * V35SOUND_DIVIDER);
	ym2151Frame(&part.fm, passed);
	ga20Frame(&part.samples, passed);
	pins();
}
