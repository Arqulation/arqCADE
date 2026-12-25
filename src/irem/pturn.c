/* Copyright (c) Tomasz Slanina, Tatsuyuki Satoh
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's jaleco/pturn.cpp (BSD-3-Clause). */

// Jaleco's pturn of 1984: two Z80s, a picture eight screens high out of a ROM of tiles behind 32 sprites of 32 dots by 32, letters over all, two
// AY-3-8910s, and a chip of Jaleco's own that the program asks for a few numbers.

#include "pturn.h"
#include "../psg.h"
#include "../tiles.h"
#include "promhue.h"

#include <stdio.h>
#include <string.h>

enum {
	LINE = 768, LINES = 256, HERTZ = 60 * LINES * LINE, TICKS_FRAME = LINE * LINES,  // (60 Hz and as many lines are a guess of MAME's)
	CPU_HERTZ = 4000000, CHIP_HERTZ = 2000000,
	BEATS = 3,                                       // the second Z80's NMIs in a frame (another guess)
	STEPS = 4, CHIPS = 2,
	WIDTH = 256, HEIGHT = 224, TOP = 16, SIZE = 256, BLANKED = 32,  // (the first lines are the blank)
	WORK = 0x800, MAP = 0x400, LIST = 0x80, SECOND_WORK = 0x400, SCENES = 0x2000,
};
enum Port { PLAYER1, PLAYER2, SYSTEM, SWITCHES2, SWITCHES1, PORTS };
enum Latch { Q_TURNED = 1, Q_NMI = 2, Q_BACK_BANK = 0x10, Q_LETTER_BANK = 0x20 };

static struct {
	struct ArcZ80 cpu, second;
	struct ArcClock clock, secondClock, stepClock;
	struct Psg psg[CHIPS];
	uint8_t work[WORK], letters[MAP], list[2 * LIST], secondWork[SECOND_WORK];
	uint8_t latch;
	uint8_t scene;                     // which of the eight screens is behind, and its colors
	uint8_t across;
	uint8_t letterColor, floor;        // the letters' colors, and what is behind everything
	uint8_t said;                      // the main processor to the second
	uint8_t asks;                      // the second wants its NMI
	uint8_t odd;                       // a byte of the second's that is RAM by itself
	uint8_t late;
	uint8_t spare[7];
} board;
static struct {
	const uint32_t* port[PORTS];
	const uint8_t* scenes;
	struct ArcTiles letters, tiles, bodies;
	uint32_t colors[256];
	uint16_t pens[32][8];
} hw;
static struct ArcZ80Bus bus, secondBus;
static struct ArcStream noises[CHIPS];
static uint16_t dots[SIZE][WIDTH];
static int drawn;                      // the lines that are, since the last blank: of those shown

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arcZ80Now());
}

// --- Drawing ---

static struct ArcCell backCell(unsigned column, unsigned row) {
	unsigned const color = board.scene & 31;                              // (what 1 stands for instead is MAME's guess)
	return (struct ArcCell) { hw.scenes[row * 32 + column] | (board.latch & Q_BACK_BANK) << 4, hw.pens[color == 1 ? 25 : color], false, false };
}

static struct ArcCell letterCell(unsigned column, unsigned row) {
	unsigned const c = board.letters[row * 32 + column];
	unsigned const high = (c & 0x90) | (c & 0x20) << 1 | (c & 0x40) >> 1;  // (two of its bits have changed places)
	return (struct ArcCell) { high | (c & 15) | (board.latch & Q_LETTER_BANK) << 3, hw.pens[board.letterColor], false, false };
}

static void bodiesDraw(struct ArcCanvas* c) {
	for (int at = LIST - 4; at >= 0; at -= 4) {
		const uint8_t* const s = &board.list[at];
		int const x = s[3] - 16, y = 240 - s[0];
		if (x || y) {
			arcDraw(c, &hw.bodies, s[1] & 0x3F, hw.pens[s[2] & 31], s[1] & 0x40, s[1] & 0x80, x, y);
		}
	}
}

// A turned picture is the same one from the other end.
static void drawTo(int end) {
	if (arcPictureSkipped) {
		return;
	}
	end = end < HEIGHT ? end : HEIGHT;
	if (end <= drawn) {
		return;
	}
	bool const turned = board.latch & Q_TURNED;
	struct ArcCanvas c = { .dots = dots[0], .width = WIDTH, .height = SIZE, .left = 0, .right = WIDTH };
	c.top = turned ? SIZE - TOP - end : TOP + drawn, c.bottom = turned ? SIZE - TOP - drawn : TOP + end;
	for (int y = c.top; y < c.bottom; y++) {
		for (int x = 0; x < WIDTH; x++) {
			dots[y][x] = board.floor;
		}
	}
	arcMap(&c, &hw.tiles, 32, 256, board.across, (board.scene >> 5) * 256u, false, false, backCell);
	bodiesDraw(&c);
	arcMap(&c, &hw.letters, 32, 32, 0, 0, false, false, letterCell);
	for (int y = drawn; y < end; y++) {
		const uint16_t* const from = dots[turned ? SIZE - 1 - TOP - y : TOP + y];
		for (int x = 0; x < WIDTH; x++) {
			arcPicture[y * WIDTH + x] = hw.colors[from[turned ? WIDTH - 1 - x : x]];
		}
	}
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

static uint8_t portsNone(unsigned port) {
	(void) port;
	return 0xFF;
}

static const struct PsgWiring wiring = { .steps = STEPS, .in = portsNone };

static uint8_t secondRead(uint16_t at) {
	return at == 0x3000 ? board.said : at == 0x4000 ? board.odd : 0;
}

static void secondWrite(uint16_t at, uint8_t data) {
	unsigned const chip = (at >> 12) - 5;
	if (chip < CHIPS && (at & 0xFFF) < 2) {
		if (at & 1) {
			psgTo(&board.psg[chip], &wiring, arcCycles(&board.stepClock, arcTicks(&board.secondClock, arcZ80Now())), &noises[chip]);
			psgWrite(&board.psg[chip], &wiring, data);
		} else {
			psgAddress(&board.psg[chip], data);
		}
	} else if (at == 0x3000) {
		board.asks = data & 1;
	} else if (at == 0x4000) {
		board.odd = data;
	}
}

// --- The main Z80's bus ---

static uint8_t nothing(uint16_t address) {
	(void) address;
	return 0;
}

static void nowhere(uint16_t address, uint8_t data) {
	(void) address, (void) data;
}

static uint8_t readOther(uint16_t at) {
	switch (at) {
	case 0xCA73: return 0xBE;             // Jaleco's chip: what the program wants to hear from it, which is all that is known
	case 0xCA74: return 0x66;
	case 0xF800: return (uint8_t) *hw.port[PLAYER1];
	case 0xF801: return (uint8_t) *hw.port[PLAYER2];
	case 0xF802: return (uint8_t) *hw.port[SYSTEM];
	case 0xF804: return (uint8_t) *hw.port[SWITCHES2];
	case 0xF805: return (uint8_t) *hw.port[SWITCHES1];
	default: return 0;
	}
}

static void set(uint8_t* what, uint8_t data) {
	if (*what != data) {
		changes();
		*what = data;
	}
}

static void writeOther(uint16_t at, uint8_t data) {
	if (at >= 0xE000 && at < 0xE400) {
		set(&board.letters[at & (MAP - 1)], data);
	} else if (at >= 0xF000 && at < 0xF100) {
		set(&board.list[at & 0xFF], data);
	} else if (at >= 0xFC00 && at < 0xFC08) {
		uint8_t const bit = (uint8_t) (1 << (at & 7));
		set(&board.latch, data & 1 ? board.latch | bit : board.latch & (uint8_t) ~bit);
	} else if (at == 0xE400) {
		set(&board.letterColor, data & 31);
	} else if (at == 0xE800) {
		soundTo(nowTicks());
		board.said = data;
	} else if (at == 0xF400) {
		set(&board.scene, data);
	} else if (at == 0xF801) {
		set(&board.floor, data);
	} else if (at == 0xF803) {
		set(&board.across, data);
	}
}

// --- Loading ---

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) CPU_HERTZ * arcCpuPercent / 100, board.clock.base = HERTZ;
	board.secondClock.hertz = CPU_HERTZ, board.secondClock.base = HERTZ;
	board.stepClock.hertz = CHIP_HERTZ, board.stepClock.base = (uint64_t) HERTZ * PSG_CLOCKS;
}

static void stateLoaded(void) {
	clocksSet();
	board.clock.rest %= HERTZ, board.secondClock.rest %= HERTZ, board.stepClock.rest %= board.stepClock.base;
	arcZ80Loaded(&board.cpu), arcZ80Loaded(&board.second);
	for (unsigned i = 0; i < CHIPS; i++) {
		psgLoaded(&board.psg[i]), arcStreamLoaded(&noises[i]);
	}
	board.letterColor &= 31, board.asks &= 1, board.late &= 1;
}

static void unload(void) {
	arcTilesFree(&hw.letters), arcTilesFree(&hw.tiles), arcTilesFree(&hw.bodies);
	memset(&hw, 0, sizeof(hw));
}

static bool tilesLoad(struct ArcTiles* tiles, const char* tag, unsigned size) {
	const struct ArcMemory* const from = arcMemory(tag);
	if (!from) {
		return false;
	}
	unsigned const bytes = size * size / 8, plane = from->size / 3;
	struct ArcLayout l = { .width = (uint8_t) size, .height = (uint8_t) size, .planes = 3, .count = plane / bytes, .step = bytes * 8 };
	for (unsigned i = 0; i < 3; i++) {
		l.plane[i] = i * plane * 8;
	}
	for (unsigned i = 0; i < size; i++) {
		l.x[i] = (i & 7) + (i >> 3) * 64, l.y[i] = (i & 7) * 8 + (i >> 3) * size * 8;
	}
	return arcTilesLoad(tiles, from, &l);
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "P1", "P2", "SYSTEM", "DSW2", "DSW1" };
	const struct ArcMemory *const program = arcMemory("maincpu"), *const second = arcMemory("audiocpu"), *const proms = arcMemory("proms");
	const struct ArcMemory* const scenes = arcMemory("user1");
	memset(&hw, 0, sizeof(hw));
	bool const good = program && program->size >= 0x8000 && second && second->size >= 0x1000 && proms && proms->size >= 0x300 && scenes && scenes->size >= SCENES;
	if (!good || !tilesLoad(&hw.letters, "gfx1", 8) || !tilesLoad(&hw.tiles, "gfx2", 8) || !tilesLoad(&hw.bodies, "gfx3", 32)) {
		unload();
		snprintf(problem, size, "%s's ROMs aren't what its board needs", arcGame.set->name);
		return false;
	}
	hw.scenes = scenes->data;
	for (unsigned i = 0; i < 256; i++) {
		hw.colors[i] = promHue(proms->data, 0x100, i);
		hw.pens[i >> 3][i & 7] = i & 7 ? (uint16_t) i : (uint16_t) ARC_CLEAR;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	memset(&bus, 0, sizeof(bus)), memset(&secondBus, 0, sizeof(secondBus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.in = nothing, bus.out = nowhere;
	arcZ80Map(&bus, 0x0000, 0x7FFF, program->data, NULL);
	arcZ80Map(&bus, 0xC000, 0xC7FF, board.work, board.work);
	arcZ80Map(&bus, 0xE000, 0xE3FF, board.letters, NULL);
	arcZ80Map(&bus, 0xF000, 0xF0FF, board.list, NULL);
	secondBus.readOther = secondRead, secondBus.writeOther = secondWrite, secondBus.in = nothing, secondBus.out = nowhere;
	arcZ80Map(&secondBus, 0x0000, 0x0FFF, second->data, NULL);
	arcZ80Map(&secondBus, 0x2000, 0x23FF, board.secondWork, board.secondWork);

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT, arcOutput.frameRate = (double) HERTZ / TICKS_FRAME, arcOutput.aspect = 4.0 / 3.0;
	arcOutput.soundRate = (double) CHIP_HERTZ / PSG_CLOCKS / STEPS;
	arcWork = arcWatched[0] = (struct ArcWork) { board.work, WORK, 0xC000 };
	arcWatched[1] = (struct ArcWork) { board.letters, MAP, 0xE000 };
	arcWatched[2] = (struct ArcWork) { board.list, 2 * LIST, 0xF000 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&noises[0]), arcStreamPart(&noises[1]);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	arcZ80Power(&board.cpu), arcZ80Power(&board.second);
	board.cpu.event = board.second.event = INT64_MAX, board.cpu.vector = board.second.vector = 0xFF;
	for (unsigned i = 0; i < CHIPS; i++) {
		psgPower(&board.psg[i]);
		arcStreamSet(&noises[i], arcOutput.soundRate, arcOutput.soundRate, 0.25 * 0.5);
	}
	board.late = arcMameLike;        // (MAME's screens start at a blank that nobody is told of)
}

// From one blank's start to the next
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	clocksSet();
	drawn = 0;
	board.cpu.nmi |= (board.latch & Q_NMI) && !board.late;
	board.late = 0;
	for (unsigned i = 1; i <= BEATS; i++) {
		uint64_t const ticks = TICKS_FRAME / BEATS * i;
		arcZ80Run(&board.cpu, &bus, arcCycles(&board.clock, ticks));
		soundTo(ticks);
		board.second.nmi |= board.asks;
	}
	drawTo(HEIGHT);

	int64_t const end = arcCycles(&board.stepClock, TICKS_FRAME);
	psgTo(&board.psg[0], &wiring, end, &noises[0]), psgTo(&board.psg[1], &wiring, end, &noises[1]);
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

const struct ArcBoard pturnBoard = { "Jaleco's pturn", load, unload, power, frame, mode };
