/* Copyright (c) Angelo Salese, Tomasz Slanina, Olivier Galibert
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's misc/mirax.cpp (BSD-3-Clause). */

// Current Technology's board of 1985: a Z80 with a scrambled program, a map whose columns scroll each by itself, 128 objects between that map's middle
// and its sides, and a second Z80 with two PSGs

#include "mirax.h"
#include "../psg.h"
#include "../tiles.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
	FRAMES = 60, CPU_HERTZ = 3000000, CYCLES_FRAME = CPU_HERTZ / FRAMES, CALLS = 4,  // of the second Z80, in a frame
	STEPS_SAMPLE = 8,
	WIDTH = 256, HEIGHT = 240, TOP = 8, RAM = 0x1000, MAP = 0x400, OBJECTS = 0x200, COLUMNS = 0x100, COLORS = 0x40, PROGRAM = 0xC000, CHIPS = 2,
};
enum Port { P1, P2, DSW1, DSW2, PORTS };
enum Latch { NMIS = 2, TURN_X = 0x40, TURN_Y = 0x80 };

static struct {
	struct ArcZ80 cpu, sound;
	struct ArcClock stepClock;
	struct Psg psg[CHIPS];
	uint8_t ram[RAM], map[MAP], objects[OBJECTS], columns[COLUMNS], soundRam[RAM];
	uint8_t latch, nmi;                            // nmi: its line, which stays on until the latch takes it off
	uint8_t command, chosen, late;                 // chosen: which of the PSGs' registers comes next
	uint8_t spare[3];
} board;
static struct {
	const uint32_t* port[PORTS];
	uint8_t* program;
	struct ArcTiles tiles, objects;
	uint32_t colors[COLORS];
} hw;
static struct PsgWiring const wiring = { .steps = STEPS_SAMPLE };
static struct ArcZ80Bus bus, soundBus;
static struct ArcStream notes[CHIPS];

// --- The sound ---

static void soundTo(int64_t until) {
	arcZ80Run(&board.sound, &soundBus, until);
}

static uint8_t soundRead(uint16_t at) {
	return at == 0xA000 ? board.command : 0;
}

static void soundWrite(uint16_t at, uint8_t data) {
	if (at == 0xE003 || at == 0xE403) {
		unsigned const n = at >> 10 & 1;
		psgTo(&board.psg[n], &wiring, arcCycles(&board.stepClock, (uint64_t) arcZ80Now()), &notes[n]);
		psgAddress(&board.psg[n], board.chosen);
		psgWrite(&board.psg[n], &wiring, data);
	} else if (at >= 0xF900 && at < 0xFA00) {
		board.chosen = (uint8_t) at;
	}
}

static void soundAcknowledge(void) {
	board.sound.irq = 0;
}

static uint8_t nothing(uint16_t port) {
	(void) port;
	return 0;
}

static void nowhere(uint16_t port, uint8_t data) {
	(void) port, (void) data;
}

// --- The main bus ---

static uint8_t readOther(uint16_t at) {
	switch (at) {
	case 0xF000: return (uint8_t) *hw.port[P1];
	case 0xF100: return (uint8_t) *hw.port[P2];
	case 0xF200: return (uint8_t) *hw.port[DSW1];
	case 0xF400: return (uint8_t) *hw.port[DSW2];
	default: return at >= 0xEA00 && at < 0xEA40 ? board.columns[at & 0xFF] : 0;
	}
}

static void writeOther(uint16_t at, uint8_t data) {
	if (at >= 0xEA00 && at < 0xEA40) {
		board.columns[at & 0xFF] = data;
	} else if (at >= 0xF500 && at < 0xF508) {
		unsigned const bit = 1u << (at & 7);
		board.latch = (uint8_t) ((board.latch & ~bit) | (data & 1 ? bit : 0));
		board.nmi &= board.latch / NMIS & 1;
	} else if (at == 0xF800) {
		soundTo(arcZ80Now());
		board.command = data;
		board.sound.nmi = 1;
	}
}

// --- The picture ---

static void map(struct ArcCanvas* c, bool sides) {
	bool const turnX = board.latch & TURN_X, turnY = board.latch & TURN_Y;
	for (unsigned column = 0; column < 32; column++) {
		if ((column < 2 || column >= 30) != sides) {
			continue;
		}
		unsigned const scroll = board.columns[column * 2], more = board.columns[column * 2 + 1];
		uint16_t pens[8];
		for (unsigned i = 0; i < 8; i++) {
			pens[i] = (uint16_t) ((more & 7) * 8 + i);
		}
		for (unsigned row = 0; row < 32; row++) {
			int const y = (turnY ? 248 - (int) (row * 8) + (int) scroll : (int) (row * 8) - (int) scroll) - TOP, x = (int) (turnX ? 31 - column : column) * 8;
			unsigned const tile = (board.map[row * 32 + column] | (more & 0xE0) << 3) % hw.tiles.count;
			arcDraw(c, &hw.tiles, tile, pens, turnX, turnY, x, y);
			arcDraw(c, &hw.tiles, tile, pens, turnX, turnY, x, y + (turnY ? -256 : 256));
		}
	}
}

static void show(void) {
	static uint16_t dots[WIDTH * HEIGHT];
	struct ArcCanvas canvas = { .dots = dots, .width = WIDTH, .height = HEIGHT };
	bool const turnX = board.latch & TURN_X, turnY = board.latch & TURN_Y;
	arcCanvasStart(&canvas, 0);
	map(&canvas, false);
	for (unsigned i = 0; i < OBJECTS; i += 4) {
		const uint8_t* const o = board.objects + i;
		uint16_t pens[8] = { ARC_CLEAR };
		for (unsigned n = 1; n < 8; n++) {
			pens[n] = (uint16_t) ((o[2] & 7) * 8 + n);
		}
		if (o[0] && o[3]) {
			unsigned const tile = (o[1] & 0x3Fu) + ((o[2] & 0xE0u) << 1) + ((o[2] & 0x10u) << 5);
			arcDraw(&canvas, &hw.objects, tile % hw.objects.count, pens, !(o[1] & 0x40) == turnX, !(o[1] & 0x80) == turnY, turnX ? 240 - o[3] : o[3],
				(turnY ? o[0] : 240 - o[0]) - TOP);
		}
	}
	map(&canvas, true);
	arcCanvasShow(&canvas, 0, 0, hw.colors);
}

// --- Loading ---

static void stateLoaded(void) {
	arcZ80Loaded(&board.cpu);
	arcZ80Loaded(&board.sound);
	uint64_t const rest = board.stepClock.rest;
	arcClockSet(&board.stepClock, 1, PSG_CLOCKS);
	board.stepClock.rest = rest % PSG_CLOCKS;
	for (unsigned n = 0; n < CHIPS; n++) {
		psgLoaded(&board.psg[n]);
		arcStreamLoaded(&notes[n]);
	}
	board.nmi &= 1, board.late &= 1;
}

static void unload(void) {
	arcTilesFree(&hw.tiles);
	arcTilesFree(&hw.objects);
	free(hw.program);
	memset(&hw, 0, sizeof(hw));
}

// Four of the address lines and all of the data's are mixed up, the latter in two ways.
static bool programLoad(const struct ArcMemory* from) {
	static uint8_t const lines[2][8] = { { 2, 4, 6, 5, 0, 7, 3, 1 }, { 4, 3, 5, 7, 6, 0, 1, 2 } };  // which bit each one is, from the lowest on
	hw.program = malloc(PROGRAM);
	for (unsigned i = 0; hw.program && i < PROGRAM; i++) {
		unsigned const at = (i & 0xFE1F) | (i >> 8 & 1) << 5 | (i >> 6 & 1) << 6 | (i >> 7 & 1) << 7 | (i >> 5 & 1) << 8;
		unsigned data = 0;
		for (unsigned bit = 0; bit < 8; bit++) {
			data |= (from->data[i] >> lines[i >> 14 == 1][bit] & 1u) << bit;
		}
		hw.program[at] = (uint8_t) ~data;
	}
	return hw.program;
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "P1", "P2", "DSW1", "DSW2" };
	static uint32_t const adds[8] = { 0x210000, 0x470000, 0x970000, 0x2100, 0x4700, 0x9700, 0x52, 0xAD };  // what each bit of a color does
	const struct ArcMemory *const program = arcMemory("data_code"), *const sound = arcMemory("audiocpu"), *const proms = arcMemory("proms");
	const struct ArcMemory *const tiles = arcMemory("tiles"), *const objects = arcMemory("sprites");
	memset(&hw, 0, sizeof(hw));
	bool good = program && program->size >= PROGRAM && sound && sound->size >= 0x2000 && proms && proms->size >= COLORS && tiles && objects;
	if (good) {
		uint32_t const third = tiles->size / 3 * 8, part = objects->size / 3 * 8;
		struct ArcLayout const small = { 8, 8, 3, third / 64, 64, { 2 * third, third, 0 }, { 0, 1, 2, 3, 4, 5, 6, 7 }, { 0, 8, 16, 24, 32, 40, 48, 56 } };
		struct ArcLayout large = { 16, 16, 3, part / 256, 256, { 2 * part, part, 0 }, { 0 }, { 0 } };
		for (unsigned i = 0; i < 16; i++) {
			large.x[i] = (i & 8) * 8 + (i & 7), large.y[i] = i * 8;
		}
		for (unsigned i = 8; i < 16; i++) {
			large.y[i] = 128 + (i & 7) * 8;
		}
		good = arcTilesLoad(&hw.tiles, tiles, &small) && arcTilesLoad(&hw.objects, objects, &large) && programLoad(program);
	}
	if (!good) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	for (unsigned i = 0; i < COLORS; i++) {
		for (unsigned bit = 0; bit < 8; bit++) {
			hw.colors[i] += proms->data[i] >> bit & 1 ? adds[bit] : 0;
		}
	}

	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.in = nothing, bus.out = nowhere;
	arcZ80Map(&bus, 0x0000, 0xBFFF, hw.program, NULL);
	arcZ80Map(&bus, 0xC800, 0xD7FF, board.ram, board.ram);
	arcZ80Map(&bus, 0xE000, 0xE3FF, board.map, board.map);
	arcZ80Map(&bus, 0xE800, 0xE9FF, board.objects, board.objects);
	memset(&soundBus, 0, sizeof(soundBus));
	soundBus.readOther = soundRead, soundBus.writeOther = soundWrite, soundBus.in = nothing, soundBus.out = nowhere, soundBus.acknowledge = soundAcknowledge;
	arcZ80Map(&soundBus, 0x0000, 0x1FFF, sound->data, NULL);
	arcZ80Map(&soundBus, 0x8000, 0x8FFF, board.soundRam, board.soundRam);

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = FRAMES;
	arcOutput.soundRate = (double) CPU_HERTZ / PSG_CLOCKS / STEPS_SAMPLE;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { board.ram, RAM, 0xC800 };
	arcWatched[1] = (struct ArcWork) { board.map, MAP, 0xE000 };
	arcWatched[2] = (struct ArcWork) { board.objects, OBJECTS, 0xE800 };
	arcWatched[3] = (struct ArcWork) { board.columns, 0x40, 0xEA00 };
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
	arcClockSet(&board.stepClock, 1, PSG_CLOCKS);
	for (unsigned n = 0; n < CHIPS; n++) {
		psgPower(&board.psg[n]);
		arcStreamSet(&notes[n], arcOutput.soundRate, arcOutput.soundRate, 0.80 * 0.5);
	}
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

// From one blank's start to the next
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	if (!board.late && board.latch & NMIS) {
		board.cpu.nmi |= !board.nmi, board.nmi = 1;
	}
	for (unsigned i = 1; i <= CALLS; i++) {
		if (i > 1 || !board.late) {
			board.sound.irq = 1;
		}
		arcZ80Run(&board.cpu, &bus, (int64_t) i * CYCLES_FRAME / CALLS);
		soundTo((int64_t) i * CYCLES_FRAME / CALLS);
	}
	board.late = 0;
	show();
	for (unsigned n = 0; n < CHIPS; n++) {
		psgTo(&board.psg[n], &wiring, arcCycles(&board.stepClock, CYCLES_FRAME), &notes[n]);
	}
	unsigned const n = notes[0].count ? notes[0].count - 1 : 0;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	int64_t const steps = arcClockFrame(&board.stepClock, CYCLES_FRAME);
	for (unsigned i = 0; i < CHIPS; i++) {
		arcStreamMix(&notes[i], sums, n);
		psgFrame(&board.psg[i], steps);
	}
	arcSoundFinish(sums, n);
	arcZ80Frame(&board.cpu, CYCLES_FRAME);
	arcZ80Frame(&board.sound, CYCLES_FRAME);
}

static void mode(void) {
}

const struct ArcBoard miraxBoard = { "Current Technology's board of 1985", load, unload, power, frame, mode };
