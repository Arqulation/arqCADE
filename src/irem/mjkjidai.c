/* Copyright (c) Nicola Salmoria
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's sanritsu/mjkjidai.cpp (BSD-3-Clause). */

// Sanritsu's mahjong board of 1986: a Z80 with a battery behind part of its RAM, a map of 64 by 32 tiles, sixteen sprites, two SN76489s,
// and an MSM5205 that reads its samples out of a ROM by itself.

#include "mjkjidai.h"
#include "../dac.h"
#include "../msm5205.h"
#include "../ppi.h"
#include "../sn.h"
#include "../tiles.h"
#include "promhue.h"

#include <stdio.h>
#include <string.h>

enum {
	HERTZ = 7680000, CPU_HERTZ = 5000000, SOUND_HERTZ = 2500000,  // the board's ticks; the Z80; the sound chips
	LINE = 500, LINES = 256, BLANK = 240, TICKS_FRAME = LINE * LINES,  // (60 Hz is a guess of MAME's)
	TICKS_NIBBLE = HERTZ / 6000,                                  // (384 kHz by 64)
	STEPS = 3, CHIPS = 2,
	LEFT = 24, TOP = 16, WIDTH = 464, HEIGHT = 224,
	WORK = 0x1000, KEPT = 0x1000, VIDEO = 0x1800, LOOKS = 0x800, INKS = 0x1000, BODIES = 32,
	BANKED = 0x8000, BANK = 0x4000, PHRASE = 0x2000, SAMPLES = 0x8000, ROWS = 5, DARK = 256,
};
enum Port { KEYS, REST = 10, SWITCHES1, SWITCHES2, SERVICE, PORTS };   // (KEYS: five rows for each player)
enum Control { ASKS = 0x01, TURNED = 0x02, SHOWN = 0x04 };             // and the bank in bits 6 and 7

static struct {
	struct ArcZ80 cpu;
	struct ArcClock clock, stepClock;
	struct Sn chip[CHIPS];
	struct ArcDac dac;
	struct Msm5205 voice;
	uint32_t tick;                    // when it takes its next nibble
	uint32_t place, end;              // which one that is, and where it stops
	struct ArcPpi keyboard, other;    // the 8255s: the keys' rows and what is beside them; the control lines and the switches
	uint8_t work[WORK], video[VIDEO]; // codes, looks and colors of the map. The sprites are in its first row, which isn't seen
	uint8_t asked;                    // the NMI line is down
	uint8_t late;
	uint8_t spare[2];
} board;
static uint8_t kept[KEPT];
static struct {
	const uint32_t* port[PORTS];
	const uint8_t *program, *samples;
	struct ArcTiles tiles, bodies;
	uint32_t colors[DARK + 1];    // (the last is the dark of a picture that isn't shown)
	uint16_t pens[32][8], clear[16][8];
} hw;
static struct ArcZ80Bus bus;
static uint16_t dots[HEIGHT * WIDTH];
static struct ArcStream noises[CHIPS], spoken;
static int drawn;                         // the lines that are, since the last blank

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arcZ80Now());
}

static unsigned control(void) {
	return arcPpiPins(&board.other, 0, 0xFF);
}

// --- Drawing ---

static struct ArcCell cell(unsigned column, unsigned row) {
	unsigned const at = row * 64 + column;
	return (struct ArcCell) { board.video[at] | (board.video[LOOKS + at] & 0x1Fu) << 8, hw.pens[board.video[INKS + at] >> 3], false, false };
}

static void drawTo(int end) {
	end = end < HEIGHT ? end : HEIGHT;
	if (end <= drawn) {
		return;
	}
	bool const turned = control() & TURNED;
	struct ArcCanvas c = { .dots = dots, .width = WIDTH, .height = HEIGHT, .left = 0, .top = turned ? HEIGHT - end : drawn, .right = WIDTH,
		.bottom = turned ? HEIGHT - drawn : end };
	drawn = end;
	if (!(control() & SHOWN)) {
		for (int i = c.top * WIDTH; i < c.bottom * WIDTH; i++) {
			dots[i] = DARK;
		}
		return;
	}
	arcMap(&c, &hw.tiles, 64, 32, LEFT, TOP, turned, turned, cell);
	for (int at = BODIES - 2; at >= 0; at -= 2) {
		const uint8_t* const s = board.video + at;
		unsigned const code = s[0] | (s[LOOKS] & 0x1Fu) << 8;
		int const x = 2 * s[LOOKS + 1] + (s[LOOKS] >> 5 & 1) + 16 - LEFT, y = 240 - s[1] + 1 - TOP;
		arcDraw(&c, &hw.bodies, code >> 2, hw.clear[s[INKS] >> 3 & 15], (code & 1) != turned, !(code & 2) == turned, turned ? WIDTH - 16 - x : x,
			turned ? HEIGHT - 16 - y : y);
	}
}

// --- Sound ---

static void voiceTo(uint64_t ticks) {
	for (; board.tick <= ticks; board.tick += TICKS_NIBBLE) {
		int level = 0;
		if (board.place >= board.end) {
			msm5205Reset(&board.voice);
		} else {
			uint8_t const data = hw.samples[board.place >> 1];
			level = msm5205Next(&board.voice, board.place & 1 ? data & 15u : data >> 4);
			board.place++;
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

// Six lines of keys for each player, of which those that are low are asked; five rows come back
static uint8_t keys(void) {
	unsigned const lines = arcPpiPins(&board.keyboard, 1, 0xFF) | (unsigned) arcPpiPins(&board.keyboard, 2, 0xFF) << 8;
	uint8_t rows = 0x3F;
	for (unsigned i = 0; i < ROWS; i++) {
		unsigned const first = ~*hw.port[KEYS + i], second = ~*hw.port[KEYS + ROWS + i];
		for (unsigned column = 0; column < 6; column++) {
			if ((first >> (5 - column) & ~lines >> (6 + column) & 1) || (second >> (5 - column) & ~lines >> column & 1)) {
				rows &= (uint8_t) ~(1u << i);
			}
		}
	}
	return rows;
}

static uint8_t portIn(uint16_t port) {
	port &= 0xFF;
	unsigned const n = port & 3;
	if (port < 4) {
		return arcPpiRead(&board.keyboard, n, n == 0 ? (uint8_t) ((*hw.port[REST] & 0xC0) | keys()) : n == 2 ? (uint8_t) *hw.port[SERVICE] : 0xFF);
	}
	return port >= 0x10 && port < 0x14 ? arcPpiRead(&board.other, n, n == 1 ? (uint8_t) *hw.port[SWITCHES1] : n == 2 ? (uint8_t) *hw.port[SWITCHES2] : 0xFF) : 0;
}

static void bankSet(void) {
	arcZ80Map(&bus, 0x8000, 0xBFFF, hw.program + BANKED + (control() >> 6) * BANK, NULL);
}

static void portOut(uint16_t port, uint8_t data) {
	port &= 0xFF;
	if (port < 4) {
		arcPpiWrite(&board.keyboard, port, data);
	} else if (port >= 0x10 && port < 0x14) {
		if (!arcMameLike) {
			drawTo((int) (nowTicks() / LINE) - (LINES - BLANK) - TOP);
		}
		arcPpiWrite(&board.other, port & 3, data);
		board.asked &= control() & ASKS;
		bankSet();
	} else if (port == 0x20 || port == 0x30) {
		unsigned const n = port >> 4 & 1;
		snTo(&board.chip[n], STEPS, arcCycles(&board.stepClock, nowTicks()), &noises[n]);
		snWrite(&board.chip[n], data);
	} else if (port == 0x40) {
		voiceTo(nowTicks());
		board.place = (data & 7u) * PHRASE, board.end = board.place + PHRASE;
	}
}

// --- Loading ---

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) CPU_HERTZ * arcCpuPercent / 100, board.clock.base = HERTZ;
	board.stepClock.hertz = SOUND_HERTZ, board.stepClock.base = (uint64_t) HERTZ * SN_CLOCKS;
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
	board.end = board.end <= 2 * SAMPLES ? board.end : 0;
	board.asked &= 1, board.late &= 1;
	bankSet();
}

static void unload(void) {
	arcTilesFree(&hw.tiles), arcTilesFree(&hw.bodies);
	memset(&hw, 0, sizeof(hw));
}

static bool tilesLoad(void) {
	const struct ArcMemory* const from = arcMemory("gfx");
	if (!from || from->size < 0x30000) {
		return false;
	}
	struct ArcLayout tile = { .width = 8, .height = 8, .planes = 3, .count = 0x2000, .step = 64, .plane = { 0, 0x80000, 0x100000 } };
	struct ArcLayout body = { .width = 16, .height = 16, .planes = 3, .count = 0x800, .step = 256, .plane = { 0, 0x80000, 0x100000 } };
	for (unsigned i = 0; i < 16; i++) {
		tile.x[i] = i & 7, tile.y[i] = (i & 7) * 8;
		body.x[i] = i / 8 * 64 + i % 8, body.y[i] = i / 8 * 128 + i % 8 * 8;
	}
	return arcTilesLoad(&hw.tiles, from, &tile) && arcTilesLoad(&hw.bodies, from, &body);
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "KEY0", "KEY1", "KEY2", "KEY3", "KEY4", "KEY5", "KEY6", "KEY7", "KEY8", "KEY9", "KEYBOARD", "DSW1", "DSW2", "IN2" };
	const struct ArcMemory *const program = arcMemory("maincpu"), *const samples = arcMemory("adpcm"), *const proms = arcMemory("proms"),
		*const first = arcMemory("nvram");
	memset(&hw, 0, sizeof(hw));
	if (strcmp(arcGame.set->machine, "mjkjidai") || !program || program->size < 0x18000 || !samples || samples->size < SAMPLES || !proms || proms->size < 0x300
			|| !tilesLoad()) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	hw.program = program->data, hw.samples = samples->data;
	for (unsigned i = 0; i < 256; i++) {
		hw.colors[i] = promHue(proms->data, 0x100, i);
		hw.pens[i >> 3][i & 7] = (uint16_t) i;
		if (i < 128) {
			hw.clear[i >> 3][i & 7] = i & 7 ? (uint16_t) i : ARC_CLEAR;
		}
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	memset(kept, 0, sizeof(kept));
	if (first) {
		memcpy(kept, first->data, first->size < KEPT ? first->size : KEPT);
	}

	memset(&bus, 0, sizeof(bus));
	bus.readOther = nothing, bus.writeOther = nowhere, bus.in = portIn, bus.out = portOut;
	arcZ80Map(&bus, 0x0000, 0x7FFF, program->data, NULL);
	arcZ80Map(&bus, 0xC000, 0xCFFF, board.work, board.work);
	arcZ80Map(&bus, 0xD000, 0xDFFF, kept, kept);
	arcZ80Map(&bus, 0xE000, 0xF7FF, board.video, board.video);

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) HERTZ / TICKS_FRAME, arcOutput.aspect = 4.0 / 3.0, arcOutput.soundRate = (double) SOUND_HERTZ / SN_CLOCKS / STEPS;
	arcWork = arcWatched[0] = (struct ArcWork) { board.work, WORK, 0xC000 };
	arcWatched[1] = (struct ArcWork) { kept, KEPT, 0xD000 };
	arcWatched[2] = (struct ArcWork) { board.video, VIDEO, 0xE000 };
	arcKept = (struct ArcKept) { kept, KEPT };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStatePart(kept, KEPT, NULL);
	arcStreamPart(&noises[0]), arcStreamPart(&noises[1]), arcStreamPart(&spoken);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	arcZ80Power(&board.cpu);
	board.cpu.event = INT64_MAX;
	arcPpiReset(&board.keyboard), arcPpiReset(&board.other);
	for (unsigned i = 0; i < CHIPS; i++) {
		snPower(&board.chip[i]);
		arcStreamSet(&noises[i], arcOutput.soundRate, arcOutput.soundRate, 0.5);
	}
	arcDacPower(&board.dac), msm5205Reset(&board.voice);
	arcStreamSet(&spoken, arcOutput.soundRate, arcOutput.soundRate, 8);
	board.tick = TICKS_NIBBLE;
	bankSet();
	board.late = arcMameLike;        // (MAME's screens start at a blank that nobody is told of)
}

// From one blank's start to the next
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	clocksSet();
	drawn = 0;
	if (!board.late && (control() & ASKS) && !board.asked) {
		board.asked = 1;
		board.cpu.nmi |= 1;
	}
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

const struct ArcBoard mjkjidaiBoard = { "Sanritsu's mjkjidai", load, unload, power, frame, mode };
