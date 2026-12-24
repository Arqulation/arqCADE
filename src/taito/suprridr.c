/* Copyright (c) Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's taito/suprridr.cpp (BSD-3-Clause). */

// Venture Line's board of 1983 that Taito sold: a Z80, two layers of characters, of which the one behind has columns at both sides that stand still,
// and 48 objects; and a second Z80 with two PSGs. (A noise that the board makes by itself is still unknown.)

#include "suprridr.h"
#include "../psg.h"
#include "../tiles.h"

#include <stdio.h>
#include <string.h>

enum {
	BASE_HERTZ = 18432000, TICKS_FRAME = BASE_HERTZ / 60,  // (60 frames a second and the sound Z80's crystal are guesses)
	CPU_HERTZ = BASE_HERTZ / 6, SOUND_HERTZ = 10000000 / 4, STEP_HERTZ = BASE_HERTZ / 12 / PSG_CLOCKS, STEPS = 4, SOUND_RATE = STEP_HERTZ / STEPS,
	WIDTH = 256, TOP = 16, HEIGHT = 224, COLORS = 96, FRONT_PENS = 32, OBJECT_PENS = 64, STILL = 4 * 8, STILL_FAR = 8,
	RAM = 0x800, BACK = 0x400, FRONT = 0x800, LISTS = 0x400, OBJECTS = 0x40, OBJECTS_END = 0x100, SOUND_RAM = 0x400, PSGS = 2,
	PATIENCE = 3 * 60,  // blanks without a sign of the program until it starts anew
};
enum Port { SYSTEM, DSW, CONTROLS, OTHERS, PORTS };

static struct {
	struct ArcZ80 cpu, sound;
	struct ArcClock clock, soundClock, stepClock;
	struct Psg psg[PSGS];
	uint8_t ram[RAM], back[BACK], front[FRONT], lists[LISTS], soundRam[SOUND_RAM];
	uint8_t asks, turnX, turnY, frontOff;
	uint8_t frontY, backY, command, late;
	uint8_t quiet, watched;               // blanks since the program's last sign, once there has been one
	uint8_t spare[6];
} board;
static struct {
	const uint32_t* port[PORTS];
	struct ArcTiles back, front, objects;
	uint16_t backPens[16], frontPens[16], objectPens[2][8];
	uint32_t colors[COLORS];
} hw;
static struct ArcZ80Bus bus, soundBus;
static struct PsgWiring wiring[PSGS];
static struct ArcStream notes[PSGS];

// --- The sound ---

static uint8_t commandIn(unsigned port) {
	return port ? 0xFF : board.command;
}

static void psgTicks(uint64_t ticks) {
	int64_t const step = arcCycles(&board.stepClock, ticks);
	for (unsigned n = 0; n < PSGS; n++) {
		psgTo(&board.psg[n], &wiring[n], step, &notes[n]);
	}
}

static uint8_t soundIn(uint16_t port) {
	unsigned const n = (port & 0xFF) - 0x8C;
	return n < 2 * PSGS && n & 1 ? psgRead(&board.psg[n >> 1], &wiring[n >> 1]) : 0;
}

static void soundOut(uint16_t port, uint8_t data) {
	unsigned const n = (port & 0xFF) - 0x8C;
	if (!(port & 0xFF)) {
		board.command = 0;
	} else if (n < 2 * PSGS && n & 1) {
		psgTicks(arcTicks(&board.soundClock, arcZ80Now()));
		psgWrite(&board.psg[n >> 1], &wiring[n >> 1], data);
	} else if (n < 2 * PSGS) {
		psgAddress(&board.psg[n >> 1], data);
	}
}

static void soundAcknowledge(void) {
	board.sound.irq = 0;
}

static void soundTo(uint64_t ticks) {
	arcZ80Run(&board.sound, &soundBus, arcCycles(&board.soundClock, ticks));
}

// --- The game's bus ---

static uint8_t readOther(uint16_t at) {
	switch (at) {
	case 0xA000: return (uint8_t) *hw.port[board.turnX ? OTHERS : CONTROLS];
	case 0xA800: return (uint8_t) *hw.port[SYSTEM];
	case 0xB000: return (uint8_t) *hw.port[DSW];
	default: return 0;
	}
}

static void writeOther(uint16_t at, uint8_t data) {
	switch (at) {
	case 0xB000:
		board.asks = data != 0;
		break;
	case 0xB006:
		board.turnX = data & 1;
		break;
	case 0xB007:
		board.turnY = data & 1;
		break;
	case 0xB800:
		soundTo(arcTicks(&board.clock, arcZ80Now()));
		board.command = data;
		break;
	case 0xC801:
		board.frontOff = data & 1;
		break;
	case 0xC802:
		board.frontY = data;
		break;
	case 0xC804:
		board.backY = data;
		break;
	default:  // (B002 and B003 lock the coin slots, but no program ever opens them again)
		break;
	}
}

static uint8_t in(uint16_t port) {
	if (!(port & 0xFF)) {
		board.quiet = 0, board.watched = 1;
	}
	return 0;
}

static void out(uint16_t port, uint8_t data) {
	(void) port, (void) data;
}

// --- The picture ---

static struct ArcCell backCell(unsigned column, unsigned row) {
	return (struct ArcCell) { .tile = board.back[row * 32 + column], .pens = hw.backPens };
}

static struct ArcCell frontCell(unsigned column, unsigned row) {
	return (struct ArcCell) { .tile = board.front[row * 32 + column], .pens = hw.frontPens };
}

static void show(void) {
	static uint16_t dots[WIDTH * HEIGHT];
	struct ArcCanvas canvas = { .dots = dots, .width = WIDTH, .height = HEIGHT };
	bool const turnX = board.turnX, turnY = board.turnY;
	int const left = turnX ? STILL_FAR : STILL, right = WIDTH - (turnX ? STILL : STILL_FAR);
	arcCanvasStart(&canvas, 0);
	canvas.right = left;
	arcMap(&canvas, &hw.back, 32, 32, 0, TOP, turnX, turnY, backCell);
	canvas.left = right, canvas.right = WIDTH;
	arcMap(&canvas, &hw.back, 32, 32, 0, TOP, turnX, turnY, backCell);
	canvas.left = left, canvas.right = right;
	arcMap(&canvas, &hw.back, 32, 32, 0, (TOP + board.backY) & 0xFF, turnX, turnY, backCell);
	canvas.left = 0, canvas.right = WIDTH;
	if (!board.frontOff) {
		arcMap(&canvas, &hw.front, 32, 32, 0, (TOP + board.frontY) & 0xFF, turnX, turnY, frontCell);
	}
	for (unsigned i = OBJECTS; i < OBJECTS_END; i += 4) {
		const uint8_t* const o = board.lists + i;
		int const x = turnX ? 240 - o[3] : o[3], y = turnY ? o[0] : 240 - o[0];
		arcDraw(&canvas, &hw.objects, (o[1] & 0x3F) | (o[2] >> 1 & 0x40), hw.objectPens[o[2] & 1], !(o[1] & 0x40) == turnX, !(o[1] & 0x80) == turnY, x, y - TOP);
	}
	arcCanvasShow(&canvas, 0, 0, hw.colors);
}

// --- Loading ---

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) CPU_HERTZ * arcCpuPercent / 100, board.soundClock.hertz = SOUND_HERTZ, board.stepClock.hertz = STEP_HERTZ;
	board.clock.base = board.soundClock.base = board.stepClock.base = BASE_HERTZ;
}

static void stateLoaded(void) {
	arcZ80Loaded(&board.cpu);
	arcZ80Loaded(&board.sound);
	board.clock.rest %= BASE_HERTZ, board.soundClock.rest %= BASE_HERTZ, board.stepClock.rest %= BASE_HERTZ;
	clocksSet();
	for (unsigned n = 0; n < PSGS; n++) {
		psgLoaded(&board.psg[n]);
		arcStreamLoaded(&notes[n]);
	}
	board.asks &= 1, board.turnX &= 1, board.turnY &= 1, board.frontOff &= 1, board.late &= 1, board.watched &= 1;
}

static bool colorsSet(const struct ArcMemory* proms) {
	if (!proms || proms->size < COLORS) {
		return false;
	}
	static const uint8_t threes[8] = { 0, 0x21, 0x47, 0x68, 0x97, 0xB8, 0xDE, 0xFF }, twos[4] = { 0, 0x52, 0xAD, 0xFF };
	for (unsigned i = 0; i < COLORS; i++) {
		unsigned const color = proms->data[i];
		hw.colors[i] = (uint32_t) threes[color & 7] << 16 | (uint32_t) threes[color >> 3 & 7] << 8 | twos[color >> 6];
	}
	for (unsigned i = 0; i < 16; i++) {
		hw.backPens[i] = (uint16_t) i, hw.frontPens[i] = i ? (uint16_t) (FRONT_PENS + i) : ARC_CLEAR;
		hw.objectPens[i >> 3][i & 7] = i & 7 ? (uint16_t) (OBJECT_PENS + i) : ARC_CLEAR;
	}
	return true;
}

static bool tilesLoad(void) {
	const struct ArcMemory *const back = arcMemory("bgtiles"), *const front = arcMemory("fgtiles"), *const objects = arcMemory("sprites");
	uint32_t const chip = 0x1000 * 8;
	struct ArcLayout const small = { 8, 8, 4, 0x100, 128, { chip, chip + 4, 0, 4 }, { 0, 1, 2, 3, 8, 9, 10, 11 }, { 0, 16, 32, 48, 64, 80, 96, 112 } };
	struct ArcLayout large = { 16, 16, 3, 0x80, 256, { 0, chip, 2 * chip }, { 0 }, { 0 } };
	for (unsigned i = 0; i < 16; i++) {
		large.x[i] = (i >> 3) * 64 + (i & 7), large.y[i] = (i >> 3) * 128 + (i & 7) * 8;
	}
	return back && front && objects && arcTilesLoad(&hw.back, back, &small) && arcTilesLoad(&hw.front, front, &small) && arcTilesLoad(&hw.objects, objects, &large);
}

static void unload(void) {
	arcTilesFree(&hw.back);
	arcTilesFree(&hw.front);
	arcTilesFree(&hw.objects);
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "SYSTEM", "DSW", "CONTP1", "CONTP2" };
	const struct ArcMemory *const program = arcMemory("maincpu"), *const second = arcMemory("audiocpu");
	memset(&hw, 0, sizeof(hw));
	if (!program || program->size < 0xF000 || !second || second->size < 0x1000 || !colorsSet(arcMemory("proms")) || !tilesLoad()) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}

	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.in = in, bus.out = out;
	arcZ80Map(&bus, 0x0000, 0x7FFF, program->data, NULL);
	arcZ80Map(&bus, 0x8000, 0x87FF, board.ram, board.ram);
	arcZ80Map(&bus, 0x8800, 0x8BFF, board.back, board.back);
	arcZ80Map(&bus, 0x9000, 0x97FF, board.front, board.front);
	arcZ80Map(&bus, 0x9800, 0x9BFF, board.lists, board.lists);
	arcZ80Map(&bus, 0xC000, 0xEFFF, program->data + 0xC000, NULL);
	memset(&soundBus, 0, sizeof(soundBus));
	soundBus.in = soundIn, soundBus.out = soundOut, soundBus.acknowledge = soundAcknowledge;
	arcZ80Map(&soundBus, 0x0000, 0x0FFF, second->data, NULL);
	arcZ80Map(&soundBus, 0x3800, 0x3BFF, board.soundRam, board.soundRam);
	wiring[0] = (struct PsgWiring) { .steps = STEPS }, wiring[1] = (struct PsgWiring) { .steps = STEPS, .in = commandIn };

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) BASE_HERTZ / TICKS_FRAME;
	arcOutput.soundRate = SOUND_RATE;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { board.ram, sizeof(board.ram), 0x8000 };
	arcWatched[1] = (struct ArcWork) { board.front, sizeof(board.front), 0x9000 };
	arcWatched[2] = (struct ArcWork) { board.back, sizeof(board.back), 0x8800 };
	arcWatched[3] = (struct ArcWork) { board.lists + OBJECTS, OBJECTS_END - OBJECTS, 0x9840 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	for (unsigned n = 0; n < PSGS; n++) {
		arcStreamPart(&notes[n]);
	}
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	arcZ80Power(&board.cpu);
	arcZ80Power(&board.sound);
	for (unsigned n = 0; n < PSGS; n++) {
		psgPower(&board.psg[n]);
		arcStreamSet(&notes[n], SOUND_RATE, SOUND_RATE, 0.25 * 0.5);
	}
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

// From one blank's start to the next
static void frame(void) {
	clocksSet();
	if (!board.late) {
		board.cpu.nmi |= board.asks;
		board.sound.irq = 1;
	}
	board.late = 0;
	if (board.watched && ++board.quiet > PATIENCE) {
		arcZ80Reset(&board.cpu);
		arcZ80Reset(&board.sound);
		board.quiet = board.watched = 0;
	}
	arcZ80Run(&board.cpu, &bus, arcCycles(&board.clock, TICKS_FRAME));
	soundTo(TICKS_FRAME);
	psgTicks(TICKS_FRAME);
	show();

	static int32_t sums[2 * ARC_SOUND_MAX];
	unsigned const n = notes[0].count - 1;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	for (unsigned i = 0; i < PSGS; i++) {
		arcStreamMix(&notes[i], sums, n);
	}
	arcSoundFinish(sums, n);
	arcZ80Frame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
	arcZ80Frame(&board.sound, arcClockFrame(&board.soundClock, TICKS_FRAME));
	int64_t const steps = arcClockFrame(&board.stepClock, TICKS_FRAME);
	for (unsigned i = 0; i < PSGS; i++) {
		psgFrame(&board.psg[i], steps);
	}
}

static void mode(void) {
}

const struct ArcBoard suprridrBoard = { "Venture Line's board of 1983", load, unload, power, frame, mode };
