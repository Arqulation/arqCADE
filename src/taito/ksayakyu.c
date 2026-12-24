/* Copyright (c) Tomasz Slanina
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's taito/ksayakyu.cpp (BSD-3-Clause). */

// Taito's baseball board of 1985: one of eight backgrounds that are all in ROMs, a map of characters over it, and up to 512 objects over
// both. A second Z80 plays two sound chips, and a voice through a DAC. The screen is seen upside down in a mirror.

#include "ksayakyu.h"
#include "../dac.h"
#include "../psg.h"
#include "../tiles.h"

#include <stdio.h>
#include <string.h>

enum {
	BASE_HERTZ = 18432000, TICKS_FRAME = BASE_HERTZ / 60,  // (this, the Z80s' and the sound chips' clocks are its authors' guesses)
	CPU_HERTZ = BASE_HERTZ / 8, STEP = 16 * PSG_CLOCKS, STEPS = 3,  // ticks to a step of the sound chips, and those to a sample
	WIDTH = 256, LINES_ALL = 256, TOP = 16, HEIGHT = 224, BANK = 0x4000, RAM = 0x800, SOUND_RAM = 0x400, CELLS = 0x2000, COLORS = 256, BACK_PENS = 128,
};
enum Port { P1, P2, SWITCHES, PORTS };
enum { SEEN = 1, BACK_TURNED = 2, TURNED = 4 };  // A804's bits; the upper three say which background it is

static struct {
	struct ArcZ80 cpu, sound;
	struct ArcClock clock, soundClock, stepClock;
	struct Psg psg[2];
	struct ArcDac dac;
	uint8_t ram[RAM], text[RAM], objects[RAM], soundRam[SOUND_RAM];
	uint8_t bank, control;
	uint8_t latch, status;            // to the sound, and from it
	uint8_t late;
	uint8_t spare[3];
} board;
static struct {
	const uint32_t* port[PORTS];
	const uint8_t *program, *cells;   // cells: of the backgrounds, the tiles' numbers and then what else there is to them
	struct ArcTiles text, back, objects;
	uint16_t whole[COLORS], seen[COLORS];  // the pens of each color, and those without the first of every eight, which isn't drawn
	uint32_t colors[COLORS];
} hw;
static struct ArcZ80Bus bus, soundBus;
static struct PsgWiring chips[2];
static struct ArcStream noises[2], voice;

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arcZ80Now());
}

static void soundTo(uint64_t ticks) {
	arcZ80Run(&board.sound, &soundBus, arcCycles(&board.soundClock, ticks));
}

// --- The first Z80's bus ---

static uint8_t nothing(uint16_t at) {
	(void) at;
	return 0;
}

static void nowhere(uint16_t at, uint8_t data) {
	(void) at, (void) data;
}

static void bankSet(void) {
	arcZ80Map(&bus, 0x4000, 0x7FFF, hw.program + 0x10000 + board.bank * BANK, NULL);
}

static uint8_t readOther(uint16_t at) {
	switch (at) {
	case 0xA800: case 0xA801: case 0xA802:
		return (uint8_t) *hw.port[at & 3];
	case 0xA806:
		soundTo(nowTicks());
		return board.status | 4;
	case 0xA807:
		board.cpu.irq = 0;
		return 0xFF;
	default: return 0;
	}
}

static void writeOther(uint16_t at, uint8_t data) {
	switch (at) {
	case 0xA804:
		board.control = data;
		break;
	case 0xA805:
		soundTo(nowTicks());
		board.latch = data | 0x80, board.status &= 0x7F;
		break;
	case 0xA808:
		board.bank = data & 1;
		bankSet();
		break;
	default:
		break;
	}
}

// --- The second's ---

static int64_t soundSteps(void) {
	return arcCycles(&board.stepClock, arcTicks(&board.soundClock, arcZ80Now()));
}

static uint8_t latched(unsigned port) {
	return port ? 0xFF : board.latch;
}

static uint8_t soundRead(uint16_t at) {
	if (at != 0xA001) {
		return 0;
	}
	psgTo(&board.psg[0], &chips[0], soundSteps(), &noises[0]);
	return psgRead(&board.psg[0], &chips[0]);
}

static void soundWrite(uint16_t at, uint8_t data) {
	unsigned const n = at >> 2 & 1;
	switch (at) {
	case 0xA002: case 0xA006:
		psgTo(&board.psg[n], &chips[n], soundSteps(), &noises[n]);
		psgWrite(&board.psg[n], &chips[n], data);
		break;
	case 0xA003: case 0xA007:
		psgAddress(&board.psg[n], data);
		break;
	case 0xA008:
		arcDacTo(&board.dac, STEPS, soundSteps(), &voice);
		arcDacWrite(&board.dac, (uint8_t) (data << 2));  // (it has six bits)
		break;
	case 0xA00C:
		board.latch = data, board.status |= 0x80;
		break;
	case 0xA010:  // (the interrupt's routine begins with it. MAME, which wonders what it is, ends the interrupt as it is taken.)
		board.sound.irq = arcMameLike ? board.sound.irq : 0;
		break;
	default:
		break;
	}
}

static void soundTaken(void) {
	board.sound.irq = arcMameLike ? 0 : board.sound.irq;
}

// --- The picture ---

static struct ArcCell backCell(unsigned column, unsigned row) {
	const uint8_t* const c = hw.cells + row * 32 + column;
	uint8_t const what = c[CELLS];
	return (struct ArcCell) { c[0] | (what & 3u) << 8, hw.whole + BACK_PENS + (what >> 2 & 15) * 8, what & 0x80, false };
}

static struct ArcCell textCell(unsigned column, unsigned row) {
	const uint8_t* const c = board.text + (row * 32 + column) * 2;
	return (struct ArcCell) { c[1] | (c[0] & 3u) << 8, hw.seen + (c[0] >> 2 & 15) * 8, c[0] & 0x80, false };
}

static void show(void) {
	static uint16_t dots[WIDTH * LINES_ALL];
	struct ArcCanvas canvas = { .dots = dots, .width = WIDTH, .height = LINES_ALL };
	bool const turned = board.control & TURNED;
	bool const down = turned != !arcMameLike;  // (MAME leaves the mirror to what shows its picture)
	arcCanvasStart(&canvas, 0);
	if (board.control & SEEN) {
		arcMap(&canvas, &hw.back, 32, 256, 0, (board.control >> 5) * 256u, turned != ((board.control & BACK_TURNED) != 0), down, backCell);
	}
	arcMap(&canvas, &hw.text, 32, 32, 0, 0, turned, down, textCell);
	for (unsigned at = RAM; at; at -= 4) {
		const uint8_t* const o = board.objects + at - 4;
		int const x = o[2], y = 240 - o[1];
		arcDraw(&canvas, &hw.objects, o[0] & 0x7F, hw.seen + (o[3] >> 3 & 15) * 8, (o[0] >> 7) != turned, down, turned ? 240 - x : x, down ? 240 - y : y);
	}
	arcCanvasShow(&canvas, 0, TOP, hw.colors);
}

// --- Loading ---

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) CPU_HERTZ * arcCpuPercent / 100, board.soundClock.hertz = CPU_HERTZ, board.stepClock.hertz = BASE_HERTZ / STEP;
	board.clock.base = board.soundClock.base = board.stepClock.base = BASE_HERTZ;
}

static void stateLoaded(void) {
	arcZ80Loaded(&board.cpu);
	arcZ80Loaded(&board.sound);
	board.clock.rest %= BASE_HERTZ, board.soundClock.rest %= BASE_HERTZ, board.stepClock.rest %= BASE_HERTZ;
	clocksSet();
	for (unsigned n = 0; n < 2; n++) {
		psgLoaded(&board.psg[n]);
		arcStreamLoaded(&noises[n]);
	}
	arcDacLoaded(&board.dac, STEPS);
	arcStreamLoaded(&voice);
	board.bank &= 1, board.late &= 1;
	bankSet();
}

static void unload(void) {
	arcTilesFree(&hw.text);
	arcTilesFree(&hw.back);
	arcTilesFree(&hw.objects);
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "P1", "P2", "DSW" };
	static const struct ArcLayout characters = { 8, 8, 3, 1024, 64, { 0, 0x10000, 0x20000 }, { 0, 1, 2, 3, 4, 5, 6, 7 }, { 0, 8, 16, 24, 32, 40, 48, 56 } };
	static const struct ArcLayout backs = { 8, 8, 2, 1024, 64, { 0, 0x10000 }, { 0, 1, 2, 3, 4, 5, 6, 7 }, { 0, 8, 16, 24, 32, 40, 48, 56 } };
	static const struct ArcLayout objects = { 16, 16, 3, 256, 256, { 0, 0x10000, 0x20000 }, { 0, 1, 2, 3, 4, 5, 6, 7, 64, 65, 66, 67, 68, 69, 70, 71 },
		{ 0, 8, 16, 24, 32, 40, 48, 56, 128, 136, 144, 152, 160, 168, 176, 184 } };
	const struct ArcMemory *const program = arcMemory("maincpu"), *const sound = arcMemory("audiocpu"), *const chars = arcMemory("chars");
	const struct ArcMemory *const tiles = arcMemory("tiles"), *const sprites = arcMemory("sprites"), *const cells = arcMemory("user1"), *const colors = arcMemory("proms");
	memset(&hw, 0, sizeof(hw));
	if (!program || program->size < 0x10000 + 2 * BANK || !sound || sound->size < 0x8000 || !chars || chars->size < 0x6000 || !tiles || tiles->size < 0x4000
			|| !sprites || sprites->size < 0x6000 || !cells || cells->size < 2 * CELLS || !colors || colors->size < COLORS
			|| !arcTilesLoad(&hw.text, chars, &characters) || !arcTilesLoad(&hw.back, tiles, &backs) || !arcTilesLoad(&hw.objects, sprites, &objects)) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	hw.program = program->data, hw.cells = cells->data;
	for (unsigned i = 0; i < COLORS; i++) {
		unsigned const red = colors->data[i] & 7, green = colors->data[i] >> 3 & 7, blue = colors->data[i] >> 6;
		hw.colors[i] = (red << 5 | red << 2 | red >> 1) << 16 | (green << 5 | green << 2 | green >> 1) << 8 | blue * 0x55;
		hw.whole[i] = (uint16_t) i, hw.seen[i] = i & 7 ? (uint16_t) i : ARC_CLEAR;
	}

	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.in = nothing, bus.out = nowhere;
	arcZ80Map(&bus, 0x0000, 0x3FFF, program->data, NULL);
	arcZ80Map(&bus, 0x8000, 0x9FFF, program->data + 0x8000, NULL);
	arcZ80Map(&bus, 0xA000, 0xA7FF, board.ram, board.ram);
	arcZ80Map(&bus, 0xB000, 0xB7FF, board.text, board.text);
	arcZ80Map(&bus, 0xB800, 0xBFFF, board.objects, board.objects);
	bankSet();
	memset(&soundBus, 0, sizeof(soundBus));
	soundBus.readOther = soundRead, soundBus.writeOther = soundWrite, soundBus.in = nothing, soundBus.out = nowhere, soundBus.acknowledge = soundTaken;
	arcZ80Map(&soundBus, 0x0000, 0x7FFF, sound->data, NULL);
	arcZ80Map(&soundBus, 0x8000, 0x83FF, board.soundRam, board.soundRam);
	chips[0] = (struct PsgWiring) { .steps = STEPS, .in = latched };
	chips[1] = (struct PsgWiring) { .steps = STEPS };

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) BASE_HERTZ / TICKS_FRAME;
	arcOutput.soundRate = (double) BASE_HERTZ / STEP / STEPS;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { board.ram, sizeof(board.ram), 0xA000 };
	arcWatched[1] = (struct ArcWork) { board.text, sizeof(board.text), 0xB000 };
	arcWatched[2] = (struct ArcWork) { board.objects, sizeof(board.objects), 0xB800 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&noises[0]);
	arcStreamPart(&noises[1]);
	arcStreamPart(&voice);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	arcZ80Power(&board.cpu);
	arcZ80Power(&board.sound);
	for (unsigned n = 0; n < 2; n++) {
		psgPower(&board.psg[n]);
		arcStreamSet(&noises[n], arcOutput.soundRate, arcOutput.soundRate, 0.25 * 0.5);
	}
	arcDacPower(&board.dac);
	arcStreamSet(&voice, arcOutput.soundRate, arcOutput.soundRate, 0.25);
	board.status = 0xFF;
	bankSet();
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

// From one blank's start to the next
static void frame(void) {
	clocksSet();
	if (!board.late) {
		board.cpu.irq = 1, board.sound.irq = 1;  // (the second's: how often is a guess of its authors, by how fast its music goes)
	}
	board.late = 0;
	arcZ80Run(&board.cpu, &bus, arcCycles(&board.clock, TICKS_FRAME));
	soundTo(TICKS_FRAME);
	show();

	static int32_t sums[2 * ARC_SOUND_MAX];
	int64_t const end = arcCycles(&board.stepClock, TICKS_FRAME);
	psgTo(&board.psg[0], &chips[0], end, &noises[0]);
	psgTo(&board.psg[1], &chips[1], end, &noises[1]);
	arcDacTo(&board.dac, STEPS, end, &voice);
	unsigned const n = noises[0].count - 1;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&noises[0], sums, n);
	arcStreamMix(&noises[1], sums, n);
	arcStreamMix(&voice, sums, n);
	arcSoundFinish(sums, n);
	arcZ80Frame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
	arcZ80Frame(&board.sound, arcClockFrame(&board.soundClock, TICKS_FRAME));
	int64_t const steps = arcClockFrame(&board.stepClock, TICKS_FRAME);
	psgFrame(&board.psg[0], steps);
	psgFrame(&board.psg[1], steps);
	arcDacFrame(&board.dac, steps);
}

static void mode(void) {
}

const struct ArcBoard ksayakyuBoard = { "Taito's baseball board of 1985", load, unload, power, frame, mode };
