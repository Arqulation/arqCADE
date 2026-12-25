/* Copyright (c) Allard van der Bas
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's nichibutsu/wiping.cpp (BSD-3-Clause). */

// Nichibutsu's board of 1982: two Z80s that share 2 KiB of RAM and the latch of the board's switches, a map of 36 letters by 28, some of which cover the
// 64 sprites, and a custom sound chip

#include "wiping.h"
#include "wipingsound.h"
#include "../tiles.h"

#include <stdio.h>
#include <string.h>

enum {
	HERTZ = 6144000, CPU_HERTZ = 3072000,                          // a tick is a dot, a third of the crystal's
	LINE = 384, LINES = 264, BLANKED = 40, TICKS_FRAME = LINE * LINES,  // (the first lines are the blank)
	STEP = 128, SOUND_RATE = HERTZ / STEP,                         // ticks to a sample
	TIMER = HERTZ / 120,                                           // the second Z80's interrupts
	WIDTH = 288, HEIGHT = 224, COLUMNS = 36, ROWS = 28, HIDDEN = 2, BODIES = 64,
	MAP = 0x400, WORK = 0x800, COLORS = 32, PENS = 256, NONE = 0x1F,
	Q_IRQ = 1, Q_SOUND_IRQ = 2, Q_TURNED = 4, Q_SOUND_RUNS = 8,    // the latch
	COVERS = 0x80,                                                 // a letter's look: it is over the sprites
	PORTS = 8,
};

static struct {
	struct ArcZ80 cpu, second;
	struct ArcClock clock, secondClock;
	struct WipingSound chip;
	uint8_t work[WORK], tiles[MAP], looks[MAP], lists[MAP], shared[2][MAP];
	int32_t timer;                     // ticks to the second Z80's next interrupt
	uint8_t latch;
	uint8_t late;
	uint8_t spare[2];
} board;
static struct {
	const uint32_t* port[PORTS];
	const struct ArcMemory* samples;
	struct ArcTiles letters, bodies;
	uint32_t colors[COLORS];
	uint16_t letterPens[64][4], bodyPens[64][4];
} hw;
static struct ArcZ80Bus bus, secondBus;
static struct ArcStream noise;
static uint16_t dots[HEIGHT][WIDTH];
static int drawn;                      // the lines that are, since the last blank

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arcZ80Now());
}

// --- Drawing ---

static void lettersDraw(struct ArcCanvas* c, bool covering) {
	bool const turned = board.latch & Q_TURNED;
	for (int row = c->top / 8; row * 8 < c->bottom; row++) {
		for (int column = 0; column < COLUMNS; column++) {
			unsigned const at = wideCell((unsigned) (turned ? COLUMNS - 1 - column : column), (unsigned) (turned ? ROWS - 1 - row : row) + HIDDEN);
			unsigned const look = board.looks[at];
			if (!covering || look & COVERS) {
				arcDraw(c, &hw.letters, board.tiles[at], hw.letterPens[look & 63], turned, turned, column * 8, row * 8);
			}
		}
	}
}

// (In a turned picture they are upside down, but the program puts them where they belong from left to right)
static void bodiesDraw(struct ArcCanvas* c) {
	bool const turned = board.latch & Q_TURNED;
	for (unsigned i = 0; i < BODIES; i++) {
		const uint8_t* const what = &board.lists[2 * i], *const upper = what + 0x80, *const where = what + 0x100;
		int const x = where[1] + (upper[1] & 1) * 256 - 40, y = 224 - where[0];
		unsigned const code = (what[0] & 0x3Fu) | (upper[0] & 1u) << 6;
		arcDraw(c, &hw.bodies, code, hw.bodyPens[what[1] & 63], !(what[0] & 0x80) == turned, !(what[0] & 0x40) == turned, x, turned ? 208 - y : y);
	}
}

static void drawTo(int end) {
	if (arcPictureSkipped) {
		return;
	}
	end = end < HEIGHT ? end : HEIGHT;
	if (end <= drawn) {
		return;
	}
	struct ArcCanvas c = { .dots = dots[0], .width = WIDTH, .height = HEIGHT, .left = 0, .top = drawn, .right = WIDTH, .bottom = end };
	lettersDraw(&c, false);
	bodiesDraw(&c);
	lettersDraw(&c, true);
	for (int y = drawn; y < end; y++) {
		for (int x = 0; x < WIDTH; x++) {
			arcPicture[y * WIDTH + x] = hw.colors[dots[y][x]];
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

// --- The buses ---

// The latch, which both can write to: a switch to an address
static void latchWrite(uint16_t at, uint8_t data) {
	uint8_t const bit = (uint8_t) (1 << (at & 7)), latch = data & 1 ? board.latch | bit : board.latch & (uint8_t) ~bit;
	if (latch != board.latch) {
		board.latch = latch;
		if (!(latch & Q_SOUND_RUNS) && !board.second.held) {
			arcZ80Reset(&board.second);
		}
		board.second.held = !(latch & Q_SOUND_RUNS);
	}
}

static uint8_t readOther(uint16_t at) {
	unsigned value = 0;
	for (unsigned i = 0; i < PORTS && at >= 0xA800 && at < 0xA808; i++) {
		value |= (*hw.port[i] >> (at & 7) & 1) << i;                  // (a bit of each of the switches' groups)
	}
	return (uint8_t) value;
}

static void writeOther(uint16_t at, uint8_t data) {
	uint8_t* to = NULL;
	switch (at >> 10) {
	case 0x8000 >> 10: to = &board.tiles[at & (MAP - 1)]; break;
	case 0x8400 >> 10: to = &board.looks[at & (MAP - 1)]; break;
	case 0x8800 >> 10: to = &board.lists[at & (MAP - 1)]; break;
	case 0xA000 >> 10:
		if (at < 0xA008) {
			if ((at & 7) == 2) {
				changes();
			}
			latchWrite(at, data);
		}
		break;
	default: break;
	}
	if (to && *to != data) {
		changes();
		*to = data;
	}
}

static void secondWrite(uint16_t at, uint8_t data) {
	if (at >= 0x4000 && at < 0x8000) {
		wipingSoundTo(&board.chip, (int64_t) (arcTicks(&board.secondClock, arcZ80Now()) / STEP), hw.samples, &noise);
		wipingSoundWrite(&board.chip, at & 0x3FFF, data);
	} else if (at >= 0xA000 && at < 0xA008) {
		latchWrite(at, data);
	}
}

static uint8_t nothingIn(uint16_t at) {
	(void) at;
	return 0;
}

static void nothingOut(uint16_t at, uint8_t data) {
	(void) at, (void) data;
}

static void taken(void) {
	board.cpu.irq = 0;
}

static void secondTaken(void) {
	board.second.irq = 0;
}

// --- Loading ---

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) CPU_HERTZ * arcCpuPercent / 100, board.clock.base = HERTZ;
	board.secondClock.hertz = CPU_HERTZ, board.secondClock.base = HERTZ;
}

static void stateLoaded(void) {
	clocksSet();
	board.clock.rest %= HERTZ, board.secondClock.rest %= HERTZ;
	arcZ80Loaded(&board.cpu), arcZ80Loaded(&board.second);
	wipingSoundLoaded(&board.chip), arcStreamLoaded(&noise);
	board.timer = board.timer > 0 && board.timer <= TIMER ? board.timer : TIMER;
	board.late &= 1;
}

static void unload(void) {
	arcTilesFree(&hw.letters), arcTilesFree(&hw.bodies);
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "P1", "P2", "IN2", "IN3", "IN4", "IN5", "SYSTEM", "DSW" };
	static const struct ArcLayout letter = { 8, 8, 2, 256, 128, { 0, 4 }, { 0, 1, 2, 3, 8, 9, 10, 11 }, { 0, 16, 32, 48, 64, 80, 96, 112 } };
	static const struct ArcLayout body = { 16, 16, 2, 128, 512, { 0, 4 }, { 0, 1, 2, 3, 8, 9, 10, 11, 128, 129, 130, 131, 136, 137, 138, 139 },
		{ 0, 16, 32, 48, 64, 80, 96, 112, 256, 272, 288, 304, 320, 336, 352, 368 } };
	static const struct ArcWire wires[2] = { { 3, { 1000, 470, 220 }, 470, 0 }, { 2, { 470, 220 }, 470, 0 } };
	static uint8_t levels[2][256];
	const struct ArcMemory *const program = arcMemory("maincpu"), *const second = arcMemory("audiocpu"), *const proms = arcMemory("proms");
	const struct ArcMemory *const letters = arcMemory("chars"), *const bodies = arcMemory("sprites");
	memset(&hw, 0, sizeof(hw));
	hw.samples = arcMemory("wiping:samples");
	bool const good = program && program->size >= 0x6000 && second && second->size >= 0x2000 && letters && letters->size >= 0x1000 && bodies && bodies->size >= 0x2000
		&& proms && proms->size >= COLORS + 2 * PENS && hw.samples;
	if (!good || !arcTilesLoad(&hw.letters, letters, &letter) || !arcTilesLoad(&hw.bodies, bodies, &body)) {
		unload();
		snprintf(problem, size, "%s's ROMs aren't what its board needs", arcGame.set->name);
		return false;
	}
	arcWires(wires, 2, levels);
	for (unsigned i = 0; i < COLORS; i++) {
		uint8_t const p = proms->data[i];
		hw.colors[i] = (uint32_t) levels[0][p & 7] << 16 | (uint32_t) levels[0][p >> 3 & 7] << 8 | levels[1][p >> 6];
	}
	for (unsigned i = 0; i < PENS; i++) {
		uint8_t const body16 = (uint8_t) ((proms->data[COLORS + PENS + (i ^ 3)] & 15) | 16);
		hw.letterPens[i >> 2][i & 3] = proms->data[COLORS + (i ^ 3)] & 15;
		hw.bodyPens[i >> 2][i & 3] = body16 == NONE ? (uint16_t) ARC_CLEAR : body16;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.in = nothingIn, bus.out = nothingOut, bus.acknowledge = taken;
	arcZ80Map(&bus, 0x0000, 0x5FFF, program->data, NULL);
	arcZ80Map(&bus, 0x8000, 0x83FF, board.tiles, NULL);
	arcZ80Map(&bus, 0x8400, 0x87FF, board.looks, NULL);
	arcZ80Map(&bus, 0x8800, 0x8BFF, board.lists, NULL);
	arcZ80Map(&bus, 0x9000, 0x93FF, board.shared[0], board.shared[0]);
	arcZ80Map(&bus, 0x9800, 0x9BFF, board.shared[1], board.shared[1]);
	arcZ80Map(&bus, 0xB000, 0xB7FF, board.work, board.work);
	memset(&secondBus, 0, sizeof(secondBus));
	secondBus.readOther = nothingIn, secondBus.writeOther = secondWrite, secondBus.in = nothingIn, secondBus.out = nothingOut, secondBus.acknowledge = secondTaken;
	arcZ80Map(&secondBus, 0x0000, 0x1FFF, second->data, NULL);
	arcZ80Map(&secondBus, 0x9000, 0x93FF, board.shared[0], board.shared[0]);
	arcZ80Map(&secondBus, 0x9800, 0x9BFF, board.shared[1], board.shared[1]);

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT, arcOutput.frameRate = (double) HERTZ / TICKS_FRAME, arcOutput.aspect = 4.0 / 3.0;
	arcOutput.soundRate = SOUND_RATE;
	arcWork = arcWatched[0] = (struct ArcWork) { board.work, WORK, 0xB000 };
	arcWatched[1] = (struct ArcWork) { board.tiles, MAP, 0x8000 };
	arcWatched[2] = (struct ArcWork) { board.shared[0], MAP, 0x9000 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&noise);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	arcZ80Power(&board.cpu), arcZ80Power(&board.second);
	board.cpu.event = board.second.event = INT64_MAX, board.cpu.vector = board.second.vector = 0xFF;
	board.second.held = 1;
	board.timer = TIMER;
	wipingSoundPower(&board.chip);
	arcStreamSet(&noise, SOUND_RATE, SOUND_RATE, 1.0);
	board.late = arcMameLike;        // (MAME's screens start at a blank that nobody is told of)
}

// From one blank's start to the next. The two Z80s take turns of a line, which is often enough for how they speak through the RAM they share.
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	clocksSet();
	drawn = 0;
	board.cpu.irq |= (board.latch & Q_IRQ) && !board.late;
	board.late = 0;
	for (int ticks = LINE; ticks <= TICKS_FRAME; ticks += LINE) {
		arcZ80Run(&board.cpu, &bus, arcCycles(&board.clock, (uint64_t) ticks));
		for (; board.timer <= ticks; board.timer += TIMER) {
			arcZ80Run(&board.second, &secondBus, arcCycles(&board.secondClock, (uint64_t) board.timer));
			board.second.irq |= board.latch >> 1 & 1;
		}
		arcZ80Run(&board.second, &secondBus, arcCycles(&board.secondClock, (uint64_t) ticks));
	}
	drawTo(HEIGHT);

	wipingSoundTo(&board.chip, TICKS_FRAME / STEP, hw.samples, &noise);
	unsigned const n = noise.count - 1;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&noise, sums, n);
	arcSoundFinish(sums, n);
	wipingSoundFrame(&board.chip, TICKS_FRAME / STEP);
	arcZ80Frame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
	arcZ80Frame(&board.second, arcClockFrame(&board.secondClock, TICKS_FRAME));
	board.timer -= TICKS_FRAME;
}

static void mode(void) {
}

const struct ArcBoard wipingBoard = { "Nichibutsu's wiping", load, unload, power, frame, mode };
