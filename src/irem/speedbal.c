/* Copyright (c) Joseba Epalza, Andreas Naive
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's tecfri/speedbal.cpp (BSD-3-Clause). */

// Tecfri's pinball board of 1987: two Z80s that share some RAM, two maps, 64 sprites between them, and a YM3812. (The second Z80 also shows
// the score on a panel of digits beside the screen, which isn't here.)

#include "speedbal.h"
#include "../tiles.h"
#include "../ym3812.h"

#include <stdio.h>
#include <string.h>

enum {
	HERTZ = 20000000, CPU_HERTZ = 4000000, FM_HERTZ = 4000000,
	TICKS_FRAME = 354610,                             // 56.4 Hz, as measured; how many dots and lines there are isn't known: 256 lines as in MAME
	LINES = 256, BLANK = 240,
	BEATS = 500,                                      // the sound processor's interrupts in a second: MAME's guess
	WIDTH = 256, HEIGHT = 224, TOP = 16,
	WORK = 0x900, SHARED = 0x400, REAR = 0x200, FRONT = 0x800, PALETTE = 0x600, COLORS = PALETTE / 2,
	BODIES = 64, BODIES_AT = 0xFF00 - 0xF600,         // the sprites' list is the last page of the RAM
	IN_FRONT_REAR = 8, IN_FRONT = 9,                  // the colors whose tiles are in front of the sprites as well
};
enum Port { SWITCHES2, SWITCHES1, PLAYER1, PLAYER2, PORTS };

static struct {
	struct ArcZ80 cpu, sound;                         // the second's event: its interrupts
	struct ArcClock clock, soundClock, beat, fmClock;
	struct Ym3812 fm;
	int64_t beats;                                    // of the interrupts, in this frame
	uint8_t work[WORK + 0x100], shared[SHARED], rear[REAR], front[FRONT], palette[PALETTE], soundWork[SHARED];
	uint8_t turned;
	uint8_t late;
	uint8_t spare[6];
} board;
static struct {
	const uint32_t* port[PORTS];
	struct ArcTiles letters, tiles, bodies;
	uint16_t bodyPens[16][16], letterPens[16][16], tilePens[16][16], frontTile[16];
} hw;
static struct ArcZ80Bus bus, soundBus;
static uint16_t dots[HEIGHT * WIDTH];
static struct ArcStream notes;
static int drawn;                                     // the lines that are, since the last blank
static uint16_t const none[16] = { ARC_CLEAR, ARC_CLEAR, ARC_CLEAR, ARC_CLEAR, ARC_CLEAR, ARC_CLEAR, ARC_CLEAR, ARC_CLEAR, ARC_CLEAR, ARC_CLEAR, ARC_CLEAR,
	ARC_CLEAR, ARC_CLEAR, ARC_CLEAR, ARC_CLEAR, ARC_CLEAR };

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arcZ80Now());
}

static void soundTo(uint64_t ticks) {
	arcZ80Run(&board.sound, &soundBus, arcCycles(&board.soundClock, ticks));
}

// --- Drawing ---

static struct ArcCell rearCell(unsigned column, unsigned row) {
	const uint8_t* const v = board.rear + 2 * ((15 - column) * 16 + row);
	return (struct ArcCell) { v[0] | (v[1] & 0x30) << 4, hw.tilePens[v[1] & 15], false, false };
}

static struct ArcCell rearAgain(unsigned column, unsigned row) {
	struct ArcCell c = rearCell(column, row);
	c.pens = c.pens == hw.tilePens[IN_FRONT_REAR] ? hw.frontTile : none;
	return c;
}

static struct ArcCell frontCell(unsigned column, unsigned row) {
	const uint8_t* const v = board.front + 2 * ((31 - column) * 32 + row);
	return (struct ArcCell) { v[0] | (v[1] & 0x30) << 4, hw.letterPens[v[1] & 15], false, false };
}

static struct ArcCell frontAgain(unsigned column, unsigned row) {
	struct ArcCell c = frontCell(column, row);
	c.pens = c.pens == hw.letterPens[IN_FRONT] ? c.pens : none;
	return c;
}

static void drawTo(int end) {
	end = end < HEIGHT ? end : HEIGHT;
	if (end <= drawn) {
		return;
	}
	bool const turned = board.turned;
	struct ArcCanvas c = { .dots = dots, .width = WIDTH, .height = HEIGHT, .top = turned ? HEIGHT - end : drawn, .right = WIDTH,
		.bottom = turned ? HEIGHT - drawn : end };
	drawn = end;
	arcMap(&c, &hw.tiles, 16, 16, 0, TOP, turned, turned, rearCell);
	arcMap(&c, &hw.letters, 32, 32, 0, TOP, turned, turned, frontCell);
	for (unsigned i = 0; i < BODIES; i++) {
		const uint8_t* const s = board.work + BODIES_AT + 4 * i;
		int const x = turned ? 3 + s[3] : 243 - s[3], y = turned ? s[0] - 1 : 239 - s[0];
		if (s[2] & 0x80) {
			arcDraw(&c, &hw.bodies, s[1] | (s[2] & 0x40) << 2, hw.bodyPens[s[2] & 15], turned, turned, x, y - TOP);
		}
	}
	arcMap(&c, &hw.tiles, 16, 16, 0, TOP, turned, turned, rearAgain);
	arcMap(&c, &hw.letters, 32, 32, 0, TOP, turned, turned, frontAgain);
}

static void changes(void) {
	if (!arcMameLike) {
		drawTo((int) (nowTicks() * LINES / TICKS_FRAME) - (LINES - BLANK) - TOP);
	}
}

static void show(void) {
	struct ArcCanvas const whole = { .dots = dots, .width = WIDTH, .height = HEIGHT };
	uint32_t colors[COLORS];
	for (unsigned i = 0; i < COLORS; i++) {
		unsigned const c = (unsigned) board.palette[2 * i] << 8 | board.palette[2 * i + 1];
		colors[i] = (c >> 12) * 0x110000 | (c >> 8 & 15) * 0x1100 | (c >> 4 & 15) * 0x11;
	}
	arcCanvasShow(&whole, 0, 0, colors);
}

// --- The two Z80s' buses ---

static uint8_t nothing(uint16_t address) {
	(void) address;
	return 0;
}

static void nowhere(uint16_t address, uint8_t data) {
	(void) address, (void) data;
}

static uint8_t portIn(uint16_t port) {
	return !(port & 0xCF) ? (uint8_t) *hw.port[port >> 4 & 3] : 0;
}

static void portOut(uint16_t port, uint8_t data) {
	if ((port & 0xFF) == 0x40 && board.turned != (data >> 3 & 1)) {
		changes();
		board.turned = data >> 3 & 1;
	}
}

static void taken(void) {
	board.cpu.irq = 0;
}

static void fmTo(void) {
	ym3812To(&board.fm, arcCycles(&board.fmClock, arcTicks(&board.soundClock, arcZ80Now())), &notes);
}

static uint8_t soundIn(uint16_t port) {
	if ((port & 0xFE) != 0) {
		return 0;
	}
	fmTo();
	return ym3812Read(&board.fm, port & 1);
}

static void soundOut(uint16_t port, uint8_t data) {
	if ((port & 0xFE) == 0) {
		fmTo();
		ym3812Write(&board.fm, port & 1, data);
	}
}

static void soundTaken(void) {
	board.sound.irq = 0;
}

static void beatNext(void) {
	board.sound.event = arcCycles(&board.soundClock, arcTicks(&board.beat, board.beats + 1));
}

static void beatComes(int64_t now) {
	(void) now;
	board.sound.irq = 1;
	board.beats++;
	beatNext();
}

// --- Loading ---

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) CPU_HERTZ * arcCpuPercent / 100, board.clock.base = HERTZ;
	board.soundClock.hertz = CPU_HERTZ, board.soundClock.base = HERTZ;
	board.beat.hertz = BEATS, board.beat.base = HERTZ;
	board.fmClock.hertz = FM_HERTZ, board.fmClock.base = HERTZ;
}

static void stateLoaded(void) {
	clocksSet();
	struct ArcClock* const clocks[] = { &board.clock, &board.soundClock, &board.beat, &board.fmClock };
	for (unsigned i = 0; i < sizeof(clocks) / sizeof(clocks[0]); i++) {
		clocks[i]->rest %= clocks[i]->base;
	}
	arcZ80Loaded(&board.cpu), arcZ80Loaded(&board.sound);
	ym3812Loaded(&board.fm), arcStreamLoaded(&notes);
	board.beats = board.beats < 0 ? -1 : 0, board.turned &= 1, board.late &= 1;  // (one that was due in a frame's last cycle comes in the next)
	beatNext();
}

static void unload(void) {
	arcTilesFree(&hw.letters), arcTilesFree(&hw.tiles), arcTilesFree(&hw.bodies);
	memset(&hw, 0, sizeof(hw));
}

// musicbal's program: bits 0, 1, 2 and 7 of the first half change places and are turned over, by three of the address's lines
static void descramble(uint8_t* program) {
	static const uint8_t over[8] = { 0x05, 0x06, 0x84, 0x84, 0x00, 0x87, 0x84, 0x84 };
	static const uint8_t from[4][4] = { { 1, 0, 7, 2 }, { 2, 7, 0, 1 }, { 7, 2, 1, 0 }, { 0, 2, 1, 7 } };  // for bits 0, 1, 2 and 7
	for (unsigned i = 0; i < 0x8000; i++) {
		unsigned const x = over[(i >> 3 & 1) ^ (i >> 5 & 1) << 1 ^ (i >> 9 & 1) << 2], d = program[i];
		const uint8_t* const f = from[x & 3];
		program[i] = (uint8_t) (((d & 0x78) | (d >> f[0] & 1) | (d >> f[1] & 1) << 1 | (d >> f[2] & 1) << 2 | (d >> f[3] & 1) << 7) ^ x);
	}
}

static bool tilesLoad(void) {
	const struct ArcMemory *const letters = arcMemory("chars"), *const tiles = arcMemory("bgtiles");
	struct ArcMemory* const bodies = arcMemory("sprites");
	if (!letters || letters->size < 0x8000 || !tiles || tiles->size < 0x20000 || !bodies || bodies->size < 0x10000) {
		return false;
	}
	uint32_t const half = 0x4000 * 8;
	struct ArcLayout letter = { .width = 8, .height = 8, .planes = 4, .count = 1024, .step = 128, .plane = { half + 4, half, 4, 0 } };
	struct ArcLayout tile = { .width = 16, .height = 16, .planes = 4, .count = 1024, .step = 1024, .plane = { 0, 2, 4, 6 } };
	struct ArcLayout body = { .width = 16, .height = 16, .planes = 4, .count = 512, .step = 1024, .plane = { 0, 2, 4, 6 } };
	for (unsigned i = 0; i < 16; i++) {
		letter.x[i] = (i & 4 ? 0 : 8) + (3 - i % 4), letter.y[i] = i * 16;
		tile.x[i] = (8 - i / 2) % 8 * 8 + i % 2, tile.y[i] = i * 64;
		body.x[i] = (7 - i / 2) * 8 + 1 - i % 2, body.y[i] = i * 64;
	}
	// The lines that choose a sprite go to their ROMs the wrong way round, but the highest
	static uint8_t inOrder[0x10000];
	for (unsigned i = 0; i < 512; i++) {
		unsigned j = i & 0x100;
		for (unsigned bit = 0; bit < 8; bit++) {
			j |= (i >> bit & 1) << (7 - bit);
		}
		memcpy(inOrder + i * 128, bodies->data + j * 128, 128);
	}
	struct ArcMemory const ordered = { .data = inOrder, .size = sizeof(inOrder) };
	return arcTilesLoad(&hw.letters, letters, &letter) && arcTilesLoad(&hw.tiles, tiles, &tile) && arcTilesLoad(&hw.bodies, &ordered, &body);
}

static void busesSet(const uint8_t* program, const uint8_t* sound) {
	memset(&bus, 0, sizeof(bus)), memset(&soundBus, 0, sizeof(soundBus));
	bus.readOther = nothing, bus.writeOther = nowhere, bus.in = portIn, bus.out = portOut, bus.acknowledge = taken;
	arcZ80Map(&bus, 0x0000, 0xDBFF, program, NULL);
	arcZ80Map(&bus, 0xDC00, 0xDFFF, board.shared, board.shared);
	arcZ80Map(&bus, 0xE000, 0xE1FF, board.rear, board.rear);
	arcZ80Map(&bus, 0xE800, 0xEFFF, board.front, board.front);
	arcZ80Map(&bus, 0xF000, 0xF5FF, board.palette, board.palette);
	arcZ80Map(&bus, 0xF600, 0xFFFF, board.work, board.work);
	soundBus.readOther = nothing, soundBus.writeOther = nowhere, soundBus.in = soundIn, soundBus.out = soundOut;
	soundBus.acknowledge = soundTaken, soundBus.event = beatComes;
	arcZ80Map(&soundBus, 0x0000, 0x7FFF, sound, NULL);
	arcZ80Map(&soundBus, 0xD800, 0xDBFF, board.soundWork, board.soundWork);
	arcZ80Map(&soundBus, 0xDC00, 0xDFFF, board.shared, board.shared);
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "DSW2", "DSW1", "P1", "P2" };
	struct ArcMemory* const program = arcMemory("maincpu");
	const struct ArcMemory* const sound = arcMemory("audiocpu");
	memset(&hw, 0, sizeof(hw));
	if (!program || program->size < 0x10000 || !sound || sound->size < 0x8000 || !tilesLoad()) {
		unload();
		snprintf(problem, size, "ROMs are missing");
		return false;
	}
	if (!strcmp(arcGame.set->init, "musicbal")) {
		descramble(program->data);
	}
	for (unsigned i = 0; i < 256; i++) {
		hw.bodyPens[i >> 4][i & 15] = i & 15 ? (uint16_t) i : ARC_CLEAR;
		hw.letterPens[i >> 4][i & 15] = i & 15 ? (uint16_t) (256 + i) : ARC_CLEAR;
		hw.tilePens[i >> 4][i & 15] = (uint16_t) (512 + i);
	}
	for (unsigned i = 0; i < 16; i++) {
		hw.frontTile[i] = i == 3 || i > 7 ? hw.tilePens[IN_FRONT_REAR][i] : ARC_CLEAR;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	busesSet(program->data, sound->data);

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) HERTZ / TICKS_FRAME, arcOutput.aspect = 4.0 / 3.0, arcOutput.soundRate = (double) FM_HERTZ / YM3812_SAMPLE;
	arcWork = arcWatched[0] = (struct ArcWork) { board.work, sizeof(board.work), 0xF600 };
	arcWatched[1] = (struct ArcWork) { board.shared, SHARED, 0xDC00 };
	arcWatched[2] = (struct ArcWork) { board.rear, REAR, 0xE000 };
	arcWatched[3] = (struct ArcWork) { board.front, FRONT, 0xE800 };
	arcWatched[4] = (struct ArcWork) { board.palette, PALETTE, 0xF000 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&notes);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	arcZ80Power(&board.cpu), arcZ80Power(&board.sound);
	board.cpu.event = INT64_MAX, board.cpu.vector = board.sound.vector = 0xFF;
	ym3812Power(&board.fm);
	arcStreamSet(&notes, arcOutput.soundRate, arcOutput.soundRate, 1.0);
	beatNext();
	board.late = arcMameLike;        // (MAME's screens start at a blank that nobody is told of)
}

// From one blank's start to the next. The Z80s talk through their shared RAM, so they go on in turns
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	enum { TURNS = 128 };
	clocksSet();
	drawn = 0;
	board.cpu.irq |= !board.late;
	board.late = 0;
	for (unsigned i = 1; i <= TURNS; i++) {
		uint64_t const until = (uint64_t) TICKS_FRAME * i / TURNS;
		arcZ80Run(&board.cpu, &bus, arcCycles(&board.clock, until));
		soundTo(until);
	}
	drawTo(HEIGHT);
	show();

	ym3812To(&board.fm, arcCycles(&board.fmClock, TICKS_FRAME), &notes);
	unsigned const n = notes.count - 1;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&notes, sums, n);
	arcSoundFinish(sums, n);
	ym3812Frame(&board.fm, arcClockFrame(&board.fmClock, TICKS_FRAME));
	arcZ80Frame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
	arcZ80Frame(&board.sound, arcClockFrame(&board.soundClock, TICKS_FRAME));
	board.beats -= arcClockFrame(&board.beat, TICKS_FRAME);
	beatNext();
}

static void mode(void) {
}

const struct ArcBoard speedbalBoard = { "Tecfri's speedbal", load, unload, power, frame, mode };
