/* Copyright (c) Tatsuyuki Satoh
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's sanritsu/appoooh.cpp (BSD-3-Clause). */

// Sanritsu's boards of 1984 and 1986 that Sega sold: a Z80, in robowres an encrypted one, two maps of tiles, eight sprites from each map's
// ROMs, three SN76489As, and an MSM5205 that reads its samples out of a ROM by itself.

#include "appoooh.h"
#include "../dac.h"
#include "../msm5205.h"
#include "../sega/segacrp2.h"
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
	WORK = 0x1000, VIDEO = 0x1000, HALF = 0x8000, BANKED = 0xA000, BANK = 0x6000, SILENT = 0x70,
};
enum Port { PLAYER1, PLAYER2, SWITCHES, THIRD, PORTS };
enum Control { ASKS = 0x01, TURNED = 0x02, ORDER = 0x30, SECOND = 0x40 };  // which of maps and sprites are in front of which; the other bank
enum Layer { FRONT, BACK, LAYERS };

static struct {
	struct ArcZ80 cpu;
	struct ArcClock clock, stepClock;
	struct Sn chip[CHIPS];
	struct ArcDac dac;
	struct Msm5205 voice;
	uint32_t tick;                    // when it takes its next nibble
	uint32_t place;                   // which one that is
	uint8_t playing;
	uint8_t work[WORK], video[VIDEO]; // codes and looks of the map in front, then of the other; each map's sprites are in its first 32 bytes
	uint8_t control;
	uint8_t late;
	uint8_t spare;
} board;
static struct {
	const uint32_t* port[PORTS];
	const uint8_t *program, *samples;
	uint32_t nibbles, firstBody;
	struct ArcTiles tiles[LAYERS], bodies[LAYERS];
	uint32_t colors[32];
	uint16_t pens[LAYERS][32][8], clear[LAYERS][32][8];
	uint8_t opcodes[HALF];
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
	const uint8_t* const map = board.video + layer * 0x800;
	unsigned const look = map[0x400 + at];
	return (struct ArcCell) { map[at] | look >> 5 << 8, (layer == FRONT ? hw.clear : hw.pens)[layer][look & 15], look & 0x10, false };
}

static struct ArcCell backCell(unsigned column, unsigned row) {
	return cell(BACK, row * 32 + column);
}

static struct ArcCell frontCell(unsigned column, unsigned row) {
	return cell(FRONT, row * 32 + column);
}

static void bodiesDraw(struct ArcCanvas* c, unsigned layer, bool turned) {
	const uint8_t* const list = board.video + layer * 0x800;
	for (int at = 32 - 4; at >= 0; at -= 4) {
		const uint8_t* const s = list + at;
		int const x = s[3] - (s[3] >= 248 ? 256 : 0), y = 240 - s[0] - TOP;
		arcDraw(c, &hw.bodies[layer], hw.firstBody + (s[1] >> 2) + (s[2] >> 5) * 64u, hw.clear[layer][s[2] & 15], (s[1] & 1) != turned, turned,
			turned ? WIDTH - 16 - x : x, turned ? HEIGHT - 16 - y : y);
	}
}

static void drawTo(int end) {
	end = end < HEIGHT ? end : HEIGHT;
	if (end <= drawn) {
		return;
	}
	bool const turned = board.control & TURNED;
	unsigned const order = (board.control & ORDER) >> 4;
	struct ArcCanvas c = { .dots = dots, .width = WIDTH, .height = HEIGHT, .left = 0, .top = turned ? HEIGHT - end : drawn, .right = WIDTH,
		.bottom = turned ? HEIGHT - drawn : end };
	drawn = end;
	arcMap(&c, &hw.tiles[BACK], 32, 32, 0, TOP, turned, turned, backCell);
	if (order == 0) {
		arcMap(&c, &hw.tiles[FRONT], 32, 32, 0, TOP, turned, turned, frontCell);
	}
	bodiesDraw(&c, order == 1 ? FRONT : BACK, turned), bodiesDraw(&c, order == 1 ? BACK : FRONT, turned);
	if (order != 0) {
		arcMap(&c, &hw.tiles[FRONT], 32, 32, 0, TOP, turned, turned, frontCell);
	}
}

// --- Sound ---

static void voiceTo(uint64_t ticks) {
	for (; board.tick <= ticks; board.tick += TICKS_NIBBLE) {
		uint8_t const data = board.playing ? hw.samples[board.place >> 1 & (hw.nibbles / 2 - 1)] : SILENT;
		int level = 0;
		if (data == SILENT) {
			board.playing = 0;
			msm5205Reset(&board.voice);
		} else {
			level = msm5205Next(&board.voice, board.place & 1 ? data & 15u : data >> 4);
			board.place = (board.place + 1) & (hw.nibbles - 1);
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
	static const uint8_t which[] = { PLAYER1, PLAYER2, PORTS, SWITCHES, THIRD };
	port &= 0xFF;
	return port < sizeof(which) && which[port] < PORTS ? (uint8_t) *hw.port[which[port]] : 0;
}

static void bankSet(void) {
	arcZ80Map(&bus, 0xA000, 0xDFFF, hw.program + BANKED + (board.control & SECOND ? BANK : 0), NULL);
}

static void portOut(uint16_t port, uint8_t data) {
	port &= 0xFF;
	if (port < CHIPS) {
		snTo(&board.chip[port], STEPS, arcCycles(&board.stepClock, nowTicks()), &noises[port]);
		snWrite(&board.chip[port], data);
	} else if (port == 3) {
		voiceTo(nowTicks());
		board.place = data * 512u & (hw.nibbles - 1), board.playing = 1;
	} else if (port == 4) {
		if (!arcMameLike) {
			drawTo((int) (nowTicks() / LINE) - (LINES - BLANK) - TOP);
		}
		board.control = data;
		bankSet();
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
	board.place &= hw.nibbles - 1, board.playing &= 1, board.late &= 1;
	bankSet();
}

static void unload(void) {
	for (unsigned i = 0; i < LAYERS; i++) {
		arcTilesFree(&hw.tiles[i]), arcTilesFree(&hw.bodies[i]);
	}
	memset(&hw, 0, sizeof(hw));
}

static bool tilesLoad(unsigned layer, const struct ArcMemory* from) {
	if (!from || from->size < 0xC000) {
		return false;
	}
	uint32_t const third = from->size / 3;
	struct ArcLayout tile = { .width = 8, .height = 8, .planes = 3, .count = third / 8, .step = 64, .plane = { 2 * third * 8, third * 8, 0 } };
	struct ArcLayout body = { .width = 16, .height = 16, .planes = 3, .count = third / 32, .step = 256, .plane = { 2 * third * 8, third * 8, 0 } };
	for (unsigned i = 0; i < 16; i++) {
		tile.x[i] = 7 - (i & 7), tile.y[i] = (i & 7) * 8;
		body.x[i] = i / 8 * 64 + 7 - i % 8, body.y[i] = i / 8 * 128 + i % 8 * 8;
	}
	return arcTilesLoad(&hw.tiles[layer], from, &tile) && arcTilesLoad(&hw.bodies[layer], from, &body);
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "P1", "P2", "DSW1", "BUTTON3" };
	static const uint8_t three[8] = { 0x00, 0x21, 0x47, 0x68, 0x97, 0xB8, 0xDE, 0xFF }, two[4] = { 0x00, 0x52, 0xAD, 0xFF };  // (1 K, 470 and 220 ohms)
	struct ArcMemory* const program = arcMemory("maincpu");
	const struct ArcMemory *const samples = arcMemory("adpcm"), *const proms = arcMemory("proms");
	const char* const machine = arcGame.set->machine;
	bool const second = !strcmp(machine, "robowres"), encrypted = !strcmp(machine, "robowrese");
	memset(&hw, 0, sizeof(hw));
	if ((strcmp(machine, "appoooh") && !second && !encrypted) || !program || program->size < (second ? 0x24000u : 0x14000u) || !samples || samples->size < 0x100
			|| (samples->size & (samples->size - 1)) || !proms || proms->size < 0x220 || !tilesLoad(FRONT, arcMemory("gfx1")) || !tilesLoad(BACK, arcMemory("gfx2"))) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", machine);
		return false;
	}
	if (encrypted) {
		segacrp2Decrypt(5179, program->data, hw.opcodes);
	} else if (second) {
		memcpy(hw.opcodes, program->data + 0x1C000, HALF);  // (a copy, with a ROM of opcodes beside that of the data)
	}
	hw.program = program->data, hw.samples = samples->data, hw.nibbles = (uint32_t) samples->size * 2;
	hw.firstBody = second || encrypted ? 0x200 : 0;
	for (unsigned i = 0; i < 32; i++) {
		unsigned const c = proms->data[i];
		hw.colors[i] = (uint32_t) three[c & 7] << 16 | (uint32_t) three[c >> 3 & 7] << 8 | two[c >> 6];
	}
	for (unsigned i = 0; i < 512; i++) {
		uint16_t const color = (uint16_t) ((proms->data[0x20 + i] & 15) | (i >= 256 && !hw.firstBody ? 16 : 0));
		hw.pens[i >> 8][i >> 3 & 31][i & 7] = color, hw.clear[i >> 8][i >> 3 & 31][i & 7] = i & 7 ? color : ARC_CLEAR;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}

	memset(&bus, 0, sizeof(bus));
	bus.readOther = nothing, bus.writeOther = nowhere, bus.in = portIn, bus.out = portOut;
	arcZ80Map(&bus, 0x0000, 0x9FFF, program->data, NULL);
	for (unsigned page = 0; hw.firstBody && page < HALF >> 8; page++) {
		bus.fetch[page] = hw.opcodes + (page << 8);
	}
	arcZ80Map(&bus, 0xE000, 0xEFFF, board.work, board.work);
	arcZ80Map(&bus, 0xF000, 0xFFFF, board.video, board.video);
	bankSet();

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) HERTZ / TICKS_FRAME, arcOutput.aspect = 4.0 / 3.0, arcOutput.soundRate = (double) CPU_HERTZ / SN_CLOCKS / STEPS;
	arcWork = arcWatched[0] = (struct ArcWork) { board.work, WORK, 0xE000 };
	arcWatched[1] = (struct ArcWork) { board.video, VIDEO, 0xF000 };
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
		arcStreamSet(&noises[i], arcOutput.soundRate, arcOutput.soundRate, 0.3);
	}
	arcDacPower(&board.dac), msm5205Reset(&board.voice);
	arcStreamSet(&spoken, arcOutput.soundRate, arcOutput.soundRate, 0.5 * 8);
	board.tick = TICKS_NIBBLE;
	bankSet();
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

const struct ArcBoard appooohBoard = { "Sanritsu's appoooh and robowres", load, unload, power, frame, mode };
