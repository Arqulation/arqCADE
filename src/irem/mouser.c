/* Copyright (c) Frank Palazzolo
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's upl/mouser.cpp (BSD-3-Clause). */

// UPL's board of 1983 before the ones of nova2001.c: a Z80 whose opcodes go through a table in two PROMs, a map whose columns scroll by themselves, 15
// sprites, and a second Z80 with two AY-3-8910s.

#include "mouser.h"
#include "../psg.h"
#include "../tiles.h"

#include <stdio.h>
#include <string.h>

enum {
	HERTZ = 12000000, CPU_HERTZ = 4000000,  // the board's ticks (a crystal of 4 MHz has no whole number of them in a frame); both Z80s
	TICKS_FRAME = HERTZ / 60, TICKS_NMI = HERTZ / 240,  // (60 Hz, and the sound's 240, are guesses of MAME's)
	STEP_TICKS = HERTZ / 2000000 * PSG_CLOCKS, STEPS = 4,
	WIDTH = 256, HEIGHT = 224, TOP = 16,
	WORK = 0xC00, MAP = 0x400, SOUND_RAM = 0x400, CODE = 0x6000, SOUND_CODE = 0x1000, TILES = 0x4000,
	PENS = 64,
};
enum { LATCH_NMI = 1, LATCH_X = 2, LATCH_Y = 4 };  // (the flips are on while these are 0)
enum Port { PLAYER1, PLAYER2, SYSTEM, SWITCHES, PORTS };

static struct {
	struct ArcZ80 cpu, sound;
	struct ArcClock clock, soundClock, psgClock;
	struct Psg psg[2];
	uint32_t nmi;                    // when the sound's next NMI is due
	uint8_t work[WORK], map[MAP], sprites[MAP], colors[MAP], soundRam[SOUND_RAM];
	uint8_t latch, sent;
	uint8_t asked, soundAsked;       // the two NMI lines, which stay until the program lets go of them
	uint8_t late;
	uint8_t spare[3];
} board;
static struct {
	const uint32_t* port[PORTS];
	uint8_t opcodes[CODE];
	struct ArcTiles tiles, bodies;
	uint32_t colors[PENS];
	uint16_t pens[PENS / 4][4], clear[PENS / 4][4];
} hw;
static struct ArcZ80Bus bus, soundBus;
static uint16_t dots[HEIGHT * WIDTH];
static struct ArcStream tones[2];

// --- Drawing ---

static void drawBodies(struct ArcCanvas* c, unsigned from, unsigned to, bool turnX, bool turnY) {
	for (unsigned at = from; at < to; at += 4) {
		const uint8_t* const s = board.sprites + at;
		if (!(s[1] & 0x10)) {
			continue;
		}
		int const x = turnX ? 240 - s[3] : s[3], y = turnY ? s[2] - 1 : 239 - s[2];
		arcDraw(c, &hw.bodies, (s[0] & 63u) | (s[1] & 0x20u) << 1, hw.clear[s[1] & 15], !(s[0] & 0x40) == turnX, !(s[0] & 0x80) == turnY, x, y - TOP);
	}
}

static void draw(void) {
	bool const turnX = !(board.latch & LATCH_X), turnY = !(board.latch & LATCH_Y);
	struct ArcCanvas c = { .dots = dots, .width = WIDTH, .height = HEIGHT };
	arcCanvasStart(&c, 0);
	for (unsigned at = 0; at < MAP; at++) {
		unsigned const column = at & 31, row = at >> 5, scroll = board.sprites[column];
		// A column's codes scroll. The colors stay where they are, by whole tiles at least.
		unsigned const color = board.colors[column + (((row * 8 - scroll) & 255) >> 3 << 5)];
		unsigned const code = board.map[at] | ((color >> 5 << 8) & 0x300) | (color & 0x10) << 5;
		arcDraw(&c, &hw.tiles, code, hw.pens[color & 15], turnX, turnY, (int) (turnX ? 31 - column : column) * 8,
			(int) (((turnY ? 31 - row : row) * 8 - scroll) & 255) - TOP);
	}
	drawBodies(&c, 0x84, 0xA0, turnX, turnY), drawBodies(&c, 0xC4, 0xE4, turnX, turnY);
	arcCanvasShow(&c, 0, 0, hw.colors);
}

// --- Sound ---

static const struct PsgWiring wiring = { .steps = STEPS };

static void tonesTo(uint64_t ticks) {
	for (unsigned i = 0; i < 2; i++) {
		psgTo(&board.psg[i], &wiring, arcCycles(&board.psgClock, ticks), &tones[i]);
	}
}

static uint8_t soundRead(uint16_t address) {
	if (address != 0x3000) {
		return 0;
	}
	board.sound.irq = 0;
	return board.sent;
}

static void soundWrite(uint16_t address, uint8_t data) {
	(void) data;
	board.soundAsked = address == 0x4000 ? 0 : board.soundAsked;
}

static uint8_t soundIn(uint16_t port) {
	(void) port;
	return 0;
}

static void soundOut(uint16_t port, uint8_t data) {
	struct Psg* const p = &board.psg[port >> 7 & 1];
	if (port & 0x7E) {
		return;
	}
	if (port & 1) {
		psgAddress(p, data);
	} else {
		tonesTo(arcTicks(&board.soundClock, arcZ80Now()));
		psgWrite(p, &wiring, data);
	}
}

static void soundTo(uint64_t ticks) {
	for (;;) {
		uint64_t const until = board.nmi < ticks ? board.nmi : ticks;
		arcZ80Run(&board.sound, &soundBus, arcCycles(&board.soundClock, until));
		if (board.nmi > ticks) {
			break;
		}
		if ((board.latch & LATCH_NMI) && !board.soundAsked) {
			board.sound.nmi = board.soundAsked = 1;
		}
		board.nmi += TICKS_NMI;
	}
}

// --- The first Z80's bus ---

static uint8_t readOther(uint16_t address) {
	switch (address) {
	case 0xA000: return (uint8_t) *hw.port[PLAYER1];
	case 0xA800: return (uint8_t) *hw.port[SYSTEM];
	case 0xB000: return (uint8_t) *hw.port[SWITCHES];
	case 0xB800: return (uint8_t) *hw.port[PLAYER2];
	default: return 0;
	}
}

static void writeOther(uint16_t address, uint8_t data) {
	if (address >= 0xA000 && address < 0xA008) {
		unsigned const bit = 1u << (address & 7);
		soundTo(arcTicks(&board.clock, arcZ80Now()));
		board.latch = (uint8_t) (data & 1 ? board.latch | bit : board.latch & ~bit);
		board.asked &= board.latch & LATCH_NMI;
	} else if (address == 0xB800) {
		soundTo(arcTicks(&board.clock, arcZ80Now()));
		board.sent = data, board.sound.irq = 1;
	}
}

static void nowhere(uint16_t port, uint8_t data) {
	(void) port, (void) data;
}

// --- Loading ---

static bool tilesLoad(const struct ArcMemory* all) {
	if (!all || all->size < TILES) {
		return false;
	}
	struct ArcLayout tile = { .width = 8, .height = 8, .planes = 2, .count = 1024, .step = 64, .plane = { TILES / 2 * 8, 0 } };
	struct ArcLayout body = { .width = 16, .height = 16, .planes = 2, .count = 128, .step = 256, .plane = { TILES / 2 * 8, 0 } };
	for (unsigned i = 0; i < 16; i++) {
		tile.x[i] = i & 7, tile.y[i] = (i & 7) * 8;
		body.x[i] = 0x1000 * 8 + i / 8 * 64 + i % 8, body.y[i] = i / 8 * 128 + i % 8 * 8;
	}
	return arcTilesLoad(&hw.tiles, all, &tile) && arcTilesLoad(&hw.bodies, all, &body);
}

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) CPU_HERTZ * arcCpuPercent / 100, board.soundClock.hertz = CPU_HERTZ;
	board.clock.base = board.soundClock.base = HERTZ;
	board.psgClock.hertz = 1, board.psgClock.base = STEP_TICKS;
}

static void stateLoaded(void) {
	clocksSet();
	board.clock.rest %= HERTZ, board.soundClock.rest %= HERTZ, board.psgClock.rest %= STEP_TICKS;
	arcZ80Loaded(&board.cpu), arcZ80Loaded(&board.sound);
	for (unsigned i = 0; i < 2; i++) {
		psgLoaded(&board.psg[i]);
		arcStreamLoaded(&tones[i]);
	}
	board.nmi = board.nmi && board.nmi <= TICKS_NMI ? board.nmi : TICKS_NMI;
	board.asked &= 1, board.soundAsked &= 1, board.late &= 1;
}

static void unload(void) {
	arcTilesFree(&hw.tiles), arcTilesFree(&hw.bodies);
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "P1", "P2", "SYSTEM", "DSW" };
	const struct ArcMemory *const program = arcMemory("maincpu"), *const sound = arcMemory("audiocpu"), *const table = arcMemory("user1"), *const proms = arcMemory("proms");
	memset(&hw, 0, sizeof(hw));
	if (strcmp(arcGame.set->machine, "mouser") || !program || program->size < CODE || !sound || sound->size < SOUND_CODE || !table || table->size < 256
			|| !proms || proms->size < PENS || !tilesLoad(arcMemory("gfx"))) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	for (unsigned i = 0; i < CODE; i++) {
		hw.opcodes[i] = table->data[program->data[i]];
	}
	for (unsigned i = 0; i < PENS; i++) {  // (MAME's round numbers: nobody has read the resistors)
		static const uint8_t three[8] = { 0x00, 0x21, 0x47, 0x68, 0x97, 0xB8, 0xDE, 0xFF }, two[4] = { 0x00, 0x52, 0xAD, 0xFF };
		unsigned const c = proms->data[i];
		hw.colors[i] = (uint32_t) three[c & 7] << 16 | (uint32_t) three[c >> 3 & 7] << 8 | two[c >> 6];
		hw.pens[i / 4][i % 4] = (uint16_t) i, hw.clear[i / 4][i % 4] = i % 4 ? (uint16_t) i : ARC_CLEAR;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}

	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.in = soundIn, bus.out = nowhere;
	arcZ80Map(&bus, 0x0000, CODE - 1, program->data, NULL);
	for (unsigned page = 0; page < CODE >> 8; page++) {
		bus.fetch[page] = hw.opcodes + (page << 8);
	}
	arcZ80Map(&bus, 0x6000, 0x6BFF, board.work, board.work);
	arcZ80Map(&bus, 0x9000, 0x93FF, board.map, board.map);
	arcZ80Map(&bus, 0x9800, 0x9BFF, board.sprites, board.sprites);
	arcZ80Map(&bus, 0x9C00, 0x9FFF, board.colors, board.colors);
	memset(&soundBus, 0, sizeof(soundBus));
	soundBus.readOther = soundRead, soundBus.writeOther = soundWrite, soundBus.in = soundIn, soundBus.out = soundOut;
	arcZ80Map(&soundBus, 0x0000, SOUND_CODE - 1, sound->data, NULL);
	arcZ80Map(&soundBus, 0x2000, 0x23FF, board.soundRam, board.soundRam);

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) HERTZ / TICKS_FRAME, arcOutput.aspect = 4.0 / 3.0, arcOutput.soundRate = (double) HERTZ / STEP_TICKS / STEPS;
	arcWork = arcWatched[0] = (struct ArcWork) { board.work, WORK, 0x6000 };
	arcWatched[1] = (struct ArcWork) { board.map, MAP, 0x9000 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&tones[0]), arcStreamPart(&tones[1]);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	arcZ80Power(&board.cpu), arcZ80Power(&board.sound);
	board.cpu.event = board.sound.event = INT64_MAX, board.sound.vector = 0xFF;
	for (unsigned i = 0; i < 2; i++) {
		psgPower(&board.psg[i]);
		arcStreamSet(&tones[i], arcOutput.soundRate, arcOutput.soundRate, 0.25);
	}
	board.nmi = TICKS_NMI;
	board.late = arcMameLike;        // (MAME's screens start at a blank that nobody is told of)
}

// From one blank's start to the next
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	clocksSet();
	if (!board.late && (board.latch & LATCH_NMI) && !board.asked) {
		board.cpu.nmi = board.asked = 1;
	}
	board.late = 0;
	arcZ80Run(&board.cpu, &bus, arcCycles(&board.clock, TICKS_FRAME));
	draw();
	soundTo(TICKS_FRAME);
	tonesTo(TICKS_FRAME);

	unsigned const n = tones[0].count - 1;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&tones[0], sums, n), arcStreamMix(&tones[1], sums, n);
	arcSoundFinish(sums, n);
	arcZ80Frame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
	arcZ80Frame(&board.sound, arcClockFrame(&board.soundClock, TICKS_FRAME));
	int64_t const steps = arcClockFrame(&board.psgClock, TICKS_FRAME);
	psgFrame(&board.psg[0], steps), psgFrame(&board.psg[1], steps);
	board.nmi -= TICKS_FRAME;
}

static void mode(void) {
}

const struct ArcBoard mouserBoard = { "UPL's 83001", load, unload, power, frame, mode };
