/* Copyright (c) Eugene Sandulenko
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's ussr/tiamc1.cpp (BSD-3-Clause). */

// Terminal's TIA-MC-1: an 8080, an 8255, one map of letters that the program draws itself, sixteen objects of 16 by 16 dots, and two 8253s, of which the
// second opens and closes the first one's counters. A later board of one piece has its letters in ROMs, and one 8253.

#include "tiamc1.h"
#include "../cpu8080.h"
#include "../dac.h"
#include "../pit8253.h"
#include "../ppi.h"
#include "../tiles.h"

#include <stdio.h>
#include <string.h>

enum {
	HERTZ = 1750000, LINE = 336 / 3, LINES = 312, TICKS_FRAME = LINE * LINES,                   // ticks: the 8080's states, three dots of the picture each
	SIDE = 256, BLANK = (LINES - SIDE) * LINE, LEFT = 4,
	RAM = 0x2000, CELLS = 0x400, LETTERS = 0x2000, OBJECTS = 16, HUES = 16, CLEAR = 15,
	DAC_TICKS = 32, SLOW = 228,                                                                 // ticks to a sample, and to a clock of the second 8253
	LEVEL = 8192,
};
enum Port { IN0, IN1, IN2, PORTS };
enum Object { OBJECT_Y, OBJECT_X, OBJECT_CODE, OBJECT_LOOK, OBJECT_PARTS };
enum Control { MAP_KEPT = 0x01, PLANE_KEPT = 0x02, SECOND_MAP = 0x80 };                         // of what the video RAM's writes go to

static struct {
	struct Arc8080 cpu;
	struct ArcPpi ppi;
	struct Pit8253 pit[2];
	struct ArcDac dac;
	int64_t at;                          // how far the 8253s have run
	uint32_t slow, quarter;              // ticks since the second one's last clock; and quarters of a clock of the later board's first counter
	uint8_t ram[RAM], map[2 * CELLS], letters[LETTERS];
	uint8_t objects[OBJECT_PARTS][OBJECTS], hues[HUES];
	uint8_t control, down, across, planes;
} board;
static struct {
	const uint32_t* port[PORTS];
	uint32_t blank;                      // the bits of the last port that are on in the picture's blank
	const uint8_t* letters;              // the later board's; NULL on the other
	struct ArcTiles objects;
	uint32_t colors[256];
} hw;
static struct Arc8080Bus bus;
static struct ArcStream said;

// --- The sound ---

static bool isOn(unsigned chip, unsigned counter) {
	return board.pit[chip].counter[counter].out;
}

static void gatesSet(void) {
	for (unsigned i = 0; i < PIT8253_COUNTERS; i++) {
		pit8253Gate(&board.pit[0], i, isOn(1, i));
	}
}

static void heard(bool high) {
	arcDacTo(&board.dac, DAC_TICKS, board.at, &said);
	arcDacLevels(&board.dac, high ? LEVEL : 0, high ? LEVEL : 0);
}

static void oneTo(int64_t tick) {        // the later board's
	while (board.at < tick) {
		int64_t const left = tick - board.at, next = pit8253Next(&board.pit[0], 2), n = next < left ? next : left;
		heard(isOn(0, 2));
		pit8253Run(&board.pit[0], 2, n);
		board.quarter += (uint32_t) n * 3;
		pit8253Run(&board.pit[0], 0, board.quarter / 4);
		board.quarter %= 4, board.at += n;
	}
	heard(isOn(0, 2));
}

static void twoTo(int64_t tick) {
	while (board.at < tick) {
		int64_t n = tick - board.at;
		n = SLOW - board.slow < n ? SLOW - board.slow : n;
		for (unsigned i = 0; i < PIT8253_COUNTERS; i++) {
			int64_t const next = pit8253Next(&board.pit[0], i);
			n = next < n ? next : n;
		}
		heard(!isOn(0, 0) && !isOn(0, 1) && isOn(0, 2));
		for (unsigned i = 0; i < PIT8253_COUNTERS; i++) {
			pit8253Run(&board.pit[0], i, n);
		}
		board.at += n, board.slow += (uint32_t) n;
		if (board.slow == SLOW) {
			board.slow = 0;
			for (unsigned i = 0; i < PIT8253_COUNTERS; i++) {
				pit8253Run(&board.pit[1], i, 1);
			}
			gatesSet();
		}
	}
	heard(!isOn(0, 0) && !isOn(0, 1) && isOn(0, 2));
}

static void soundTo(int64_t tick) {
	(hw.letters ? oneTo : twoTo)(tick);
}

static void pitWrite(unsigned chip, uint8_t port, uint8_t data) {
	soundTo(board.cpu.clock);
	pit8253Write(&board.pit[chip], port & 3, data);
	if (!hw.letters) {
		gatesSet();
	}
}

// --- The 8080's bus ---

static uint8_t readOther(uint16_t at) {
	(void) at;
	return 0;
}

static void writeOther(uint16_t at, uint8_t data) {
	if (hw.letters) {
		if (at >= 0xF000 && at < 0xF400 && !(board.control & MAP_KEPT)) {
			board.map[at & 0x3FF] = data;
		}
	} else if (at >= 0xB000 && at < 0xB800) {
		for (unsigned plane = 0; plane < 4; plane++) {
			if (!(board.control & PLANE_KEPT << plane)) {
				board.letters[plane * 0x800 + (at & 0x7FF)] = data;
			}
		}
		if (!(board.control & MAP_KEPT)) {
			board.map[at & 0x7FF] = data;
		}
	}
}

static uint8_t outside(unsigned port) {
	return (uint8_t) (*hw.port[port] ^ (port == IN2 && board.cpu.clock < BLANK ? hw.blank : 0));
}

static uint8_t in(uint8_t port) {
	if (port >= 0xD0 && port < 0xD4) {
		return arcPpiRead(&board.ppi, port & 3, port == 0xD3 ? 0xFF : outside(port & 3));
	} else if (hw.letters && port >= 0xC0 && port < 0xC4) {
		soundTo(board.cpu.clock);
		return pit8253Read(&board.pit[0], port & 3);
	}
	return 0;
}

static void out(uint8_t port, uint8_t data) {
	uint8_t const objects = hw.letters ? 0x00 : 0x40, hues = hw.letters ? 0xE0 : 0xA0;
	if (port >= objects && port < objects + 0x40) {
		board.objects[port >> 4 & 3][port & 15] = data;
	} else if ((port & 0xF0) == hues) {
		board.hues[port & 15] = data;
	} else if (port >= 0xD0 && port < 0xD4) {
		arcPpiWrite(&board.ppi, port & 3, data);
		arcCoinLocks(1, arcPpiPins(&board.ppi, 2, 0xFF) & 2 ? 0 : 1);
	} else if (port >= 0xC0 && port < 0xC4) {
		pitWrite(0, port, data);
	} else if (hw.letters) {
		switch (port) {
		case 0xF0: board.down = data; break;
		case 0xF4: board.across = data; break;
		case 0xF8: board.control = data; break;
		default: break;
		}
	} else if (port >= 0xD4 && port < 0xD8) {
		pitWrite(1, port, data);
	} else {
		switch (port) {
		case 0xBC: board.down = data; break;
		case 0xBD: board.across = data; break;
		case 0xBE: board.control = data; break;
		case 0xBF: board.planes = data; break;
		case 0xDA:
			soundTo(board.cpu.clock);
			for (unsigned i = 0; i < PIT8253_COUNTERS; i++) {
				pit8253Gate(&board.pit[1], i, data >> i & 1);
			}
			gatesSet();
			break;
		default: break;
		}
	}
}

// --- The picture ---

static void mapDraw(uint16_t* to) {
	bool const later = hw.letters;
	const uint8_t *const map = board.map + (!later && board.control & SECOND_MAP ? CELLS : 0), *const letters = later ? hw.letters : board.letters;
	unsigned const plane = later ? 0x2000 : 0x800, first = later ? (board.control >> 1) * 0x100u : 0;
	for (unsigned y = 0; y < SIDE; y++) {
		unsigned const row = (y + board.down) & 0xFF;
		for (unsigned x = 0; x < SIDE; x++) {
			unsigned const column = (x + board.across - LEFT) & 0xFF, at = first + map[row / 8 * 32 + column / 8] * 8u + row % 8;
			unsigned dot = 0;
			for (unsigned i = 0; i < 4; i++) {
				dot |= (unsigned) (letters[(at + i * plane) & (4 * plane - 1)] >> (7 - column % 8) & 1) << i;
			}
			*to++ = (uint16_t) (later ? dot : HUES + dot);
		}
	}
}

static void show(void) {
	static uint16_t dots[SIDE * SIDE];
	static uint16_t pens[16];
	uint32_t colors[2 * HUES];
	struct ArcCanvas canvas = { .dots = dots, .width = SIDE, .height = SIDE };
	unsigned const shown = (board.planes & 1) | (board.planes >> 1 & 2) | (board.planes >> 2 & 4) | (board.planes >> 3 & 8);
	arcCanvasStart(&canvas, 0);
	mapDraw(dots);
	for (unsigned i = 0; i < HUES; i++) {
		colors[i] = hw.colors[board.hues[i]], colors[HUES + i] = hw.colors[board.hues[i | shown]];
		pens[i] = i == CLEAR ? ARC_CLEAR : (uint16_t) i;
	}
	for (unsigned i = 0; i < OBJECTS; i++) {
		uint8_t const look = board.objects[OBJECT_LOOK][i];
		if (!(look & 1)) {
			arcDraw(&canvas, &hw.objects, board.objects[OBJECT_CODE][i] ^ 0xFF, pens, !(look & 8), !(look & 2), board.objects[OBJECT_X][i] ^ 0xFF, board.objects[OBJECT_Y][i] ^ 0xFF);
		}
	}
	arcCanvasShow(&canvas, 0, 0, colors);
}

// --- Loading ---

static void stateLoaded(void) {
	arc8080Loaded(&board.cpu);
	pit8253Loaded(&board.pit[0]);
	pit8253Loaded(&board.pit[1]);
	arcDacLoaded(&board.dac, DAC_TICKS);
	arcStreamLoaded(&said);
	board.slow %= SLOW, board.quarter %= 4;
	board.at = board.at < 0 || board.at > 64 ? 0 : board.at;
}

static void unload(void) {
	arcTilesFree(&hw.objects);
	memset(&hw, 0, sizeof(hw));
}

static void colorsMake(void) {           // from what the resistors and transistors give, in volts
	static const float red[8] = { 1.5937F, 1.3125F, 1.1562F, 0.8750F, 0.7187F, 0.4375F, 0.2812F, 0.0F };
	static const float green[8] = { 1.2071F, 0.9971F, 0.9259F, 0.7159F, 0.4912F, 0.2812F, 0.2100F, 0.0F }, blue[4] = { 1.3523F, 0.8750F, 0.4773F, 0.0F };
	for (unsigned i = 0; i < 256; i++) {
		unsigned const r = (unsigned) (255.0F * red[i >> 3 & 7] / red[0]), g = (unsigned) (255.0F * green[i & 7] / green[0]), b = (unsigned) (255.0F * blue[i >> 6] / blue[0]);
		hw.colors[i] = (255 - r) << 16 | (255 - g) << 8 | (255 - b);
	}
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "IN0", "IN1", "IN2" };
	struct ArcLayout object = { 16, 16, 4, 256, 128, { 0x30000, 0x20000, 0x10000, 0 }, { 0 }, { 0 } };
	struct ArcPortLine line;
	const struct ArcMemory *const program = arcMemory("maincpu"), *const letters = arcMemory("gfx2");
	bool const later = !strcmp(arcGame.set->machine, "kot");
	for (unsigned i = 0; i < 16; i++) {
		object.x[i] = (uint16_t) (i / 8 * 0x8000 + i % 8), object.y[i] = (uint16_t) (i * 8);
	}
	memset(&hw, 0, sizeof(hw));
	if (!program || program->size < (later ? 0xC000 : 0xE000) || (later && (!letters || letters->size < 0x8000)) || !arcTilesLoad(&hw.objects, arcMemory("gfx1"), &object)) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	hw.blank = arcPortLines("IN2", &line, 1) ? line.mask : 0;
	hw.letters = later ? letters->data : NULL;
	colorsMake();

	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.in = in, bus.out = out;
	arc8080Map(&bus, 0x0000, later ? 0xBFFF : 0xDFFF, program->data, NULL);
	arc8080Map(&bus, later ? 0xC000 : 0xE000, later ? 0xCFFF : 0xFFFF, board.ram, board.ram);

	arcOutput.width = SIDE, arcOutput.height = SIDE;
	arcOutput.frameRate = (double) HERTZ / TICKS_FRAME;
	arcOutput.soundRate = (double) HERTZ / DAC_TICKS;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { board.ram, later ? 0x1000 : RAM, later ? 0xC000 : 0xE000 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&said);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	arc8080Power(&board.cpu);
	arcPpiReset(&board.ppi);
	pit8253Power(&board.pit[0]);
	pit8253Power(&board.pit[1]);
	if (!hw.letters) {
		for (unsigned i = 0; i < PIT8253_COUNTERS; i++) {
			pit8253Gate(&board.pit[1], i, false);
		}
		gatesSet();
	}
	arcDacPower(&board.dac);
	// (MAME gives the later board's speaker 0.50, and its filter for speakers lets 0.546 of that through)
	arcStreamSet(&said, arcOutput.soundRate, arcOutput.soundRate, (hw.letters ? 0.50 * 0.546 : 0.30) * 32768 / LEVEL);
}

// From one blank's start to the next
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	arc8080Run(&board.cpu, &bus, TICKS_FRAME);
	show();
	soundTo(TICKS_FRAME);
	arcDacTo(&board.dac, DAC_TICKS, TICKS_FRAME, &said);
	unsigned const n = said.count - 1;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&said, sums, n);
	arcSoundFinish(sums, n);
	arcDacFrame(&board.dac, TICKS_FRAME);
	board.at -= TICKS_FRAME;
	arc8080Frame(&board.cpu, TICKS_FRAME);
}

static void mode(void) {
}

const struct ArcBoard tiamc1Board = { "Terminal's TIA-MC-1", load, unload, power, frame, mode };
