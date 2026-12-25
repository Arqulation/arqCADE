/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

#include "opnsound.h"
#include "../ym2203.h"

#include <string.h>

enum { SAMPLE = SSG_SAMPLE / 2 };
static struct {
	struct ArcZ80 cpu;
	struct ArcClock clock, chipClock;
	struct Ym2203 opn[2];
	uint8_t ram[0x800];
	uint8_t latch, asked;
	uint8_t spare[6];
} sound;
static struct OpnSoundWires wires;
static unsigned chips;
static uint32_t ticksBase;
static struct ArcZ80Bus bus;
static struct ArcStream fm[2], tones[2];

static int64_t chipNow(void) {
	return arcCycles(&sound.chipClock, arcTicks(&sound.clock, arcZ80Now()));
}

static void chipsTo(int64_t clock) {
	for (unsigned i = 0; i < chips; i++) {
		ym2203To(&sound.opn[i], clock, &fm[i], &tones[i]);
	}
}

static void pins(void) {
	int64_t const timer = wires.asks ? ym2203Next(&sound.opn[0]) : INT64_MAX;
	sound.cpu.irq = (wires.asks && ym2203Irq(&sound.opn[0])) || sound.asked;
	sound.cpu.event = timer == INT64_MAX ? timer : arcCycles(&sound.clock, arcTicks(&sound.chipClock, timer > 0 ? timer : 0)) + 1;
}

static void event(int64_t now) {
	chipsTo(arcCycles(&sound.chipClock, arcTicks(&sound.clock, now)));
	pins();
	sound.cpu.event = sound.cpu.event <= now ? now + 1 : sound.cpu.event;
}

static void taken(void) {
	sound.asked = 0;
	pins();
}

static uint8_t chipRead(unsigned which, unsigned port) {
	int64_t const now = chipNow();
	chipsTo(now);
	uint8_t const data = port && which && wires.latch == OPNSOUND_NONE && sound.opn[1].address == 0x0E ? sound.latch  // (at its port A)
		: ym2203Read(&sound.opn[which], port, now);
	pins();
	return data;
}

static void chipWrite(unsigned which, unsigned port, uint8_t data) {
	int64_t const now = chipNow();
	chipsTo(now);
	ym2203Write(&sound.opn[which], port, data, now);
	pins();
}

static int chipAt(uint16_t at) {
	return (at & ~1u) == wires.chip[0] ? 0 : (at & ~1u) == wires.chip[1] ? 1 : -1;
}

static uint8_t memoryRead(uint16_t at) {
	int const which = wires.memory ? chipAt(at) : -1;
	if (at == wires.latch) {
		uint8_t const data = sound.latch;
		sound.latch &= wires.once ? 0x7F : 0xFF;
		return data;
	}
	return which >= 0 ? chipRead((unsigned) which, at & 1) : 0;
}

static void memoryWrite(uint16_t at, uint8_t data) {
	int const which = wires.memory ? chipAt(at) : -1;
	if (which >= 0) {
		chipWrite((unsigned) which, at & 1, data);
	}
}

static uint8_t portRead(uint16_t port) {
	int const which = wires.memory ? -1 : chipAt(port & 0xFF);
	return which >= 0 ? chipRead((unsigned) which, port & 1) : 0;
}

static void portWrite(uint16_t port, uint8_t data) {
	int const which = wires.memory ? -1 : chipAt(port & 0xFF);
	if (which >= 0) {
		chipWrite((unsigned) which, port & 1, data);
	}
}

static void clocksSet(void) {
	sound.clock.hertz = wires.hertz, sound.chipClock.hertz = wires.chipHertz;
	sound.clock.base = sound.chipClock.base = ticksBase;
}

static void loaded(void) {
	clocksSet();
	sound.clock.rest %= ticksBase, sound.chipClock.rest %= ticksBase;
	arcZ80Loaded(&sound.cpu);
	sound.asked &= 1;
	for (unsigned i = 0; i < chips; i++) {
		ym2203Loaded(&sound.opn[i]);
		arcStreamLoaded(&fm[i]), arcStreamLoaded(&tones[i]);
	}
}

bool opnSoundLoad(const struct OpnSoundWires* w, const struct ArcMemory* program, uint32_t base) {
	wires = *w;
	ticksBase = base;
	chips = wires.chip[1] == OPNSOUND_NONE ? 1 : 2;
	if (!program || program->size < wires.rom) {
		return false;
	}
	memset(&bus, 0, sizeof(bus));
	bus.readOther = memoryRead, bus.writeOther = memoryWrite, bus.in = portRead, bus.out = portWrite, bus.event = event, bus.acknowledge = taken;
	arcZ80Map(&bus, 0x0000, (uint16_t) (wires.rom - 1), program->data, NULL);
	arcZ80Map(&bus, wires.ram, (uint16_t) (wires.ram + sizeof(sound.ram) - 1), sound.ram, sound.ram);
	arcOutput.soundRate = (double) wires.chipHertz / SAMPLE;
	arcStatePart(&sound, sizeof(sound), loaded);
	for (unsigned i = 0; i < chips; i++) {
		arcStreamPart(&fm[i]), arcStreamPart(&tones[i]);
	}
	return true;
}

void opnSoundPower(void) {
	double const rate = arcOutput.soundRate;
	memset(&sound, 0, sizeof(sound));
	clocksSet();
	arcZ80Power(&sound.cpu);
	sound.cpu.vector = 0xFF;
	for (unsigned i = 0; i < chips; i++) {
		ym2203Power(&sound.opn[i]);
		sound.opn[i].ssg.sample = SAMPLE;
		sound.opn[i].divider = wires.divider;
		arcStreamSet(&fm[i], (double) wires.chipHertz / YM2203_FM, rate, wires.fm);
		arcStreamSet(&tones[i], rate, rate, wires.psg);
	}
	pins();
}

void opnSoundTo(uint64_t ticks) {
	arcZ80Run(&sound.cpu, &bus, arcCycles(&sound.clock, ticks));
}

void opnSoundSend(uint64_t ticks, uint8_t data) {
	opnSoundTo(ticks);
	sound.latch = data;
}

void opnSoundAsk(uint64_t ticks) {
	opnSoundTo(ticks);
	sound.asked = 1;
	pins();
}

void opnSoundFrame(uint32_t length) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	opnSoundTo(length);
	chipsTo(arcCycles(&sound.chipClock, length));
	unsigned const n = tones[0].count - 1;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	for (unsigned i = 0; i < chips; i++) {
		arcStreamMix(&fm[i], sums, n), arcStreamMix(&tones[i], sums, n);
	}
	if (wires.more) {
		wires.more(sums, n);
	}
	arcSoundFinish(sums, n);
	arcZ80Frame(&sound.cpu, arcClockFrame(&sound.clock, length));
	int64_t const passed = arcClockFrame(&sound.chipClock, length);
	for (unsigned i = 0; i < chips; i++) {
		ym2203Frame(&sound.opn[i], passed);
	}
	pins();
}
