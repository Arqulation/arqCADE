/* Copyright (c) Tomasz Slanina
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's seibu/mustache.cpp (BSD-3-Clause). */

// Seibu's board of mustache (1987): an encrypted Z80, a map of 64 by 32 tiles that scrolls in its first 24 rows, 512 sprites of 16 dots, colors from
// PROMs, and a T5182 with a YM2151.

#include "mustache.h"
#include "../tiles.h"
#include "sei80bu.h"
#include "t5182.h"

#include <stdio.h>
#include <string.h>

enum {
	HERTZ = 6000000, SOUND_HERTZ = 14318181 / 4,
	BASE_HERTZ = 113494000, TICKS_FRAME = 2000000, BLANK = 283735,  // 56.747 Hz, and a blank of 2.5 ms
	WIDTH = 240, HEIGHT = 248, LEFT = 8, ENCRYPTED = 0x8000, COLORS = 256, COLORS_BODIES = 0x80, BODIES = 0x800, VIDEO = 0x1000, WORK = 0x1000,
	TURNED = 0x01, WHOLE = 0x0A, BANK = 0x08, PANEL = 56,
};
enum Port { P1, P2, START, DSW1, DSW2, PORTS };

static struct {
	struct ArcZ80 cpu;
	struct ArcClock clock;
	uint8_t work[WORK], video[VIDEO], bodies[BODIES];
	uint8_t scroll, control, late, spare[5];
} board;
static struct {
	const uint32_t* port[PORTS];
	uint32_t colors[COLORS];
	struct ArcTiles tiles, bodies;
	uint16_t pens[COLORS], bodyPens[COLORS - COLORS_BODIES];
	uint8_t data[ENCRYPTED], opcodes[ENCRYPTED];
} hw;
static struct ArcZ80Bus bus;

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arcZ80Now());
}

// --- The picture ---

static struct ArcCell cellOf(unsigned column, unsigned row) {
	const uint8_t* const c = &board.video[2 * (row * 64 + 63 - column)];
	return (struct ArcCell) { c[0] | (c[1] & 0x60) << 3 | (board.control & BANK) << 7, hw.pens + (c[1] & 15) * 8, c[1] & 0x10, c[1] & 0x80 };
}

static void draw(void) {
	if (arcPictureSkipped) {
		return;
	}
	static uint16_t dots[WIDTH * HEIGHT];
	struct ArcCanvas canvas = { .dots = dots, .width = WIDTH, .height = HEIGHT };
	arcCanvasStart(&canvas, 0);
	for (int part = 0; part < 4; part++) {       // (its last quarter stands still)
		canvas.top = part * 64, canvas.bottom = part == 3 ? HEIGHT : canvas.top + 64;
		arcMap(&canvas, &hw.tiles, 64, 32, LEFT + 0x100u - (part == 3 ? 0 : board.scroll), 0, false, false, cellOf);
	}
	canvas.top = 0, canvas.bottom = board.control & WHOLE ? HEIGHT : HEIGHT - PANEL;
	for (unsigned i = 0; i < BODIES; i += 4) {   // the last one lies on top
		const uint8_t* const s = &board.bodies[i];
		if (s[0]) {
			arcDraw(&canvas, &hw.bodies, s[2] | (s[1] & 0x0C) << 6, hw.bodyPens + (s[1] >> 5) * 16, false, false, 240 - s[3] - LEFT, 240 - s[0]);
		}
	}
	bool const turned = (board.control & TURNED) ^ (~*hw.port[DSW2] >> 7 & 1);
	for (unsigned i = 0; i < WIDTH * HEIGHT; i++) {
		arcPicture[i] = hw.colors[dots[turned ? WIDTH * HEIGHT - 1 - i : i]];
	}
}

// --- The Z80's bus ---

static uint8_t readOther(uint16_t at) {
	if (at >= 0xD400 && at < 0xD500) {
		return t5182Read(nowTicks(), at & 0xFF);
	}
	switch (at) {
	case 0xD001: return t5182Busy(nowTicks());
	case 0xD800: return (uint8_t) *hw.port[P1];
	case 0xD801: return (uint8_t) *hw.port[P2];
	case 0xD802: return (uint8_t) *hw.port[START];
	case 0xD803: return (uint8_t) *hw.port[DSW1];
	case 0xD804: return (uint8_t) *hw.port[DSW2];
	default: return 0;
	}
}

static void writeOther(uint16_t at, uint8_t data) {
	if (at >= 0xD400 && at < 0xD500) {
		t5182Write(nowTicks(), at & 0xFF, data);
	} else if (at >= 0xE800 && at < 0xF000) {
		board.bodies[at - 0xE800] = data;
	} else {
		switch (at) {
		case 0xD000: t5182Ask(nowTicks()); break;
		case 0xD002: case 0xD003: t5182Hold(nowTicks(), at == 0xD002); break;
		case 0xD806: board.scroll = data; break;
		case 0xD807: board.control = data; break;
		default: break;
		}
	}
}

// --- The board's side ---

static void clockSet(void) {
	board.clock.hertz = (uint64_t) HERTZ * arcCpuPercent / 100, board.clock.base = BASE_HERTZ;
}

static void stateLoaded(void) {
	clockSet();
	board.clock.rest %= BASE_HERTZ;
	arcZ80Loaded(&board.cpu);
	board.late &= 1;
}

static void unload(void) {
	arcTilesFree(&hw.tiles), arcTilesFree(&hw.bodies);
	memset(&hw, 0, sizeof(hw));
}

// A number whose bits come from another's: `from` names the one that each comes from, the highest first
static uint32_t shuffled(uint32_t value, const uint8_t* from, unsigned count) {
	uint32_t made = 0;
	for (unsigned i = 0; i < count; i++) {
		made = made << 1 | (value >> from[i] & 1);
	}
	return made;
}

// The picture's ROMs have their data and address lines in an order of their own
static bool romsSort(void) {
	static const uint8_t first[8] = { 0, 5, 2, 6, 4, 1, 7, 3 }, others[16] = { 14, 1, 13, 5, 9, 2, 10, 6, 3, 8, 4, 15, 0, 11, 12, 7 };
	static const uint8_t lines[16] = { 15, 14, 13, 2, 1, 0, 12, 11, 10, 9, 8, 7, 6, 5, 4, 3 };
	static const uint8_t bodies[16] = { 5, 7, 11, 4, 15, 10, 3, 14, 9, 2, 13, 8, 1, 12, 0, 6 };
	static const uint8_t bodyLines[17] = { 16, 15, 12, 11, 10, 9, 8, 7, 6, 5, 4, 13, 14, 3, 2, 1, 0 };
	enum { TILES = 0xC000, THIRD = TILES / 3, BODY_ROMS = 0x20000, HALF = BODY_ROMS / 2 };
	static uint8_t sorted[BODY_ROMS];
	struct ArcMemory *const t = (struct ArcMemory*) arcMemory("tiles"), *const b = (struct ArcMemory*) arcMemory("sprites");
	if (!t || t->size != TILES || !b || b->size != BODY_ROMS) {
		return false;
	}
	for (unsigned i = 0; i < THIRD; i++) {
		uint32_t const pair = shuffled((uint32_t) t->data[i + THIRD] << 8 | t->data[i + 2 * THIRD], others, 16);
		sorted[i] = (uint8_t) shuffled(t->data[i], first, 8), sorted[i + THIRD] = (uint8_t) (pair >> 8), sorted[i + 2 * THIRD] = (uint8_t) pair;
	}
	for (unsigned i = 0; i < TILES; i++) {
		t->data[i] = sorted[shuffled(i, lines, 16)];
	}
	for (unsigned i = 0; i < HALF; i++) {
		uint32_t const pair = shuffled((uint32_t) b->data[i] << 8 | b->data[i + HALF], bodies, 16);
		sorted[i] = (uint8_t) (pair >> 8), sorted[i + HALF] = (uint8_t) pair;
	}
	for (unsigned i = 0; i < BODY_ROMS; i++) {
		b->data[i] = sorted[shuffled(i, bodyLines, 17)];
	}
	struct ArcLayout l = { .width = 8, .height = 8, .planes = 3, .count = THIRD / 8, .step = 64, .plane = { 0, THIRD * 8, 2 * THIRD * 8 } };
	struct ArcLayout s = { .width = 16, .height = 16, .planes = 4, .count = BODY_ROMS / 4 / 32, .step = 256,
		.plane = { BODY_ROMS * 2, BODY_ROMS * 6, 0, BODY_ROMS * 4 } };
	for (unsigned i = 0; i < 16; i++) {
		s.x[i] = 15 - i, s.y[i] = i * 16;
		if (i < 8) {
			l.x[i] = 7 - i, l.y[i] = i * 8;
		}
	}
	return arcTilesLoad(&hw.tiles, t, &l) && arcTilesLoad(&hw.bodies, b, &s);
}

static bool load(char* problem, size_t size) {
	static const char* const portNames[PORTS] = { "P1", "P2", "START", "DSW1", "DSW2" };
	memset(&hw, 0, sizeof(hw));
	const struct ArcMemory *const program = arcMemory("maincpu"), *const proms = arcMemory("proms");
	if (!program || program->size < 0xC000 || !proms || proms->size < 3 * COLORS || !romsSort() || !t5182Load(SOUND_HERTZ, BASE_HERTZ, 0.5)) {
		unload();
		snprintf(problem, size, "ROMs are missing, of the set or of its sound chip (t5182.zip, which belongs beside the game's zip)");
		return false;
	}
	for (unsigned i = 0; i < COLORS; i++) {
		static const uint8_t levels[4] = { 0x0E, 0x1F, 0x43, 0x8F };
		for (unsigned k = 0; k < 3; k++) {
			unsigned level = 0;
			for (unsigned b = 0; b < 4; b++) {
				level += proms->data[k * COLORS + i] >> b & 1 ? levels[b] : 0;
			}
			hw.colors[i] = hw.colors[i] << 8 | level;
		}
		hw.pens[i] = (uint16_t) i;
	}
	for (unsigned i = 0; i < COLORS - COLORS_BODIES; i++) {
		hw.bodyPens[i] = i % 16 ? (uint16_t) (COLORS_BODIES + i) : ARC_CLEAR;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(portNames[i]);
	}
	sei80buDecrypt(program->data, ENCRYPTED, hw.data, hw.opcodes);
	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther;
	arcZ80Map(&bus, 0x0000, ENCRYPTED - 1, hw.data, NULL);
	for (unsigned page = 0; page < ENCRYPTED >> 8; page++) {
		bus.fetch[page] = hw.opcodes + (page << 8);
	}
	arcZ80Map(&bus, 0x8000, 0xBFFF, program->data + 0x8000, NULL);
	arcZ80Map(&bus, 0xC000, 0xCFFF, board.video, board.video);
	arcZ80Map(&bus, 0xF000, 0xFFFF, board.work, board.work);

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.aspect = 4.0 / 3.0, arcOutput.frameRate = (double) BASE_HERTZ / TICKS_FRAME;
	arcWork = (struct ArcWork) { board.work, sizeof(board.work), 0xF000 };
	arcWatched[0] = arcWork;
	arcWatched[1] = (struct ArcWork) { board.video, sizeof(board.video), 0xC000 };
	arcWatched[2] = (struct ArcWork) { board.bodies, sizeof(board.bodies), 0xE800 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	return true;
}

static void power(void) {
	memset(&board, 0, sizeof(board));
	board.late = arcMameLike;                    // (MAME's screens start at a blank that nobody is told of)
	clockSet();
	t5182Power();
	arcZ80Power(&board.cpu);
	board.cpu.vector = 0xFF;
}

// From one blank's start to the next. The Z80's INT is the blank itself, so its program comes round to it twice.
static void frame(void) {
	clockSet();
	board.cpu.irq = !board.late;
	board.late = 0;
	arcZ80Run(&board.cpu, &bus, arcCycles(&board.clock, BLANK));
	board.cpu.irq = 0;
	arcZ80Run(&board.cpu, &bus, arcCycles(&board.clock, TICKS_FRAME));
	draw();
	arcZ80Frame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
	t5182Frame(TICKS_FRAME);
}

static void mode(void) {
}

const struct ArcBoard mustacheBoard = { "Seibu's board of mustache", load, unload, power, frame, mode };
