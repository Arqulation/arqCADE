/* Copyright (c) Uki
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's sunelectronics/markham.cpp and sunelectronics/ikki.cpp (BSD-3-Clause). */

// Sun Electronics' boards of 1983 to 1985: two Z80s that share 2 KiB of RAM, a map whose parts scroll by themselves, sprites, and two
// SN76496s that the second Z80 plays. banbam and pettanp ask an MB8841 for a few numbers.

#include "markham.h"
#include "../sn.h"
#include "../tiles.h"

#include <stdio.h>
#include <string.h>

enum {
	HERTZ = 20000000, CPU_HERTZ = 4000000,                 // the board's ticks; the Z80s
	LINE = 320 * 4, LINES = 262, BLANK = 240, TICKS_FRAME = LINE * LINES,  // (a dot takes 4 ticks. MAME's guess, as the lines are)
	CHIPS = 2, SOUND_RATE = 62500,
	LEFT = 8, TOP = 16, WIDTH = 240, HEIGHT = 224,
	RAM = 0x800, PENS = 0x200, HOLE = 0x100, NEVER = 0xFFFF,
	WINDOW = 22 * 8,                                       // how wide the part of ikki's picture is that scrolls: from its left edge on
};
enum Kind { MARKHAM, STRNSKIL, BANBAM, IKKI };
enum Port { SWITCHES1, SWITCHES2, PLAYER1, PLAYER2, SYSTEM, PORTS };
static const struct Machine {
	char name[12];
	uint8_t kind;
	uint16_t second;                                       // the line at which the first Z80 has its other interrupt
	uint32_t chipHertz[CHIPS];
	double gain[CHIPS];
} machines[] = {
	{ "markham", MARKHAM, NEVER, { 4000000, 4000000 }, { 0.2, 1 } },
	{ "strnskil", STRNSKIL, 109, { 2000000, 4000000 }, { 0.2, 1 } },
	{ "banbam", BANBAM, 109, { 2000000, 4000000 }, { 0.2, 1 } },
	{ "ikki", IKKI, 120, { 2000000, 4000000 }, { 0.75, 0.75 } },
};

static struct {
	struct ArcZ80 cpu, sub;
	struct ArcClock clock, subClock, stepClock[CHIPS];
	struct Sn chip[CHIPS];
	uint8_t ram[RAM], video[RAM], bodies[RAM], shared[RAM];
	uint8_t scroll[2];
	uint8_t parts;                                         // which of the PROM's tables says what scrolls
	uint8_t turned;
	uint8_t second;                                        // the first Z80's last interrupt was the one in mid-picture
	uint8_t asked[2], place, answers;                      // of the MB8841: what it was told, where the next byte goes, and whether it does its work
	uint8_t late;
	uint8_t spare[2];
	uint32_t noise;                                        // for the numbers that it makes up
} board;
static struct {
	const struct Machine* machine;
	const uint32_t* port[PORTS];
	const uint8_t *parts, *guard;
	uint32_t guardSize;
	struct ArcTiles tiles, bodies;
	uint32_t colors[256];
	uint16_t pens[64][8], bodyPens[64][8];
} hw;
static struct ArcZ80Bus bus, subBus;
static uint16_t dots[HEIGHT * WIDTH], front[HEIGHT * WIDTH];
static struct ArcStream noises[CHIPS];
static int drawn;                                          // the lines that are, since the last blank

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arcZ80Now());
}

static void subTo(uint64_t ticks) {
	arcZ80Run(&board.sub, &subBus, arcCycles(&board.subClock, ticks));
}

// --- Drawing ---

static struct ArcCell cell(unsigned column, unsigned row) {
	const uint8_t* const at = board.video + 2 * (column * 32 + row);
	unsigned const bank = at[0] & (hw.machine->kind == IKKI ? 0xE0 : 0x60);
	return (struct ArcCell) { at[1] | bank << 3, hw.pens[(at[0] & 0x1F) | (at[0] & 0x80) >> 2], false, false };
}

// Part of the canvas: from the picture's left and top on, before it is turned
static struct ArcCanvas part(uint16_t* to, int left, int top, int right, int bottom) {
	bool const turned = board.turned;
	return (struct ArcCanvas) { .dots = to, .width = WIDTH, .height = HEIGHT, .left = turned ? WIDTH - right : left, .top = turned ? HEIGHT - bottom : top,
		.right = turned ? WIDTH - left : right, .bottom = turned ? HEIGHT - top : bottom };
}

static void map(int left, int top, int right, int bottom, unsigned x, unsigned y) {
	if (left < right) {
		struct ArcCanvas c = part(dots, left, top, right, bottom);
		arcMap(&c, &hw.tiles, 32, 32, LEFT + x, TOP + y, board.turned, board.turned, cell);
	}
}

static void bodiesDraw(struct ArcCanvas* c) {
	bool const turned = board.turned, tall = hw.machine->kind == IKKI;
	int const height = tall ? 32 : 16;
	for (unsigned at = tall ? 0 : 0x60; at < (tall ? RAM : 0x100); at += 4) {
		const uint8_t* const s = board.bodies + at;
		int x = tall ? s[3] : (s[3] - 2) & 255, y = tall ? (224 - s[0]) & 255 : 240 - s[0];
		x -= x > 248 ? 256 : 0, y -= tall && y > 240 ? 256 : 0;
		x -= LEFT, y -= TOP;
		arcDraw(c, &hw.bodies, tall ? (s[2] & 0x80) | s[1] >> 1 : s[1], hw.bodyPens[s[2] & 63], turned, turned, turned ? WIDTH - 16 - x : x,
			turned ? HEIGHT - height - y : y);
	}
}

// Its map has a part that scrolls both ways and one that stands still; the latter's first two columns are in front of the sprites. A dot of a
// sprite can also be a hole in those that were drawn before it.
static void ikkiDraw(int top, int bottom) {
	unsigned const x = board.scroll[1] % WINDOW, y = board.scroll[0] + 1u;
	int const edge = (int) (WINDOW - x) - LEFT;
	map(0, top, edge > 0 ? edge : 0, bottom, x, y);
	map(edge > 0 ? edge : 0, top, WINDOW - LEFT, bottom, x - WINDOW, y);
	map(WINDOW - LEFT, top, WIDTH, bottom, 0, 0);
	struct ArcCanvas c = part(front, 0, top, WIDTH, bottom);
	for (int i = c.top * WIDTH; i < c.bottom * WIDTH; i++) {
		front[i] = HOLE;
	}
	bodiesDraw(&c);
	for (int i = c.top * WIDTH; i < c.bottom * WIDTH; i++) {
		dots[i] = front[i] == HOLE ? dots[i] : front[i];
	}
	for (int column = LEFT / 8; column < (LEFT + WIDTH) / 8; column++) {
		if (hw.parts[column] == 0 || hw.parts[column] == 0x0D) {
			map(column * 8 - LEFT, top, column * 8 + 8 - LEFT, bottom, 0, 0);
		}
	}
}

static unsigned rowScroll(int row) {
	if (hw.machine->kind == MARKHAM) {
		return row < 4 ? 0 : board.scroll[row >= 16];
	}
	unsigned const what = hw.parts[board.parts * 32 + row];
	return what == 2 ? board.scroll[1] + 1u : what == 4 ? board.scroll[0] + 1u : 0;
}

static void drawTo(int end) {
	end = end < HEIGHT ? end : HEIGHT;
	if (end <= drawn) {
		return;
	}
	if (hw.machine->kind == IKKI) {
		ikkiDraw(drawn, end);
	} else {
		for (int from = drawn, to; from < end; from = to) {
			int const row = (TOP + from) / 8, next = (row + 1) * 8 - TOP;
			to = next < end ? next : end;
			map(0, from, WIDTH, to, rowScroll(row), 0);
		}
		struct ArcCanvas c = part(dots, 0, drawn, WIDTH, end);
		bodiesDraw(&c);
	}
	drawn = end;
}

static void changes(void) {
	if (!arcMameLike) {
		drawTo((int) (nowTicks() / LINE) - (LINES - BLANK) - TOP);
	}
}

// --- The MB8841 ---

// As MAME has what it answers, from what the programs do with it: the chip's own program is dumped, but not how it is wired
static uint8_t guardRead(void) {
	unsigned const command = board.asked[1] >> 4, given = board.asked[1] & 15, first = board.asked[0] & 15;
	unsigned answer = 0;
	if (!board.answers) {
		return 0xA5;
	}
	if (first != 8 && first != 5) {
		return 0xFF;
	}
	switch (command) {
	case 3:
		answer = hw.guard[(0x799 + given * 4) % hw.guardSize];
		break;
	case 4:
		answer = hw.guard[(0x7C5 + given * 4) % hw.guardSize];
		break;
	case 6:
		board.noise = board.noise * 1103515245u + 12345;
		answer = board.noise >> 16;
		break;
	case 7:
		answer = given + 1;
		break;
	case 11:
		answer = given + 3;
		break;
	}
	return (uint8_t) (command << 4 | (answer & 15));
}

static void guardWrite(uint8_t data) {
	board.answers = board.place;
	board.asked[board.place] = data;
	board.place ^= 1;
}

// --- The first Z80's bus ---

static uint8_t portRead(uint16_t address) {
	static const uint8_t markham[8] = { SWITCHES2, SWITCHES1, PLAYER1, PLAYER2, PORTS, SYSTEM, PORTS, PORTS };
	static const uint8_t later[8] = { PORTS, SWITCHES1, SWITCHES2, SYSTEM, PLAYER1, PLAYER2, PORTS, PORTS };
	unsigned const kind = hw.machine->kind, which = address < 8 ? (kind == MARKHAM ? markham : later)[address] : PORTS;
	if (address == 0 && kind != MARKHAM) {
		return (uint8_t) (board.second << (kind == IKKI));
	}
	if (address == 6 && kind == BANBAM) {
		return guardRead();
	}
	return which < PORTS ? (uint8_t) *hw.port[which] : 0;
}

static void portWrite(uint16_t address, uint8_t data) {
	unsigned const kind = hw.machine->kind;
	if (address == (kind == MARKHAM ? 0x0E : 0x08)) {
		changes();
		board.turned = data >> (kind == MARKHAM ? 0 : kind == IKKI ? 2 : 3) & 1;
		board.parts = data >> 5;
	} else if ((address & ~1) == (kind == MARKHAM ? 0x0C : 0x0A)) {
		changes();
		board.scroll[address & 1] = data;
	} else if (address == 0x0D && kind == BANBAM) {
		guardWrite(data);
	}
}

static bool isShared(uint16_t address) {
	return (address & 0xF800) == (hw.machine->kind == MARKHAM ? 0xD800 : 0xC800);
}

static uint16_t portsAt(void) {
	return hw.machine->kind == MARKHAM || hw.machine->kind == IKKI ? 0xE000 : 0xD800;
}

static uint8_t readOther(uint16_t address) {
	if (isShared(address)) {
		subTo(nowTicks());
		return board.shared[address & (RAM - 1)];
	}
	uint16_t const at = (uint16_t) (address - portsAt());
	return at < 16 ? portRead(at) : 0;
}

static void writeOther(uint16_t address, uint8_t data) {
	uint16_t const at = (uint16_t) (address - portsAt());
	if (isShared(address)) {
		subTo(nowTicks());
		board.shared[address & (RAM - 1)] = data;
	} else if (at < 16) {
		portWrite(at, data);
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

static void subWrite(uint16_t address, uint8_t data) {
	uint16_t const n = (uint16_t) (address - (hw.machine->kind == MARKHAM ? 0xC000 : 0xD801));
	if (n < CHIPS) {
		uint64_t const now = arcTicks(&board.subClock, arcZ80Now());
		snTo(&board.chip[n], hw.machine->chipHertz[n] / SN_CLOCKS / SOUND_RATE, arcCycles(&board.stepClock[n], now), &noises[n]);
		snWrite(&board.chip[n], data);
	}
}

static void subTaken(void) {
	board.sub.irq = 0;
}

// --- Loading ---

static void clocksSet(void) {
	board.clock.hertz = board.subClock.hertz = (uint64_t) CPU_HERTZ * arcCpuPercent / 100, board.clock.base = board.subClock.base = HERTZ;
	for (unsigned i = 0; i < CHIPS; i++) {
		board.stepClock[i].hertz = hw.machine->chipHertz[i], board.stepClock[i].base = (uint64_t) HERTZ * SN_CLOCKS;
	}
}

static void stateLoaded(void) {
	clocksSet();
	board.clock.rest %= HERTZ, board.subClock.rest %= HERTZ;
	arcZ80Loaded(&board.cpu), arcZ80Loaded(&board.sub);
	for (unsigned i = 0; i < CHIPS; i++) {
		board.stepClock[i].rest %= board.stepClock[i].base;
		snLoaded(&board.chip[i]);
		arcStreamLoaded(&noises[i]);
	}
	board.parts &= 7, board.turned &= 1, board.second &= 1, board.place &= 1, board.answers &= 1, board.late &= 1;
}

static void unload(void) {
	arcTilesFree(&hw.tiles), arcTilesFree(&hw.bodies);
	memset(&hw, 0, sizeof(hw));
}

static bool tilesLoad(bool ikki) {
	const struct ArcMemory *const tiles = arcMemory(ikki ? "tiles" : "gfx2"), *const bodies = arcMemory(ikki ? "sprites" : "gfx1");
	uint32_t const third = ikki ? 0x4000 : 0x2000;
	if (!tiles || tiles->size < 3 * third || !bodies || bodies->size < 3 * third) {
		return false;
	}
	struct ArcLayout tile = { .width = 8, .height = 8, .planes = 3, .count = third / 8, .step = 64, .plane = { 0, third * 8, 2 * third * 8 } };
	struct ArcLayout body = { .width = 16, .height = 16, .planes = 3, .count = 256, .step = 256, .plane = { 2 * third * 8, third * 8, 0 } };
	if (ikki) {
		body.height = 32, body.step = 512, body.plane[0] = 0, body.plane[2] = 2 * third * 8;
	}
	for (unsigned i = 0; i < 32; i++) {
		tile.x[i & 7] = 7 - (i & 7), tile.y[i & 7] = (i & 7) * 8;
		body.x[i & 15] = (i & 8) * 16 + 7 - (i & 7), body.y[i] = (i & 16) * 16 + (i & 15) * 8;
	}
	return arcTilesLoad(&hw.tiles, tiles, &tile) && arcTilesLoad(&hw.bodies, bodies, &body);
}

static void colorsLoad(const uint8_t* prom, bool ikki) {
	for (unsigned i = 0; i < 256; i++) {
		hw.colors[i] = (uint32_t) (prom[i] & 15) * 0x11 << 16 | (uint32_t) (prom[0x100 + i] & 15) * 0x11 << 8 | (prom[0x200 + i] & 15) * 0x11u;
	}
	for (unsigned i = 0; i < PENS; i++) {
		uint8_t const body = prom[0x300 + i] ^ (ikki ? 0xFF : 0);
		hw.bodyPens[i >> 3][i & 7] = body ? body : ikki && (i & 7) == 7 ? HOLE : ARC_CLEAR;
		hw.pens[i >> 3][i & 7] = prom[0x500 + i];
	}
}

static void busesSet(const uint8_t* program, const uint8_t* sub, unsigned kind) {
	memset(&bus, 0, sizeof(bus)), memset(&subBus, 0, sizeof(subBus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.in = nothing, bus.out = nowhere, bus.acknowledge = taken;
	arcZ80Map(&bus, 0x0000, kind == MARKHAM ? 0x5FFF : 0x9FFF, program, NULL);
	arcZ80Map(&bus, 0xC000, 0xC7FF, board.ram, board.ram);
	arcZ80Map(&bus, 0xD000, 0xD7FF, board.video, board.video);
	subBus.readOther = nothing, subBus.writeOther = subWrite, subBus.in = nothing, subBus.out = nowhere, subBus.acknowledge = subTaken;
	arcZ80Map(&subBus, 0x0000, kind == IKKI ? 0x1FFF : 0x5FFF, sub, NULL);
	// (When the first Z80 comes to what they share, the second has got as far)
	if (kind == MARKHAM) {
		arcZ80Map(&bus, 0xC800, 0xCFFF, board.bodies, board.bodies);
		arcZ80Map(&subBus, 0x8000, 0x87FF, board.shared, board.shared);
	} else {
		arcZ80Map(&subBus, 0xC000, 0xC7FF, board.bodies, board.bodies);
		arcZ80Map(&subBus, 0xC800, 0xCFFF, board.shared, board.shared);
	}
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "DSW1", "DSW2", "P1", "P2", "SYSTEM" };
	memset(&hw, 0, sizeof(hw));
	for (unsigned i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		hw.machine = strcmp(arcGame.set->machine, machines[i].name) ? hw.machine : &machines[i];
	}
	bool const ikki = hw.machine && hw.machine->kind == IKKI;
	const struct ArcMemory *const program = arcMemory("maincpu"), *const sub = arcMemory(ikki ? "sub" : "subcpu"), *const proms = arcMemory("proms"),
		*const parts = arcMemory(ikki ? "videoattr_proms" : "scroll_prom"), *const guard = arcMemory("prot");
	if (!hw.machine || !program || program->size < 0x10000 || !sub || sub->size < 0x10000 || !proms || proms->size < 0x700
			|| (hw.machine->kind != MARKHAM && (!parts || parts->size < 0x100)) || (hw.machine->kind == BANBAM && (!guard || !guard->size)) || !tilesLoad(ikki)) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	hw.parts = parts ? parts->data : NULL;
	hw.guard = guard ? guard->data : NULL, hw.guardSize = guard ? (uint32_t) guard->size : 0;
	colorsLoad(proms->data, ikki);
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	busesSet(program->data, sub->data, hw.machine->kind);

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) HERTZ / TICKS_FRAME, arcOutput.aspect = 4.0 / 3.0, arcOutput.soundRate = SOUND_RATE;
	arcWork = arcWatched[0] = (struct ArcWork) { board.ram, RAM, 0xC000 };
	arcWatched[1] = (struct ArcWork) { board.shared, RAM, hw.machine->kind == MARKHAM ? 0xD800 : 0xC800 };
	arcWatched[2] = (struct ArcWork) { board.video, RAM, 0xD000 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&noises[0]), arcStreamPart(&noises[1]);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	arcZ80Power(&board.cpu), arcZ80Power(&board.sub);
	board.cpu.event = board.sub.event = INT64_MAX, board.cpu.vector = board.sub.vector = 0xFF;
	for (unsigned i = 0; i < CHIPS; i++) {
		snPower(&board.chip[i]);
		arcStreamSet(&noises[i], SOUND_RATE, SOUND_RATE, hw.machine->gain[i]);
	}
	board.noise = 1;
	board.late = arcMameLike;        // (MAME's screens start at a blank that nobody is told of)
}

static uint64_t lineTicks(unsigned line) {
	return (uint64_t) (LINES - BLANK + line) * LINE;
}

// From one blank's start to the next. Each Z80 has an interrupt there; in all but markham's another in mid-picture, the second one's halfway
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	clocksSet();
	drawn = 0;
	if (!board.late) {
		board.cpu.irq = board.sub.irq = 1, board.second = 0;
	}
	board.late = 0;
	if (hw.machine->second != NEVER) {
		uint64_t const half = TICKS_FRAME / 2, second = lineTicks(hw.machine->second);
		arcZ80Run(&board.cpu, &bus, arcCycles(&board.clock, half));
		subTo(half);
		board.sub.irq = 1;
		arcZ80Run(&board.cpu, &bus, arcCycles(&board.clock, second));
		board.cpu.irq = 1, board.second = 1;
	}
	arcZ80Run(&board.cpu, &bus, arcCycles(&board.clock, TICKS_FRAME));
	subTo(TICKS_FRAME);
	drawTo(HEIGHT);
	struct ArcCanvas const whole = { .dots = dots, .width = WIDTH, .height = HEIGHT };
	arcCanvasShow(&whole, 0, 0, hw.colors);

	for (unsigned i = 0; i < CHIPS; i++) {
		snTo(&board.chip[i], hw.machine->chipHertz[i] / SN_CLOCKS / SOUND_RATE, arcCycles(&board.stepClock[i], TICKS_FRAME), &noises[i]);
	}
	unsigned const n = (noises[0].count < noises[1].count ? noises[0].count : noises[1].count) - 1;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	for (unsigned i = 0; i < CHIPS; i++) {
		arcStreamMix(&noises[i], sums, n);
		snFrame(&board.chip[i], arcClockFrame(&board.stepClock[i], TICKS_FRAME));
	}
	arcSoundFinish(sums, n);
	arcZ80Frame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
	arcZ80Frame(&board.sub, arcClockFrame(&board.subClock, TICKS_FRAME));
}

static void mode(void) {
}

const struct ArcBoard markhamBoard = { "Sun Electronics' markham, strnskil and ikki", load, unload, power, frame, mode };
