/* Copyright (c) Acho A. Tang, Nicola Salmoria
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's alpha/ad_sound.cpp (BSD-3-Clause). */

#include "adsound.h"

#include <stdio.h>
#include <string.h>

#include "../cpu8080.h"
#include "../dac.h"
#include "../i8155.h"
#include "../msm5232.h"
#include "../psg.h"
#include "../samples.h"

enum {
	STATES = 6144000 / 2, PSG_HERTZ = 6144000 / 4, MUSIC_LEAST = 214000, MUSIC_MOST = 6144000,  // 59MC07's
	Z80_HERTZ = 16000000 / 4, OLD_PSG_HERTZ = 16000000 / 8, OLD_CYCLES = Z80_HERTZ / 128,       // 60MC01's: guesses, and MAME's interrupt
	RATE = 48000, DAC_STATES = STATES / RATE, PSG_STEPS = PSG_HERTZ / PSG_CLOCKS / RATE, OLD_STEPS = 5, OLD_RATE = OLD_PSG_HERTZ / PSG_CLOCKS / OLD_STEPS,
	DACS = 2, DRUMS = 3, NANOFARADS = 470, ONE = 65536, PROGRAM = 0x10000,
};
enum Group { FIRST, SECOND, SOLO, GROUPS };  // the MSM5232's volumes, of four bits, on the 8155's ports A (two) and C

static struct {
	struct Arc8080 cpu;
	struct ArcZ80 z80;
	struct ArcClock clock, psgClock, musicClock, drumClock;
	struct I8155 ports;
	struct Msm5232 music;
	struct Psg psg;
	struct ArcDac dac[DACS];
	struct ArcSamples drums;
	int64_t played, drummed;             // how far the MSM5232 is, in its clocks, and the drums, in samples
	int32_t cymbal, hat, hiss;           // how loud they are still, and the noise that both are made of: of 65536
	uint8_t latch, level, lines;
	uint8_t strikes[2];                  // the AY-3-8910's ports
	uint8_t volumes[2], drives;          // the 8155's ports A and C, and B
	uint8_t ram[0x800];                  // 60MC01's
} side;
static struct {
	enum AdSound board;
	uint32_t musicHertz;
	uint64_t base;
} hw;
static struct Arc8080Bus bus;
static struct ArcZ80Bus busZ80;
static struct ArcStream music, notes, spoken[DACS], drums;

// --- 59MC07's voices ---

static uint64_t nowTicks(void) {
	return arcTicks(&side.clock, side.cpu.clock);
}

static void musicTo(uint64_t ticks) {
	enum { LOWEST = 45875, FOUR = 30583, TWO = 20852, SOLO_LOUD = 45875, SOLO_16 = 0x20 };  // 0.7, through 10, 15 or 22 kilohms
	static const int32_t routes[4] = { LOWEST, LOWEST, FOUR, TWO };
	int64_t const clock = arcCycles(&side.musicClock, ticks), samples = (clock - side.played) / MSM5232_SAMPLE;
	if (samples <= 0) {
		return;
	}
	struct Msm5232Loud loud = { .noise = side.hiss };
	for (unsigned o = 0; o < 4; o++) {
		loud.octaves[0][o] = routes[o] * (side.volumes[0] >> 4) / 15, loud.octaves[1][o] = routes[o] * (side.volumes[0] & 15) / 15;
	}
	loud.solo[1] = SOLO_LOUD * (side.volumes[1] & 15) / 15, loud.solo[0] = side.volumes[1] & SOLO_16 ? loud.solo[1] : 0;
	msm5232RunApart(&side.music, NANOFARADS, (unsigned) samples, &loud, &music);
	side.played += samples * MSM5232_SAMPLE;
}

static void drumsTo(uint64_t ticks) {
	int64_t const until = arcCycles(&side.drumClock, ticks);
	if (until > side.drummed) {
		arcSamplesTo(&side.drums, (unsigned) (until - side.drummed), RATE, &drums);
		side.drummed = until;
	}
}

// The AY-3-8910's ports: port A for two drums, port B for the third and the cymbals. A bit that rises is a stroke.
static void strike(unsigned port, uint8_t data) {
	enum { DRUM = 0x80, OTHER = 0x08, CYMBAL = 0x08, HAT = 0x04, HAT_ON = 0x40, HAT_LOUD = 52429, THIRD = 84 };
	uint8_t const risen = data & ~side.strikes[port];
	drumsTo(nowTicks());
	side.drums.channel[2 * port].volume = (uint16_t) ((data >> 4 & 3) * THIRD);
	if (risen & DRUM) {
		arcSampleStart(&side.drums, 2 * port, 2 * port, false);
	}
	if (port == 0) {
		side.drums.channel[1].volume = (uint16_t) ((data & 3) * THIRD);
		if (risen & OTHER) {
			arcSampleStart(&side.drums, 1, 1, false);
		}
	} else {
		side.cymbal = risen & CYMBAL ? ONE : side.cymbal;
		side.hat = !(data & HAT_ON) ? 0 : risen & HAT ? HAT_LOUD : side.hat;
	}
	side.strikes[port] = data;
}

static const struct PsgWiring wiring = { .steps = PSG_STEPS, .out = strike }, oldWiring = { .steps = OLD_STEPS };

static void psgTo_(uint64_t ticks) {
	psgTo(&side.psg, hw.board == AD_59MC07 ? &wiring : &oldWiring, arcCycles(&side.psgClock, ticks), &notes);
}

// Sixty times a second. (The cymbals are the MSM5232's noise, made louder and softer by circuits that nobody has measured: this is MAME's guess.)
static void fade(void) {
	enum { KEPT = 61604, LOUD = 5505, THIRD = 21627 };  // 0.94; 0.084; 0.33
	side.cymbal = (int32_t) ((int64_t) side.cymbal * KEPT / ONE), side.hat = (int32_t) ((int64_t) side.hat * KEPT / ONE);
	int64_t const both = side.hat + (int64_t) side.cymbal * (side.strikes[1] & 3) * THIRD / ONE;
	side.hiss = (int32_t) (both * LOUD / ONE);
}

// One latch for two DACs of six bits. The 8155 says which takes it.
static void speak(void) {
	for (unsigned i = 0; i < DACS; i++) {
		if (side.drives >> i & 1) {
			arcDacTo(&side.dac[i], DAC_STATES, side.cpu.clock, &spoken[i]);
			arcDacWrite(&side.dac[i], (uint8_t) (side.level << 2));
		}
	}
}

static void portOut(unsigned port, uint8_t data) {
	if (port == I8155_B - I8155_A) {
		side.drives = data;
		speak();
	} else {
		musicTo(nowTicks());
		side.volumes[port != 0] = data;
	}
}

static void timerOut(bool high) {
	if (!high) {
		arc8085Lines(&side.cpu, side.lines |= ARC_8085_TRAP);
	}
}

static const struct I8155Wiring ports = { .out = portOut, .timer = timerOut };

// --- 59MC07's 8085 ---

static uint8_t readOther(uint16_t a) {
	return a == 0xC000 ? side.latch : 0;
}

static void strobe(unsigned which) {
	switch (which) {
	case 0: arc8085Lines(&side.cpu, side.lines &= (uint8_t) ~ARC_8085_TRAP); break;
	case 1:
		arc8085Lines(&side.cpu, side.lines | ARC_8085_RST75);
		arc8085Lines(&side.cpu, side.lines);
		break;
	case 2: side.cpu.irq = 1; break;
	case 7: side.latch = 0; break;
	default: break;                      // (4 turns the MSM5232's clock through a PROM, which isn't heard)
	}
}

static void writeOther(uint16_t a, uint8_t data) {
	if (a >= 0xC080 && a < 0xC080 + MSM5232_REGS) {
		musicTo(nowTicks());
		msm5232Write(&side.music, a & 15, data);
	} else if (a == 0xC0A0) {
		psgTo_(nowTicks());
		psgWrite(&side.psg, &wiring, data);
	} else if (a == 0xC0A1) {
		psgAddress(&side.psg, data);
	} else if (a == 0xC0D0 || a == 0xC0E0) {
		side.level = data;
		speak();
	} else if (a >= 0xC0F8 && a <= 0xC0FF) {
		strobe(a & 7);
	}
}

static uint8_t in(uint8_t port) {
	if (port >> 3 != 0xE0 >> 3) {
		return 0;
	}
	i8155To(&side.ports, &ports, side.cpu.clock);
	return i8155Read(&side.ports, &ports, port & 7, side.cpu.clock);
}

static void out(uint8_t port, uint8_t data) {
	if (port >> 3 == 0xE0 >> 3) {
		i8155To(&side.ports, &ports, side.cpu.clock);
		i8155Write(&side.ports, &ports, port & 7, data, side.cpu.clock);
		side.cpu.event = i8155Next(&side.ports);
	}
}

static void timerEvent(int64_t now) {
	i8155To(&side.ports, &ports, now);
	side.cpu.event = i8155Next(&side.ports);
}

static void taken(void) {
	side.cpu.irq = 0;
}

// --- 60MC01's Z80 ---

static uint8_t oldRead(uint16_t a) {
	return a == 0xC100 ? side.latch : 0;
}

static void oldWrite(uint16_t a, uint8_t data) {
	(void) data;
	side.latch = a == 0xC102 ? 0 : side.latch;
}

static uint8_t oldIn(uint16_t port) {
	(void) port;
	return 0;
}

static void oldOut(uint16_t port, uint8_t data) {
	switch (port & 0xFF) {
	case 0x80:
		psgTo_(arcTicks(&side.clock, arcZ80Now()));
		psgWrite(&side.psg, &oldWiring, data);
		break;
	case 0x81: psgAddress(&side.psg, data); break;
	default: break;
	}
}

static void oldEvent(int64_t now) {
	(void) now;
	side.z80.irq = 1;
	side.z80.event += OLD_CYCLES;
}

static void oldTaken(void) {
	side.z80.irq = 0;
}

// --- What the board calls ---

static void clocksSet(void) {
	bool const old = hw.board == AD_60MC01;
	side.clock.hertz = old ? Z80_HERTZ : STATES, side.psgClock.hertz = old ? OLD_PSG_HERTZ : PSG_HERTZ;
	side.musicClock.hertz = hw.musicHertz, side.drumClock.hertz = RATE;
	side.clock.base = side.musicClock.base = side.drumClock.base = hw.base, side.psgClock.base = hw.base * PSG_CLOCKS;
}

static void loaded(void) {
	clocksSet();
	side.clock.rest %= side.clock.base, side.psgClock.rest %= side.psgClock.base;
	side.musicClock.rest %= side.musicClock.base, side.drumClock.rest %= side.drumClock.base;
	psgLoaded(&side.psg);
	arcStreamLoaded(&notes);
	if (hw.board == AD_60MC01) {
		arcZ80Loaded(&side.z80);
		return;
	}
	arc8080Loaded(&side.cpu);
	i8155Loaded(&side.ports);
	msm5232Loaded(&side.music);
	arcStreamLoaded(&music);
	arcStreamLoaded(&drums);
	for (unsigned i = 0; i < DACS; i++) {
		arcDacLoaded(&side.dac[i], DAC_STATES);
		arcStreamLoaded(&spoken[i]);
	}
	side.played = side.played < -MSM5232_SAMPLE || side.played > MSM5232_SAMPLE ? 0 : side.played, side.drummed = 0;
	side.cymbal = side.cymbal < 0 || side.cymbal > ONE ? 0 : side.cymbal, side.hat = side.hat < 0 || side.hat > ONE ? 0 : side.hat;
	side.hiss = side.hiss < 0 || side.hiss > ONE ? 0 : side.hiss;
}

bool adSoundLoad(enum AdSound board, unsigned percent, uint64_t ticksSecond, char* problem, size_t size) {
	static const char* const names[DRUMS + 1] = { "bongo1", "bongo2", "bongo3" };
	const struct ArcMemory* const program = arcMemory("sound_board:audiocpu");
	bool const old = board == AD_60MC01;
	if (!program || program->size < (old ? 0x2000 : PROGRAM)) {
		return false;
	}
	hw.board = board, hw.base = ticksSecond, hw.musicHertz = MUSIC_LEAST + percent * ((MUSIC_MOST - MUSIC_LEAST) / 100);
	memset(&bus, 0, sizeof(bus));
	memset(&busZ80, 0, sizeof(busZ80));
	arcStatePart(&side, sizeof(side), loaded);
	arcStreamPart(&notes);
	if (old) {
		arcZ80Map(&busZ80, 0, 0x1FFF, program->data, NULL);
		arcZ80Map(&busZ80, 0x8000, 0x87FF, side.ram, side.ram);
		busZ80.readOther = oldRead, busZ80.writeOther = oldWrite, busZ80.in = oldIn, busZ80.out = oldOut;
		busZ80.event = oldEvent, busZ80.acknowledge = oldTaken;
		arcOutput.soundRate = OLD_RATE;
		return true;
	}
	bus.is8085 = true;
	arc8080Map(&bus, 0, 0xBFFF, program->data, NULL);
	arc8080Map(&bus, 0xE000, 0xE0FF, side.ports.ram, side.ports.ram);
	bus.readOther = readOther, bus.writeOther = writeOther, bus.in = in, bus.out = out, bus.event = timerEvent, bus.acknowledge = taken;
	arcStreamPart(&music);
	arcStreamPart(&drums);
	arcStreamPart(&spoken[0]);
	arcStreamPart(&spoken[1]);
	arcSamplesLoad("equites", names, problem, size);
	arcOutput.soundRate = RATE;
	return true;
}

void adSoundPower(void) {
	double const psgGain = 0.105, dacGain = 0.35, drumGain = 0.21, oldGain = 0.50;
	bool const old = hw.board == AD_60MC01;
	memset(&side, 0, sizeof(side));
	clocksSet();
	psgPower(&side.psg);
	if (old) {
		arcZ80Power(&side.z80);
		side.z80.event = OLD_CYCLES;
		arcStreamSet(&notes, OLD_RATE, OLD_RATE, oldGain / 2);
		return;
	}
	arc8080Power(&side.cpu);
	i8155Power(&side.ports);
	side.cpu.event = INT64_MAX, side.cpu.vector = 0xFF;
	msm5232Power(&side.music);
	arcSamplesPower(&side.drums);
	arcStreamSet(&notes, RATE, RATE, psgGain / 2);
	arcStreamSet(&music, (double) hw.musicHertz / MSM5232_SAMPLE, RATE, 1);
	arcStreamSet(&drums, RATE, RATE, drumGain);
	for (unsigned i = 0; i < DACS; i++) {
		arcDacPower(&side.dac[i]);
		arcStreamSet(&spoken[i], RATE, RATE, dacGain / 2);
	}
}

static void runTo(uint64_t ticks) {
	if (hw.board == AD_60MC01) {
		arcZ80Run(&side.z80, &busZ80, arcCycles(&side.clock, ticks));
	} else {
		arc8080Run(&side.cpu, &bus, arcCycles(&side.clock, ticks));
	}
}

void adSoundLatch(uint64_t ticks, uint8_t data) {
	runTo(ticks);
	side.latch = data;
}

unsigned adSoundFrame(uint64_t ticks, int32_t* sums) {
	bool const old = hw.board == AD_60MC01;
	runTo(ticks);
	psgTo_(ticks);
	psgFrame(&side.psg, arcClockFrame(&side.psgClock, ticks));
	int64_t const cycles = arcCycles(&side.clock, ticks);
	if (!old) {
		musicTo(ticks);
		side.played -= arcClockFrame(&side.musicClock, ticks);
		drumsTo(ticks);
		side.drummed -= arcClockFrame(&side.drumClock, ticks);
		for (unsigned i = 0; i < DACS; i++) {
			arcDacTo(&side.dac[i], DAC_STATES, cycles, &spoken[i]);
			arcDacFrame(&side.dac[i], cycles);
		}
		fade();
	}
	unsigned const n = (old ? notes.count : spoken[0].count) - 1;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&notes, sums, n);
	if (old) {
		arcZ80Frame(&side.z80, cycles);
	} else {
		arcStreamMix(&music, sums, n);
		arcStreamMix(&drums, sums, n);
		arcStreamMix(&spoken[0], sums, n);
		arcStreamMix(&spoken[1], sums, n);
		arc8080Frame(&side.cpu, cycles);
		i8155Frame(&side.ports, cycles);
	}
	arcClockFrame(&side.clock, ticks);
	return n;
}
