/* Copyright (c) Jarek Burczynski
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * After MAME's valadon/tankbust.cpp (GPL-2.0+). */

// Valadon Automation's board of 1985: two Z80s, a map of 64 tiles by 32 that scrolls both ways and has roofs that hide the sprites, 64 of those, which are
// 32 dots by 32, letters over all, and two AY-3-8910s.

#include "tankbust.h"
#include "../psg.h"
#include "../tiles.h"

#include <stdio.h>
#include <string.h>

enum {
	LINE = 512, LINES = 256, HERTZ = 60 * LINES * LINE, TICKS_FRAME = LINE * LINES,  // (60 Hz and as many lines are a guess of MAME's)
	CRYSTAL = 14318181, CPU_HERTZ = CRYSTAL / 2, SOUND_HERTZ = CRYSTAL / 4, CHIP_HERTZ = CRYSTAL / 16,
	STEPS = 2, CHIPS = 2,
	WIDTH = 320, HEIGHT = 240, LEFT = 128, TOP = 8, BLANKED = 16,   // (the first lines are the blank)
	MAP = 0x800, LIST = 0x100, WORK = 0x800, COLORS = 128,
	LETTERS = 0x60, TILES = 0x20,                                    // their colors
	OVER = 0x08,                                                     // a tile's look: it hides the sprites
	NOBODY = 4,                                                      // the line of a sprite that isn't there
};
enum Port { INPUTS, SYSTEM, SWITCHES, PORTS };
enum Latch { ASKS, SOUND_IRQ, COUNTER, BANK = 7 };                   // the switches at E000 to E007

static struct {
	struct ArcZ80 cpu, second;
	struct ArcClock clock, secondClock, stepClock;
	struct Psg psg[CHIPS];
	uint8_t work[WORK], secondWork[WORK];
	uint8_t tiles[MAP], looks[MAP], letters[MAP], list[LIST];
	uint16_t across;
	uint8_t down;
	uint8_t switches[8];
	uint8_t latch;                     // what the main processor said
	uint8_t beats;                     // the second one's counter
	uint8_t changing;                  // something at E803 that must change between two reads
	uint8_t late;
	uint8_t spare;
} board;
static struct {
	const uint32_t* port[PORTS];
	uint8_t* program;
	struct ArcTiles letters, tiles, bodies;
	uint32_t colors[COLORS];
	uint16_t letterPens[4][2], tilePens[8][8], bodyPens[16];
} hw;
static struct ArcZ80Bus bus, secondBus;
static struct ArcStream noises[CHIPS];
static uint16_t dots[HEIGHT][WIDTH];
static int drawn;                      // the lines that are, since the last blank: of those shown

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arcZ80Now());
}

// --- Drawing ---

static struct ArcCell tileCell(unsigned column, unsigned row) {
	unsigned const at = row * 64 + column, look = board.looks[at];
	return (struct ArcCell) { board.tiles[at] | (look & 7) << 8, hw.tilePens[look >> 4 & 7], false, false };
}

static struct ArcCell letterCell(unsigned column, unsigned row) {
	uint8_t const letter = board.letters[row * 64 + column];
	return (struct ArcCell) { letter & 63, hw.letterPens[letter >> 6], false, false };
}

static void roofsDraw(struct ArcCanvas* c) {
	unsigned const x = board.across + (unsigned) LEFT, y = (unsigned) (c->top + TOP + board.down);
	for (int line = c->top - (int) (y & 7); line < c->bottom; line += 8) {
		for (int i = -(int) (x & 7); i < WIDTH; i += 8) {
			unsigned const column = (x + (unsigned) (i + 8)) / 8 - 1, row = (y + (unsigned) (line - c->top + 8)) / 8 - 1;
			struct ArcCell const cell = tileCell(column & 63, row & 31);
			if (board.looks[(row & 31) * 64 + (column & 63)] & OVER) {
				arcDraw(c, &hw.tiles, cell.tile, cell.pens, false, false, i, line);
			}
		}
	}
}

static void bodiesDraw(struct ArcCanvas* c) {
	for (const uint8_t* s = board.list; s < board.list + LIST; s += 4) {
		if (s[1] != NOBODY) {
			arcDraw(c, &hw.bodies, s[0] & 0x3F, hw.bodyPens, s[0] & 0x80, s[0] & 0x40, (s[2] & 1) * 256 + s[3] - 7 - LEFT, 226 - s[1] - TOP);
		}
	}
}

static void drawTo(int end) {
	end = end < HEIGHT ? end : HEIGHT;
	if (end <= drawn) {
		return;
	}
	struct ArcCanvas c = { .dots = dots[0], .width = WIDTH, .height = HEIGHT, .left = 0, .top = drawn, .right = WIDTH, .bottom = end };
	arcMap(&c, &hw.tiles, 64, 32, board.across + (unsigned) LEFT, board.down + (unsigned) TOP, false, false, tileCell);
	bodiesDraw(&c);
	roofsDraw(&c);
	arcMap(&c, &hw.letters, 64, 32, LEFT, TOP, false, false, letterCell);
	drawn = end;
}

// Before something changes that the picture is made of: what the screen has shown is drawn.
static void changes(void) {
	if (!arcMameLike) {
		drawTo((int) (nowTicks() / LINE) - BLANKED);
	}
}

// --- Sound ---

static void soundTo(uint64_t ticks) {
	arcZ80Run(&board.second, &secondBus, arcCycles(&board.secondClock, ticks));
}

// The first chip's ports: what the main processor said, and a counter. (Nobody has seen what that counts: here it is, as in MAME, how often it's asked.)
static uint8_t firstPins(unsigned port) {
	return port ? ++board.beats : board.latch;
}

static uint8_t secondPins(unsigned port) {
	(void) port;
	return 0xFF;
}

static const struct PsgWiring wiring[CHIPS] = { { .steps = STEPS, .in = firstPins }, { .steps = STEPS, .in = secondPins } };

static uint8_t secondIn(uint16_t port) {
	port &= 0xFF;
	return port == 0xC0 ? psgRead(&board.psg[0], &wiring[0]) : port == 0x30 ? psgRead(&board.psg[1], &wiring[1]) : 0;
}

static void secondOut(uint16_t port, uint8_t data) {
	port &= 0xFF;
	if (port == 0xC0 || port == 0x30) {
		psgAddress(&board.psg[port == 0x30], data);
	} else if (port == 0x40 || port == 0x10) {
		unsigned const chip = port == 0x10;
		psgTo(&board.psg[chip], &wiring[chip], arcCycles(&board.stepClock, arcTicks(&board.secondClock, arcZ80Now())), &noises[chip]);
		psgWrite(&board.psg[chip], &wiring[chip], data);
	}
}

static void secondTaken(void) {
	board.second.irq = 0;
}

// --- The main Z80's bus ---

static uint8_t nothing(uint16_t address) {
	(void) address;
	return 0;
}

static void nowhere(uint16_t address, uint8_t data) {
	(void) address, (void) data;
}

static void bankSet(void) {
	unsigned const bank = board.switches[BANK] & 1;
	arcZ80Map(&bus, 0x6000, 0x9FFF, hw.program + 0x10000 + bank * 0x4000, NULL);
	arcZ80Map(&bus, 0xA000, 0xBFFF, hw.program + 0x18000 + bank * 0x2000, NULL);
}

static uint8_t readOther(uint16_t at) {
	switch (at) {
	case 0xE000: case 0xE001: case 0xE002: case 0xE003: case 0xE004: case 0xE005: case 0xE006: case 0xE007: return board.switches[at & 7];
	case 0xE800: case 0xE801: case 0xE802: return (uint8_t) *hw.port[at & 3];
	case 0xE803: return board.changing = (uint8_t) (board.changing + 8);  // (the program waits until this is another number: MAME's guess as well)
	default: return 0;
	}
}

static void switchWrite(unsigned at, uint8_t data) {
	board.switches[at] = data;
	if (at == BANK) {
		bankSet();
	} else if (at == SOUND_IRQ && !(data & 1)) {
		soundTo(nowTicks());
		board.second.irq = 1;
	}
}

static void writeOther(uint16_t at, uint8_t data) {
	uint8_t* to = NULL;
	switch (at >> 11) {
	case 0xC000 >> 11: to = &board.tiles[at & (MAP - 1)]; break;
	case 0xC800 >> 11: to = &board.looks[at & (MAP - 1)]; break;
	case 0xD000 >> 11: to = &board.letters[at & (MAP - 1)]; break;
	case 0xD800 >> 11: to = at < 0xD900 ? &board.list[at & (LIST - 1)] : NULL; break;
	case 0xE000 >> 11:
		if (at < 0xE008) {
			switchWrite(at & 7, data);
		}
		break;
	case 0xE800 >> 11:
		if (at < 0xE803) {
			changes();
			board.down = at == 0xE800 ? data : board.down;
			board.across = at == 0xE801 ? (uint16_t) ((board.across & 0x100) | data) : at == 0xE802 ? (uint16_t) ((board.across & 0xFF) | (data & 1) << 8) : board.across;
		} else if (at == 0xE803) {
			soundTo(nowTicks());
			board.latch = data;
		}
		break;
	default: break;
	}
	if (to && *to != data) {
		changes();
		*to = data;
	}
}

static void taken(void) {
	board.cpu.irq = 0;
}

// --- Loading ---

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) CPU_HERTZ * arcCpuPercent / 100, board.clock.base = HERTZ;
	board.secondClock.hertz = SOUND_HERTZ, board.secondClock.base = HERTZ;
	board.stepClock.hertz = CHIP_HERTZ, board.stepClock.base = (uint64_t) HERTZ * PSG_CLOCKS;
}

static void stateLoaded(void) {
	clocksSet();
	board.clock.rest %= HERTZ, board.secondClock.rest %= HERTZ, board.stepClock.rest %= board.stepClock.base;
	arcZ80Loaded(&board.cpu), arcZ80Loaded(&board.second);
	for (unsigned i = 0; i < CHIPS; i++) {
		psgLoaded(&board.psg[i]), arcStreamLoaded(&noises[i]);
	}
	board.across &= 0x1FF, board.late &= 1;
	bankSet();
}

static void unload(void) {
	arcTilesFree(&hw.letters), arcTilesFree(&hw.tiles), arcTilesFree(&hw.bodies);
	memset(&hw, 0, sizeof(hw));
}

static bool tilesLoad(void) {
	const struct ArcMemory *const bodies = arcMemory("sprites"), *const tiles = arcMemory("bgtiles"), *const letters = arcMemory("txtiles");
	if (!bodies || bodies->size < 0x8000 || !tiles || tiles->size < 0xC000 || !letters || letters->size < 0x800) {
		return false;
	}
	struct ArcLayout body = { .width = 32, .height = 32, .planes = 4, .count = 64, .step = 1024 };
	struct ArcLayout tile = { .width = 8, .height = 8, .planes = 3, .count = 2048, .step = 64 };
	struct ArcLayout letter = { .width = 8, .height = 8, .planes = 1, .count = 256, .step = 64 };
	for (unsigned i = 0; i < 4; i++) {
		body.plane[i] = i * 0x2000 * 8, tile.plane[i] = i * 0x4000 * 8;
	}
	for (unsigned i = 0; i < 32; i++) {
		body.x[i] = (i & 7) + (i & 8) * 8 + (i & 16) * 16;
		body.y[i] = (7 - (i & 7) + (i & 8) * 2 + (i & 16) * 4) * 8;
	}
	for (unsigned i = 0; i < 8; i++) {
		tile.x[i] = letter.x[i] = i, tile.y[i] = (7 - i) * 8, letter.y[i] = i * 8;
	}
	return arcTilesLoad(&hw.bodies, bodies, &body) && arcTilesLoad(&hw.tiles, tiles, &tile) && arcTilesLoad(&hw.letters, letters, &letter);
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "INPUTS", "SYSTEM", "DSW" };
	static const uint8_t three[8] = { 0x00, 0x21, 0x47, 0x68, 0x97, 0xB8, 0xDE, 0xFF };  // (which bits are which color, and the resistors, are guesses)
	struct ArcMemory* const program = arcMemory("maincpu");
	const struct ArcMemory *const second = arcMemory("sub"), *const proms = arcMemory("proms");
	memset(&hw, 0, sizeof(hw));
	if (!program || program->size < 0x1C000 || !second || second->size < 0x2000 || !proms || proms->size < COLORS || !tilesLoad()) {
		unload();
		snprintf(problem, size, "%s's ROMs aren't what its board needs", arcGame.set->name);
		return false;
	}
	hw.program = program->data;
	for (unsigned i = 0; i < COLORS; i++) {
		unsigned const c = proms->data[i];
		hw.colors[i] = (uint32_t) (c >> 6) * 0x55 << 16 | (uint32_t) three[c >> 3 & 7] << 8 | three[c & 7];
	}
	for (unsigned i = 0; i < 64; i++) {  // (the lowest two bits of a color's number are the other way round)
		unsigned const color = i >> 3;
		hw.tilePens[color][i & 7] = (uint16_t) (TILES + ((color & 4) | (color >> 1 & 1) | (color & 1) << 1) * 8 + (i & 7));
	}
	for (unsigned i = 0; i < 16; i++) {
		hw.bodyPens[i] = i ? (uint16_t) i : (uint16_t) ARC_CLEAR;
	}
	for (unsigned i = 0; i < 4; i++) {
		hw.letterPens[i][0] = ARC_CLEAR, hw.letterPens[i][1] = (uint16_t) (LETTERS + ((i >> 1) | (i & 1) << 1) * 2 + 1);
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	memset(&bus, 0, sizeof(bus)), memset(&secondBus, 0, sizeof(secondBus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.in = nothing, bus.out = nowhere, bus.acknowledge = taken;
	arcZ80Map(&bus, 0x0000, 0x5FFF, hw.program, NULL);
	arcZ80Map(&bus, 0xC000, 0xC7FF, board.tiles, NULL);
	arcZ80Map(&bus, 0xC800, 0xCFFF, board.looks, NULL);
	arcZ80Map(&bus, 0xD000, 0xD7FF, board.letters, NULL);
	arcZ80Map(&bus, 0xD800, 0xD8FF, board.list, NULL);
	arcZ80Map(&bus, 0xF000, 0xF7FF, board.work, board.work);
	secondBus.readOther = nothing, secondBus.writeOther = nowhere, secondBus.in = secondIn, secondBus.out = secondOut, secondBus.acknowledge = secondTaken;
	arcZ80Map(&secondBus, 0x0000, 0x1FFF, second->data, NULL);
	arcZ80Map(&secondBus, 0x8000, 0x87FF, board.secondWork, board.secondWork);

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT, arcOutput.frameRate = (double) HERTZ / TICKS_FRAME, arcOutput.aspect = 4.0 / 3.0;
	arcOutput.soundRate = (double) CHIP_HERTZ / PSG_CLOCKS / STEPS;
	arcWork = arcWatched[0] = (struct ArcWork) { board.work, WORK, 0xF000 };
	arcWatched[1] = (struct ArcWork) { board.tiles, MAP, 0xC000 };
	arcWatched[2] = (struct ArcWork) { board.letters, MAP, 0xD000 };
	arcWatched[3] = (struct ArcWork) { board.list, LIST, 0xD800 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&noises[0]), arcStreamPart(&noises[1]);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	bankSet();
	arcZ80Power(&board.cpu), arcZ80Power(&board.second);
	board.cpu.event = board.second.event = INT64_MAX, board.cpu.vector = board.second.vector = 0xFF;
	board.changing = 0x11;
	for (unsigned i = 0; i < CHIPS; i++) {
		psgPower(&board.psg[i]);
		arcStreamSet(&noises[i], arcOutput.soundRate, arcOutput.soundRate, 0.10 * 0.5);
	}
	board.late = arcMameLike;        // (MAME's screens start at a blank that nobody is told of)
}

// From one blank's start to the next
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	clocksSet();
	drawn = 0;
	board.cpu.irq |= (board.switches[ASKS] & 1) && !board.late;
	board.late = 0;
	arcZ80Run(&board.cpu, &bus, arcCycles(&board.clock, TICKS_FRAME));
	soundTo(TICKS_FRAME);
	drawTo(HEIGHT);
	struct ArcCanvas const whole = { .dots = dots[0], .width = WIDTH, .height = HEIGHT };
	arcCanvasShow(&whole, 0, 0, hw.colors);

	int64_t const end = arcCycles(&board.stepClock, TICKS_FRAME);
	psgTo(&board.psg[0], &wiring[0], end, &noises[0]), psgTo(&board.psg[1], &wiring[1], end, &noises[1]);
	unsigned const n = noises[0].count - 1;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&noises[0], sums, n), arcStreamMix(&noises[1], sums, n);
	arcSoundFinish(sums, n);
	int64_t const steps = arcClockFrame(&board.stepClock, TICKS_FRAME);
	psgFrame(&board.psg[0], steps), psgFrame(&board.psg[1], steps);
	arcZ80Frame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
	arcZ80Frame(&board.second, arcClockFrame(&board.secondClock, TICKS_FRAME));
}

static void mode(void) {
}

const struct ArcBoard tankbustBoard = { "Valadon's tankbust", load, unload, power, frame, mode };
