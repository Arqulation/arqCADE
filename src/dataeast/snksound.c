/* Copyright (c) Bryan McPhail, Acho A. Tang, Nicola Salmoria
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's snk/snk68.cpp, prehisle.cpp, bbusters.cpp and mechatt.cpp (BSD-3-Clause). */

#include "snksound.h"

#include <string.h>

#include "../sega/upd7759.h"
#include "../ym3812.h"

enum { HERTZ = 4000000, OPN = 2, SPOKEN_CLOCKS = 4, RAM = 0x800 };  // (an OPN's clocks for each of the Z80's)

static struct {
	struct ArcZ80 cpu;
	struct ArcClock clock, spokenClock;
	struct Ym3812 opl;
	struct Ym2610 opn;
	struct Upd7759 speech;
	int64_t spokenAt;
	uint8_t ram[RAM];
	uint8_t latch, answer;
	uint8_t asked;                 // the latch asks for the interrupt
	uint8_t other;                 // a byte of RAM on its own
	uint8_t spare[4];
} side;
static struct SnkSound set;
static struct Upd7759Rom speechRom;
static struct ArcZ80Bus bus;
static struct ArcStream fm, psg, spoken;

static bool isOpl(void) {
	return set.chip == SNK_YM3812;
}

static void chipTo(int64_t now) {  // in the Z80's cycles
	if (isOpl()) {
		ym3812To(&side.opl, now, &fm);
	} else {
		ym2610To(&side.opn, &set.samples, OPN * now, &fm, &psg);
	}
}

static void askSet(void) {
	int64_t const next = isOpl() ? ym3812Next(&side.opl) : ym2610Next(&side.opn), each = isOpl() ? 1 : OPN;
	side.cpu.irq = (isOpl() ? ym3812Irq(&side.opl) : ym2610Irq(&side.opn)) || side.asked;
	side.cpu.event = next == INT64_MAX ? next : (next + each - 1) / each;
}

static void event(int64_t now) {
	chipTo(now);
	askSet();
	side.cpu.event = side.cpu.event <= now ? now + 1 : side.cpu.event;
}

static void speechTo(uint64_t ticks) {
	struct Upd7759* const u = &side.speech;
	int64_t const until = arcCycles(&side.spokenClock, ticks);
	for (; side.spokenAt + SPOKEN_CLOCKS <= until; side.spokenAt += SPOKEN_CLOCKS) {
		int32_t left = SPOKEN_CLOCKS;
		while (upd7759Busy(u) && u->left <= left) {
			left -= u->left > 0 ? u->left : 0;
			upd7759StepAlone(u, &speechRom);
		}
		u->left -= upd7759Busy(u) ? left : 0;
		int32_t const level = upd7759Busy(u) ? u->sample * 128 : 0;
		arcStreamAdd(&spoken, level, level);
	}
}

static uint8_t in(uint16_t port) {
	int64_t const now = arcZ80Now();
	unsigned const at = port & 0xFF;
	uint8_t data = 0;
	if (at < 4 && !isOpl()) {
		chipTo(now);
		data = set.chip == SNK_YM2608 ? ym2608Read(&side.opn, at, OPN * now) : ym2610Read(&side.opn, at, OPN * now);
		askSet();
	} else if (!at) {
		chipTo(now);
		data = ym3812Read(&side.opl, 0);
		askSet();
	}
	return data;
}

static void out(uint16_t port, uint8_t data) {
	enum { ADDRESS = 0x00, DATA = 0x20, SAY = 0x40, HUSH = 0x80 };
	int64_t const now = arcZ80Now();
	unsigned const at = port & 0xFF;
	if (!isOpl()) {
		if (at < 4) {
			chipTo(now);
			(set.chip == SNK_YM2608 ? ym2608Write : ym2610Write)(&side.opn, at, data, OPN * now);
			askSet();
		}
	} else if (at == ADDRESS || at == DATA) {
		chipTo(now);
		ym3812Write(&side.opl, at == DATA, data);
		askSet();
	} else if (set.speech && (at == SAY || at == HUSH)) {
		speechTo(arcTicks(&side.clock, now));
		if (at == HUSH) {
			upd7759Reset(&side.speech, data & 0x80);
			return;
		}
		side.speech.fifo = data;
		upd7759Start(&side.speech, false);
		upd7759Start(&side.speech, true);
	}
}

static uint8_t readOther(uint16_t a) {
	bool const inMemory = set.wiring == SNK_IN_MEMORY;
	return a == (inMemory ? 0xE000 : 0xF800) ? side.latch : inMemory && a == 0xE800 ? in(0x00) : inMemory && a == 0xFC00 ? side.other : 0;
}

static void writeOther(uint16_t a, uint8_t data) {
	if (set.wiring == SNK_ANSWERS) {
		side.answer = a == 0xF800 ? data : side.answer;
	} else if (a == (set.wiring == SNK_CLEARS ? 0xF800 : 0xE000)) {
		side.latch = 0;
	} else if (set.wiring == SNK_IN_MEMORY) {
		switch (a) {
		case 0xE800: out(0x00, data); break;
		case 0xEC00: out(0x20, data); break;
		case 0xFC00: side.other = data; break;
		default: break;
		}
	}
}

static void taken(void) {
	side.asked = 0;
	askSet();
}

static void clocksSet(uint64_t base) {
	side.clock.hertz = HERTZ, side.spokenClock.hertz = UPD7759_CLOCK;
	side.clock.base = side.spokenClock.base = base;
}
static uint64_t second;

static void loaded(void) {
	clocksSet(second);
	side.clock.rest %= second, side.spokenClock.rest %= second;
	arcZ80Loaded(&side.cpu);
	ym3812Loaded(&side.opl);
	side.opn.drums = set.chip == SNK_YM2608;
	ym2610Loaded(&side.opn);
	upd7759Loaded(&side.speech);
	side.spokenAt = side.spokenAt < -200000 || side.spokenAt > 200000 ? 0 : side.spokenAt;
	arcStreamLoaded(&fm);
	arcStreamLoaded(&psg);
	arcStreamLoaded(&spoken);
}

void snkSoundLoad(const struct SnkSound* sound, uint64_t ticksSecond) {
	enum { PROGRAM_END = 0xEFFF, OLDER_END = 0x9FFF, RAM_AT = 0xF000 };
	set = *sound, second = ticksSecond;
	speechRom = (struct Upd7759Rom) { set.speech ? set.speech->data : NULL, set.speech ? (uint32_t) set.speech->size : 0, 0 };
	memset(&bus, 0, sizeof(bus));
	arcZ80Map(&bus, 0x0000, set.wiring == SNK_IN_MEMORY ? OLDER_END : PROGRAM_END, set.program, NULL);
	arcZ80Map(&bus, RAM_AT, RAM_AT + RAM - 1, side.ram, side.ram);
	bus.readOther = readOther, bus.writeOther = writeOther, bus.event = event;
	if (set.wiring == SNK_IN_MEMORY) {
		bus.acknowledge = taken;
	} else {
		bus.in = in, bus.out = out;
	}
	arcOutput.soundRate = isOpl() ? (double) HERTZ / YM3812_SAMPLE : (double) (OPN * HERTZ) / YM2610_PSG;
	arcStatePart(&side, sizeof(side), loaded);
	arcStreamPart(&fm);
	if (!isOpl()) {
		arcStreamPart(&psg);
	}
	if (set.speech) {
		arcStreamPart(&spoken);
	}
}

void snkSoundPower(void) {
	double const rate = arcOutput.soundRate;
	memset(&side, 0, sizeof(side));
	clocksSet(second);
	arcZ80Power(&side.cpu);
	ym3812Power(&side.opl);
	if (set.chip == SNK_YM2608) {
		ym2608Power(&side.opn);
	} else {
		ym2610Power(&side.opn, false);
	}
	upd7759Power(&side.speech);
	arcStreamSet(&fm, isOpl() ? rate : (double) (OPN * HERTZ) / YM2610_FM, rate, set.fm);
	arcStreamSet(&psg, rate, rate, set.psg);
	arcStreamSet(&spoken, (double) UPD7759_CLOCK / SPOKEN_CLOCKS, rate, set.spoken);
	askSet();
}

void snkSoundTo(uint64_t ticks) {
	arcZ80Run(&side.cpu, &bus, arcCycles(&side.clock, ticks));
}

void snkSoundLatch(uint64_t ticks, uint8_t data) {
	snkSoundTo(ticks);
	side.latch = data;
	if (set.wiring == SNK_IN_MEMORY) {
		side.asked = 1;
		askSet();
	} else {
		side.cpu.nmi = 1;
	}
}

uint8_t snkSoundAnswer(uint64_t ticks) {
	snkSoundTo(ticks);
	return side.answer;
}

unsigned snkSoundFrame(uint64_t ticks, int32_t* sums) {
	snkSoundTo(ticks);
	chipTo(arcCycles(&side.clock, ticks));
	const struct ArcStream* const first = isOpl() ? &fm : &psg;
	unsigned const n = first->count - 1;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&fm, sums, n);
	if (!isOpl()) {
		arcStreamMix(&psg, sums, n);
	}
	if (set.speech) {
		speechTo(ticks);
		arcStreamMix(&spoken, sums, n);
		side.spokenAt -= arcClockFrame(&side.spokenClock, ticks);
	}
	int64_t const passed = arcClockFrame(&side.clock, ticks);
	arcZ80Frame(&side.cpu, passed);
	if (isOpl()) {
		ym3812Frame(&side.opl, passed);
	} else {
		ym2610Frame(&side.opn, OPN * passed);
	}
	askSet();
	return n;
}
