/* Copyright (c) Ernesto Corvi
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's misc/timelimt.cpp (BSD-3-Clause). */

// Chuo's board of 1983: a Z80, a map that scrolls and one of characters in front, 64 objects, and a second Z80 with two PSGs

#include "timelimt.h"
#include "../psg.h"
#include "../tiles.h"

#include <stdio.h>
#include <string.h>

enum {                                                  // ticks: cycles of the first Z80
	FRAMES = 60, CPU_HERTZ = 3072000, SOUND_HERTZ = 2500000, TICKS_FRAME = CPU_HERTZ / FRAMES, TICKS_STEP = 16, STEPS_SAMPLE = 4, SAMPLES = 800,
	WIDTH = 256, HEIGHT = 224, TOP = 16, RAM = 0x800, TEXT = 0x400, MAP = 0x800, OBJECTS = 0x100, SOUND_RAM = 0x400, COLORS = 0x60, CHIPS = 2,
};
enum Port { INPUTS, SYSTEM, DSW, PORTS };

static struct {
	struct ArcZ80 cpu, sound;
	struct ArcClock soundClock;
	struct Psg psg[CHIPS];
	uint8_t ram[RAM], text[TEXT], map[MAP], objects[OBJECTS], soundRam[SOUND_RAM];
	uint8_t scroll[3];                             // across, its ninth bit, down
	uint8_t command;
	uint8_t asks;                                  // the blank's interrupt is wanted
	uint8_t odd, late;                             // it comes in every other frame
	uint8_t spare[1];
} board;
static struct {
	const uint32_t* port[PORTS];
	struct ArcTiles text, tiles, objects;
	uint32_t colors[COLORS];
} hw;
static struct ArcZ80Bus bus, soundBus;
static struct ArcStream notes[CHIPS];

// --- The sound ---

static uint8_t commandRead(unsigned port) {
	return port ? 0xFF : board.command;
}

static struct PsgWiring const wiring[CHIPS] = { { .steps = STEPS_SAMPLE }, { .steps = STEPS_SAMPLE, .in = commandRead } };

static void notesTo(unsigned n, uint64_t ticks) {
	psgTo(&board.psg[n], &wiring[n], (int64_t) (ticks / TICKS_STEP), &notes[n]);
}

static void soundTo(uint64_t ticks) {
	arcZ80Run(&board.sound, &soundBus, arcCycles(&board.soundClock, ticks));
}

static uint8_t nowhereRead(uint16_t at) {
	(void) at;
	return 0;
}

static void nowhere(uint16_t at, uint8_t data) {
	(void) at, (void) data;
}

static uint8_t soundIn(uint16_t port) {
	port &= 0xFF;
	return port >= 0x8C && port < 0x90 ? psgRead(&board.psg[port >> 1 & 1], &wiring[port >> 1 & 1]) : 0;
}

static void soundOut(uint16_t port, uint8_t data) {
	unsigned const n = port >> 1 & 1;
	port &= 0xFF;
	if (!port) {
		board.command = 0;
	} else if (port >= 0x8C && port < 0x90) {
		notesTo(n, arcTicks(&board.soundClock, arcZ80Now()));
		if (port & 1) {
			psgWrite(&board.psg[n], &wiring[n], data);
		} else {
			psgAddress(&board.psg[n], data);
		}
	}
}

static void soundAcknowledge(void) {
	board.sound.irq = 0;
}

// --- The main bus ---

static uint8_t readOther(uint16_t at) {
	switch (at) {
	case 0xA000: return (uint8_t) *hw.port[INPUTS];
	case 0xA800: return (uint8_t) *hw.port[SYSTEM];
	case 0xB000: return (uint8_t) *hw.port[DSW];
	default: return 0;
	}
}

static void writeOther(uint16_t at, uint8_t data) {
	if (at == 0xB000) {
		board.asks = data & 1;
	} else if (at == 0xB002) {
		arcCoinLocks(1, !(data & 1));
	} else if (at == 0xB800) {
		soundTo((uint64_t) arcZ80Now());
		board.command = data;
	} else if (at >= 0xC800 && at < 0xC803) {
		board.scroll[at - 0xC800] = data;
	}
}

// --- The picture ---

static struct ArcCell textCell(unsigned column, unsigned row) {
	static uint16_t pens[16];
	for (unsigned i = 0; i < 16; i++) {
		pens[i] = i ? (uint16_t) (32 + i) : ARC_CLEAR;
	}
	return (struct ArcCell) { board.text[row * 32 + column], pens, false, false };
}

static struct ArcCell mapCell(unsigned column, unsigned row) {
	static uint16_t const pens[16] = { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15 };
	return (struct ArcCell) { board.map[row * 64 + column], pens, false, false };
}

static void show(void) {
	static uint16_t dots[WIDTH * HEIGHT];
	struct ArcCanvas canvas = { .dots = dots, .width = WIDTH, .height = HEIGHT };
	arcCanvasStart(&canvas, 0);
	arcMap(&canvas, &hw.tiles, 64, 32, board.scroll[0] | (board.scroll[1] & 1u) << 8, board.scroll[2] + (unsigned) TOP, false, false, mapCell);
	for (unsigned i = OBJECTS; i; i -= 4) {
		const uint8_t* const o = board.objects + i - 4;
		uint16_t pens[8] = { ARC_CLEAR };
		for (unsigned n = 1; n < 8; n++) {
			pens[n] = (uint16_t) (64 + (o[2] & 3) * 8 + n);
		}
		arcDraw(&canvas, &hw.objects, (o[1] & 0x3Fu) | (o[2] & 0x80u) >> 1 | (o[2] & 0x40u) << 1, pens, o[1] & 0x40, o[1] & 0x80, o[3], 240 - o[0] - TOP);
	}
	arcMap(&canvas, &hw.text, 32, 32, 0, TOP, false, false, textCell);
	arcCanvasShow(&canvas, 0, 0, hw.colors);
}

// --- Loading ---

static void stateLoaded(void) {
	uint64_t const rest = board.soundClock.rest;
	arcZ80Loaded(&board.cpu);
	arcZ80Loaded(&board.sound);
	arcClockSet(&board.soundClock, SOUND_HERTZ, CPU_HERTZ);
	board.soundClock.rest = rest % CPU_HERTZ;
	for (unsigned n = 0; n < CHIPS; n++) {
		psgLoaded(&board.psg[n]);
		arcStreamLoaded(&notes[n]);
	}
	board.asks &= 1, board.odd &= 1, board.late &= 1;
}

static void unload(void) {
	arcTilesFree(&hw.text);
	arcTilesFree(&hw.tiles);
	arcTilesFree(&hw.objects);
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "INPUTS", "SYSTEM", "DSW" };
	static struct ArcLayout const small = { 8, 8, 4, 0x100, 128, { 0, 4, 0x8000, 0x8004 }, { 0, 1, 2, 3, 8, 9, 10, 11 }, { 0, 16, 32, 48, 64, 80, 96, 112 } };
	struct ArcLayout large = { 16, 16, 3, 0x100, 256, { 0, 0x10000, 0x20000 }, { 0 }, { 0 } };
	const struct ArcMemory *const program = arcMemory("maincpu"), *const sound = arcMemory("audiocpu"), *const proms = arcMemory("proms");
	const struct ArcMemory *const text = arcMemory("tiles_1"), *const tiles = arcMemory("tiles_2"), *const objects = arcMemory("sprites");
	memset(&hw, 0, sizeof(hw));
	for (unsigned i = 0; i < 16; i++) {
		large.x[i] = (i & 8) * 8 + (i & 7), large.y[i] = (i & 8) * 16 + (i & 7) * 8;
	}
	if (!program || program->size < 0x8000 || !sound || sound->size < 0x2000 || !proms || proms->size < COLORS || !text || text->size < 0x2000 || !tiles
			|| tiles->size < 0x2000 || !objects || objects->size < 0x6000 || !arcTilesLoad(&hw.text, text, &small) || !arcTilesLoad(&hw.tiles, tiles, &small)
			|| !arcTilesLoad(&hw.objects, objects, &large)) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	static struct ArcWire const wires[3] = { { 3, { 1000, 470, 220 }, 0, 0 }, { 3, { 1000, 470, 220 }, 0, 0 }, { 2, { 470, 220 }, 0, 0 } };
	uint8_t levels[3][256];
	arcWires(wires, 3, levels);
	for (unsigned i = 0; i < COLORS; i++) {
		unsigned const bits = proms->data[i];
		hw.colors[i] = (uint32_t) levels[0][bits & 7] << 16 | (uint32_t) levels[1][bits >> 3 & 7] << 8 | levels[2][bits >> 6];
	}

	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.in = nowhereRead, bus.out = nowhere;
	arcZ80Map(&bus, 0x0000, 0x7FFF, program->data, NULL);
	arcZ80Map(&bus, 0x8000, 0x87FF, board.ram, board.ram);
	arcZ80Map(&bus, 0x8800, 0x8BFF, board.text, board.text);
	arcZ80Map(&bus, 0x9000, 0x97FF, board.map, board.map);
	arcZ80Map(&bus, 0x9800, 0x98FF, board.objects, board.objects);
	memset(&soundBus, 0, sizeof(soundBus));
	soundBus.readOther = nowhereRead, soundBus.writeOther = nowhere, soundBus.in = soundIn, soundBus.out = soundOut, soundBus.acknowledge = soundAcknowledge;
	arcZ80Map(&soundBus, 0x0000, 0x1FFF, sound->data, NULL);
	arcZ80Map(&soundBus, 0x3800, 0x3BFF, board.soundRam, board.soundRam);

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = FRAMES;
	arcOutput.soundRate = SAMPLES * FRAMES;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { board.ram, RAM, 0x8000 };
	arcWatched[1] = (struct ArcWork) { board.text, TEXT, 0x8800 };
	arcWatched[2] = (struct ArcWork) { board.map, MAP, 0x9000 };
	arcWatched[3] = (struct ArcWork) { board.objects, OBJECTS, 0x9800 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&notes[0]);
	arcStreamPart(&notes[1]);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	arcZ80Power(&board.cpu);
	arcZ80Power(&board.sound);
	arcClockSet(&board.soundClock, SOUND_HERTZ, CPU_HERTZ);
	for (unsigned n = 0; n < CHIPS; n++) {
		psgPower(&board.psg[n]);
		arcStreamSet(&notes[n], arcOutput.soundRate, arcOutput.soundRate, 0.25 * 0.5);
	}
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

// From one blank's start to the next
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	if (!board.late) {
		board.odd ^= 1;
		board.cpu.nmi |= board.asks & board.odd;
		board.sound.irq = 1;
	}
	board.late = 0;
	arcZ80Run(&board.cpu, &bus, TICKS_FRAME);
	soundTo(TICKS_FRAME);
	show();
	memset(sums, 0, 2 * SAMPLES * sizeof(sums[0]));
	for (unsigned n = 0; n < CHIPS; n++) {
		notesTo(n, TICKS_FRAME);
		arcStreamMix(&notes[n], sums, SAMPLES);
		psgFrame(&board.psg[n], TICKS_FRAME / TICKS_STEP);
	}
	arcSoundFinish(sums, SAMPLES);
	arcZ80Frame(&board.cpu, TICKS_FRAME);
	arcZ80Frame(&board.sound, arcClockFrame(&board.soundClock, TICKS_FRAME));
}

static void mode(void) {
}

const struct ArcBoard timelimtBoard = { "Chuo's board of 1983", load, unload, power, frame, mode };
