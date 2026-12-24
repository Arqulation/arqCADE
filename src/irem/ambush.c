/* Copyright (c) Zsolt Vasvari, Dirk Best
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's tecfri/ambush.cpp (BSD-3-Clause). */

// Tecfri's board of 1983: a Z80, a map whose columns scroll by themselves, 128 sprites of two sizes and two AY-3-8912s. Copies of two
// other makers' games run on a changed one, with more RAM, sprites from ROMs of their own and no scrolling.

#include "ambush.h"
#include "../psg.h"
#include "../tiles.h"

#include <stdio.h>
#include <string.h>

enum {
	HERTZ = 18432000 / 3, CPU_HERTZ = 18432000 / 6, SOUND_HERTZ = CPU_HERTZ / 2,  // a tick is a dot
	LINE = 384, LINES = 264, BLANK = 240, TICKS_FRAME = LINE * LINES,
	STEPS = 4, CHIPS = 2,
	WIDTH = 256, HEIGHT = 224, TOP = 16,
	BODIES = 0x200, LOOKS = 0x100, MAP = 0x400,
};
enum Kind { AMBUSH, MARIO, KONG };
enum Port { BUTTONS, STICKS, SWITCHES, PORTS };
static const struct Machine {
	char name[12];
	uint8_t kind;
	uint8_t bank;                     // which of the latch's bits is the lower one of the bank of colors
} machines[] = { { "ambush", AMBUSH, 5 }, { "mariobl", MARIO, 6 }, { "mariobla", MARIO, 5 }, { "dkong3abl", KONG, 6 } };

static struct {
	struct ArcZ80 cpu;
	struct ArcClock clock, stepClock;
	struct Psg psg[CHIPS];
	uint8_t work[0x1000];
	uint8_t video[0x800];             // ambush: 80 the columns' scrolling, 100 the map's looks, 200 the sprites, 400 the map; the copies: 0, 200, 380
	uint8_t latch[2];                 // two of eight bits each; the copies have the first only
	uint8_t late;
	uint8_t spare;
} board;
static struct {
	const struct Machine* machine;
	const uint32_t* port[PORTS];
	struct ArcTiles tiles, bodies;
	uint32_t colors[256];
	uint16_t pens[64][4], clear[64][8];
	const uint8_t *map, *looks, *list, *scroll;
} hw;
static struct ArcZ80Bus bus;
static uint16_t dots[HEIGHT * WIDTH];
static struct ArcStream noises[CHIPS];
static int drawn;                     // the lines that are, since the last blank

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arcZ80Now());
}

// --- Drawing ---

static bool turned(void) {
	return hw.machine->kind == AMBUSH && (board.latch[0] & 0x10);
}

static unsigned bank(void) {
	return (board.latch[0] >> hw.machine->bank & 1) | (hw.machine->kind == AMBUSH ? board.latch[1] >> 5 & 1 : 0) << 1;
}

static struct ArcCell cell(unsigned column, unsigned row) {
	unsigned const code = hw.map[row * 32 + column], look = hw.looks[row / 4 * 32 + column];
	switch (hw.machine->kind) {
	case MARIO:
		return (struct ArcCell) { code | (look & 0x40) << 2, hw.pens[(look & 0x40) >> 1 | 0x10 | code >> 5 << 1], false, false };  // (sets of eight)
	case KONG:
		return (struct ArcCell) { code | (look & 0x40) << 2, hw.pens[(look & 0x40 ? 0x30 : 0) | (look & 7)], false, false };
	default:
		return (struct ArcCell) { code | (look & 0x60) << 3, hw.pens[bank() << 4 | (look & 15)], false, false };
	}
}

// The same, but only what is in front of the sprites
static struct ArcCell frontCell(unsigned column, unsigned row) {
	static const uint16_t none[4] = { ARC_CLEAR, ARC_CLEAR, ARC_CLEAR, ARC_CLEAR };
	unsigned const look = hw.looks[row / 4 * 32 + column];
	struct ArcCell c = cell(column, row);
	c.pens = look & 0x10 ? hw.clear[bank() << 4 | (look & 15)] : none;
	return c;
}

static void columnsDraw(const struct ArcCanvas* whole, struct ArcCell (*which)(unsigned column, unsigned row)) {
	for (int column = 0; column < 32; column++) {
		struct ArcCanvas c = *whole;
		c.left = turned() ? WIDTH - 8 - column * 8 : column * 8, c.right = c.left + 8;
		arcMap(&c, &hw.tiles, 32, 32, 0, TOP + hw.scroll[column] + 1u, turned(), turned(), which);
	}
}

static void bodiesDraw(struct ArcCanvas* c) {
	for (int at = BODIES - 4; at >= 0; at -= 4) {
		const uint8_t* const s = hw.list + at;
		bool const wraps = s[2] & 0x10, large = s[2] & 0x80;
		if (s[0] == 0 || s[0] == 0xFF || (wraps ? s[3] < 0x40 : s[3] >= 0xC0)) {
			continue;
		}
		int const side = large ? 16 : 8, x = s[3], y = 256 - side - s[0] - TOP;
		uint32_t const code = (uint32_t) (s[2] & 0x60) << 1 | (s[1] & 63);
		arcDraw(c, large ? &hw.bodies : &hw.tiles, large ? code : code * 4, hw.clear[bank() << 4 | (s[2] & 15)], !(s[1] & 0x40) == turned(),
			!(s[1] & 0x80) == turned(), turned() ? WIDTH - side - x : x, turned() ? HEIGHT - side - y : y);
	}
}

static void copyBodiesDraw(struct ArcCanvas* c) {
	for (int at = BODIES - 4; at >= 0; at -= 4) {
		const uint8_t* const s = hw.list + at;
		if (s[3] != 0 && s[3] != 0xFF) {
			arcDraw(c, &hw.bodies, (uint32_t) (s[1] & 0x40) << 1 | (s[2] & 127), hw.clear[bank() << 4 | (s[1] & 15)], s[1] & 0x80, s[2] & 0x80, s[0],
				240 - s[3] - TOP);
		}
	}
}

static void drawTo(int end) {
	end = end < HEIGHT ? end : HEIGHT;
	if (end <= drawn) {
		return;
	}
	struct ArcCanvas c = { .dots = dots, .width = WIDTH, .height = HEIGHT, .left = 0, .top = turned() ? HEIGHT - end : drawn, .right = WIDTH,
		.bottom = turned() ? HEIGHT - drawn : end };
	drawn = end;
	if (hw.machine->kind == AMBUSH) {
		columnsDraw(&c, cell);
		bodiesDraw(&c);
		columnsDraw(&c, frontCell);
	} else {
		arcMap(&c, &hw.tiles, 32, 32, 0, TOP, false, false, cell);
		copyBodiesDraw(&c);
	}
}

// --- Sound ---

static uint8_t buttonsIn(unsigned port) {
	return port ? 0xFF : (uint8_t) *hw.port[BUTTONS];
}

static uint8_t sticksIn(unsigned port) {
	return port ? 0xFF : (uint8_t) *hw.port[STICKS];
}

static const struct PsgWiring wiring[CHIPS] = { { .steps = STEPS, .in = buttonsIn }, { .steps = STEPS, .in = sticksIn } };

// --- The Z80's bus ---

static uint8_t readOther(uint16_t address) {
	return address == (hw.machine->kind == AMBUSH ? 0xC800 : 0xA100) ? (uint8_t) *hw.port[SWITCHES] : 0;
}

static void writeOther(uint16_t address, uint8_t data) {
	bool const copy = hw.machine->kind != AMBUSH;
	if ((address & ~7) == (copy ? 0xA200 : 0xCC00)) {
		if (!arcMameLike) {
			drawTo((int) (nowTicks() / LINE) - (LINES - BLANK) - TOP);
		}
		uint8_t const bit = (uint8_t) (1u << (address & 7));
		for (unsigned i = 0; i < (copy ? 1 : 2); i++) {
			board.latch[i] = (uint8_t) (data >> i & 1 ? board.latch[i] | bit : board.latch[i] & ~bit);
		}
	}
}

static uint8_t portIn(uint16_t port) {
	unsigned const n = port >> 7 & 1;
	return port & 0x7F ? 0 : psgRead(&board.psg[n], &wiring[n]);
}

static void portOut(uint16_t port, uint8_t data) {
	unsigned const n = port >> 7 & 1;
	if ((port & 0x7F) == 0) {
		psgAddress(&board.psg[n], data);
	} else if ((port & 0x7F) == 1) {
		psgTo(&board.psg[n], &wiring[n], arcCycles(&board.stepClock, nowTicks()), &noises[n]);
		psgWrite(&board.psg[n], &wiring[n], data);
	}
}

static void taken(void) {
	board.cpu.irq = 0;
}

// --- Loading ---

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) CPU_HERTZ * arcCpuPercent / 100, board.clock.base = HERTZ;
	board.stepClock.hertz = SOUND_HERTZ, board.stepClock.base = (uint64_t) HERTZ * PSG_CLOCKS;
}

static void stateLoaded(void) {
	clocksSet();
	board.clock.rest %= board.clock.base, board.stepClock.rest %= board.stepClock.base;
	arcZ80Loaded(&board.cpu);
	for (unsigned i = 0; i < CHIPS; i++) {
		psgLoaded(&board.psg[i]);
		arcStreamLoaded(&noises[i]);
	}
	board.late &= 1;
}

static void unload(void) {
	arcTilesFree(&hw.tiles), arcTilesFree(&hw.bodies);
	memset(&hw, 0, sizeof(hw));
}

static bool tilesLoad(void) {
	bool const copy = hw.machine->kind != AMBUSH;
	unsigned const planes = hw.machine->kind == MARIO ? 3 : 2;
	const struct ArcMemory *const tiles = arcMemory("gfx1"), *const bodies = arcMemory(copy ? "gfx2" : "gfx1");
	if (!tiles || tiles->size < (copy ? 0x2000 : 0x4000) || !bodies || bodies->size < planes * 0x2000) {
		return false;
	}
	uint32_t const half = (uint32_t) (tiles->size / 2);
	struct ArcLayout tile = { .width = 8, .height = 8, .planes = 2, .count = half / 8, .step = 64, .plane = { half * 8, 0 } };
	struct ArcLayout body = { .width = 16, .height = 16, .planes = (uint8_t) planes, .count = 256, .step = 256 };
	for (unsigned i = 0; i < 16; i++) {
		tile.x[i & 7] = i & 7, tile.y[i & 7] = (i & 7) * 8;
		body.x[i] = i / 8 * 64 + i % 8, body.y[i] = i / 8 * 128 + i % 8 * 8;
	}
	for (unsigned i = 0; i < planes; i++) {
		body.plane[i] = (planes - 1 - i) * 0x2000 * 8;
	}
	return arcTilesLoad(&hw.tiles, tiles, &tile) && arcTilesLoad(&hw.bodies, bodies, &body);
}

static bool colorsLoad(void) {
	static const uint8_t three[8] = { 0x00, 0x21, 0x47, 0x68, 0x97, 0xB8, 0xDE, 0xFF }, two[4] = { 0x00, 0x52, 0xAD, 0xFF };  // (1 K, 470 and 220 ohms)
	static const uint8_t four[16] = { 0xFF, 0xF1, 0xE0, 0xD2, 0xBC, 0xAE, 0x9D, 0x8F, 0x70, 0x62, 0x51, 0x43, 0x2D, 0x1F, 0x0E, 0x00 };  // (upside down)
	const struct ArcMemory* const proms = arcMemory("colors");
	unsigned const kind = hw.machine->kind, wide = kind == MARIO ? 8 : 4;
	if (!proms || proms->size < (kind == KONG ? 0x400u : kind == MARIO ? 0x200u : 0x100u)) {
		return false;
	}
	for (unsigned i = 0; i < 256; i++) {
		if (kind == KONG) {
			unsigned const c = proms->data[i];
			hw.colors[i] = (uint32_t) four[c >> 4] << 16 | (uint32_t) four[c & 15] << 8 | four[proms->data[0x200 + i] & 15];
		} else {
			unsigned const c = proms->data[kind == MARIO ? (i & 4) << 6 | (i & 0xC0) | (i >> 1 & 0x1C) | (i & 3) : i];
			hw.colors[i] = (uint32_t) three[c & 7] << 16 | (uint32_t) three[c >> 3 & 7] << 8 | two[c >> 6];
		}
		hw.pens[i >> 2][i & 3] = (uint16_t) i;
	}
	for (unsigned i = 0; i < 64; i++) {
		for (unsigned pen = 0; pen < 8; pen++) {
			hw.clear[i][pen] = pen ? (uint16_t) ((i * wide + pen) & 255) : ARC_CLEAR;
		}
	}
	return true;
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "buttons", "joystick", "sw1" };
	const struct ArcMemory* const program = arcMemory("maincpu");
	memset(&hw, 0, sizeof(hw));
	for (unsigned i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		hw.machine = strcmp(arcGame.set->machine, machines[i].name) ? hw.machine : &machines[i];
	}
	bool const copy = hw.machine && hw.machine->kind != AMBUSH;
	if (!hw.machine || !program || program->size < (copy ? 0x10000 : 0x8000) || !tilesLoad() || !colorsLoad()) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	hw.map = board.video + MAP, hw.looks = board.video + (copy ? 0x200 : 0x100), hw.list = board.video + (copy ? 0 : 0x200);
	hw.scroll = board.video + (copy ? 0x380 : 0x80);

	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.in = portIn, bus.out = portOut, bus.acknowledge = taken;
	if (copy) {
		arcZ80Map(&bus, 0x0000, 0x5FFF, program->data, NULL);
		arcZ80Map(&bus, 0x6000, 0x6FFF, board.work, board.work);
		arcZ80Map(&bus, 0x7000, 0x77FF, board.video, board.video);
		arcZ80Map(&bus, 0x8000, 0x9FFF, program->data + 0x8000, NULL);
		arcZ80Map(&bus, 0xB000, 0xBFFF, program->data + 0xB000, NULL);
		arcZ80Map(&bus, 0xE000, 0xFFFF, program->data + 0xE000, NULL);
	} else {
		arcZ80Map(&bus, 0x0000, 0x7FFF, program->data, NULL);
		arcZ80Map(&bus, 0x8000, 0x87FF, board.work, board.work);
		arcZ80Map(&bus, 0xC000, 0xC7FF, board.video, board.video);
	}

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) HERTZ / TICKS_FRAME, arcOutput.aspect = 4.0 / 3.0, arcOutput.soundRate = (double) SOUND_HERTZ / PSG_CLOCKS / STEPS;
	arcWork = (struct ArcWork) { board.work, copy ? 0x1000 : 0x800, copy ? 0x6000 : 0x8000 };
	arcWatched[0] = (struct ArcWork) { board.work, sizeof(board.work), arcWork.address };
	arcWatched[1] = (struct ArcWork) { board.video, sizeof(board.video), copy ? 0x7000 : 0xC000 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&noises[0]), arcStreamPart(&noises[1]);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	arcZ80Power(&board.cpu);
	board.cpu.event = INT64_MAX, board.cpu.vector = 0xFF;
	for (unsigned i = 0; i < CHIPS; i++) {
		psgPower(&board.psg[i]);
		arcStreamSet(&noises[i], arcOutput.soundRate, arcOutput.soundRate, 0.33 * 0.5);
	}
	board.late = arcMameLike;        // (MAME's screens start at a blank that nobody is told of)
}

// From one blank's start to the next
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	clocksSet();
	drawn = 0;
	board.cpu.irq |= !board.late;
	board.late = 0;
	arcZ80Run(&board.cpu, &bus, arcCycles(&board.clock, TICKS_FRAME));
	drawTo(HEIGHT);
	struct ArcCanvas const whole = { .dots = dots, .width = WIDTH, .height = HEIGHT };
	arcCanvasShow(&whole, 0, 0, hw.colors);

	int64_t const end = arcCycles(&board.stepClock, TICKS_FRAME);
	for (unsigned i = 0; i < CHIPS; i++) {
		psgTo(&board.psg[i], &wiring[i], end, &noises[i]);
	}
	unsigned const n = noises[0].count - 1;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	int64_t const steps = arcClockFrame(&board.stepClock, TICKS_FRAME);
	for (unsigned i = 0; i < CHIPS; i++) {
		arcStreamMix(&noises[i], sums, n);
		psgFrame(&board.psg[i], steps);
	}
	arcSoundFinish(sums, n);
	arcZ80Frame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
}

static void mode(void) {
}

const struct ArcBoard ambushBoard = { "Tecfri's ambush", load, unload, power, frame, mode };
