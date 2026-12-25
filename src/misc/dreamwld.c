/* Copyright (c) David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's misc/dreamwld.cpp (BSD-3-Clause). */

// SemiCom's boards of 1997 to 2000 with a 68EC020: two maps whose lines move by themselves, objects whose tiles are looked up in a ROM, one or two
// MSM6295s, and an 8052 that hands out the program's interrupt routine byte by byte

#include "dreamwld.h"
#include "../cpu8051.h"
#include "../oki6295.h"
#include "../tiles.h"

#include <stdio.h>
#include <string.h>

enum {
	TICKS_FRAME = 1000 * 554, BASE_HERTZ = 57793 * 554, CPU_HERTZ = 16000000, OKI_HERTZ = 1000000, CHIPS = 2,
	WIDTH = 308, HEIGHT = 224, PROGRAM = 0x200000, RAM = 0x20000, OBJECT_RAM = 0x2000, OBJECTS = 0x1000, COLORS = 0x1000, MAP = 0x2000, CONTROL = 0x2000,
	MAP_COLORS = 0x800, REGS = 0x200, LOOKUP = 0x20000, BANKED = 0x30000, BANK = 0x10000,
	ANSWER = 800,                                  // cycles that the 68020 is kept waiting for the 8052, 50 us
	SENT = 4, TAKEN = 8,                           // bits of the 8052's port 2, low when the 68020 has written, and when it has read
};

static struct {
	struct Arc68020 cpu;
	struct Arc8051 mcu;
	struct ArcClock clock, mcuClock, okiClock;
	struct Oki6295 oki[CHIPS];
	uint16_t ram[RAM / 2], objects[OBJECT_RAM / 2], shades[COLORS], maps[2][MAP / 2];
	uint16_t control[CONTROL / 2];                 // how far each line of the two maps moves by itself, then the registers
	uint16_t shown[OBJECTS / 2];                   // the objects, as they were a blank ago
	uint8_t pins, byte, answer;                    // the 8052's port 2, its port 1, and what the 68020 reads
	uint8_t late;
	uint8_t spare[4];
} board;
static struct {
	const uint32_t *inputs, *switches;
	const uint8_t* lookup;
	struct ArcTiles tiles, objects;
	uint16_t pens[64][16];
	struct Oki6295Rom samples[CHIPS];
	unsigned chips;
} hw;
static struct Arc68020Bus bus;
static struct Arc8051Bus mcuBus;
static struct ArcStream said[CHIPS];

static uint64_t now(void) {
	return arcTicks(&board.clock, arc68020Now());
}

// --- The 8052 ---

static uint8_t mcuIn(unsigned port) {
	return port == 2 ? board.pins : 0xFF;
}

static void mcuOut(unsigned port, uint8_t data) {
	if (port == 1) {
		board.byte = data;
	} else if (port == 2) {
		board.answer = data & ~board.pins & 2 ? board.byte : board.answer;
		board.pins = data;
	}
}

static void mcuTo(uint64_t ticks) {
	arc8051Run(&board.mcu, &mcuBus, arcCycles(&board.mcuClock, ticks));
}

// --- The 68020's bus ---

static void okiTo(unsigned n, uint64_t ticks) {
	oki6295To(&board.oki[n], &hw.samples[n], arcCycles(&board.okiClock, ticks), &said[n]);
}

static uint32_t readOther(uint32_t at, uint32_t mask) {
	at &= 0xFFFFFC;
	switch (at) {
	case 0xC00000: return *hw.inputs;
	case 0xC00004: return (*hw.switches & 0xFFFF) * 0x10001;
	case 0xC00018: case 0xC00028: {
		unsigned const n = at >> 5 & 1;
		if (!(mask >> 24) || n >= hw.chips) {
			return 0;
		}
		okiTo(n, now());
		return (uint32_t) oki6295Read(&board.oki[n]) << 24;
	}
	case 0xC00030:
		mcuTo(now());
		board.pins &= (uint8_t) ~TAKEN;
		arc68020Wait(ANSWER);
		return (uint32_t) board.answer << 24;
	default: return 0;
	}
}

static void writeOther(uint32_t at, uint32_t data, uint32_t mask) {
	at &= 0xFFFFFC;
	unsigned const n = at >> 5 & 1;
	if ((at & 0xFFFFDC) == 0xC0000C && mask & 0xFF && n < hw.chips) {
		okiTo(n, now());
		board.oki[n].bank = (data & 3) * BANK;
	} else if ((at & 0xFFFFCC) == 0xC00008 && (at & 0x10) && mask >> 24 && n < hw.chips) {
		okiTo(n, now());
		oki6295Write(&board.oki[n], &hw.samples[n], (uint8_t) (data >> 24));
	} else if (at == 0xC00020) {
		mcuTo(now());
		board.pins &= (uint8_t) ~SENT;
		arc68020Wait(ANSWER);
	}
}

static void acknowledge(int level) {
	(void) level;
	board.cpu.irq = 0;
}

// --- The picture ---

static uint32_t reg(unsigned n) {
	return (uint32_t) board.control[REGS + 2 * n] << 16 | board.control[REGS + 2 * n + 1];
}

// A line of a map of 64 by 64 or 128 by 32 tiles. The first has no clear dots.
static void mapLine(unsigned n, unsigned y, uint16_t* dots) {
	uint32_t const how = reg(4 + n);
	unsigned const columns = how & 0x400 ? 128 : 64, rows = 4096 / columns, down = (y + reg(2 * n) + 32) & (rows * 16 - 1);
	unsigned across = reg(2 * n + 1) + 2 * n;
	if (how & 0x300) {                             // each line by itself, or 16 together
		across += board.control[n * 0x100 + (((y + 32) & 0xFF) >> (how & 0x200 ? 4 : 0))];
	}
	for (unsigned x = 0; x < WIDTH;) {
		unsigned at = (across + x) & (columns * 16 - 1);
		unsigned const word = board.maps[n][down / 16 * columns + at / 16], tile = (word & 0x1FFF) | (how & 0x40) << 7;
		unsigned const pens = MAP_COLORS + n * 0x400 + (word >> 13) * 16;
		const uint8_t* const line = hw.tiles.dots + tile % hw.tiles.count * 256 + (down & 15) * 16;
		for (at &= 15; at < 16 && x < WIDTH; at++, x++) {
			dots[x] = line[at] || !n ? (uint16_t) (pens | line[at]) : dots[x];
		}
	}
}

static void objectsDraw(struct ArcCanvas* canvas) {
	for (const uint16_t* o = board.shown; o < board.shown + OBJECTS / 2; o += 4) {
		int const wide = (o[1] >> 9 & 7) + 1, high = (o[0] >> 9 & 7) + 1, x = ((o[1] + 4) & 0x1FF) - 16, y = o[0] & 0x1FF;
		bool const flipX = o[2] & 0x4000, flipY = o[2] & 0x8000;
		uint32_t const first = (o[2] & 1u) << 16 | o[3];
		for (int i = 0; i < wide * high; i++) {
			const uint8_t* const to = hw.lookup + (first + (unsigned) i) % LOOKUP * 2;
			int const left = x + (flipX ? wide - 1 - i % wide : i % wide) * 16, top = y + (flipY ? high - 1 - i / wide : i / wide) * 16;
			for (int j = 0; j < 4; j++) {
				arcDraw(canvas, &hw.objects, (unsigned) (to[0] | to[1] << 8), hw.pens[o[2] >> 8 & 63], flipX, flipY, left - (j & 1) * 0x200, top - (j >> 1) * 0x200);
			}
		}
	}
}

static void show(void) {
	static uint16_t dots[WIDTH * HEIGHT];
	uint32_t colors[COLORS + 1];
	struct ArcCanvas canvas = { .dots = dots, .width = WIDTH, .height = HEIGHT };
	arcCanvasStart(&canvas, COLORS);
	for (unsigned y = 0; y < HEIGHT; y++) {
		mapLine(0, y, dots + y * WIDTH);
		mapLine(1, y, dots + y * WIDTH);
	}
	objectsDraw(&canvas);
	for (unsigned i = 0; i < COLORS; i++) {
		unsigned const raw = board.shades[i], r = raw >> 10 & 31, g = raw >> 5 & 31, b = raw & 31;
		colors[i] = (r << 3 | r >> 2) << 16 | (g << 3 | g >> 2) << 8 | (b << 3 | b >> 2);
	}
	colors[COLORS] = 0;
	arcCanvasShow(&canvas, 0, 0, colors);
}

// --- Loading ---

static void clocksSet(void) {
	uint64_t const rests[3] = { board.clock.rest, board.mcuClock.rest, board.okiClock.rest };
	arcClockSet(&board.clock, CPU_HERTZ, BASE_HERTZ);
	arcClockSet(&board.mcuClock, CPU_HERTZ, (uint64_t) BASE_HERTZ * ARC_8051_DIVIDER);
	arcClockSet(&board.okiClock, OKI_HERTZ, (uint64_t) BASE_HERTZ * oki6295Clocks(false));
	board.clock.rest = rests[0] % board.clock.base, board.mcuClock.rest = rests[1] % board.mcuClock.base, board.okiClock.rest = rests[2] % board.okiClock.base;
}

static void stateLoaded(void) {
	clocksSet();
	arc68020Loaded(&board.cpu);
	arc8051Loaded(&board.mcu);
	for (unsigned n = 0; n < CHIPS; n++) {
		oki6295Loaded(&board.oki[n]);
		board.oki[n].bank &= 3 * BANK;
		arcStreamLoaded(&said[n]);
	}
	board.late &= 1;
}

static void unload(void) {
	arcTilesFree(&hw.tiles);
	arcTilesFree(&hw.objects);
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	static struct ArcLayout const layout = { 16, 16, 4, 0, 1024, { 0, 1, 2, 3 }, { 0, 4, 8, 12, 16, 20, 24, 28, 32, 36, 40, 44, 48, 52, 56, 60 },
			{ 0, 64, 128, 192, 256, 320, 384, 448, 512, 576, 640, 704, 768, 832, 896, 960 } };
	const struct ArcMemory *const program = arcMemory("maincpu"), *const mcu = arcMemory("mcu"), *const lookup = arcMemory("spritelut");
	const struct ArcMemory* const samples[CHIPS] = { arcMemory("oki1"), arcMemory("oki2") };
	memset(&hw, 0, sizeof(hw));
	hw.chips = strcmp(arcGame.set->machine, "dreamwld") ? 1 : 2;
	if (!program || program->size < PROGRAM || !mcu || mcu->size < 0x2000 || !lookup || lookup->size < 2 * LOOKUP || !samples[0] || samples[0]->size < 0x70000
			|| (hw.chips > 1 && (!samples[1] || samples[1]->size < 0x70000)) || !arcTilesLoad(&hw.objects, arcMemory("gfx1"), &layout)
			|| !arcTilesLoad(&hw.tiles, arcMemory("gfx2"), &layout)) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	for (unsigned i = 0; i < 64 * 16; i++) {
		hw.pens[i / 16][i % 16] = i % 16 ? (uint16_t) i : ARC_CLEAR;
	}
	for (unsigned n = 0; n < hw.chips; n++) {
		hw.samples[n] = (struct Oki6295Rom) { samples[n]->data, (uint32_t) samples[n]->size, BANKED };
	}
	hw.inputs = arcPort("INPUTS"), hw.switches = arcPort("DSW"), hw.lookup = lookup->data;
	arcWordsToHost(program->data, program->size);

	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.acknowledge = acknowledge;
	arc68020Map(&bus, 0x000000, PROGRAM - 1, program->data, NULL);
	arc68020Map(&bus, 0x400000, 0x401FFF, board.objects, board.objects);
	arc68020Map(&bus, 0x600000, 0x601FFF, board.shades, board.shades);
	arc68020Map(&bus, 0x800000, 0x803FFF, board.maps, board.maps);
	arc68020Map(&bus, 0x804000, 0x805FFF, board.control, board.control);
	arc68020Map(&bus, 0xFE0000, 0xFFFFFF, board.ram, board.ram);
	mcuBus = (struct Arc8051Bus) { .rom = mcu->data, .mask = 0x1FFF, .in = mcuIn, .out = mcuOut };

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) BASE_HERTZ / TICKS_FRAME;
	arcOutput.soundRate = (double) OKI_HERTZ / oki6295Clocks(false);
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { (uint8_t*) board.ram, RAM, 0xFE0000 };
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.maps, 2 * MAP, 0x800000 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) board.objects, OBJECT_RAM, 0x400000 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) board.shades, 2 * COLORS, 0x600000 };
	arcWatched[4] = (struct ArcWork) { (uint8_t*) &board.control[REGS], CONTROL - 2 * REGS, 0x804400 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	for (unsigned n = 0; n < hw.chips; n++) {
		arcStreamPart(&said[n]);
	}
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	arc68020Power(&board.cpu, &bus);
	arc8051Reset(&board.mcu);
	for (unsigned n = 0; n < CHIPS; n++) {
		oki6295Power(&board.oki[n], false);
		arcStreamSet(&said[n], arcOutput.soundRate, arcOutput.soundRate, 16);
	}
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

// From one blank's start to the next
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	if (!board.late) {
		memcpy(board.shown, board.objects, sizeof(board.shown));
		board.cpu.irq = 4;
	}
	board.late = 0;
	arc68020Run(&board.cpu, &bus, arcCycles(&board.clock, TICKS_FRAME));
	mcuTo(TICKS_FRAME);
	show();
	int64_t const samples = arcClockFrame(&board.okiClock, TICKS_FRAME);
	unsigned count = 0;
	for (unsigned n = 0; n < hw.chips; n++) {
		oki6295To(&board.oki[n], &hw.samples[n], samples, &said[n]);
		count = said[n].count - 1;
		if (!n) {
			memset(sums, 0, 2 * count * sizeof(sums[0]));
		}
		arcStreamMix(&said[n], sums, count);
	}
	for (unsigned n = 0; n < CHIPS; n++) {
		oki6295Frame(&board.oki[n], n < hw.chips ? samples : 0);
	}
	arcSoundFinish(sums, count);
	arc68020Frame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
	board.mcu.clock -= arcClockFrame(&board.mcuClock, TICKS_FRAME);
}

static void mode(void) {
}

const struct ArcBoard dreamwldBoard = { "SemiCom's boards with a 68020", load, unload, power, frame, mode };
