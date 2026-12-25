/* Copyright (c) David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's vsystem/welltris.cpp (BSD-3-Clause). */

// Video System's board of 1991 for welltris and quiz18k: a 68000, a picture with a byte to a dot (two dots to each of the program's words, 512 across),
// a map in front of it and a list of sprites (vsspr.h) before both. The sound's side is in vssound.c.

#include "welltris.h"
#include "vssound.h"
#include "vsspr.h"

#include <stdio.h>
#include <string.h>

enum {
	WIDTH = 512, LINES = 256, TICKS_LINE = 400, TICKS_FRAME = LINES * TICKS_LINE, BASE_HERTZ = 60 * TICKS_FRAME, MAIN_HERTZ = 10000000, COLORS = 0x800,
	PROGRAM = 0x40000, MORE_AT = 0x100000, MORE = 0x80000, LEFT = 15,
};
enum { CLEAR = 15, PICTURE_PENS = 0x400, BODY_PENS = 0x600 };
enum Port { P1, P2, P3, P4, SYSTEM, EXTRA, DSW1, DSW2, PORTS };
static const struct Machine {
	const char* name;
	int top, width, height, x, y;            // of what is seen; and what is added to every sprite's place
} machines[] = { { "welltris", 8, 351, 240, 0, 0 }, { "quiz18k", 0, 319, 224, 6, 1 } };

static struct {
	struct Arc68k cpu;
	struct ArcClock clock;
	uint16_t picture[0x10000], work[0x2000], bodies[0x200], map[0x800], palette[COLORS];
	uint16_t scroll[2];
	uint8_t bank[2];
	uint8_t mapColors, bodyColors, pictureColors, turned, late;
	uint8_t spare[5];
} board;
static struct {
	const struct Machine* machine;
	const uint32_t* port[PORTS];
	uint16_t* program;
	struct ArcTiles tiles, bodies;
} hw;
static struct Arc68kBus bus;
static uint16_t dots[LINES * WIDTH], numbers[COLORS];
static struct ArcCanvas canvas = { dots, WIDTH, LINES, 0, 0, WIDTH, LINES };

static inline void put(uint16_t* to, uint16_t data, uint16_t mask) {
	*to = (uint16_t) ((*to & ~mask) | (data & mask));
}

// --- The picture ---

static void lineDraw(int line) {
	uint16_t* const to = dots + (size_t) line * WIDTH;
	unsigned const from = (unsigned) (board.turned ? LINES - 1 - line : line), row = (from + board.scroll[1]) & (LINES - 1);
	const uint16_t* const picture = board.picture + (size_t) line * (WIDTH / 2);  // (which doesn't turn, as far as MAME knows)
	for (int i = canvas.left; i < canvas.right; i++) {
		to[i] = (uint16_t) (PICTURE_PENS + 0x100 * board.pictureColors + (i & 1 ? picture[i >> 1] & 0xFF : picture[i >> 1] >> 8));
		unsigned const at = ((unsigned) (board.turned ? WIDTH - 1 - i : i) + board.scroll[0] - 14u) & (WIDTH - 1);
		unsigned const w = board.map[(row >> 3) * 64 + (at >> 3)];
		unsigned const tile = (w & 0x0FFF) + ((unsigned) board.bank[w >> 12 & 1] << 12);
		uint8_t const dot = hw.tiles.dots[(size_t) (tile % hw.tiles.count) * 64 + (row & 7) * 8 + (at & 7)];
		if (dot != CLEAR) {
			to[i] = (uint16_t) (((w >> 13) + 8 * board.mapColors) * 16 + dot);
		}
	}
}

static void draw(void) {
	static uint32_t hues[COLORS];
	for (unsigned i = 0; i < COLORS; i++) {
		unsigned const c = board.palette[i], red = c >> 10 & 31, green = c >> 5 & 31, blue = c & 31;
		hues[i] = (red << 3 | red >> 2) << 16 | (green << 3 | green >> 2) << 8 | (blue << 3 | blue >> 2);
	}
	for (int line = canvas.top; line < canvas.bottom; line++) {
		lineDraw(line);
	}
	struct VsSprites const all = { board.bodies, &hw.bodies, numbers + BODY_PENS + 256 * board.bodyColors, NULL, hw.machine->x, hw.machine->y, false };
	vsSpritesDraw(&canvas, NULL, &all, VS_ALL, false, false);
	arcCanvasShow(&canvas, LEFT, hw.machine->top, hues);
}

// --- The bus ---

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arc68kNow());
}

static void taken(int level) {
	(void) level;
	arc68kIrq(&board.cpu, 0);
}

static uint16_t readOther(uint32_t address, uint16_t mask) {
	(void) mask;
	if (address >= 0xFFF000 && address < 0xFFF010) {
		unsigned const at = (address & 15) >> 1;
		uint16_t const data = (uint16_t) *hw.port[at];
		return at == SYSTEM ? (uint16_t) ((data & ~0x80) | (vsSoundWaits(nowTicks()) ? 0x80 : 0)) : data;
	}
	return address >= 0xFFC000 && address < 0xFFC400 ? board.bodies[address >> 1 & 0x1FF] : 0;
}

static void writeOther(uint32_t address, uint16_t data, uint16_t mask) {
	if (address >= 0xFFC000 && address < 0xFFC400) {
		put(&board.bodies[address >> 1 & 0x1FF], data, mask);
		return;
	}
	switch (address) {
	case 0xFFF000:
		if (mask & 0x00FF) {
			board.mapColors = data & 3, board.pictureColors = data >> 3 & 1, board.bodyColors = data >> 5 & 1, board.turned = data >> 7 & 1;
		}
		break;
	case 0xFFF002:
		if (mask & 0x00FF) {
			board.bank[0] = data >> 4 & 15, board.bank[1] = data & 15;
		}
		break;
	case 0xFFF004: case 0xFFF006: put(&board.scroll[address >> 1 & 1], data, mask); break;
	case 0xFFF008:
		if (mask & 0x00FF) {
			vsSoundSend(nowTicks(), (uint8_t) data);
		}
		break;
	default: break;                          // (0xFFF00C and 0xFFF00E: the chip that makes the screen's signals)
	}
}

// --- Loading ---

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) MAIN_HERTZ * arcCpuPercent / 100;
	board.clock.base = BASE_HERTZ;
	board.clock.rest %= board.clock.base;
}

static void stateLoaded(void) {
	clocksSet();
	board.late &= 1, board.turned &= 1, board.mapColors &= 3, board.bodyColors &= 1, board.pictureColors &= 1, board.bank[0] &= 15, board.bank[1] &= 15;
	arc68kLoaded(&board.cpu);
}

static bool tilesLoad(struct ArcTiles* to, const char* tag, unsigned side) {
	const struct ArcMemory* const rom = arcMemory(tag);
	if (!rom || rom->size < 128) {
		return false;
	}
	struct ArcLayout l = { .width = (uint8_t) side, .height = (uint8_t) side, .planes = 4, .plane = { 0, 1, 2, 3 } };
	l.step = side * side * 4, l.count = (uint32_t) rom->size * 8 / l.step;
	for (unsigned i = 0; i < side; i++) {
		l.x[i] = (i ^ 1) * 4, l.y[i] = i * side * 4;
	}
	return arcTilesLoad(to, rom, &l);
}

static void unload(void) {
	arcTilesFree(&hw.tiles), arcTilesFree(&hw.bodies);
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	static const char* const portNames[PORTS] = { "P1", "P2", "P3", "P4", "SYSTEM", "EXTRA", "DSW1", "DSW2" };
	static const struct VsSoundWires sound = {
		.chip = 0x08, .bank = 0x00, .latch = 0x10, .heard = 0x18, .banks = 4, .one = true, .hertz = 4000000, .chipHertz = 8000000, .fm = 0.75, .psg = 0.75,
	};
	const char* const name = arcGame.set->machine;
	memset(&hw, 0, sizeof(hw));
	for (size_t i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		hw.machine = !strcmp(name, machines[i].name) ? &machines[i] : hw.machine;
	}
	if (!hw.machine) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", name);
		return false;
	}
	struct ArcMemory* const program = (struct ArcMemory*) arcMemory("maincpu");
	const struct ArcMemory* const talker = arcMemory("audiocpu");
	if (!program || program->size < MORE_AT + MORE || !talker || talker->size < 0x20000 || !tilesLoad(&hw.tiles, "chars", 8)
		|| !tilesLoad(&hw.bodies, "sprites", 16)) {
		unload();
		snprintf(problem, size, "ROMs are missing");
		return false;
	}
	hw.program = (uint16_t*) (void*) program->data;
	arcWordsToHost(program->data, program->size);
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(portNames[i]);
	}
	for (unsigned i = 0; i < COLORS; i++) {
		numbers[i] = (uint16_t) i;
	}
	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.acknowledge = taken;
	arc68kMap(&bus, 0, PROGRAM - 1, hw.program, NULL);
	arc68kMap(&bus, MORE_AT, MORE_AT + MORE - 1, hw.program + MORE_AT / 2, NULL);
	arc68kMap(&bus, 0x800000, 0x81FFFF, board.picture, board.picture);
	arc68kMap(&bus, 0xFF8000, 0xFFBFFF, board.work, board.work);
	arc68kMap(&bus, 0xFFD000, 0xFFDFFF, board.map, board.map);
	arc68kMap(&bus, 0xFFE000, 0xFFEFFF, board.palette, board.palette);
	canvas.left = LEFT, canvas.right = LEFT + hw.machine->width, canvas.top = hw.machine->top, canvas.bottom = hw.machine->top + hw.machine->height;
	arcOutput.width = (unsigned) hw.machine->width, arcOutput.height = (unsigned) hw.machine->height;
	arcOutput.aspect = 4.0 / 3.0, arcOutput.frameRate = 60;
	arcWork = (struct ArcWork) { (uint8_t*) board.work, sizeof(board.work), 0xFF8000 };
	arcWatched[0] = arcWork;
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.map, sizeof(board.map), 0xFFD000 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) board.bodies, sizeof(board.bodies), 0xFFC000 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) board.palette, sizeof(board.palette), 0xFFE000 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	vsSoundLoad(&sound, talker->data, talker->data, BASE_HERTZ);
	return true;
}

static void power(void) {
	memset(&board, 0, sizeof(board));
	board.late = arcMameLike;                // (MAME's screens start at a blank that nobody is told of)
	clocksSet();
	vsSoundPower();
	arc68kPower(&board.cpu, &bus);
}

// From one blank's start to the next
static void frame(void) {
	clocksSet();
	if (!board.late) {
		arc68kIrq(&board.cpu, 1);            // (until it is taken)
	}
	board.late = 0;
	arc68kRun(&board.cpu, &bus, arcCycles(&board.clock, TICKS_FRAME));
	draw();
	arc68kFrame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
	vsSoundFrame(TICKS_FRAME);
}

static void mode(void) {
}

const struct ArcBoard welltrisBoard = { "Video System's board of welltris", load, unload, power, frame, mode };
