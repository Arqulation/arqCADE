/* Copyright (c) Bryan McPhail, Aaron Giles, R. Belmont, Philip Bennett
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's taito/taito_en.cpp, sound/esqpump.cpp and sound/mb87077.cpp (BSD-3-Clause). */

// The voices come out in four pairs. One goes to the speakers as it is, and the effects' processor has the other three, 16 bits
// of the 20, and gives a pair back.
//
// Not as in MAME: the volume chip is after all this, as an analog one is, and so it counts once. MAME sets both what goes into
// the effects and what comes out by it.

#include "en.h"

#include "../es5505.h"
#include "../es5510.h"
#include "../mc68681.h"

#include <stdio.h>
#include <string.h>

enum { HERTZ = 30476180 / 2, DUART_HERTZ = 4000000, PAIR = 16 * 32 };  // PAIR: the voices' clocks for a sample of all 32
enum { RAM = 0x10000, SHARED = 0x800, PROGRAM = 0x100000, WINDOW = 0x20000, VOICE_BANK = 0x200000 };
enum { INPUTS = 3 };  // (two of the timer's inputs are at 5 V, and the others clocks)

static struct {
	struct Arc68k cpu;
	struct ArcClock clock;
	struct Mc68681 duart;
	int64_t duartRest;       // what the last frames left over of its clock, in parts of the 68000's
	int64_t voicesAt, pairsAt;  // the cycles at which the voices' next sample is due, and the output's
	struct Es5505 voices;
	uint16_t bank[32];       // of the samples, for each voice
	uint16_t ram[RAM / 2];
	uint8_t shared[SHARED];
	uint8_t window[2];       // of the program's two that can be changed
	uint8_t volumeAt, volumeData;
	uint16_t volume[4];
	uint8_t spare[4];
} side;
static struct Es5510 effects;
static struct Arc68kBus bus;
static struct ArcStream sound;
static uint64_t base;
static const uint16_t* program;
static unsigned windows;
static const uint16_t* samples;
static unsigned sampleBanks;
static const uint16_t* voiceRom[32];
static uint32_t loudness[2];     // of the left side and the right, in 1/65536

// --- The volume ---

static uint32_t loudnessOf(uint16_t latch) {  // in half decibels from 0 down to -32
	unsigned const steps = latch & 0x100 ? 64 : latch & 0x80 ? 0 : ~latch & 0x3F;
	uint64_t level = UINT64_C(65536) << 16;
	for (unsigned i = 0; i < steps; i++) {
		level = level * 4054710589u >> 32;
	}
	return latch & 0x40 ? (uint32_t) ((level + 0x8000) >> 16) : 0;
}

static void loudnessSet(void) {
	loudness[0] = loudnessOf(side.volume[2]), loudness[1] = loudnessOf(side.volume[3]);
}

// --- The chips, by the 68000's clock ---

static int64_t duartClock(int64_t cycles) {
	return (cycles * DUART_HERTZ + side.duartRest) / HERTZ;
}

static int64_t duartCycles(int64_t clock) {  // the first at which it is that far
	return (clock * HERTZ - side.duartRest + DUART_HERTZ - 1) / DUART_HERTZ;
}

static void voicesTo(int64_t now) {
	while (side.voicesAt <= now) {
		int32_t out[8];
		int16_t in[6], back[2];
		es5505Sample(&side.voices, voiceRom, out);
		for (unsigned i = 0; i < 6; i++) {
			in[i] = (int16_t) (out[2 + i] >> 4);
		}
		es5510Sample(&effects, in, back);
		arcStreamAdd(&sound, (int32_t) ((int64_t) (out[0] + 16 * back[0]) * loudness[0] >> 16), (int32_t) ((int64_t) (out[1] + 16 * back[1]) * loudness[1] >> 16));
		side.voicesAt += es5505Clocks(&side.voices);
	}
}

static void voiceBanks(void) {
	for (unsigned n = 0; n < 32; n++) {
		voiceRom[n] = samples + (size_t) (side.bank[n] & (sampleBanks - 1)) * (VOICE_BANK / 2);
	}
}

static void rateSet(void) {
	arcStreamRate(&sound, (double) HERTZ / es5505Clocks(&side.voices), enRate());
}

static void interrupts(void) {
	arc68kIrq(&side.cpu, mc68681Asks(&side.duart) ? 6 : 0);
}

static int vector(int level) {
	return level == 6 ? mc68681Vector(&side.duart) : 24 + level;
}

// --- Its bus ---

enum { AT_SHARED = 0x14, AT_VOICES = 0x20, AT_EFFECTS = 0x26, AT_DUART = 0x28, AT_BANKS = 0x30, AT_VOLUME = 0x34 };

static uint16_t readOther(uint32_t address, uint16_t mask) {
	uint32_t const low = address & 0xFFFF;
	int64_t const now = arc68kNow();
	(void) mask;
	switch (address >> 16) {
	case AT_SHARED:
		return low < 2 * SHARED ? (uint16_t) (side.shared[low >> 1] << 8) : 0;
	case AT_VOICES:
		if (low < 0x20) {
			voicesTo(now);
			return es5505Read(&side.voices, low >> 1, voiceRom);
		}
		return 0;
	case AT_EFFECTS:
		if (low < 0x200) {
			voicesTo(now);
			return es5510Read(&effects, low >> 1);
		}
		return 0;
	case AT_DUART:
		if (low < 0x20) {
			int64_t const clock = duartClock(now);
			mc68681To(&side.duart, clock);
			uint8_t const data = mc68681Read(&side.duart, low >> 1, clock, INPUTS);
			interrupts();
			arc68kStop();
			return data;
		}
		return 0;
	default:
		return 0;
	}
}

static void writeOther(uint32_t address, uint16_t data, uint16_t mask) {
	uint32_t const low = address & 0xFFFF;
	int64_t const now = arc68kNow();
	switch (address >> 16) {
	case AT_SHARED:
		if (low < 2 * SHARED && mask & 0xFF00) {
			side.shared[low >> 1] = (uint8_t) (data >> 8);
		}
		break;
	case AT_VOICES:
		if (low < 0x20) {
			uint8_t const active = side.voices.active;
			voicesTo(now);
			es5505Write(&side.voices, low >> 1, data, mask);
			if (active != side.voices.active) {
				rateSet();
			}
		}
		break;
	case AT_EFFECTS:
		if (low < 0x200 && mask & 0xFF) {
			voicesTo(now);
			es5510Write(&effects, low >> 1, (uint8_t) data);
		}
		break;
	case AT_DUART:
		if (low < 0x20 && mask & 0xFF) {
			int64_t const clock = duartClock(now);
			mc68681To(&side.duart, clock);
			mc68681Write(&side.duart, low >> 1, (uint8_t) data, clock);
			bool const halted = mc68681Pins(&side.duart) & 0x40;
			if (halted != effects.halted) {
				voicesTo(now);
				es5510Halt(&effects, halted);
			}
			interrupts();
			arc68kStop();
		}
		break;
	case AT_BANKS:
		if (low < 0x40) {
			voicesTo(now);
			side.bank[low >> 1] = (uint16_t) ((side.bank[low >> 1] & ~mask) | (data & mask));
			voiceBanks();
		}
		break;
	case AT_VOLUME:
		if (low < 4 && mask & 0xFF00) {
			voicesTo(now);
			if (!(low & 2)) {
				side.volumeAt = data >> 8 & 0x1F;
			} else {
				side.volumeData = data >> 8 & 0x3F;
				side.volume[side.volumeAt & 3] = (uint16_t) ((side.volumeAt << 4 & 0x1C0) | side.volumeData);
				loudnessSet();
			}
		}
		break;
	default:
		break;
	}
}

static void windowsSet(void) {
	arc68kMap(&bus, 0xC00000, 0xC1FFFF, program + (PROGRAM + (size_t) (side.window[0] % windows) * WINDOW) / 2, NULL);
	arc68kMap(&bus, 0xC20000, 0xC3FFFF, program + (PROGRAM + (size_t) (side.window[1] % windows) * WINDOW) / 2, NULL);
}

// --- For the board ---

double enRate(void) {
	return (double) HERTZ / PAIR;
}

bool enLoad(uint64_t ticksSecond, char* problem, size_t size) {
	struct ArcMemory* const code = arcMemory("taito_en:audiocpu");
	struct ArcMemory* const waves = arcMemory("taito_en:ensoniq");
	if (!code || code->size < PROGRAM + 2 * WINDOW || !waves || waves->size < VOICE_BANK || (waves->size & (waves->size - 1))) {
		snprintf(problem, size, "This set has no sound ROMs that arqCADE knows");
		return false;
	}
	base = ticksSecond;
	arcWordsToHost(code->data, code->size);
	arcWordsToHost(waves->data, waves->size);
	program = (const uint16_t*) (const void*) code->data, windows = (unsigned) ((code->size - PROGRAM) / WINDOW);
	samples = (const uint16_t*) (const void*) waves->data, sampleBanks = (unsigned) (waves->size / VOICE_BANK);

	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.vector = vector;
	for (uint32_t at = 0; at < 0x40000; at += RAM) {
		arc68kMap(&bus, at, at + RAM - 1, side.ram, side.ram);
	}
	arc68kMap(&bus, 0xFF0000, 0xFFFFFF, side.ram, side.ram);
	for (uint32_t i = 2; i < 4; i++) {  // (the third window is twice as large, and stays)
		arc68kMap(&bus, 0xC00000 + i * WINDOW, 0xC00000 + (i + 1) * WINDOW - 1, program + (PROGRAM + (size_t) (i % windows) * WINDOW) / 2, NULL);
	}
	// (As loud as MAME has it with the volume up: 0.18 and then a half, and 100/32 twice. A sample is 20 bits.)
	arcStreamSet(&sound, enRate(), enRate(), 0.18 * 0.5 * (100.0 / 32) * (100.0 / 32) / 16);
	arcStatePart(&side, sizeof(side), NULL);
	arcStatePart(&effects, sizeof(effects), NULL);
	arcStreamPart(&sound);
	return true;
}

void enLoaded(void) {
	arc68kLoaded(&side.cpu);
	side.cpu.held &= 1;
	side.clock.hertz = HERTZ, side.clock.base = base, side.clock.rest %= base;
	side.duartRest = side.duartRest < 0 || side.duartRest >= HERTZ ? 0 : side.duartRest;
	mc68681Loaded(&side.duart);
	es5505Loaded(&side.voices);
	es5510Loaded(&effects);
	side.voicesAt = side.voicesAt < 0 || side.voicesAt > 2 * PAIR ? 0 : side.voicesAt;
	side.pairsAt = side.pairsAt < 0 || side.pairsAt > 2 * PAIR ? 0 : side.pairsAt;
	arcStreamLoaded(&sound);
	voiceBanks();
	windowsSet();
	loudnessSet();
	rateSet();
	interrupts();
}

void enPower(void) {
	memset(&side, 0, sizeof(side));
	arcClockSet(&side.clock, HERTZ, base);
	mc68681Power(&side.duart);
	es5505Power(&side.voices);
	es5510Power(&effects);
	es5510Halt(&effects, true);
	side.voicesAt = side.pairsAt = PAIR;
	for (unsigned i = 0; i < 4; i++) {
		side.volume[i] = 0x7F;
	}
	side.window[1] = 1;
	arcStreamSet(&sound, enRate(), enRate(), 0.18 * 0.5 * (100.0 / 32) * (100.0 / 32) / 16);
	voiceBanks();
	windowsSet();
	loudnessSet();
	memcpy(side.ram, program + PROGRAM / 2, 8);  // where it starts, and its stack
	arc68kPower(&side.cpu, &bus);
	side.cpu.held = 1;
}

void enLate(uint64_t ticks) {
	side.cpu.clock = arcCycles(&side.clock, ticks);
	side.voicesAt += side.cpu.clock, side.pairsAt += side.cpu.clock;
}

void enTo(uint64_t ticks) {
	int64_t const until = arcCycles(&side.clock, ticks);
	while (side.cpu.clock < until) {
		mc68681To(&side.duart, duartClock(side.cpu.clock));
		interrupts();
		int64_t const due = side.duart.due == MC68681_NEVER ? until : duartCycles(side.duart.due);
		arc68kRun(&side.cpu, &bus, due < until ? due : until);
	}
}

void enHold(bool held) {
	if (side.cpu.held && !held) {
		side.cpu.held = 0;
		arc68kReset(&side.cpu, &bus);
	} else if (held) {
		side.cpu.held = 1;
	}
}

uint8_t enSharedRead(unsigned n) {
	return side.shared[n % SHARED];
}

void enSharedWrite(unsigned n, uint8_t data) {
	side.shared[n % SHARED] = data;
}

void enBank(unsigned bank) {
	side.window[1] = (uint8_t) bank;
	windowsSet();
}

unsigned enFrame(uint64_t ticks, int32_t* sums) {
	enTo(ticks);
	int64_t const end = arcCycles(&side.clock, ticks);
	unsigned n = 0;
	voicesTo(end);
	for (; side.pairsAt <= end && n < ARC_SOUND_MAX; side.pairsAt += PAIR) {
		n++;
	}
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&sound, sums, n);
	int64_t const passed = arcClockFrame(&side.clock, ticks);
	arc68kFrame(&side.cpu, passed);
	side.voicesAt -= passed, side.pairsAt -= passed;
	int64_t const clocks = passed * DUART_HERTZ + side.duartRest;
	side.duartRest = clocks % HERTZ;
	mc68681Frame(&side.duart, clocks / HERTZ);
	return n;
}
