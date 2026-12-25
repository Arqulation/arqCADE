/* Copyright (c) Angelo Salese
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's sanritsu/sprcros2.cpp (BSD-3-Clause). */

// Sanritsu's pair of boards of 1986: one Z80 has the sprites, the map in front and three SN76489s, the other the map behind, which scrolls
// both ways. They share 2 KiB of RAM.

#include "sprcros2.h"
#include "../sn.h"
#include "../tiles.h"

#include <stdio.h>
#include <string.h>

enum {
	HERTZ = 5000000, SOUND_HERTZ = 2500000,  // a tick: a cycle of the Z80s, and a dot
	LINE = 320, LINES = 264, BLANK = 240, TICKS_FRAME = LINE * LINES,
	STEPS = 3, CHIPS = 3,
	LEFT = 8, TOP = 16, WIDTH = 240, HEIGHT = 224,
	CODE = 0xC000, BANK = 0x2000, RAM = 0x1800, SHARED = 0x800, MAP = 0x400, BODIES = 0x40,
};
enum Port { PLAYER1, PLAYER2, EXTRA, SWITCHES1, SWITCHES2, PORTS };
enum Main { MAIN_NMI = 0x01, TURNED = 0x02, SHOWN = 0x04, MAIN_IRQ = 0x08, MAIN_BANK = 0x40 };
enum Sub { SUB_NMI = 0x01, SUB_BANK = 0x08 };
static const uint32_t asked[2] = { (LINES - BLANK + 0x40) * LINE, (LINES - BLANK + 0xC0) * LINE };  // when the first Z80 can have its interrupt

static struct {
	struct ArcZ80 cpu, sub;
	struct ArcClock clock, subClock, stepClock;
	struct Sn chip[CHIPS];
	uint8_t ram[RAM], subRam[RAM], shared[SHARED];  // (from E000 on: codes and looks of a map; the first one's sprites after those)
	uint8_t across, down;
	uint8_t mainPort, subPort;
	uint8_t late;
	uint8_t spare[3];
} board;
static struct {
	const uint32_t* port[PORTS];
	const uint8_t *program, *subProgram;
	struct ArcTiles back, front, bodies;
	uint32_t colors[32];
	uint16_t backPens[16][8], bodyPens[8][8], frontPens[64][4];
} hw;
static struct ArcZ80Bus bus, subBus;
static uint16_t dots[HEIGHT * WIDTH];
static struct ArcStream noises[CHIPS];
static int drawn;                                 // the lines that are, since the last blank

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arcZ80Now());
}

static void subTo(uint64_t ticks) {
	arcZ80Run(&board.sub, &subBus, arcCycles(&board.subClock, ticks));
}

// --- Drawing ---

static struct ArcCell backCell(unsigned column, unsigned row) {
	unsigned const at = row * 32 + column, look = board.subRam[MAP + at];
	return (struct ArcCell) { board.subRam[at] | (look & 7) << 8, hw.backPens[look >> 4], look & 8, false };
}

static struct ArcCell frontCell(unsigned column, unsigned row) {
	unsigned const at = row * 32 + column, look = board.ram[MAP + at];
	return (struct ArcCell) { board.ram[at] | (look & 3) << 8, hw.frontPens[look >> 2], false, false };
}

static void drawTo(int end) {
	end = end < HEIGHT ? end : HEIGHT;
	if (end <= drawn) {
		return;
	}
	bool const turned = board.mainPort & TURNED;
	struct ArcCanvas c = { .dots = dots, .width = WIDTH, .height = HEIGHT, .left = 0, .top = turned ? HEIGHT - end : drawn, .right = WIDTH,
		.bottom = turned ? HEIGHT - drawn : end };
	drawn = end;
	if (!(board.mainPort & SHOWN)) {
		for (int i = c.top * WIDTH; i < c.bottom * WIDTH; i++) {
			dots[i] = hw.backPens[0][0];
		}
		return;
	}
	arcMap(&c, &hw.back, 32, 32, LEFT + board.across, TOP + board.down, turned, turned, backCell);
	for (int at = BODIES - 4; at >= 0; at -= 4) {
		const uint8_t* const s = board.ram + 2 * MAP + at;
		int const x = s[3] - LEFT, y = ((224 - s[2]) & 255) + 1 - TOP;
		arcDraw(&c, &hw.bodies, s[0] & 127, hw.bodyPens[s[1] >> 3 & 7], !(s[1] & 2) == turned, turned, turned ? WIDTH - 32 - x : x, turned ? HEIGHT - 32 - y : y);
	}
	arcMap(&c, &hw.front, 32, 32, LEFT, TOP, turned, turned, frontCell);
}

static void changes(uint64_t ticks) {
	if (!arcMameLike) {
		drawTo((int) (ticks / LINE) - (LINES - BLANK) - TOP);
	}
}

// --- The first Z80's bus ---

static uint8_t readOther(uint16_t address) {
	if (address < 0xF800) {
		return 0;
	}
	subTo(nowTicks());
	return board.shared[address & (SHARED - 1)];
}

static void writeOther(uint16_t address, uint8_t data) {
	if (address >= 0xF800) {
		subTo(nowTicks());
		board.shared[address & (SHARED - 1)] = data;
	}
}

static uint8_t portIn(uint16_t port) {
	static const uint8_t which[] = { PLAYER1, PLAYER2, EXTRA, PORTS, SWITCHES1, SWITCHES2 };
	port &= 0xFF;
	return port < sizeof(which) && which[port] < PORTS ? (uint8_t) *hw.port[which[port]] : 0;
}

static void banksSet(void) {
	arcZ80Map(&bus, 0xC000, 0xDFFF, hw.program + CODE + (board.mainPort & MAIN_BANK ? BANK : 0), NULL);
	arcZ80Map(&subBus, 0xC000, 0xDFFF, hw.subProgram + CODE + (board.subPort & SUB_BANK ? BANK : 0), NULL);
}

static void portOut(uint16_t port, uint8_t data) {
	port &= 0xFF;
	if (port < CHIPS) {
		snTo(&board.chip[port], STEPS, arcCycles(&board.stepClock, nowTicks()), &noises[port]);
		snWrite(&board.chip[port], data);
	} else if (port == 7) {
		subTo(nowTicks());
		changes(nowTicks());
		board.mainPort = data;
		banksSet();
	}
}

static void taken(void) {
	board.cpu.irq = 0;
}

// --- The second's ---

static uint8_t nothing(uint16_t at) {
	(void) at;
	return 0;
}

static void nowhere(uint16_t at, uint8_t data) {
	(void) at, (void) data;
}

static void subOut(uint16_t port, uint8_t data) {
	port &= 0xFF;
	if (port < 2) {
		changes(arcTicks(&board.subClock, arcZ80Now()));
		*(port ? &board.down : &board.across) = data;
	} else if (port == 3) {
		board.subPort = data;
		banksSet();
	}
}

// --- Loading ---

static void clocksSet(void) {
	board.clock.hertz = board.subClock.hertz = (uint64_t) HERTZ * arcCpuPercent / 100, board.clock.base = board.subClock.base = HERTZ;
	board.stepClock.hertz = SOUND_HERTZ, board.stepClock.base = (uint64_t) HERTZ * SN_CLOCKS;
}

static void stateLoaded(void) {
	clocksSet();
	board.clock.rest %= HERTZ, board.subClock.rest %= HERTZ, board.stepClock.rest %= board.stepClock.base;
	arcZ80Loaded(&board.cpu), arcZ80Loaded(&board.sub);
	for (unsigned i = 0; i < CHIPS; i++) {
		snLoaded(&board.chip[i]);
		arcStreamLoaded(&noises[i]);
	}
	board.late &= 1;
	banksSet();
}

static void unload(void) {
	arcTilesFree(&hw.back), arcTilesFree(&hw.front), arcTilesFree(&hw.bodies);
	memset(&hw, 0, sizeof(hw));
}

static bool tilesLoad(void) {
	const struct ArcMemory *const back = arcMemory("bgtiles"), *const bodies = arcMemory("sprites"), *const front = arcMemory("fgtiles");
	if (!back || back->size < 0xC000 || !bodies || bodies->size < 0xC000 || !front || front->size < 0x4000) {
		return false;
	}
	struct ArcLayout behind = { .width = 8, .height = 8, .planes = 3, .count = 0x800, .step = 64, .plane = { 0x8000 * 8, 0x4000 * 8, 0 } };
	struct ArcLayout before = { .width = 8, .height = 8, .planes = 2, .count = 0x400, .step = 128, .plane = { 0, 4 } };
	struct ArcLayout body = { .width = 32, .height = 32, .planes = 3, .count = 0x80, .step = 1024, .plane = { 0, 0x4000 * 8, 0x8000 * 8 } };
	for (unsigned i = 0; i < 32; i++) {
		body.x[i] = i / 8 * 256 + i % 8, body.y[i] = i / 16 * 128 + i % 16 * 8;
		behind.x[i & 7] = i & 7, behind.y[i & 7] = before.y[i & 7] = (i & 7) * 8;
		before.x[i & 7] = (i & 4 ? 0 : 64) + (i & 3);
	}
	return arcTilesLoad(&hw.back, back, &behind) && arcTilesLoad(&hw.front, front, &before) && arcTilesLoad(&hw.bodies, bodies, &body);
}

static void colorsLoad(const uint8_t* prom) {
	static const uint8_t three[8] = { 0x00, 0x21, 0x47, 0x68, 0x97, 0xB8, 0xDE, 0xFF }, two[4] = { 0x00, 0x52, 0xAD, 0xFF };  // (1 K, 470 and 220 ohms)
	for (unsigned i = 0; i < 32; i++) {
		hw.colors[i] = (uint32_t) three[prom[i] & 7] << 16 | (uint32_t) three[prom[i] >> 3 & 7] << 8 | two[prom[i] >> 6];
	}
	for (unsigned i = 0; i < 256; i++) {
		if (i < 128) {
			hw.backPens[i >> 3][i & 7] = (prom[0x20 + i] & 15) | (prom[0x120 + i] & 1) << 4;
		}
		if (i < 64) {
			hw.bodyPens[i >> 3][i & 7] = i & 7 ? prom[0x220 + i] & 31 : ARC_CLEAR;
		}
		hw.frontPens[i >> 2][i & 3] = prom[0x320 + i] & 31 ? prom[0x320 + i] & 31 : ARC_CLEAR;  // (color 0 is the one that lets see what is behind)
	}
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "P1", "P2", "EXTRA", "DSW1", "DSW2" };
	const struct ArcMemory *const program = arcMemory("maincpu"), *const sub = arcMemory("subcpu"), *const proms = arcMemory("proms");
	memset(&hw, 0, sizeof(hw));
	if (strcmp(arcGame.set->machine, "sprcros2") || !program || program->size < 0x10000 || !sub || sub->size < 0x10000 || !proms || proms->size < 0x420
			|| !tilesLoad()) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	hw.program = program->data, hw.subProgram = sub->data;
	colorsLoad(proms->data);
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}

	memset(&bus, 0, sizeof(bus)), memset(&subBus, 0, sizeof(subBus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.in = portIn, bus.out = portOut, bus.acknowledge = taken;
	arcZ80Map(&bus, 0x0000, 0xBFFF, hw.program, NULL);
	arcZ80Map(&bus, 0xE000, 0xF7FF, board.ram, board.ram);
	subBus.readOther = nothing, subBus.writeOther = nowhere, subBus.in = nothing, subBus.out = subOut;
	arcZ80Map(&subBus, 0x0000, 0xBFFF, hw.subProgram, NULL);
	arcZ80Map(&subBus, 0xE000, 0xF7FF, board.subRam, board.subRam);
	arcZ80Map(&subBus, 0xF800, 0xFFFF, board.shared, board.shared);  // (when the first Z80 comes to it, the second has got as far)
	banksSet();

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) HERTZ / TICKS_FRAME, arcOutput.aspect = 4.0 / 3.0, arcOutput.soundRate = (double) SOUND_HERTZ / SN_CLOCKS / STEPS;
	arcWork = arcWatched[0] = (struct ArcWork) { board.ram, RAM, 0xE000 };
	arcWatched[1] = (struct ArcWork) { board.subRam, 0x400, 0xE000 };
	arcWatched[2] = (struct ArcWork) { board.subRam + 0x400, 0x400, 0xE400 };
	arcWatched[3] = (struct ArcWork) { board.shared, SHARED, 0xF800 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&noises[0]), arcStreamPart(&noises[1]), arcStreamPart(&noises[2]);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	arcZ80Power(&board.cpu), arcZ80Power(&board.sub);
	board.cpu.event = board.sub.event = INT64_MAX, board.cpu.vector = 0xFF;
	for (unsigned i = 0; i < CHIPS; i++) {
		snPower(&board.chip[i]);
		arcStreamSet(&noises[i], arcOutput.soundRate, arcOutput.soundRate, 0.5);
	}
	banksSet();
	board.late = arcMameLike;        // (MAME's screens start at a blank that nobody is told of)
}

// From one blank's start to the next
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	clocksSet();
	drawn = 0;
	board.cpu.nmi |= !board.late && (board.mainPort & MAIN_NMI), board.sub.nmi |= !board.late && (board.subPort & SUB_NMI);
	board.late = 0;
	for (unsigned i = 0; i < 2; i++) {
		arcZ80Run(&board.cpu, &bus, arcCycles(&board.clock, asked[i]));
		board.cpu.irq |= !!(board.mainPort & MAIN_IRQ);
	}
	arcZ80Run(&board.cpu, &bus, arcCycles(&board.clock, TICKS_FRAME));
	subTo(TICKS_FRAME);
	drawTo(HEIGHT);
	struct ArcCanvas const whole = { .dots = dots, .width = WIDTH, .height = HEIGHT };
	arcCanvasShow(&whole, 0, 0, hw.colors);

	int64_t const end = arcCycles(&board.stepClock, TICKS_FRAME);
	for (unsigned i = 0; i < CHIPS; i++) {
		snTo(&board.chip[i], STEPS, end, &noises[i]);
	}
	unsigned const n = noises[0].count - 1;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	int64_t const steps = arcClockFrame(&board.stepClock, TICKS_FRAME);
	for (unsigned i = 0; i < CHIPS; i++) {
		arcStreamMix(&noises[i], sums, n);
		snFrame(&board.chip[i], steps);
	}
	arcSoundFinish(sums, n);
	arcZ80Frame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
	arcZ80Frame(&board.sub, arcClockFrame(&board.subClock, TICKS_FRAME));
}

static void mode(void) {
}

const struct ArcBoard sprcros2Board = { "Sanritsu's sprcros2", load, unload, power, frame, mode };
