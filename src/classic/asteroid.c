/* Copyright (c) Brad Oliver, Bernd Wiebelt, Allard van der Bas, K.Wilkins
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's atari/asteroid.cpp, asteroid_m.cpp and asteroid_a.cpp (BSD-3-Clause). */

// Atari's first vector boards: a 6502, which an NMI wakes 246 times a second, and the digital vector generator. The sounds are circuits; the later
// one has a POKEY beside them, and 64 bytes of memory that stay without power.

#include "asteroid.h"
#include "asteroidcircuits.h"
#include "avgdvg.h"
#include "../cpu6502.h"
#include "../er2055.h"
#include "../pokey.h"

#include <stdio.h>
#include <string.h>

enum { HERTZ = AVG_HERTZ / 8, NMI = 4096 * 12 / 8, WATCHDOG = 4096 * 256 / 8, MOST_LINES = 4 };
#define NEVER INT64_MAX

enum Kind { ASTEROID, ASTEROCK, ASTDELUX, LLANDER };
static struct {
	struct Arc6502 cpu;
	struct ArcClock clock;
	struct Avg avg;
	struct Pokey pokey;
	struct PokeySound pokeySound;
	struct Er2055 kept;
	int64_t nmi, dog;           // when these come, in the processor's own cycles from the frame's start
	uint64_t before;            // cycles before this frame, of which the program sees a clock
	uint8_t ram[0x400];         // its last two pages change places
	uint8_t list[0x800];
	uint8_t swapped, late, spare[6];
} board;

static struct {
	enum Kind kind;
	bool raw;                   // asteroidb1's switches are read all at once
	int64_t frame;              // cycles
	unsigned samples;
	const uint8_t* rom;
	const uint32_t *in0, *in1, *switches, *hyperspace, *thrust, *cabinet;
	struct ArcPortLine lines[MOST_LINES];
	unsigned lineCount;
	struct PokeyWiring pokey;
	struct ArcStream* circuit;
} hw;
static struct Arc6502Bus bus;
static struct ArcStream voices;

// --- Time ---

static int64_t cyclesNow(void) {   // of the access that the processor is at
	return arcTicks(&board.clock, board.cpu.clock - 1);
}

static int64_t nextEvent(void) {
	int64_t next = board.nmi < board.dog ? board.nmi : board.dog;
	int64_t const beam = avgNext(&board.avg);
	return beam != NEVER && beam / 8 < next ? beam / 8 : next;
}

static void eventSet(void) {
	board.cpu.event = arcCycles(&board.clock, nextEvent());
}

// --- Switches ---

static uint8_t switchesNow(void) {  // and what the board itself has on their port
	uint8_t data = (uint8_t) *hw.in0;
	for (unsigned i = 0; i < hw.lineCount; i++) {
		bool const isClock = !strcmp(hw.lines[i].name, "clock_r");
		bool const high = isClock ? (board.before + (uint64_t) cyclesNow()) & 0x100 : avgDone(&board.avg);
		data = (uint8_t) (high != hw.lines[i].low ? data | hw.lines[i].mask : data & ~hw.lines[i].mask);
	}
	return data;
}

// --- Memory ---

static void pagesSet(void) {
	for (unsigned i = 0; i < 2 && hw.kind != LLANDER; i++) {
		uint8_t* const page = &board.ram[0x200 + ((i ^ board.swapped) << 8)];
		bus.read[2 + i] = bus.read[0x82 + i] = bus.write[2 + i] = bus.write[0x82 + i] = page;
	}
}

static void swap(bool swapped) {     // for the player on the other side
	board.swapped = swapped;
	pagesSet();
	board.avg.flipX = board.avg.flipY = swapped && *hw.cabinet & 1;
}

static uint8_t allSwitches(void) {
	return (uint8_t) *arcPort("DSW2");
}

static void pokeyNow(void) {
	pokeyTo(&board.pokey, &board.pokeySound, &hw.pokey, cyclesNow(), &voices);
}

static uint8_t readOther(uint16_t address) {
	unsigned const at = address & 0x7FFF;
	switch (at >> 10) {
	case 8: {
		if (hw.kind == LLANDER) {
			return at == 0x2000 ? switchesNow() : 0;
		} else if (hw.raw && at == 0x2003) {
			return (uint8_t) *hw.hyperspace;
		} else if (at > 0x2007) {
			return 0;
		}
		uint8_t const data = switchesNow();
		return hw.raw && at == 0x2000 ? data : (data >> (at & 7) & 1) != (hw.kind == ASTEROCK) ? 0x80 : 0x7F;
	}
	case 9: return at > 0x2407 ? 0 : *hw.in1 >> (at & 7) & 1 ? 0x80 : 0x7F;
	case 10: return at > 0x2803 ? 0 : 0xFC | (*hw.switches >> (6 - 2 * (at & 3)) & 3);
	case 11:
		if (hw.kind == LLANDER) {
			return at == 0x2C00 ? (uint8_t) *hw.thrust : 0;
		} else if (hw.kind == ASTDELUX && at < 0x2C10) {
			pokeyNow();
			return pokeyBoardRead(&board.pokey, &hw.pokey, at & 15);
		}
		return hw.kind == ASTDELUX && at >= 0x2C40 && at < 0x2C80 ? er2055Read(&board.kept) : 0;
	default: return 0;
	}
}

static void circuit(int node, unsigned data) {
	arcDiscreteWrite((uint64_t) cyclesNow(), node, data);
}

static void latch(unsigned which, bool on) {
	static const int nodes[6] = { ASTEROID_SAUCER_SND_EN, ASTEROID_SAUCER_FIRE_EN, ASTEROID_SAUCER_SEL, ASTEROID_THRUST_EN, ASTEROID_SHIP_FIRE_EN, ASTEROID_LIFE_EN };
	if (hw.kind != ASTDELUX && which < 6) {
		circuit(nodes[which], on);
	} else if (hw.kind == ASTDELUX && which == 3) {
		circuit(ASTEROID_THRUST_EN, on);
	} else if (hw.kind == ASTDELUX && which == 4) {
		swap(on);
	}
}

static void explode(uint8_t data) {
	static const uint8_t pitches[4] = { 12, 6, 3, 5 };
	circuit(ASTEROID_EXPLODE_DATA, data >> 2 & 15);
	circuit(ASTEROID_EXPLODE_PITCH, pitches[data >> 6]);
}

static void writeOther(uint16_t address, uint8_t data) {
	unsigned const at = address & 0x7FFF;
	bool const isLander = hw.kind == LLANDER, isDeluxe = hw.kind == ASTDELUX;
	if (isDeluxe && at >= 0x2C00 && at < 0x2C10) {
		pokeyNow();
		pokeyBoardWrite(&board.pokey, &hw.pokey, at & 15, data);
	} else if (isDeluxe && at >= 0x3200 && at < 0x3240) {
		er2055Address(&board.kept, at & 0x3F);
		er2055Data(&board.kept, data);
	} else if (isDeluxe && at == 0x3A00) {
		er2055Control(&board.kept, data >> 3 & 1, true, !(data >> 2 & 1), data >> 1 & 1);
		er2055Clock(&board.kept, data & 1);
	} else if (at >= 0x3C00 && at < 0x3C08 && !isLander) {
		latch(at & 7, data >> 7);
	} else {
		switch (at) {
		case 0x3000:
			avgGo(&board.avg, cyclesNow() * 8);
			eventSet();
			break;
		case 0x3200:
			if (!isDeluxe && !isLander && (data >> 2 & 1) != board.swapped) {
				swap(data >> 2 & 1);
			}
			break;
		case 0x3400:
			board.dog = cyclesNow() + WATCHDOG;
			eventSet();
			break;
		case 0x3600:
			if (!isLander) {
				explode(data);
			}
			break;
		case 0x3A00:
			if (!isLander) {
				circuit(ASTEROID_THUMP_EN, data >> 4 & 1);
				circuit(ASTEROID_THUMP_DATA, data & 15);
			}
			break;
		case 0x3C00:                      // (the lander's)
			circuit(LLANDER_THRUST_DATA, data & 7);
			circuit(LLANDER_TONE3K_EN, data >> 4 & 1);
			circuit(LLANDER_TONE6K_EN, data >> 5 & 1);
			circuit(LLANDER_EXPLOD_EN, data >> 3 & 1);
			break;
		case 0x3E00: circuit(isLander ? LLANDER_NOISE_RESET : ASTEROID_NOISE_RESET, 0); break;
		default: break;
		}
	}
}

static uint16_t listRead(unsigned at) {  // for the vector generator, which sees what the processor does from 4000 on
	unsigned const from = (0x4000 + at) & 0x7FFF;
	const uint8_t* const page = bus.read[from >> 8];
	return page ? page[from & 0xFF] : 0;
}

// --- The board ---

static void reset(void) {
	arc6502Reset(&board.cpu, &bus);
	avgReset(&board.avg);
	if (hw.kind == ASTDELUX) {
		er2055Control(&board.kept, false, true, true, false);
		er2055Clock(&board.kept, false);
	}
	swap(false);
}

static void event(int64_t now) {
	int64_t const until = arcTicks(&board.clock, now);
	for (int64_t at = nextEvent(); at <= until; at = nextEvent()) {
		pokeySlice(at);
		if (board.dog <= at) {
			board.dog += WATCHDOG, board.nmi = at + NMI;
			arcDiscreteTo((uint64_t) at);
			arcDiscreteReset();
			reset();
		} else if (board.nmi <= at) {
			board.nmi += NMI;
			// Not while the test switch is on. (asteroidb1 is on a lander's board; MAME takes the vector generator's bit for its switch)
			uint8_t const data = hw.raw && arcMameLike ? switchesNow() : (uint8_t) *hw.in0;
			if (hw.kind == LLANDER || (hw.raw && !arcMameLike) ? data & 0x02 : hw.kind == ASTEROCK ? data & 0x80 : !(data & 0x80)) {
				board.cpu.cpu.nmi = true;
				arc6502Seen(&board.cpu);
			}
		} else {
			avgTo(&board.avg, at * 8 + 7);
		}
	}
	eventSet();
}

static void stateLoaded(void) {
	arc6502Loaded(&board.cpu);
	board.clock.hertz = (uint64_t) HERTZ * arcCpuPercent / 100, board.clock.base = HERTZ;
	avgLoaded(&board.avg);
	if (hw.kind == ASTDELUX) {
		pokeyBoardLoaded(&board.pokey, &board.pokeySound);
		er2055Loaded(&board.kept);
	}
	board.swapped &= 1, board.late &= 1;
	board.nmi = board.nmi < 0 || board.nmi > 2 * NMI ? NMI : board.nmi;
	board.dog = board.dog < 0 || board.dog > 2 * WATCHDOG ? WATCHDOG : board.dog;
	pagesSet();
	eventSet();
}

static void unload(void) {
	arcVectorFree();
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	memset(&hw, 0, sizeof(hw));
	const char* const machine = arcGame.set->machine;
	hw.kind = !strcmp(machine, "llander") ? LLANDER : !strcmp(machine, "astdelux") ? ASTDELUX : !strcmp(machine, "asterock") ? ASTEROCK : ASTEROID;
	hw.raw = !strcmp(arcGame.set->init, "asteroidb");
	const struct ArcMemory* const rom = arcMemory("maincpu");
	const struct ArcMemory* const steps = arcMemory("dvg:prom");
	if (!rom || rom->size < 0x8000 || !steps || steps->size < 0x100) {
		snprintf(problem, size, "this set isn't one that the board knows");
		return false;
	}
	hw.rom = rom->data;
	hw.in0 = arcPort("IN0"), hw.in1 = arcPort("IN1"), hw.switches = arcPort("DSW1"), hw.hyperspace = arcPort("HS"), hw.thrust = arcPort("THRUST");
	hw.cabinet = arcPort("COCKTAIL");
	hw.lineCount = arcPortLines("IN0", hw.lines, MOST_LINES);

	bool const isLander = hw.kind == LLANDER;
	hw.frame = NMI * (isLander ? 6 : 4);
	arcOutput.frameRate = (double) HERTZ / (double) hw.frame;
	hw.samples = (unsigned) (48000 / arcOutput.frameRate + 0.5);
	arcOutput.soundRate = hw.samples * arcOutput.frameRate;
	struct AvgWiring wiring = { .kind = AVG_DIGITAL, .read = listRead, .steps = steps->data, .area = { 522, 1566, isLander ? 270 : 394, isLander ? 1070 : 1182 } };
	avgLoad(&wiring);

	memset(&bus, 0, sizeof(bus));
	bus.kind = ARC_6502, bus.readOther = readOther, bus.writeOther = writeOther, bus.event = event;
	for (unsigned half = 0; half < 0x10000; half += 0x8000) {
		if (isLander) {
			for (unsigned at = 0; at < 0x2000; at += 0x100) {
				arc6502Map(&bus, half + at, half + at + 0xFF, board.ram, board.ram);
			}
		} else {
			arc6502Map(&bus, half, half + 0x3FF, board.ram, board.ram);
		}
		arc6502Map(&bus, half + 0x4000, half + 0x47FF, board.list, board.list);
		unsigned const first = hw.kind == ASTEROID || hw.kind == ASTEROCK ? 0x5000 : 0x4800;
		arc6502Map(&bus, half + first, half + (isLander ? 0x5FFF : 0x57FF), hw.rom + first, NULL);
		arc6502Map(&bus, half + (first == 0x5000 ? 0x6800 : 0x6000), half + 0x7FFF, hw.rom + (first == 0x5000 ? 0x6800 : 0x6000), NULL);
	}

	arcWork = (struct ArcWork) { board.ram, isLander ? 0x100 : 0x400, 0 };
	arcWatched[0] = (struct ArcWork) { board.ram, isLander ? 0x100 : 0x200, 0 };
	arcWatched[1] = (struct ArcWork) { board.ram + 0x200, 0x100, 0x200 };
	arcWatched[2] = (struct ArcWork) { board.ram + 0x300, 0x100, 0x300 };
	arcWatched[3] = (struct ArcWork) { board.list, 0x800, 0x4000 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	if (hw.kind == ASTDELUX) {
		er2055Blank(&board.kept);
		memset(board.kept.bytes, 0, sizeof(board.kept.bytes));  // (its set comes with one full of zeros)
		arcKept.data = board.kept.bytes, arcKept.size = ER2055_SIZE;
		pokeyWire(&hw.pokey, POKEY_PULLED, 10e3, 0.015e-6, 5.0, HERTZ);
		hw.pokey.all = allSwitches, hw.pokey.coupled = true;
		arcStreamPart(&voices);
	}
	enum AsteroidCircuit const which = isLander ? CIRCUIT_LLANDER : hw.kind == ASTDELUX ? CIRCUIT_ASTDELUX : CIRCUIT_ASTEROID;
	if (!arcDiscreteLoad(asteroidCircuit(which), HERTZ, NULL, problem, size)) {
		unload();
		return false;
	}
	hw.circuit = arcDiscreteOutput(0, arcOutput.soundRate, hw.kind == ASTEROID || hw.kind == ASTEROCK ? 1.4 : 1.0);
	return true;
}

static void power(void) {
	struct Er2055 const kept = board.kept;
	memset(&board, 0, sizeof(board));
	board.kept = kept;
	arcClockSet(&board.clock, (uint64_t) HERTZ * arcCpuPercent / 100, HERTZ);
	board.nmi = NMI, board.dog = WATCHDOG;
	avgPower(&board.avg);
	pagesSet();
	arc6502Power(&board.cpu, &bus);
	if (hw.kind == ASTDELUX) {
		er2055Power(&board.kept);
		pokeyPower(&board.pokey, &board.pokeySound);
		arcStreamSet(&voices, (double) HERTZ / POKEY_SAMPLE, arcOutput.soundRate, 32768.0 / POKEY_FULL);
	}
	arcDiscretePower();
	reset();
	eventSet();
	board.late = arcMameLike;
}

static void frame(void) {
	int64_t const cycles = arcCycles(&board.clock, hw.frame);
	arc6502Run(&board.cpu, &bus, cycles);
	arcVectorShow();

	static int32_t sums[2 * ARC_SOUND_MAX];
	memset(sums, 0, 2 * hw.samples * sizeof(sums[0]));
	arcDiscreteFrame((uint64_t) hw.frame);
	arcStreamMix(hw.circuit, sums, hw.samples);
	if (hw.kind == ASTDELUX) {
		pokeyTo(&board.pokey, &board.pokeySound, &hw.pokey, hw.frame, &voices);
		pokeyBoardFrame(&board.pokeySound, hw.frame);
		arcStreamMix(&voices, sums, hw.samples);
	}
	arcSoundFinish(sums, hw.samples);

	arc6502Frame(&board.cpu, cycles);
	arcClockFrame(&board.clock, hw.frame);
	board.nmi -= hw.frame, board.dog -= hw.frame;
	avgFrame(&board.avg, hw.frame * 8);
	board.before += (uint64_t) hw.frame;
	eventSet();
	board.late = 0;
}

static void mode(void) {
}

const struct ArcBoard asteroidBoard = { "Atari's first vector boards", load, unload, power, frame, mode };
