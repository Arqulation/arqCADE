/* Copyright (c) Nicola Salmoria
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's vsystem/pspikes.cpp (BSD-3-Clause). */

#include "vssound.h"
#include "../ym2608.h"
#include "../ym2610.h"

#include <stdlib.h>
#include <string.h>

enum { RAM = 0x800, BANK = 0x8000 };
static struct {
	struct ArcZ80 cpu;
	struct ArcClock clock;
	struct Ym2610 chip;
	int64_t rest;                      // what the last frames left over of a clock of the chip's, in parts of the Z80's hertz
	uint8_t ram[RAM];
	uint8_t latch, waits, bank;
	uint8_t spare[5];
} sound;
static struct {                        // a YM2608 instead of the YM2610
	struct Ym2608 chip;
	int64_t mixAt;                     // up to which of its clocks the sound has gone out
} older;
static struct VsSoundWires wires;
static struct Ym2610Rom samples;
static struct Ym2608Rom olderSamples;
static uint8_t drums[YM2608_DRUMS];    // the YM2608's own ROM
static const uint8_t* bankRom;
static uint32_t ticksBase;
static struct ArcZ80Bus bus;
static struct ArcStream fm, tones;

static int64_t chipClock(int64_t z80) {
	return (z80 * wires.chipHertz + sound.rest) / wires.hertz;
}

static void chipTo(int64_t z80) {
	if (wires.older) {
		ym2608To(&older.chip, &olderSamples, chipClock(z80), &fm, &tones);
	} else {
		ym2610To(&sound.chip, &samples, chipClock(z80), &fm, &tones);
	}
}

static void pins(void) {
	int64_t const next = wires.older ? ym2608Next(&older.chip) : ym2610Next(&sound.chip);
	sound.cpu.irq = wires.older ? ym2608Irq(&older.chip) : ym2610Irq(&sound.chip);
	sound.cpu.event = next == INT64_MAX ? next : (next * wires.hertz - sound.rest + wires.chipHertz - 1) / wires.chipHertz;
}

static void event(int64_t now) {
	chipTo(now);
	pins();
	sound.cpu.event = sound.cpu.event <= now ? now + 1 : sound.cpu.event;
}

static void bankSet(void) {
	arcZ80Map(&bus, 0x8000, 0xFFFF, bankRom + (size_t) sound.bank * BANK, NULL);
}

static uint8_t nothing(uint16_t at) {
	(void) at;
	return 0;
}

static void nowhere(uint16_t at, uint8_t data) {
	(void) at, (void) data;
}

static uint8_t portIn(uint16_t port) {
	port &= 0xFF & ~wires.unseen;
	unsigned const at = (unsigned) port - wires.chip;
	if (at < 4) {
		int64_t const now = chipClock(arcZ80Now());
		chipTo(arcZ80Now());
		uint8_t const data = wires.older ? ym2608Read(&older.chip, &olderSamples, at, now) : ym2610Read(&sound.chip, at, now);
		pins();
		return data;
	}
	return port == wires.latch ? sound.latch : port == wires.heard && wires.deaf ? sound.waits : 0;
}

static void olderWrite(unsigned at, uint8_t data) {
	ym2608Write(&older.chip, &olderSamples, at, data, chipClock(arcZ80Now()));
	if (at == 1 && older.chip.address == 15) {  // its second port
		sound.bank = data & (wires.banks - 1);
		bankSet();
	}
}

static void portOut(uint16_t port, uint8_t data) {
	port &= 0xFF & ~wires.unseen;
	unsigned const at = (unsigned) port - wires.chip;
	if (at < 4) {
		chipTo(arcZ80Now());
		if (wires.older) {
			olderWrite(at, data);
		} else {
			ym2610Write(&sound.chip, at, data, chipClock(arcZ80Now()));
		}
		pins();
	} else if (port == wires.bank && !wires.older) {
		sound.bank = data & (wires.banks - 1);
		bankSet();
	} else if (port == wires.heard) {
		sound.waits = 0;
	}
}

static void clockSet(void) {
	sound.clock.hertz = wires.hertz, sound.clock.base = ticksBase;
}

static void loaded(void) {
	clockSet();
	sound.clock.rest %= sound.clock.base;
	sound.rest = sound.rest < 0 || sound.rest >= wires.hertz ? 0 : sound.rest;
	sound.waits &= 1, sound.bank &= wires.banks - 1;
	arcZ80Loaded(&sound.cpu);
	if (wires.older) {
		ym2608Loaded(&older.chip);
		older.mixAt = older.mixAt < -10000 || older.mixAt > 10000 ? 0 : older.mixAt;
	} else {
		ym2610Loaded(&sound.chip);
	}
	arcStreamLoaded(&fm), arcStreamLoaded(&tones);
	bankSet();
}

// (Without its own ROM a YM2608 plays everything but its six drums.)
static void olderLoad(void) {
	const struct ArcMemory* const rom = arcMemory("ymsnd");
	uint8_t* const own = arcChipFile("ym2608", 0x23C9E0D8, sizeof(drums));
	olderSamples = (struct Ym2608Rom) { .drums = own ? drums : NULL };
	if (own) {
		memcpy(drums, own, sizeof(drums));
		free(own);
	}
	if (rom) {
		olderSamples.samples = (struct DeltaTMemory) { .read = rom->data, .size = (uint32_t) rom->size };
	}
	arcStatePart(&older, sizeof(older), NULL);
}

void vsSoundLoad(const struct VsSoundWires* w, const uint8_t* program, const uint8_t* banks, uint32_t base) {
	const struct ArcMemory* const a = arcMemory("ymsnd:adpcma");
	const struct ArcMemory* const b = arcMemory("ymsnd:adpcmb");
	wires = *w, bankRom = banks, ticksBase = base;
	memset(&samples, 0, sizeof(samples));
	if (a) {
		samples = (struct Ym2610Rom) { .a = a->data, .b = a->data, .aSize = (uint32_t) a->size, .bSize = (uint32_t) a->size };  // (all of them on one bus)
	}
	if (b) {
		samples.b = b->data, samples.bSize = (uint32_t) b->size;
	}
	memset(&bus, 0, sizeof(bus));
	bus.readOther = nothing, bus.writeOther = nowhere, bus.in = portIn, bus.out = portOut, bus.event = event;
	arcZ80Map(&bus, 0x0000, 0x77FF, program, NULL);
	arcZ80Map(&bus, 0x7800, 0x7FFF, sound.ram, sound.ram);
	if (wires.older) {
		olderLoad();
	}
	arcStatePart(&sound, sizeof(sound), loaded);
	arcStreamPart(&fm), arcStreamPart(&tones);
	arcOutput.soundRate = (double) wires.chipHertz / YM2610_FM;  // (a YM2608's is the same)
}

void vsSoundPower(void) {
	double const rate = arcOutput.soundRate;
	memset(&sound, 0, sizeof(sound));
	clockSet();
	arcZ80Power(&sound.cpu);
	sound.cpu.vector = 0xFF;
	ym2610Power(&sound.chip, false);
	memset(&older, 0, sizeof(older));
	ym2608Power(&older.chip);
	arcStreamSet(&fm, rate, rate, wires.fm);
	if (wires.older) {
		arcStreamSet(&tones, (double) wires.chipHertz / YM2608_PSG, rate, wires.psg);
	} else {
		arcStreamSet(&tones, (double) wires.chipHertz / YM2610_PSG, rate, wires.psg * 2 / 3);  // (as MAME has the YM2610)
	}
	bankSet();
	pins();
}

void vsSoundTo(uint64_t ticks) {
	arcZ80Run(&sound.cpu, &bus, arcCycles(&sound.clock, ticks));
}

void vsSoundSend(uint64_t ticks, uint8_t data) {
	vsSoundTo(ticks);
	sound.latch = data;
	sound.cpu.nmi |= !sound.waits && !wires.deaf;  // (the pin is held down until it is heard)
	sound.waits = 1;
}

bool vsSoundWaits(uint64_t ticks) {
	vsSoundTo(ticks);
	return sound.waits;
}

void vsSoundFrame(uint32_t length) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	vsSoundTo(length);
	chipTo(arcCycles(&sound.clock, length));
	unsigned n = fm.count - 1;
	if (wires.older) {                 // (its samples come more often if the program has set it so)
		n = (unsigned) ((chipClock(arcCycles(&sound.clock, length)) - older.mixAt) / YM2608_FM);
		older.mixAt += (int64_t) n * YM2608_FM;
	}
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&fm, sums, n);
	for (unsigned i = 0; i < n && wires.one; i++) {
		sums[2 * i] = sums[2 * i + 1] = sums[2 * i] + sums[2 * i + 1];
	}
	arcStreamMix(&tones, sums, n);
	arcSoundFinish(sums, n);
	int64_t const passed = arcClockFrame(&sound.clock, length), theirs = chipClock(passed);
	sound.rest = (passed * wires.chipHertz + sound.rest) % wires.hertz;
	arcZ80Frame(&sound.cpu, passed);
	if (wires.older) {
		ym2608Frame(&older.chip, theirs);
		older.mixAt -= theirs;
	} else {
		ym2610Frame(&sound.chip, theirs);
	}
	pins();
}
