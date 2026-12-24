/* Copyright (c) Mathis Rosenhauer
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's tecfri/holeland.cpp (BSD-3-Clause). */

// Tecfri's boards of 1984 and 1985: a Z80, a map, 255 sprites and two AY-3-8910s. holeland has an SP0256 that speaks, and sprites with
// twice as many dots each way as the map; crzrally a map that scrolls and a battery behind its RAM.

#include "holeland.h"
#include "../psg.h"
#include "../sp256.h"
#include "../tiles.h"
#include "promhue.h"

#include <stdio.h>
#include <string.h>

enum {
	HERTZ = 20000000, SPEECH_HERTZ = 3355700,         // the board's ticks: 4 to a dot; the speech chip, as measured
	LINE = 332 * 4, LINES = 256, BLANK = 240, TICKS_FRAME = LINE * LINES,
	CHIPS = 2, SOUND_RATE = 1250000 / PSG_CLOCKS / 4,
	WIDTH = 256, HEIGHT = 224, TOP = 16,              // (holeland's twice that)
	WORK = 0x800, MAP = 0x400, BODIES = 0x400,
};
enum Port { PLAYER1, PLAYER2, SWITCHES1, SWITCHES2, PORTS };
enum Latch { COLORS = 0x03, TURNED_X = 0x40, TURNED_Y = 0x80 };
static const struct Machine {
	char name[12];
	bool speaks;
	uint32_t hertz;
	uint16_t bodies, latch;                           // where its sprites and its latch are
	uint8_t steps[CHIPS];                             // of its AY-3-8910s, to a sample
} machines[] = {
	{ "holeland", true, 3355700, 0xF000, 0xC000, { 2, 4 } }, { "crzrally", false, 5000000, 0xE800, 0xF800, { 4, 4 } },
};

static struct {
	struct ArcZ80 cpu;                                // its event: the speech chip has taken an address, and asks for the next
	struct ArcClock clock, stepClock[CHIPS], speechClock;
	struct Psg psg[CHIPS];
	struct Sp256 speech;
	uint8_t work[WORK], video[2 * MAP], bodies[BODIES];  // the map's looks, then its codes
	uint8_t latch, scroll;
	uint8_t asks;
	uint8_t late;
	uint8_t spare[4];
} board;
static struct {
	const struct Machine* machine;
	const uint32_t* port[PORTS];
	const uint8_t* speech;
	struct ArcTiles tiles, bodies;
	uint32_t colors[256];
	uint16_t pens[64][4], clear[64][4];
	int scale;
} hw;
static struct ArcZ80Bus bus;
static uint16_t dots[4 * HEIGHT * WIDTH];
static struct ArcStream noises[CHIPS], spoken;
static int drawn;                                     // the lines that are, since the last blank

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arcZ80Now());
}

// --- Drawing ---

static struct ArcCell cell(unsigned column, unsigned row) {
	unsigned const at = hw.machine->speaks ? row * 32 + column : column * 32 + row, look = board.video[at];
	return (struct ArcCell) { board.video[MAP + at] | (look & 3) << 8, hw.pens[(board.latch & COLORS) << 4 | look >> 4], look & 4, look & 8 };
}

// Only what is in front of the sprites: holeland's tiles with the highest bit of their color, without their first pen
static struct ArcCell frontCell(unsigned column, unsigned row) {
	static const uint16_t none[4] = { ARC_CLEAR, ARC_CLEAR, ARC_CLEAR, ARC_CLEAR };
	unsigned const look = board.video[row * 32 + column];
	struct ArcCell c = cell(column, row);
	c.pens = look & 0x80 ? hw.clear[(board.latch & COLORS) << 4 | look >> 4] : none;
	return c;
}

static void bodiesDraw(struct ArcCanvas* c, bool turnX, bool turnY) {
	bool const large = hw.machine->speaks;
	int const side = hw.bodies.width;
	for (unsigned at = 3; at < BODIES - 1; at += 4) {  // (the list begins in the middle of an entry)
		const uint8_t* const s = board.bodies + at;
		unsigned const look = s[3];
		unsigned code = s[1] & 127, color = (board.latch & COLORS) << 4 | look >> 4;
		int x = s[2], y = 236 - s[0] - TOP;
		if (!large) {
			// (Bit 1: which end of the line the ones at its edges belong to)
			if (!(look & 2) && x < 0x40) {
				continue;
			}
			x -= (look & 2) && x > 0xC0 ? 256 : 0;
			code = s[1] | (look & 1) << 8, color = look >> 4 | (look & 1) << 4;
		}
		x *= hw.scale, y *= hw.scale;
		arcDraw(c, &hw.bodies, code, hw.clear[color], !(look & 4) == turnX, !(look & 8) == turnY, turnX ? c->width - side - x : x,
			turnY ? c->height - side - y : y);
	}
}

static void drawTo(int end) {
	end = end < HEIGHT ? end : HEIGHT;
	if (end <= drawn) {
		return;
	}
	bool const speaks = hw.machine->speaks, turnX = speaks && (board.latch & TURNED_X), turnY = speaks && (board.latch & TURNED_Y);
	int const from = drawn * hw.scale, to = end * hw.scale, height = HEIGHT * hw.scale;
	struct ArcCanvas c = { .dots = dots, .width = WIDTH * hw.scale, .height = height, .left = 0, .top = turnY ? height - to : from,
		.right = WIDTH * hw.scale, .bottom = turnY ? height - from : to };
	drawn = end;
	arcMap(&c, &hw.tiles, 32, 32, speaks ? 0 : board.scroll, (unsigned) (TOP * hw.scale), turnX, turnY, cell);
	bodiesDraw(&c, turnX, turnY);
	if (speaks) {
		arcMap(&c, &hw.tiles, 32, 32, 0, (unsigned) (TOP * hw.scale), turnX, turnY, frontCell);
	}
}

static void changes(void) {
	if (!arcMameLike) {
		drawTo((int) (nowTicks() / LINE) - (LINES - BLANK) - TOP);
	}
}

// --- Sound ---

// The speech chip has an address: when will it take it, so that it asks for the next? At the end of this frame it may still be at the last
static void speechPlan(void) {
	board.cpu.event = INT64_MAX;
	if (!board.asks && sp256Takes(&board.speech, hw.speech, arcCycles(&board.speechClock, TICKS_FRAME), &spoken)) {
		board.cpu.event = arcCycles(&board.clock, arcTicks(&board.speechClock, board.speech.at)) + 1;
	}
}

static void speechAsks(int64_t now) {
	(void) now;
	board.cpu.event = INT64_MAX;
	board.asks = 1, board.cpu.nmi |= 1;
}

static uint8_t playersIn(unsigned port) {
	return (uint8_t) *hw.port[port ? PLAYER2 : PLAYER1];
}

static uint8_t switchesIn(unsigned port) {
	return (uint8_t) *hw.port[port ? SWITCHES2 : SWITCHES1];
}

static struct PsgWiring wiring[CHIPS] = { { .in = playersIn }, { .in = switchesIn } };

// --- The Z80's bus ---

static uint8_t nothing(uint16_t address) {
	(void) address;
	return 0;
}

static void writeOther(uint16_t address, uint8_t data) {
	if ((address & ~7) == hw.machine->latch) {
		changes();
		uint8_t const bit = (uint8_t) (1u << (address & 7));
		board.latch = (uint8_t) (data & 1 ? board.latch | bit : board.latch & ~bit);
	} else if (hw.machine->speaks && address == 0xA000 && board.asks) {
		sp256To(&board.speech, hw.speech, arcCycles(&board.speechClock, nowTicks()), &spoken);
		sp256Address(&board.speech, data);
		board.asks = 0;
		speechPlan();
	} else if (!hw.machine->speaks && address == 0xF000) {
		changes();
		board.scroll = data;
	}
}

static uint8_t portIn(uint16_t port) {
	unsigned const n = port >> 1 & 1;
	return (port & 0xFD) == 4 ? psgRead(&board.psg[n], &wiring[n]) : 0;
}

static void portOut(uint16_t port, uint8_t data) {
	unsigned const n = port >> 1 & 1;
	if ((port & 0xFD) == 4) {
		psgAddress(&board.psg[n], data);
	} else if ((port & 0xFD) == 5) {
		psgTo(&board.psg[n], &wiring[n], arcCycles(&board.stepClock[n], nowTicks()), &noises[n]);
		psgWrite(&board.psg[n], &wiring[n], data);
	}
}

static void taken(void) {
	board.cpu.irq = 0;
}

// --- Loading ---

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) hw.machine->hertz * arcCpuPercent / 100, board.clock.base = HERTZ;
	for (unsigned i = 0; i < CHIPS; i++) {
		board.stepClock[i].hertz = (uint64_t) SOUND_RATE * wiring[i].steps * PSG_CLOCKS, board.stepClock[i].base = (uint64_t) HERTZ * PSG_CLOCKS;
	}
	board.speechClock.hertz = SPEECH_HERTZ, board.speechClock.base = (uint64_t) HERTZ * SP0256_CLOCKS_PER_SAMPLE;
}

static void stateLoaded(void) {
	clocksSet();
	board.clock.rest %= board.clock.base, board.speechClock.rest %= board.speechClock.base;
	arcZ80Loaded(&board.cpu);
	for (unsigned i = 0; i < CHIPS; i++) {
		board.stepClock[i].rest %= board.stepClock[i].base;
		psgLoaded(&board.psg[i]);
		arcStreamLoaded(&noises[i]);
	}
	sp256Loaded(&board.speech), arcStreamLoaded(&spoken);
	board.asks &= 1, board.late &= 1;
}

static void unload(void) {
	arcTilesFree(&hw.tiles), arcTilesFree(&hw.bodies);
	memset(&hw, 0, sizeof(hw));
}

static bool tilesLoad(void) {
	bool const large = hw.machine->speaks;
	const struct ArcMemory *const tiles = arcMemory("chars"), *const bodies = arcMemory("sprites");
	if (!tiles || tiles->size < 0x4000 || !bodies || bodies->size < 0x8000) {
		return false;
	}
	uint32_t const quarter = 0x2000 * 8;
	struct ArcLayout tile = { .width = large ? 16 : 8, .height = large ? 16 : 8, .planes = 2, .count = 0x400, .step = 128, .plane = { 4, 0 } };
	struct ArcLayout body = { .width = large ? 32 : 16, .height = large ? 32 : 16, .planes = 2, .count = large ? 128 : 512, .step = large ? 512 : 128,
		.plane = { large ? 4 : 0, large ? 0 : 1 } };
	for (unsigned i = 0; i < 32; i++) {
		static const uint8_t across[4] = { 0, 2, 1, 3 };
		unsigned const n = large ? i / 2 & 7 : i & 7;     // (each dot of holeland's map is two wide and two high)
		tile.x[i] = n / 4 * 8 + n % 4, tile.y[i] = n * 16;
		body.x[i] = large ? i / 4 * 8 + across[i % 4] : i / 8 * 16 + i / 4 % 2 * 8 + (3 - i % 4) * 2;
		body.y[i] = large ? i / 2 % 4 * quarter + i % 2 * 256 + i / 8 * 64 : (3 - i % 4) * quarter + i / 4 * 32;
	}
	return arcTilesLoad(&hw.tiles, tiles, &tile) && arcTilesLoad(&hw.bodies, bodies, &body);
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "IN0", "IN1", "DSW1", "DSW2" };
	const struct ArcMemory *const program = arcMemory("maincpu"), *const proms = arcMemory("proms"), *const speech = arcMemory("speech");
	memset(&hw, 0, sizeof(hw));
	for (unsigned i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		hw.machine = strcmp(arcGame.set->machine, machines[i].name) ? hw.machine : &machines[i];
	}
	if (!hw.machine || !program || program->size < 0x10000 || !proms || proms->size < 0x300 || (hw.machine->speaks && (!speech || speech->size < 0x10000))
			|| !tilesLoad()) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	bool const speaks = hw.machine->speaks;
	hw.scale = speaks ? 2 : 1, hw.speech = speaks ? speech->data : NULL;
	for (unsigned i = 0; i < 256; i++) {
		hw.colors[i] = promHue(proms->data, 0x100, i);
		hw.pens[i >> 2][i & 3] = (uint16_t) i, hw.clear[i >> 2][i & 3] = i & 3 ? (uint16_t) i : ARC_CLEAR;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	for (unsigned i = 0; i < CHIPS; i++) {
		wiring[i].steps = hw.machine->steps[i];
	}

	memset(&bus, 0, sizeof(bus));
	bus.readOther = nothing, bus.writeOther = writeOther, bus.in = portIn, bus.out = portOut, bus.acknowledge = taken, bus.event = speechAsks;
	arcZ80Map(&bus, 0x0000, speaks ? 0x7FFF : 0xBFFF, program->data, NULL);
	if (speaks) {
		arcZ80Map(&bus, 0x8000, 0x87FF, board.work, board.work);
		arcZ80Map(&bus, 0xA000, 0xBFFF, program->data + 0xA000, NULL);
	} else {
		memset(board.work, 0xFF, WORK);                // (until what its battery held comes)
		arcZ80Map(&bus, 0xC000, 0xC7FF, board.work, board.work);
		arcKept = (struct ArcKept) { board.work, WORK };
	}
	arcZ80Map(&bus, 0xE000, 0xE7FF, board.video, board.video);
	arcZ80Map(&bus, hw.machine->bodies, (uint16_t) (hw.machine->bodies + BODIES - 1), board.bodies, board.bodies);

	arcOutput.width = WIDTH * hw.scale, arcOutput.height = HEIGHT * hw.scale;
	arcOutput.frameRate = (double) HERTZ / TICKS_FRAME, arcOutput.aspect = 4.0 / 3.0, arcOutput.soundRate = SOUND_RATE;
	arcWork = arcWatched[0] = (struct ArcWork) { board.work, WORK, speaks ? 0x8000 : 0xC000 };
	arcWatched[1] = (struct ArcWork) { board.video, sizeof(board.video), 0xE000 };
	arcWatched[2] = (struct ArcWork) { board.bodies, BODIES, hw.machine->bodies };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&noises[0]), arcStreamPart(&noises[1]);
	if (speaks) {
		arcStreamPart(&spoken);
	}
	return true;
}

// --- Running ---

static void power(void) {
	uint8_t kept[WORK];
	memcpy(kept, board.work, WORK);
	memset(&board, 0, sizeof(board));
	if (!hw.machine->speaks) {
		memcpy(board.work, kept, WORK);
	}
	clocksSet();
	arcZ80Power(&board.cpu);
	board.cpu.event = INT64_MAX, board.cpu.vector = 0xFF;
	for (unsigned i = 0; i < CHIPS; i++) {
		psgPower(&board.psg[i]);
		arcStreamSet(&noises[i], SOUND_RATE, SOUND_RATE, 0.25 * 0.5);
	}
	sp256Power(&board.speech);
	arcStreamSet(&spoken, (double) SPEECH_HERTZ / SP0256_CLOCKS_PER_SAMPLE, SOUND_RATE, 1);
	board.asks = hw.machine->speaks;         // (it asks for its first address from the start, before the Z80 can see an edge)
	board.late = arcMameLike;        // (MAME's screens start at a blank that nobody is told of)
}

// From one blank's start to the next
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	clocksSet();
	drawn = 0;
	board.cpu.irq |= !board.late;
	board.late = 0;
	if (hw.machine->speaks && board.cpu.event == INT64_MAX) {
		speechPlan();
	}
	arcZ80Run(&board.cpu, &bus, arcCycles(&board.clock, TICKS_FRAME));
	drawTo(HEIGHT);
	struct ArcCanvas const whole = { .dots = dots, .width = arcOutput.width, .height = arcOutput.height };
	arcCanvasShow(&whole, 0, 0, hw.colors);

	for (unsigned i = 0; i < CHIPS; i++) {
		psgTo(&board.psg[i], &wiring[i], arcCycles(&board.stepClock[i], TICKS_FRAME), &noises[i]);
	}
	unsigned const n = (noises[0].count < noises[1].count ? noises[0].count : noises[1].count) - 1;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	if (hw.machine->speaks) {
		sp256To(&board.speech, hw.speech, arcCycles(&board.speechClock, TICKS_FRAME), &spoken);
		arcStreamMix(&spoken, sums, n);
		sp256Frame(&board.speech, arcClockFrame(&board.speechClock, TICKS_FRAME));
	}
	for (unsigned i = 0; i < CHIPS; i++) {
		arcStreamMix(&noises[i], sums, n);
		psgFrame(&board.psg[i], arcClockFrame(&board.stepClock[i], TICKS_FRAME));
	}
	arcSoundFinish(sums, n);
	arcZ80Frame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
}

static void mode(void) {
}

const struct ArcBoard holelandBoard = { "Tecfri's holeland and crzrally", load, unload, power, frame, mode };
