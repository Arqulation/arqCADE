/* Copyright (c) Uki
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's sanritsu/drmicro.cpp (BSD-3-Clause). */

// Another board of Sanritsu's of 1983: a Z80, two maps of tiles that stand still, the lists of whose eight sprites each are their own first
// bytes, three SN76496s, and an MSM5205 that reads its samples out of a ROM by itself.

#include "drmicro.h"
#include "../dac.h"
#include "../msm5205.h"
#include "../sn.h"
#include "../tiles.h"

#include <stdio.h>
#include <string.h>

enum {
	HERTZ = 18432000 / 3, CPU_HERTZ = 18432000 / 6,   // the board's ticks; the Z80, and the sound chips
	LINE = 400, LINES = 256, BLANK = 240, TICKS_FRAME = LINE * LINES,  // (60 Hz is a guess of MAME's)
	TICKS_NIBBLE = HERTZ / 6000,                      // (384 kHz by 64)
	STEPS = 3, CHIPS = 3,
	WIDTH = 256, HEIGHT = 224, TOP = 16,
	WORK = 0x2000, WORK2 = 0x1000, MAP = 0x800, VOICE = 0x4000, SILENT = 0x70,
};
enum Port { PLAYER1, PLAYER2, SWITCHES1, SWITCHES2, PORTS };
enum Control { ASKS = 1, TURNED = 2 };

static struct {
	struct ArcZ80 cpu;
	struct ArcClock clock, stepClock;
	struct Sn chip[CHIPS];
	struct ArcDac dac;
	struct Msm5205 voice;
	uint32_t tick;                    // when it takes its next nibble
	uint16_t place;                   // which one that is
	uint8_t nibble, quiet;            // what is at its pins, and whether it's held in reset
	uint8_t work[WORK], work2[WORK2], front[MAP], back[MAP];
	uint8_t control;
	uint8_t late;
	uint8_t spare[2];
} board;
static struct {
	const uint32_t* port[PORTS];
	const uint8_t* samples;
	struct ArcTiles tiles[2], bodies[2];
	uint32_t colors[32];
	uint16_t pens[2][64][8], clear[2][64][8];  // those of the map behind, and of the one in front
} hw;
static struct ArcZ80Bus bus;
static uint16_t dots[HEIGHT * WIDTH];
static struct ArcStream noises[CHIPS], spoken;
static int drawn;                         // the lines that are, since the last blank

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arcZ80Now());
}

// --- Drawing ---

static struct ArcCell cell(unsigned layer, unsigned at) {
	const uint8_t* const map = layer ? board.front : board.back;
	unsigned const look = map[0x400 + at];
	return (struct ArcCell) { map[at] | (look & 0xC0) << 2, (layer ? hw.clear : hw.pens)[layer][look & 15], look & 0x10, look & 0x20 };
}

static struct ArcCell backCell(unsigned column, unsigned row) {
	return cell(0, row * 32 + column);
}

static struct ArcCell frontCell(unsigned column, unsigned row) {
	return cell(1, row * 32 + column);
}

static void bodiesDraw(struct ArcCanvas* c, unsigned layer, bool turned) {
	const uint8_t* const list = layer ? board.front : board.back;
	for (const uint8_t* s = list; s < list + 32; s += 4) {
		int const x = s[3], y = ((240 - s[0]) & 255) - TOP;
		for (int left = x; left > -16; left -= x > 240 ? 256 : 512) {  // (one that leaves on the right comes in on the left)
			arcDraw(c, &hw.bodies[layer], s[1] >> 2 | (s[2] & 0xC0u), hw.clear[layer][s[2] & 15], (s[1] & 1) != turned, !(s[1] & 2) == turned,
				turned ? WIDTH - 16 - left : left, turned ? HEIGHT - 16 - y : y);
		}
	}
}

static void drawTo(int end) {
	end = end < HEIGHT ? end : HEIGHT;
	if (end <= drawn) {
		return;
	}
	bool const turned = board.control & TURNED;
	struct ArcCanvas c = { .dots = dots, .width = WIDTH, .height = HEIGHT, .left = 0, .top = turned ? HEIGHT - end : drawn, .right = WIDTH,
		.bottom = turned ? HEIGHT - drawn : end };
	drawn = end;
	arcMap(&c, &hw.tiles[0], 32, 32, 0, TOP, turned, turned, backCell);
	arcMap(&c, &hw.tiles[1], 32, 32, 0, TOP, turned, turned, frontCell);
	bodiesDraw(&c, 0, turned), bodiesDraw(&c, 1, turned);
}

// --- Sound ---

static void step(void) {  // the next nibble goes to its pins, or a certain byte ends the sample
	uint8_t const data = hw.samples[board.place >> 1];
	board.quiet = data == SILENT;
	if (!board.quiet) {
		board.nibble = board.place & 1 ? data & 15 : data >> 4;
		board.place = (board.place + 1) & (2 * VOICE - 1);
	}
}

static void voiceTo(uint64_t ticks) {
	for (; board.tick <= ticks; board.tick += TICKS_NIBBLE) {
		step();
		int level = 0;
		if (board.quiet) {
			msm5205Reset(&board.voice);
		} else {
			level = msm5205Next(&board.voice, board.nibble);
		}
		arcDacTo(&board.dac, STEPS, arcCycles(&board.stepClock, board.tick), &spoken);
		arcDacLevels(&board.dac, (int16_t) level, (int16_t) level);
	}
}

// --- The Z80's bus ---

static uint8_t nothing(uint16_t address) {
	(void) address;
	return 0;
}

static void nowhere(uint16_t address, uint8_t data) {
	(void) address, (void) data;
}

static uint8_t portIn(uint16_t port) {
	static const uint8_t which[] = { PLAYER1, PLAYER2, PORTS, SWITCHES1, SWITCHES2 };
	port &= 0xFF;
	return port < sizeof(which) && which[port] < PORTS ? (uint8_t) *hw.port[which[port]] : 0;
}

static void portOut(uint16_t port, uint8_t data) {
	port &= 0xFF;
	if (port < CHIPS) {
		snTo(&board.chip[port], STEPS, arcCycles(&board.stepClock, nowTicks()), &noises[port]);
		snWrite(&board.chip[port], data);
	} else if (port == 3) {
		voiceTo(nowTicks());
		board.place = (uint16_t) ((data & 0x3F) << 9);
		step();
	} else if (port == 4) {
		if (!arcMameLike) {
			drawTo((int) (nowTicks() / LINE) - (LINES - BLANK) - TOP);
		}
		board.control = data & (ASKS | TURNED);
	}
}

// --- Loading ---

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) CPU_HERTZ * arcCpuPercent / 100, board.clock.base = HERTZ;
	board.stepClock.hertz = CPU_HERTZ, board.stepClock.base = (uint64_t) HERTZ * SN_CLOCKS;
}

static void stateLoaded(void) {
	clocksSet();
	board.clock.rest %= board.clock.base, board.stepClock.rest %= board.stepClock.base;
	arcZ80Loaded(&board.cpu);
	for (unsigned i = 0; i < CHIPS; i++) {
		snLoaded(&board.chip[i]);
		arcStreamLoaded(&noises[i]);
	}
	arcDacLoaded(&board.dac, STEPS), msm5205Loaded(&board.voice), arcStreamLoaded(&spoken);
	board.tick = board.tick && board.tick <= TICKS_NIBBLE ? board.tick : TICKS_NIBBLE;
	board.place &= 2 * VOICE - 1;
	board.control &= ASKS | TURNED, board.late &= 1;
}

static void unload(void) {
	for (unsigned i = 0; i < 2; i++) {
		arcTilesFree(&hw.tiles[i]), arcTilesFree(&hw.bodies[i]);
	}
	memset(&hw, 0, sizeof(hw));
}

static bool tilesLoad(unsigned layer, const struct ArcMemory* from) {
	unsigned const planes = 2 + layer;
	if (!from || from->size < planes * 0x2000u) {
		return false;
	}
	struct ArcLayout tile = { .width = 8, .height = 8, .planes = (uint8_t) planes, .count = 1024, .step = 64 };
	struct ArcLayout body = { .width = 16, .height = 16, .planes = (uint8_t) planes, .count = 256, .step = 256 };
	for (unsigned i = 0; i < planes; i++) {
		tile.plane[i] = body.plane[i] = (layer ? 2 - i : i) * 0x2000 * 8;
	}
	for (unsigned i = 0; i < 16; i++) {
		tile.x[i] = 7 - (i & 7), tile.y[i] = (i & 7) * 8;
		body.x[i] = i / 8 * 64 + 7 - i % 8, body.y[i] = i / 8 * 128 + i % 8 * 8;
	}
	return arcTilesLoad(&hw.tiles[layer], from, &tile) && arcTilesLoad(&hw.bodies[layer], from, &body);
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "P1", "P2", "DSW1", "DSW2" };
	static const uint8_t three[8] = { 0x00, 0x21, 0x47, 0x68, 0x97, 0xB8, 0xDE, 0xFF }, two[4] = { 0x00, 0x52, 0xAD, 0xFF };  // (1 K, 470 and 220 ohms)
	const struct ArcMemory *const program = arcMemory("maincpu"), *const samples = arcMemory("adpcm"), *const proms = arcMemory("proms");
	memset(&hw, 0, sizeof(hw));
	if (strcmp(arcGame.set->machine, "drmicro") || !program || program->size < 0xC000 || !samples || samples->size < VOICE || !proms || proms->size < 0x220
			|| !tilesLoad(0, arcMemory("gfx1")) || !tilesLoad(1, arcMemory("gfx2"))) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	hw.samples = samples->data;
	for (unsigned i = 0; i < 32; i++) {
		unsigned const c = proms->data[i];
		hw.colors[i] = (uint32_t) three[c & 7] << 16 | (uint32_t) three[c >> 3 & 7] << 8 | two[c >> 6];
	}
	for (unsigned i = 0; i < 256; i++) {
		uint16_t const back = proms->data[0x20 + i] & 15, front = proms->data[0x120 + i] & 15;
		hw.pens[0][i >> 2][i & 3] = back, hw.clear[0][i >> 2][i & 3] = i & 3 ? back : ARC_CLEAR;
		hw.pens[1][i >> 3][i & 7] = front, hw.clear[1][i >> 3][i & 7] = i & 7 ? front : ARC_CLEAR;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}

	memset(&bus, 0, sizeof(bus));
	bus.readOther = nothing, bus.writeOther = nowhere, bus.in = portIn, bus.out = portOut;
	arcZ80Map(&bus, 0x0000, 0xBFFF, program->data, NULL);
	arcZ80Map(&bus, 0xC000, 0xDFFF, board.work, board.work);
	arcZ80Map(&bus, 0xE000, 0xE7FF, board.front, board.front);
	arcZ80Map(&bus, 0xE800, 0xEFFF, board.back, board.back);
	arcZ80Map(&bus, 0xF000, 0xFFFF, board.work2, board.work2);

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) HERTZ / TICKS_FRAME, arcOutput.aspect = 4.0 / 3.0, arcOutput.soundRate = (double) CPU_HERTZ / SN_CLOCKS / STEPS;
	arcWork = arcWatched[0] = (struct ArcWork) { board.work, WORK, 0xC000 };
	arcWatched[1] = (struct ArcWork) { board.front, MAP, 0xE000 };
	arcWatched[2] = (struct ArcWork) { board.back, MAP, 0xE800 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&noises[0]), arcStreamPart(&noises[1]), arcStreamPart(&noises[2]), arcStreamPart(&spoken);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	arcZ80Power(&board.cpu);
	board.cpu.event = INT64_MAX;
	for (unsigned i = 0; i < CHIPS; i++) {
		snPower(&board.chip[i]);
		arcStreamSet(&noises[i], arcOutput.soundRate, arcOutput.soundRate, 0.5);
	}
	arcDacPower(&board.dac), msm5205Reset(&board.voice);
	arcStreamSet(&spoken, arcOutput.soundRate, arcOutput.soundRate, 0.75 * 8);
	board.tick = TICKS_NIBBLE;
	board.late = arcMameLike;        // (MAME's screens start at a blank that nobody is told of)
}

// From one blank's start to the next
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	clocksSet();
	drawn = 0;
	board.cpu.nmi |= !board.late && (board.control & ASKS);
	board.late = 0;
	arcZ80Run(&board.cpu, &bus, arcCycles(&board.clock, TICKS_FRAME));
	drawTo(HEIGHT);
	struct ArcCanvas const whole = { .dots = dots, .width = WIDTH, .height = HEIGHT };
	arcCanvasShow(&whole, 0, 0, hw.colors);

	int64_t const end = arcCycles(&board.stepClock, TICKS_FRAME);
	voiceTo(TICKS_FRAME);
	arcDacTo(&board.dac, STEPS, end, &spoken);
	for (unsigned i = 0; i < CHIPS; i++) {
		snTo(&board.chip[i], STEPS, end, &noises[i]);
	}
	unsigned const n = noises[0].count - 1;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&spoken, sums, n);
	int64_t const steps = arcClockFrame(&board.stepClock, TICKS_FRAME);
	for (unsigned i = 0; i < CHIPS; i++) {
		arcStreamMix(&noises[i], sums, n);
		snFrame(&board.chip[i], steps);
	}
	arcDacFrame(&board.dac, steps);
	arcSoundFinish(sums, n);
	arcZ80Frame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
	board.tick -= TICKS_FRAME;
}

static void mode(void) {
}

const struct ArcBoard drmicroBoard = { "Sanritsu's drmicro", load, unload, power, frame, mode };
