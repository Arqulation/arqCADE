/* Copyright (c) David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's dgrm/blackt96.cpp (BSD-3-Clause). */

// D.G.R.M.'s board of 1996, a copy of SNK's older ones: a 68000, columns of objects, a text map, and a PIC with two MSM6295s

#include "blackt96.h"
#include "../alpha/columns.h"
#include "../oki6295.h"
#include "../pic16c5x.h"
#include "../tiles.h"

#include <stdio.h>
#include <string.h>

enum {
	BASE_HERTZ = 9000000, FRAMES = 60, TICKS_FRAME = BASE_HERTZ / FRAMES, PIC_HERTZ = 4000000, OKI_HERTZ = 1000000, MIX_HERTZ = 48000, SAMPLES = MIX_HERTZ / FRAMES,
	WIDTH = 256, HEIGHT = 224, TOP = 16, RAM = 0x4000, TEXT_RAM = 0x1000, OBJECTS = 0x8000, COLORS = 0x800, PIC_WORDS = 0x800, CHIPS = 2, OKI_FIXED = 0x30000,
};
enum Port { PLAYERS, COINS, DSW1, DSW2, PORTS };
enum Tiles { DEEP, SHALLOW, TEXT, KINDS };             // the objects of 256 and of 16 colors, and the text's

static struct {
	struct Arc68k cpu;
	struct Pic16c5x pic;
	struct ArcClock clock, picClock, okiClock;
	struct Oki6295 oki[CHIPS];
	uint16_t ram[RAM / 2], text[TEXT_RAM / 2], objects[OBJECTS / 2], shades[COLORS];
	uint8_t latch, sent;                           // a byte for the PIC, and whether it has yet to take it
	uint8_t data, control;                         // the PIC's ports B and C
	uint8_t chip;                                  // the MSM6295 that it talks to
	uint8_t textBank, turned;
	uint8_t late;
} board;
static struct {
	const uint32_t* port[PORTS];
	struct ArcTiles tiles[KINDS];
	struct Oki6295Rom voices[CHIPS];
	struct Pic16c5xBus pic;
	uint16_t program[PIC_WORDS];                   // the PIC's
} hw;
static struct Arc68kBus bus;
static struct ArcStream said[CHIPS];

static uint64_t now(void) {
	return arcTicks(&board.clock, arc68kNow());
}

// --- The PIC ---

static void saidTo(unsigned n, uint64_t ticks) {
	oki6295To(&board.oki[n], &hw.voices[n], arcCycles(&board.okiClock, ticks), &said[n]);
}

static uint64_t picNow(void) {
	return arcTicks(&board.picClock, board.pic.clock);
}

static uint8_t picIn(unsigned port) {
	return port == 1 ? board.data : port == 2 && board.sent ? 0x40 : 0;
}

static void picOut(unsigned port, uint8_t data, uint8_t driven) {
	(void) driven;
	if (port == 0) {
		saidTo(0, picNow());
		board.oki[0].bank = ((data & 7u) * 0x10000 - OKI_FIXED) & 0x7FFFF;
	} else if (port == 1) {
		board.data = data;
	} else {
		unsigned const falls = board.control & ~(unsigned) data;
		board.sent = falls & 0x20 ? 0 : board.sent;
		board.data = falls & 0x10 ? board.latch : board.data;
		board.chip = falls & 4 ? 0 : falls & 8 ? 1 : board.chip;
		if (falls & 3) {
			saidTo(board.chip, picNow());
		}
		if (falls & 2) {
			oki6295Write(&board.oki[board.chip], &hw.voices[board.chip], board.data);
		}
		if (falls & 1) {
			board.data = oki6295Read(&board.oki[board.chip]);
		}
		board.control = data;
	}
}

static void picTo(uint64_t ticks) {
	pic16c5xRun(&board.pic, &hw.pic, arcCycles(&board.picClock, ticks));
}

// --- The 68000's bus ---

// The objects' RAM has only three bytes of every four.
static uint16_t readOther(uint32_t at, uint16_t mask) {
	(void) mask;
	at &= 0xFFFFFE;
	switch (at) {
	case 0x080000: return (uint16_t) *hw.port[PLAYERS];
	case 0x0C0000: return (uint16_t) *hw.port[COINS];
	case 0x0F0000: return (uint16_t) *hw.port[DSW1];
	case 0x0F0008: return (uint16_t) *hw.port[DSW2];
	default: return at >= 0x200000 && at < 0x200000 + OBJECTS ? (uint16_t) (board.objects[(at - 0x200000) / 2] | (at & 2 ? 0 : 0xFF00)) : 0;
	}
}

static void writeOther(uint32_t at, uint16_t data, uint16_t mask) {
	at &= 0xFFFFFE;
	if (at == 0x080000 && mask & 0xFF00) {
		picTo(now());
		board.latch = (uint8_t) (data >> 8), board.sent = 1;
	} else if (at == 0x0C0000 && mask & 0xFF) {
		board.textBank = data >> 4 & 7, board.turned = data >> 3 & 1;
	} else if (at >= 0x200000 && at < 0x200000 + OBJECTS) {
		uint16_t* const to = &board.objects[(at - 0x200000) / 2];
		*to = (uint16_t) ((*to & ~mask) | ((at & 2 ? data : data | 0xFF00) & mask));
	}
}

static void acknowledge(int level) {
	(void) level;
	arc68kIrq(&board.cpu, 0);
}

// --- The picture ---

static const struct ArcTiles* look(uint16_t tile, uint8_t color, struct ArcCell* cell) {
	static uint16_t pens[256];
	bool const deep = tile & 0x2000;
	unsigned const count = deep ? 256 : 16, base = deep ? (color >> 4 & 7u) * 256 : (color & 0x7Fu) * 16;
	pens[0] = ARC_CLEAR;
	for (unsigned i = 1; i < count; i++) {
		pens[i] = (uint16_t) (base + i);
	}
	*cell = (struct ArcCell) { tile & 0x1FFF, pens, tile & 0x4000, tile & 0x8000 };
	return &hw.tiles[deep ? DEEP : SHALLOW];
}

static struct ArcCell textCell(unsigned column, unsigned row) {
	static uint16_t pens[16];
	const uint16_t* const at = board.text + (column * 32 + row) * 2;
	for (unsigned i = 0; i < 16; i++) {
		pens[i] = i ? (uint16_t) ((at[1] & 15) * 16 + i) : ARC_CLEAR;
	}
	return (struct ArcCell) { (at[0] & 0xFF) | (unsigned) board.textBank << 8, pens, false, false };
}

static void show(void) {
	static uint16_t dots[WIDTH * HEIGHT];
	static uint32_t colors[COLORS + 1];
	static struct ColumnsLook const how = { .fine = 4, .look = look, .top = TOP };
	static uint8_t const order[3] = { 2, 3, 1 };
	bool const turned = board.turned && arcMameLike;  // (the table's picture isn't turned round for the second player here)
	struct ArcCanvas canvas = { .dots = dots, .width = WIDTH, .height = HEIGHT };
	arcCanvasStart(&canvas, COLORS);               // black
	for (unsigned i = 0; i < 3; i++) {
		columnsDraw(&canvas, board.objects, &how, order[i], 0, 32, turned);
	}
	arcMap(&canvas, &hw.tiles[TEXT], 32, 32, 0, TOP, turned, turned, textCell);
	for (unsigned i = 0; i < COLORS; i++) {
		unsigned const raw = board.shades[i];
		colors[i] = ((raw & 0xF00u) << 8 | (raw & 0xF0u) << 4 | (raw & 15u)) * 0x11;
	}
	arcCanvasShow(&canvas, 0, 0, colors);
}

// --- Loading ---

static void clocksSet(void) {
	uint64_t const rests[3] = { board.clock.rest, board.picClock.rest, board.okiClock.rest };
	arcClockSet(&board.clock, (uint64_t) BASE_HERTZ * arcCpuPercent / 100, BASE_HERTZ);
	arcClockSet(&board.picClock, PIC_HERTZ / PIC16C5X_CLOCKS, BASE_HERTZ);
	arcClockSet(&board.okiClock, OKI_HERTZ, (uint64_t) BASE_HERTZ * oki6295Clocks(true));
	board.clock.rest = rests[0] % board.clock.base, board.picClock.rest = rests[1] % board.picClock.base, board.okiClock.rest = rests[2] % board.okiClock.base;
}

static void stateLoaded(void) {
	clocksSet();
	arc68kLoaded(&board.cpu);
	pic16c5xLoaded(&board.pic);
	for (unsigned n = 0; n < CHIPS; n++) {
		oki6295Loaded(&board.oki[n]);
		arcStreamLoaded(&said[n]);
	}
	board.oki[0].bank &= 0x70000, board.oki[1].bank = 0;
	board.sent &= 1, board.chip &= 1, board.textBank &= 7, board.turned &= 1, board.late &= 1;
}

static void unload(void) {
	for (unsigned i = 0; i < KINDS; i++) {
		arcTilesFree(&hw.tiles[i]);
	}
	memset(&hw, 0, sizeof(hw));
}

static bool tilesLoad(void) {
	const struct ArcMemory *const deep = arcMemory("bgtiles"), *const shallow = arcMemory("sprtiles"), *const text = arcMemory("txttiles");
	struct ArcLayout wide = { 16, 16, 8, 0x2000, 2048, { 0, 1, 2, 3, 4, 5, 6, 7 }, { 1056, 1064, 1072, 1080, 1024, 1032, 1040, 1048, 32, 40, 48, 56, 0, 8, 16, 24 }, { 0 } };
	struct ArcLayout narrow = { 16, 16, 4, 0x2000, 1024, { 0, 24, 8, 16 }, { 519, 515, 518, 514, 517, 513, 516, 512, 7, 3, 6, 2, 5, 1, 4, 0 }, { 0 } };
	static struct ArcLayout const small = { 8, 8, 4, 0x800, 256, { 0, 4, 8, 12 }, { 131, 130, 129, 128, 3, 2, 1, 0 }, { 0, 16, 32, 48, 64, 80, 96, 112 } };
	for (unsigned i = 0; i < 16; i++) {
		wide.y[i] = i * 64, narrow.y[i] = i * 32;
	}
	return deep && deep->size >= 0x200000 && shallow && shallow->size >= 0x100000 && text && text->size >= 0x10000 && arcTilesLoad(&hw.tiles[DEEP], deep, &wide)
		&& arcTilesLoad(&hw.tiles[SHALLOW], shallow, &narrow) && arcTilesLoad(&hw.tiles[TEXT], text, &small);
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "P1_P2", "IN1", "DSW1", "DSW2" };
	const struct ArcMemory *const program = arcMemory("maincpu"), *const pic = arcMemory("audiocpu"), *const music = arcMemory("oki1"), *const noises = arcMemory("oki2");
	memset(&hw, 0, sizeof(hw));
	if (!program || program->size < 0x80000 || !pic || pic->size < 2 * PIC_WORDS || !music || music->size < 0x80000 || !noises || noises->size < 0x40000 || !tilesLoad()) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	hw.voices[0] = (struct Oki6295Rom) { music->data, 0x80000, OKI_FIXED }, hw.voices[1] = (struct Oki6295Rom) { noises->data, 0x40000, 0 };
	for (unsigned i = 0; i < PIC_WORDS; i++) {
		hw.program[i] = (uint16_t) (pic->data[2 * i] | pic->data[2 * i + 1] << 8);
	}
	hw.pic = (struct Pic16c5xBus) { .program = hw.program, .mask = PIC_WORDS - 1, .banked = true, .three = true, .in = picIn, .out = picOut };
	arcWordsToHost(program->data, program->size);

	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.acknowledge = acknowledge;
	arc68kMap(&bus, 0x000000, 0x07FFFF, program->data, NULL);
	arc68kMap(&bus, 0x100000, 0x100FFF, board.text, board.text);
	arc68kMap(&bus, 0x400000, 0x400FFF, board.shades, board.shades);
	arc68kMap(&bus, 0xC00000, 0xC03FFF, board.ram, board.ram);

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = FRAMES;
	arcOutput.soundRate = MIX_HERTZ;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { (uint8_t*) board.ram, RAM, 0xC00000 };
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.text, TEXT_RAM, 0x100000 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) board.objects, OBJECTS, 0x200000 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) board.shades, 2 * COLORS, 0x400000 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&said[0]);
	arcStreamPart(&said[1]);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	arc68kPower(&board.cpu, &bus);
	for (unsigned n = 0; n < CHIPS; n++) {
		oki6295Power(&board.oki[n], true);
		arcStreamSet(&said[n], (double) OKI_HERTZ / oki6295Clocks(true), MIX_HERTZ, 0.47 * 16);
	}
	board.oki[0].bank = -OKI_FIXED & 0x7FFFF;
	pic16c5xPower(&board.pic, &hw.pic);
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

// From one blank's start to the next
static void frame(void) {
	static int32_t sums[2 * SAMPLES];
	clocksSet();
	if (!board.late) {
		arc68kIrq(&board.cpu, 1);
	}
	board.late = 0;
	arc68kRun(&board.cpu, &bus, arcCycles(&board.clock, TICKS_FRAME));
	picTo(TICKS_FRAME);
	show();
	memset(sums, 0, sizeof(sums));
	for (unsigned n = 0; n < CHIPS; n++) {
		saidTo(n, TICKS_FRAME);
		arcStreamMix(&said[n], sums, SAMPLES);
	}
	arcSoundFinish(sums, SAMPLES);
	arc68kFrame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
	board.pic.clock -= arcClockFrame(&board.picClock, TICKS_FRAME);
	int64_t const samples = arcClockFrame(&board.okiClock, TICKS_FRAME);
	oki6295Frame(&board.oki[0], samples);
	oki6295Frame(&board.oki[1], samples);
}

static void mode(void) {
}

const struct ArcBoard blackt96Board = { "D.G.R.M.'s board of 1996", load, unload, power, frame, mode };
