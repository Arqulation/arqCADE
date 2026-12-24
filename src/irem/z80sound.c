/* Copyright (c) Nicola Salmoria
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's irem/m72_a.cpp (BSD-3-Clause). */

#include "z80sound.h"
#include "../dac.h"
#include "../ym2151.h"
#include "../ym2203.h"

#include <string.h>

enum { TO_SOUND = 1, FROM_CHIP = 2, FROM_TIMER = 4 };  // who holds the Z80's INT down
static struct {
	struct ArcZ80 cpu;
	struct ArcClock clock;
	struct Ym2151 fm;
	struct Ym2203 opn[2];
	struct ArcDac dac;
	int64_t tick;                      // when the next byte of a sample is due (before the frame's start if the last one ended in the very cycle)
	uint32_t place;                    // where it is
	uint8_t asks, latch;
	uint8_t odd;                       // half a cycle of theirs was left over at the last frame's end, where the YM2203s are at half the clock
	uint8_t spare;
} sound;
static struct Z80SoundWires wires;
static const uint8_t* rom;
static uint32_t romSize, romMask, every, ticksBase;
struct ArcZ80Bus z80SoundBus;
static struct ArcStream fm[2], tones[2], spoken;

static int64_t pairTime(int64_t clock) {
	return wires.halved ? (clock + sound.odd) >> 1 : clock;
}

static int64_t due(void) {
	return every ? arcCycles(&sound.clock, sound.tick > 0 ? (uint64_t) sound.tick : 0) : INT64_MAX;
}

static void pins(void) {
	bool const chip = wires.pair ? ym2203Irq(&sound.opn[0]) : ym2151Irq(&sound.fm, sound.fm.at);
	sound.asks = (uint8_t) ((sound.asks & ~FROM_CHIP) | (chip && !wires.swapped ? FROM_CHIP : 0));
	sound.cpu.irq = sound.asks != 0;
	sound.cpu.vector = (uint8_t) (0xFF & (sound.asks & TO_SOUND ? 0xDF : 0xFF) & (sound.asks & FROM_CHIP ? 0xEF : 0xFF));  // (RST 18, RST 28, or RST 8 for both)
	int64_t timer = wires.pair ? ym2203Next(&sound.opn[0]) : ym2151Next(&sound.fm);
	int64_t const sample = due();
	timer = wires.halved && timer < INT64_MAX ? timer * 2 - sound.odd : timer;
	sound.cpu.event = timer < sample ? timer : sample;
}

static void chipsTo(int64_t now) {
	if (wires.pair) {
		ym2203To(&sound.opn[0], pairTime(now), &fm[0], &tones[0]);
		ym2203To(&sound.opn[1], pairTime(now), &fm[1], &tones[1]);
	} else if (wires.one) {
		ym2151ToOne(&sound.fm, now, &fm[0]);
	} else {
		ym2151To(&sound.fm, now, &fm[0]);
	}
}

static void speak(int64_t clock, uint8_t level) {
	arcDacTo(&sound.dac, YM2151_SAMPLE, clock, &spoken);
	arcDacWrite(&sound.dac, level);
}

uint8_t z80SoundSample(uint32_t at) {
	at &= romMask;
	return at < romSize ? rom[at] : 0;
}

// --- The Z80's bus ---

static uint8_t nothing(uint16_t at) {
	(void) at;
	return 0;
}

static void nowhere(uint16_t at, uint8_t data) {
	(void) at, (void) data;
}

static uint8_t portIn(uint16_t port) {
	port &= 0xFF;
	if (port >= wires.chip && port < wires.chip + (wires.pair ? 4 : 2)) {
		unsigned const at = port - wires.chip;
		chipsTo(arcZ80Now());
		uint8_t const data = wires.pair ? ym2203Read(&sound.opn[at >> 1], at & 1, pairTime(arcZ80Now())) : ym2151Read(&sound.fm, at, arcZ80Now());
		pins();
		return data;
	}
	return port == wires.latch ? sound.latch : port == wires.sample && rom ? z80SoundSample(sound.place) : wires.in ? wires.in(port) : 0;
}

static void portOut(uint16_t port, uint8_t data) {
	port &= 0xFF;
	if (port >= wires.chip && port < wires.chip + (wires.pair ? 4 : 2)) {
		unsigned const at = port - wires.chip;
		chipsTo(arcZ80Now());
		if (wires.pair) {
			ym2203Write(&sound.opn[at >> 1], at & 1, data, pairTime(arcZ80Now()));
		} else {
			ym2151Write(&sound.fm, at, data);
		}
		pins();
	} else if (port == wires.heard) {
		sound.asks &= (uint8_t) ~TO_SOUND;
		pins();
	} else if (wires.place != Z80SOUND_NONE && (port == wires.place || port == wires.place + 1)) {
		uint32_t const steps = sound.place >> wires.shift;
		sound.place = (port == wires.place ? (steps & 0xFF00) | data : (steps & 0x00FF) | (uint32_t) data << 8) << wires.shift;
	} else if (port == wires.dac) {
		speak(arcZ80Now(), data);
		sound.place++;
	} else if (wires.out) {
		wires.out(port, data);
	}
}

static void taken(void) {  // (a copy's INT ends with that; nothing puts a byte on the bus, which makes it an RST 38)
	sound.asks &= (uint8_t) ~FROM_TIMER;
	pins();
}

static void event(int64_t now) {
	if (now >= due()) {
		sound.tick += every;
		if (wires.swapped) {
			sound.asks |= FROM_TIMER;
		} else if (!wires.byHand) {
			sound.cpu.nmi |= !sound.cpu.held;
		} else {
			uint8_t const level = z80SoundSample(sound.place);
			if (level != wires.last) {
				speak(now, level);
				sound.place++;
			}
		}
	}
	chipsTo(now);
	pins();
}

// --- The board's side ---

static void clockSet(void) {
	sound.clock.hertz = wires.hertz, sound.clock.base = ticksBase;
}

static void loaded(void) {
	clockSet();
	sound.clock.rest %= sound.clock.base;
	arcZ80Loaded(&sound.cpu);
	if (wires.pair) {
		ym2203Loaded(&sound.opn[0]), ym2203Loaded(&sound.opn[1]);
		arcStreamLoaded(&fm[1]), arcStreamLoaded(&tones[0]), arcStreamLoaded(&tones[1]);
	} else {
		ym2151Loaded(&sound.fm);
	}
	arcDacLoaded(&sound.dac, YM2151_SAMPLE);
	arcStreamLoaded(&fm[0]), arcStreamLoaded(&spoken);
	sound.tick = sound.tick > ticksBase || sound.tick < -(int64_t) ticksBase ? 0 : sound.tick;
	sound.asks &= TO_SOUND | FROM_CHIP | FROM_TIMER, sound.odd &= 1;
}

void z80SoundLoad(const struct Z80SoundWires* w, const struct ArcMemory* samples, uint32_t base, uint32_t period) {
	wires = *w;
	rom = samples ? samples->data : NULL, romSize = romMask = 0;
	every = period, ticksBase = base;
	if (samples && samples->size) {
		romSize = (uint32_t) samples->size, romMask = romSize - 1;
		for (unsigned i = 1; i < 32; i *= 2) {
			romMask |= romMask >> i;
		}
	}
	memset(&z80SoundBus, 0, sizeof(z80SoundBus));
	z80SoundBus.readOther = nothing, z80SoundBus.writeOther = nowhere, z80SoundBus.in = portIn, z80SoundBus.out = portOut, z80SoundBus.event = event;
	z80SoundBus.acknowledge = wires.swapped ? taken : NULL;
	arcStatePart(&sound, sizeof(sound), loaded);
	arcStreamPart(&fm[0]), arcStreamPart(&spoken);
	if (wires.pair) {
		arcStreamPart(&fm[1]), arcStreamPart(&tones[0]), arcStreamPart(&tones[1]);
	}
	arcOutput.soundRate = (double) wires.hertz / YM2151_SAMPLE;
}

void z80SoundPower(uint32_t first) {
	double const rate = arcOutput.soundRate, clock = wires.halved ? wires.hertz / 2.0 : wires.hertz;
	memset(&sound, 0, sizeof(sound));
	clockSet();
	arcZ80Power(&sound.cpu);
	ym2151Power(&sound.fm);
	for (unsigned i = 0; i < 2; i++) {
		ym2203Power(&sound.opn[i]);
		arcStreamSet(&fm[i], wires.pair ? clock / YM2203_FM : rate, rate, wires.fm);
		arcStreamSet(&tones[i], clock / YM2203_PSG, rate, wires.psg);
	}
	arcDacPower(&sound.dac);
	arcStreamSet(&spoken, rate, rate, wires.voice);
	sound.tick = first;
	pins();
}

void z80SoundTo(uint64_t ticks) {
	arcZ80Run(&sound.cpu, &z80SoundBus, arcCycles(&sound.clock, ticks));
}

uint64_t z80SoundNow(void) {
	return arcTicks(&sound.clock, arcZ80Now());
}

void z80SoundSend(uint64_t ticks, uint8_t data) {
	z80SoundTo(ticks);
	sound.latch = data;
	if (wires.swapped) {
		sound.cpu.nmi |= 1;
		return;
	}
	sound.asks |= TO_SOUND;
	pins();
}

void z80SoundHold(uint64_t ticks, bool held) {
	z80SoundTo(ticks);
	if (held && !sound.cpu.held) {
		arcZ80Reset(&sound.cpu);
	}
	sound.cpu.held = held;
}

void z80SoundNmi(uint64_t ticks) {
	z80SoundTo(ticks);
	sound.cpu.nmi = 1;
}

void z80SoundPlace(uint64_t ticks, uint32_t at) {
	z80SoundTo(ticks);
	sound.place = at;
}

void z80SoundSpeak(uint64_t ticks, uint8_t level) {
	speak(arcCycles(&sound.clock, ticks), level);
}

void z80SoundFrame(uint32_t length) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	int64_t const end = arcCycles(&sound.clock, length);
	z80SoundTo(length);
	chipsTo(end);
	arcDacTo(&sound.dac, YM2151_SAMPLE, end, &spoken);

	unsigned const n = spoken.count - 1;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&spoken, sums, n);
	arcStreamMix(&fm[0], sums, n);
	if (wires.pair) {
		arcStreamMix(&fm[1], sums, n);
		arcStreamMix(&tones[0], sums, n);
		arcStreamMix(&tones[1], sums, n);
	}
	arcSoundFinish(sums, n);
	int64_t const passed = arcClockFrame(&sound.clock, length);
	arcZ80Frame(&sound.cpu, passed);
	if (wires.pair) {
		int64_t const theirs = pairTime(passed);
		ym2203Frame(&sound.opn[0], theirs), ym2203Frame(&sound.opn[1], theirs);
		sound.odd = wires.halved ? (uint8_t) ((passed + sound.odd) & 1) : 0;
	} else {
		ym2151Frame(&sound.fm, passed);
	}
	arcDacFrame(&sound.dac, passed);
	sound.tick -= every ? length : 0;
	pins();
}
