/* Copyright (c) Nicola Salmoria
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's misc/mosaic.cpp (BSD-3-Clause). */

// Space's board of 1990: a HD64180, two maps of tiles, a YM2203 and a PIC16C55 as a guard. The PIC adds one to a byte, or looks up a word: what it
// would do is done here, with the words from its own program where that has been read out.

#include "mosaic.h"
#include "../tiles.h"
#include "../ym2203.h"
#include "../z180.h"

#include <stdio.h>
#include <string.h>

enum {
	FRAMES = 60, TICKS_FRAME = 1000000, BASE_HERTZ = TICKS_FRAME * FRAMES, CPU_HERTZ = 12288000 / 2, FM_HERTZ = 3579545,
	WIDTH = 320, HEIGHT = 224, LEFT = 64, TOP = 16, RAM = 0x8000, MAP = 0x1000, COLORS = 256,
	WORDS = 0x4F, WORDS_COUNT = 50, RETLW = 0x8,   // the PIC's words: where they begin, each two instructions that return a byte
};

static struct {
	struct ArcZ180 cpu;
	struct ArcClock clock, fmClock;
	struct Ym2203 opn;
	uint8_t ram[RAM], back[MAP], front[MAP], shades[2 * COLORS];
	uint16_t answer;                               // of which the PIC gives a byte at a time
	uint8_t late;
	uint8_t spare[5];
} board;
static struct {
	bool later;                                    // the board of 1992: more RAM elsewhere, and another program in its PIC, which nobody has read
	const uint32_t* port[3];
	uint16_t words[WORDS_COUNT];
	struct ArcTiles front, back;
} hw;
enum Port { ONE, TWO, SWITCHES };
static struct ArcZ180Bus bus;
static struct ArcStream fm, psg;

static void chipTo(uint64_t ticks) {
	ym2203To(&board.opn, arcCycles(&board.fmClock, ticks), &fm, &psg);
}

static void asked(uint8_t data) {
	if (hw.later) {                                // (01 comes again and again, and changes nothing)
		static uint16_t const words[6] = { 0, 0x0A10, 0x0A15, 0x80E3, 0x0965, 0x04B4 };
		if (data && data <= 10 && !(data & 1)) {
			board.answer = (uint16_t) (words[data / 2] << 8 | words[data / 2] >> 8);
		}
	} else if (data & 0x80) {
		board.answer = (data & 0x7F) < WORDS_COUNT ? hw.words[data & 0x7F] : 0;
	} else {
		board.answer = (uint16_t) ((data + 1) << 8);
	}
}

static uint8_t in(uint16_t port) {
	uint8_t data = 0;
	switch (port & 0xFF) {
	case 0x70: case 0x71:
		if (port & 1 && board.opn.address == 14) {  // the PSG's port A
			return (uint8_t) *hw.port[SWITCHES];
		}
		chipTo(arcTicks(&board.clock, arcZ180Now()));
		return ym2203Read(&board.opn, port & 1, arcCycles(&board.fmClock, arcTicks(&board.clock, arcZ180Now())));
	case 0x72:
		data = (uint8_t) (board.answer >> 8);
		board.answer = (uint16_t) (board.answer << 8);
		return data;
	case 0x74: return (uint8_t) *hw.port[ONE];
	case 0x76: return (uint8_t) *hw.port[TWO];
	default: return 0;
	}
}

static void out(uint16_t port, uint8_t data) {
	if ((port & 0xFE) == 0x70) {
		chipTo(arcTicks(&board.clock, arcZ180Now()));
		ym2203Write(&board.opn, port & 1, data, arcCycles(&board.fmClock, arcTicks(&board.clock, arcZ180Now())));
	} else if ((port & 0xFF) == 0x72) {
		asked(data);
	}
}

static uint8_t readOther(uint32_t at) {
	return at - 0x24000 < 2 * COLORS ? board.shades[at - 0x24000] : 0;
}

static void writeOther(uint32_t at, uint8_t data) {
	if (at - 0x24000 < 2 * COLORS) {
		board.shades[at - 0x24000] = data;
	}
}

static void acknowledge(void) {
	board.cpu.irq[0] = 0;
}

// --- The picture ---

static struct ArcCell backCell(unsigned column, unsigned row) {
	static uint16_t pens[256];
	const uint8_t* const at = board.back + (row * 64 + column) * 2;
	for (unsigned i = 0; i < 256; i++) {
		pens[i] = (uint16_t) i;
	}
	return (struct ArcCell) { at[0] | (uint32_t) at[1] << 8, pens, false, false };
}

static struct ArcCell frontCell(unsigned column, unsigned row) {
	static uint16_t pens[256];
	const uint8_t* const at = board.front + (row * 64 + column) * 2;
	for (unsigned i = 0; i < 256; i++) {
		pens[i] = i == 255 ? ARC_CLEAR : (uint16_t) i;
	}
	return (struct ArcCell) { at[0] | (uint32_t) at[1] << 8, pens, false, false };
}

static void show(void) {
	static uint16_t dots[WIDTH * HEIGHT];
	uint32_t colors[COLORS];
	struct ArcCanvas canvas = { .dots = dots, .width = WIDTH, .height = HEIGHT };
	arcCanvasStart(&canvas, 0);
	arcMap(&canvas, &hw.back, 64, 32, LEFT, TOP, false, false, backCell);
	arcMap(&canvas, &hw.front, 64, 32, LEFT, TOP, false, false, frontCell);
	for (unsigned i = 0; i < COLORS; i++) {
		unsigned const raw = board.shades[2 * i] | (unsigned) board.shades[2 * i + 1] << 8, r = raw >> 10 & 31, g = raw >> 5 & 31, b = raw & 31;
		colors[i] = (r << 3 | r >> 2) << 16 | (g << 3 | g >> 2) << 8 | (b << 3 | b >> 2);
	}
	arcCanvasShow(&canvas, 0, 0, colors);
}

// --- Loading ---

static void clocksSet(void) {
	uint64_t const rest = board.clock.rest, fmRest = board.fmClock.rest;
	arcClockSet(&board.clock, CPU_HERTZ, BASE_HERTZ);
	arcClockSet(&board.fmClock, FM_HERTZ, BASE_HERTZ);
	board.clock.rest = rest % BASE_HERTZ, board.fmClock.rest = fmRest % BASE_HERTZ;
}

static void stateLoaded(void) {
	clocksSet();
	arcZ180Loaded(&board.cpu);
	ym2203Loaded(&board.opn);
	arcStreamLoaded(&fm);
	arcStreamLoaded(&psg);
	board.late &= 1;
}

static void unload(void) {
	arcTilesFree(&hw.front);
	arcTilesFree(&hw.back);
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	static struct ArcLayout const layout = { 8, 8, 8, 0, 512, { 0, 1, 2, 3, 4, 5, 6, 7 }, { 0, 8, 16, 24, 32, 40, 48, 56 }, { 0, 64, 128, 192, 256, 320, 384, 448 } };
	const struct ArcMemory *const program = arcMemory("maincpu"), *const pic = arcMemory("pic");
	memset(&hw, 0, sizeof(hw));
	hw.later = !strcmp(arcGame.set->machine, "gfire2");
	bool good = program && program->size >= 0x10000 && (hw.later || (!strcmp(arcGame.set->machine, "mosaic") && pic && pic->size >= 0x400));
	for (unsigned i = 0; good && !hw.later && i < 2 * WORDS_COUNT; i++) {
		const uint8_t* const at = pic->data + 2 * (WORDS + i);
		good = at[1] == RETLW;
		hw.words[i / 2] = (uint16_t) (hw.words[i / 2] << 8 | at[0]);
	}
	if (!good || !arcTilesLoad(&hw.front, arcMemory("fgtiles"), &layout) || !arcTilesLoad(&hw.back, arcMemory("bgtiles"), &layout)) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	hw.port[ONE] = arcPort("P1"), hw.port[TWO] = arcPort("P2"), hw.port[SWITCHES] = arcPort("DSW");

	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.in = in, bus.out = out, bus.acknowledge = acknowledge;
	arcZ180Map(&bus, 0x00000, 0x0FFFF, program->data, NULL);
	if (hw.later) {
		arcZ180Map(&bus, 0x10000, 0x17FFF, board.ram, board.ram);
	} else {
		arcZ180Map(&bus, 0x20000, 0x21FFF, board.ram, board.ram);
	}
	arcZ180Map(&bus, 0x22000, 0x22FFF, board.back, board.back);
	arcZ180Map(&bus, 0x23000, 0x23FFF, board.front, board.front);

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = FRAMES;
	arcOutput.soundRate = (double) FM_HERTZ / YM2203_PSG;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { board.ram, RAM, hw.later ? 0x10000 : 0x20000 };  // (a quarter of it on the first board)
	arcWatched[1] = (struct ArcWork) { board.back, MAP, 0x22000 };
	arcWatched[2] = (struct ArcWork) { board.front, MAP, 0x23000 };
	arcWatched[3] = (struct ArcWork) { board.shades, sizeof(board.shades), 0x24000 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&fm);
	arcStreamPart(&psg);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	arcZ180Power(&board.cpu);
	board.cpu.vector = 0xFF;
	ym2203Power(&board.opn);
	arcStreamSet(&fm, (double) FM_HERTZ / YM2203_FM, arcOutput.soundRate, 0.50);
	arcStreamSet(&psg, arcOutput.soundRate, arcOutput.soundRate, 0.50);
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

// From one blank's start to the next
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	board.cpu.irq[0] |= !board.late, board.late = 0;
	arcZ180Run(&board.cpu, &bus, arcCycles(&board.clock, TICKS_FRAME));
	show();
	chipTo(TICKS_FRAME);
	unsigned const n = psg.count - 1;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&fm, sums, n);
	arcStreamMix(&psg, sums, n);
	arcSoundFinish(sums, n);
	arcZ180Frame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
	ym2203Frame(&board.opn, arcClockFrame(&board.fmClock, TICKS_FRAME));
}

static void mode(void) {
}

const struct ArcBoard mosaicBoard = { "Space's board of 1990", load, unload, power, frame, mode };
