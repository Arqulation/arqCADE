/* Copyright (c) David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's misc/stuntair.cpp (BSD-3-Clause). */

// Nuova Videotron's board of 1983: two Z80s, a map that scrolls, words over it, 64 objects and two AY-3-8910s

#include "stuntair.h"
#include "../psg.h"
#include "../tiles.h"

#include <stdio.h>
#include <string.h>

enum {
	FRAMES = 60, TICKS_CYCLE = 7, TICKS_FRAME = 51200 * TICKS_CYCLE, BASE_HERTZ = TICKS_FRAME * FRAMES,
	ASKS = 7, ASK_EVERY = TICKS_FRAME / ASKS,      // the sound's interrupts, 420 a second
	STEP = 16, STEPS_SAMPLE = 4, CHIPS = 2, WATCH = 180,
	WIDTH = 256, HEIGHT = 224, TOP = 16, RAM = 0x800, MAP = 0x400, OBJECTS = 0x800, SOUND_RAM = 0x400, COLORS = 258, BACK = 0xE0, FRONT = 0x100,
};
enum Port { DSWA, DSWB, IN2, IN3, PORTS };

static struct {
	struct ArcZ80 cpu, sound;
	struct ArcClock clock;
	struct Psg psg[CHIPS];
	uint8_t looks[MAP], back[MAP], front[MAP], objects[OBJECTS], soundRam[SOUND_RAM];
	uint8_t scroll, latch[8];
	uint8_t told;                                  // the blank's NMI has come, and wasn't switched off since
	uint8_t command, watch;                        // blanks until the watchdog starts it anew, or 0 for one that sleeps
	uint8_t late;
	uint8_t spare[3];
} board;
static uint8_t kept[RAM];
static struct {
	const uint32_t* port[PORTS];
	struct ArcTiles words, tiles, objects;
	uint32_t colors[COLORS];
} hw;
enum Latch { BLANKS = 1, OBJECTS_HIGH = 3, OBJECTS_HIGHER = 5 };
static struct ArcZ80Bus bus, soundBus;
static struct ArcStream notes[CHIPS];

// --- The sound ---

static uint8_t commandRead(unsigned port) {
	return port ? 0xFF : board.command;
}

static struct PsgWiring const wiring[CHIPS] = { { .steps = STEPS_SAMPLE, .in = commandRead }, { .steps = STEPS_SAMPLE } };

static void notesTo(unsigned n, int64_t cycle) {
	psgTo(&board.psg[n], &wiring[n], cycle / STEP, &notes[n]);
}

static void soundTo(int64_t cycle) {
	arcZ80Run(&board.sound, &soundBus, cycle);
}

static uint8_t soundIn(uint16_t port) {
	return (port & 0xFE) == 0x0C ? psgRead(&board.psg[0], &wiring[0]) : 0;
}

static void soundOut(uint16_t port, uint8_t data) {
	switch (port & 0xFF) {
	case 0x03:
		psgAddress(&board.psg[1], data);
		break;
	case 0x07:
		notesTo(1, arcZ80Now());
		psgWrite(&board.psg[1], &wiring[1], data);
		break;
	case 0x0C:
		psgAddress(&board.psg[0], data);
		break;
	case 0x0D:
		notesTo(0, arcZ80Now());
		psgWrite(&board.psg[0], &wiring[0], data);
		break;
	default:
		break;
	}
}

static void soundTaken(void) {
	board.sound.irq = 0;
}

// --- The main Z80's bus ---

static uint8_t readOther(uint16_t at) {
	switch (at) {
	case 0xE000: return (uint8_t) *hw.port[DSWB];
	case 0xE800: return (uint8_t) *hw.port[DSWA];
	case 0xF000: return (uint8_t) *hw.port[IN2];
	case 0xF002: return (uint8_t) *hw.port[IN3];
	case 0xF003:
		board.watch = WATCH;
		return 0;
	default: return 0;
	}
}

static void writeOther(uint16_t at, uint8_t data) {
	if (at == 0xE800) {                            // (E000: the coins' counters)
		board.scroll = data;
	} else if ((at & 0xFFF8) == 0xF000) {
		board.latch[at & 7] = data & 1;
		board.told &= board.latch[BLANKS];
	} else if (at == 0xFC03) {                     // each byte comes with bit 7 set, clear and set again
		soundTo(arcZ80Now());
		board.sound.nmi |= board.command >> 7 && !(data >> 7);
		board.command = data;
	}
}

static uint8_t nothing(uint16_t at) {
	(void) at;
	return 0;
}

static void nowhere(uint16_t at, uint8_t data) {
	(void) at, (void) data;
}

// --- The picture ---

static struct ArcCell backCell(unsigned column, unsigned row) {
	static uint16_t pens[4];
	unsigned const at = row * 32 + column, look = board.looks[at];
	for (unsigned i = 0; i < 4; i++) {
		pens[i] = (uint16_t) (BACK + (look & 7) * 4 + i);
	}
	return (struct ArcCell) { board.back[at] | (look & 8) << 5, pens, false, false };
}

static struct ArcCell frontCell(unsigned column, unsigned row) {
	static uint16_t const pens[2][2] = { { ARC_CLEAR, FRONT + 1 }, { FRONT, FRONT + 1 } };
	unsigned const tile = board.front[row * 32 + column];
	return (struct ArcCell) { tile & 0x7F, pens[tile >> 7], false, false };
}

static void show(void) {
	static uint16_t dots[WIDTH * HEIGHT];
	struct ArcCanvas canvas = { .dots = dots, .width = WIDTH, .height = HEIGHT };
	unsigned const high = board.latch[OBJECTS_HIGH] << 6 | board.latch[OBJECTS_HIGHER] << 7;
	arcCanvasStart(&canvas, 0);
	arcMap(&canvas, &hw.tiles, 32, 32, board.scroll, TOP, false, false, backCell);
	for (unsigned i = 0; i < 0x400; i += 16) {
		const uint8_t* const o = board.objects + i;
		uint16_t const from = (uint16_t) (BACK + (o[4] & 7) * 4), pens[4] = { ARC_CLEAR, from + 1, from + 2, from + 3 };
		arcDraw(&canvas, &hw.objects, (o[1] & 0x3F) | high, pens, false, o[1] >> 7, o[5], 240 - o[0] - TOP);
	}
	arcMap(&canvas, &hw.words, 32, 32, 0, TOP, false, false, frontCell);
	arcCanvasShow(&canvas, 0, 0, hw.colors);
}

// --- Loading ---

static void stateLoaded(void) {
	uint64_t const rest = board.clock.rest;
	arcClockSet(&board.clock, 1, TICKS_CYCLE);
	board.clock.rest = rest % TICKS_CYCLE;
	arcZ80Loaded(&board.cpu);
	arcZ80Loaded(&board.sound);
	for (unsigned i = 0; i < CHIPS; i++) {
		psgLoaded(&board.psg[i]);
		arcStreamLoaded(&notes[i]);
	}
	for (unsigned i = 0; i < 8; i++) {
		board.latch[i] &= 1;
	}
	board.told &= 1, board.late &= 1, board.watch = board.watch <= WATCH ? board.watch : WATCH;
}

static void unload(void) {
	arcTilesFree(&hw.words);
	arcTilesFree(&hw.tiles);
	arcTilesFree(&hw.objects);
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "DSWA", "DSWB", "IN2", "IN3" };
	static struct ArcLayout const words = { 8, 8, 1, 0, 64, { 0 }, { 0, 1, 2, 3, 4, 5, 6, 7 }, { 0, 8, 16, 24, 32, 40, 48, 56 } };
	const struct ArcMemory *const program = arcMemory("maincpu"), *const sound = arcMemory("audiocpu"), *const prom = arcMemory("proms");
	const struct ArcMemory *const tiles = arcMemory("gfx2"), *const objects = arcMemory("gfx3");
	memset(&hw, 0, sizeof(hw));
	bool good = program && program->size >= 0xA000 && sound && sound->size >= 0x2000 && prom && prom->size >= 0x100 && tiles && tiles->size && objects && objects->size;
	if (good) {
		uint32_t const half = tiles->size * 4, other = objects->size * 4;
		struct ArcLayout small = { 8, 8, 2, half / 64, 64, { 0, half }, { 0, 1, 2, 3, 4, 5, 6, 7 }, { 0, 8, 16, 24, 32, 40, 48, 56 } };
		struct ArcLayout large = { 16, 16, 2, other / 256, 256, { 0, other }, { 0, 1, 2, 3, 4, 5, 6, 7, 64, 65, 66, 67, 68, 69, 70, 71 }, { 0 } };
		for (unsigned i = 0; i < 16; i++) {
			large.y[i] = i % 8 * 8 + i / 8 * 128;
		}
		good = arcTilesLoad(&hw.words, arcMemory("gfx1"), &words) && arcTilesLoad(&hw.tiles, tiles, &small) && arcTilesLoad(&hw.objects, objects, &large);
	}
	if (!good) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	for (unsigned i = 0; i < 0x100; i++) {
		unsigned const data = prom->data[i], r = data & 7, g = data >> 3 & 7, b = data >> 6;
		hw.colors[i] = (r << 5 | r << 2 | r >> 1) << 16 | (g << 5 | g << 2 | g >> 1) << 8 | b * 0x55;
	}
	hw.colors[FRONT + 1] = 0xFFFFFF;
	memset(kept, 0, sizeof(kept));
	arcKept = (struct ArcKept) { kept, sizeof(kept) };

	memset(&bus, 0, sizeof(bus));
	memset(&soundBus, 0, sizeof(soundBus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.in = nothing, bus.out = nowhere;
	arcZ80Map(&bus, 0x0000, 0x9FFF, program->data, NULL);
	arcZ80Map(&bus, 0xC000, 0xC7FF, kept, kept);
	arcZ80Map(&bus, 0xC800, 0xCBFF, board.looks, board.looks);
	arcZ80Map(&bus, 0xD000, 0xD3FF, board.back, board.back);
	arcZ80Map(&bus, 0xD800, 0xDFFF, board.objects, board.objects);
	arcZ80Map(&bus, 0xF800, 0xFBFF, board.front, board.front);
	soundBus.readOther = nothing, soundBus.writeOther = nowhere, soundBus.in = soundIn, soundBus.out = soundOut, soundBus.acknowledge = soundTaken;
	arcZ80Map(&soundBus, 0x0000, 0x1FFF, sound->data, NULL);
	arcZ80Map(&soundBus, 0x4000, 0x43FF, board.soundRam, board.soundRam);

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = FRAMES;
	arcOutput.soundRate = 48000;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { kept, RAM, 0xC000 };
	arcWatched[1] = (struct ArcWork) { board.looks, MAP, 0xC800 };
	arcWatched[2] = (struct ArcWork) { board.back, MAP, 0xD000 };
	arcWatched[3] = (struct ArcWork) { board.objects, OBJECTS, 0xD800 };
	arcWatched[4] = (struct ArcWork) { board.front, MAP, 0xF800 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&notes[0]);
	arcStreamPart(&notes[1]);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	arcClockSet(&board.clock, 1, TICKS_CYCLE);
	arcZ80Power(&board.cpu);
	arcZ80Power(&board.sound);
	for (unsigned i = 0; i < CHIPS; i++) {
		psgPower(&board.psg[i]);
		arcStreamSet(&notes[i], arcOutput.soundRate, arcOutput.soundRate, 0.50 * 0.5);
	}
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

static void restart(void) {                        // by the watchdog
	arcZ80Reset(&board.cpu);
	arcZ80Reset(&board.sound);
	memset(board.latch, 0, sizeof(board.latch));
	board.told = 0, board.command = 0, board.sound.irq = 0;
	psgPower(&board.psg[0]);
	psgPower(&board.psg[1]);
}

// From one blank's start to the next
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	int64_t const cycles = TICKS_FRAME / TICKS_CYCLE;
	if (board.watch && !--board.watch) {
		restart();
	}
	if (!board.late && board.latch[BLANKS] && !board.told) {
		board.told = 1, board.cpu.nmi = 1;
	}
	for (unsigned i = 0; i < ASKS; i++) {
		int64_t const at = arcCycleFrom(&board.clock, (uint64_t) i * ASK_EVERY);
		arcZ80Run(&board.cpu, &bus, at);
		soundTo(at);
		board.sound.irq |= i || !board.late;       // (the first comes a while after the start)
	}
	board.late = 0;
	arcZ80Run(&board.cpu, &bus, cycles);
	soundTo(cycles);
	show();
	notesTo(0, cycles);
	notesTo(1, cycles);
	unsigned const n = notes[0].count - 1;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&notes[0], sums, n);
	arcStreamMix(&notes[1], sums, n);
	arcSoundFinish(sums, n);
	arcZ80Frame(&board.cpu, cycles);
	arcZ80Frame(&board.sound, cycles);
	psgFrame(&board.psg[0], cycles / STEP);
	psgFrame(&board.psg[1], cycles / STEP);
}

static void mode(void) {
}

const struct ArcBoard stuntairBoard = { "Nuova Videotron's board of 1983", load, unload, power, frame, mode };
