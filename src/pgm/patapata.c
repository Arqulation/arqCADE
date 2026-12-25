/* Copyright (c) David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's atlus/patapata.cpp (BSD-3-Clause). */

// Atlus's board of 1993 with a wide picture made of two layers alone: a 68000, and two MSM6295s whose sample ROMs go through an NMK112

#include "patapata.h"
#include "../nmk112.h"
#include "../tiles.h"

#include <stdio.h>
#include <string.h>

#include "msm6295.h"

enum {
	FRAMES = 60, BASE = 96000000, LINES = 512, TICKS_FRAME = BASE / FRAMES, TICKS_LINE = TICKS_FRAME / LINES, CPU_HERTZ = 16000000,
	OKI_HERTZ = 4000000, OKI_CLOCKS = 165, MIX_HERTZ = 48000, WIDTH = 480, HEIGHT = 352, MIDDLE = LINES - HEIGHT + 128,
	COLORS = 0x300, FRONT_COLORS = 0x100, COLUMNS = 1024, ROWS = 32, SCROLL_X = 0xFF0, SCROLL_Y = 0x7B0, VOICES = 0x100000,
};
enum Port { IN0, IN1, DSW1, DSW2, PORTS };

struct Voice {
	const uint8_t* rom;
	unsigned n;
};
static uint8_t voiceByte(const struct Voice* v, uint32_t at);
#define MSM6295_NAME(x) pataOki##x
#define MSM6295_BUS const struct Voice
#define MSM6295_ROM(m, s, a) voiceByte((m), (a))
#include "msm6295.inc"

static struct {
	struct Arc68k cpu;
	struct ArcClock clock, okiClock;
	struct Msm6295 oki[2];
	int64_t okiAt;                                 // how many samples both have made
	struct Nmk112 nmk;
	uint16_t registers[0x400 / 2];
	uint16_t front[0x10000 / 2], back[0x10000 / 2];
	uint16_t ram[0x10000 / 2];
	uint16_t colors[COLORS];
	uint8_t asked;                                 // the interrupts that wait, a bit each
	uint8_t turned;                                // the picture is upside down
	uint8_t late;
	uint8_t spare[5];
} board;
static struct {
	const uint32_t* port[PORTS];
	struct ArcTiles front, back;
	struct Voice voice[2];
} hw;
static struct Arc68kBus bus;
static struct ArcStream said[2];

// --- The sound ---

static uint8_t voiceByte(const struct Voice* v, uint32_t at) {
	return v->rom[nmk112Place(&board.nmk, v->n, true, VOICES, at) & (VOICES - 1)];
}

static void saidTo(uint64_t ticks) {
	int64_t const until = arcCycles(&board.okiClock, ticks);
	while (board.okiAt < until) {
		enum { MOST = 256 };
		int32_t out[MOST];
		unsigned const count = until - board.okiAt < MOST ? (unsigned) (until - board.okiAt) : MOST;
		for (unsigned n = 0; n < 2; n++) {
			if (!pataOkiRun(&hw.voice[n], &board.oki[n], out, count)) {
				memset(out, 0, sizeof(out));
			}
			for (unsigned i = 0; i < count; i++) {
				arcStreamAdd(&said[n], out[i], out[i]);
			}
		}
		board.okiAt += count;
	}
}

// --- The 68000's bus ---

static uint64_t now(void) {
	return arcTicks(&board.clock, arc68kNow());
}

static uint16_t readOther(uint32_t at, uint16_t mask) {
	(void) mask;
	at &= 0xFFFFFE;
	if (at >= 0x110000 && at < 0x110400) {
		return board.registers[(at & 0x3FE) / 2];
	} else if (at >= 0x120000 && at < 0x120000 + COLORS * 2) {
		return board.colors[(at & 0x7FE) / 2];
	}
	switch (at) {
	case 0x100000: return (uint16_t) *hw.port[IN0];
	case 0x100002: return (uint16_t) *hw.port[IN1];
	case 0x100008: return (uint16_t) *hw.port[DSW1];
	case 0x10000A: return (uint16_t) *hw.port[DSW2];
	case 0x150000:
	case 0x150010: saidTo(now()); return pataOkiRead(&board.oki[at >> 4 & 1]);
	default: return 0;
	}
}

static void put(uint16_t* to, uint16_t data, uint16_t mask) {
	*to = (uint16_t) ((*to & ~mask) | (data & mask));
}

static void writeOther(uint32_t at, uint16_t data, uint16_t mask) {
	at &= 0xFFFFFE;
	if (at >= 0x110000 && at < 0x110400) {
		put(&board.registers[(at & 0x3FE) / 2], data, mask);
	} else if (at >= 0x120000 && at < 0x120000 + COLORS * 2) {
		put(&board.colors[(at & 0x7FE) / 2], data, mask);
	} else if (!(mask & 0xFF)) {
		return;
	} else if (at == 0x100014) {
		board.turned = data & 1;
	} else if (at == 0x150000 || at == 0x150010) {
		saidTo(now());
		pataOkiWrite(&hw.voice[at >> 4 & 1], &board.oki[at >> 4 & 1], (uint8_t) data);
	} else if (at >= 0x150020 && at < 0x150030) {
		saidTo(now());
		nmk112Write(&board.nmk, at >> 1 & 7, (uint8_t) data);
	}
}

static void asks(void) {
	arc68kIrq(&board.cpu, board.asked & 1 << 4 ? 4 : board.asked & 1 << 1 ? 1 : 0);
}

static void acknowledge(int level) {
	board.asked &= (uint8_t) ~(1u << level);
	asks();
}

// --- The picture ---

static uint16_t pens[2][16][16];                   // of the back, and of the front

// 16 rows of 256 columns follow each other: four such parts beside each other, and the lower rows' four after them
static unsigned place(unsigned column, unsigned row) {
	return (column & 0xFF) * 16 + (row & 15) + ((row & 16) << 8) + ((column & 0x300) << 5);
}

static struct ArcCell backCell(unsigned column, unsigned row) {
	unsigned const tile = board.back[place(column, row)];
	return (struct ArcCell) { tile & 0x1FFF, pens[0][tile >> 12], false, false };
}

static struct ArcCell frontCell(unsigned column, unsigned row) {
	unsigned const tile = board.front[place(column, row)];
	return (struct ArcCell) { (tile & 0xFFF) + (board.registers[4] & 3u) * 0x1000, pens[1][tile >> 12], false, false };
}

static void layer(struct ArcCanvas* canvas, const struct ArcTiles* tiles, const uint16_t* scroll, struct ArcCell (*cell)(unsigned, unsigned)) {
	unsigned const x = (scroll[0] - SCROLL_X) & 0xFFF, y = (scroll[1] - SCROLL_Y) & 0x3FF;  // (the tenth bit of y is x's highest)
	arcMap(canvas, tiles, COLUMNS, ROWS, x | (y & 0x200) << 3, y & 0x1FF, board.turned, board.turned, cell);
}

static void show(void) {
	static uint16_t dots[WIDTH * HEIGHT];
	static uint32_t shades[COLORS];
	struct ArcCanvas canvas = { .dots = dots, .width = WIDTH, .height = HEIGHT };
	arcCanvasStart(&canvas, 0);
	layer(&canvas, &hw.back, board.registers + 2, backCell);
	layer(&canvas, &hw.front, board.registers, frontCell);
	for (unsigned i = 0; i < COLORS; i++) {
		unsigned const c = board.colors[i];
		unsigned const r = (c >> 11 & 30) | (c >> 3 & 1), g = (c >> 7 & 30) | (c >> 2 & 1), b = (c >> 3 & 30) | (c >> 1 & 1);
		shades[i] = (r << 3 | r >> 2) << 16 | (g << 3 | g >> 2) << 8 | (b << 3 | b >> 2);
	}
	arcCanvasShow(&canvas, 0, 0, shades);
}

// --- Loading ---

static void clocksSet(void) {
	arcClockRate(&board.clock, (uint64_t) CPU_HERTZ * arcCpuPercent / 100, BASE);
	arcClockRate(&board.okiClock, OKI_HERTZ, (uint64_t) BASE * OKI_CLOCKS);
}

static void stateLoaded(void) {
	clocksSet();
	arc68kLoaded(&board.cpu);
	for (unsigned n = 0; n < 2; n++) {
		pataOkiLoaded(&board.oki[n]);
		arcStreamLoaded(&said[n]);
	}
	board.okiAt = 0;
	board.turned &= 1, board.late &= 1;
}

static void unload(void) {
	arcTilesFree(&hw.front);
	arcTilesFree(&hw.back);
	memset(&hw, 0, sizeof(hw));
}

static bool tilesLoad(struct ArcTiles* t, const struct ArcMemory* from) {
	struct ArcLayout layout = { 16, 16, 4, from->size / 128, 1024, { 0, 1, 2, 3 }, { 0 }, { 0 } };
	for (unsigned i = 0; i < 16; i++) {
		layout.x[i] = (i & 7) * 4 + (i >> 3) * 512, layout.y[i] = i * 32;
	}
	return arcTilesLoad(t, from, &layout);
}

static bool load(char* problem, size_t size) {
	const struct ArcMemory *const program = arcMemory("maincpu"), *const front = arcMemory("tilesb"), *const back = arcMemory("tilesa");
	const struct ArcMemory* const voices[2] = { arcMemory("oki1"), arcMemory("oki2") };
	memset(&hw, 0, sizeof(hw));
	if (!program || program->size < 0x80000 || !front || !back || !voices[0] || voices[0]->size < VOICES || !voices[1] || voices[1]->size < VOICES ||
			!tilesLoad(&hw.front, front) || !tilesLoad(&hw.back, back)) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	hw.port[IN0] = arcPort("IN0"), hw.port[IN1] = arcPort("IN1"), hw.port[DSW1] = arcPort("DSW1"), hw.port[DSW2] = arcPort("DSW2");
	for (unsigned n = 0; n < 2; n++) {
		hw.voice[n] = (struct Voice) { voices[n]->data, n };
	}
	for (unsigned i = 0; i < 16 * 16; i++) {
		pens[0][i / 16][i % 16] = (uint16_t) i;
		pens[1][i / 16][i % 16] = (uint16_t) (i % 16 == 15 ? ARC_CLEAR : FRONT_COLORS + i);
	}

	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.acknowledge = acknowledge;
	arcWordsToHost(program->data, program->size);
	arc68kMap(&bus, 0x000000, 0x07FFFF, program->data, NULL);
	arc68kMap(&bus, 0x130000, 0x13FFFF, board.front, board.front);
	arc68kMap(&bus, 0x140000, 0x14FFFF, board.back, board.back);
	arc68kMap(&bus, 0x180000, 0x18FFFF, board.ram, board.ram);

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = FRAMES;
	arcOutput.soundRate = MIX_HERTZ;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { (uint8_t*) board.ram, sizeof(board.ram), 0x180000 };
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.front, sizeof(board.front), 0x130000 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) board.back, sizeof(board.back), 0x140000 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) board.registers, sizeof(board.registers), 0x110000 };
	arcWatched[4] = (struct ArcWork) { (uint8_t*) board.colors, sizeof(board.colors), 0x120000 };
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
	for (unsigned n = 0; n < 2; n++) {
		pataOkiPower(&board.oki[n], false);
		arcStreamSet(&said[n], (double) OKI_HERTZ / OKI_CLOCKS, MIX_HERTZ, 0.40 * 16);
	}
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

// From one blank's start to the next: an interrupt there, and one in the middle of the picture for the controls
static void frame(void) {
	static int32_t sums[2 * (MIX_HERTZ / FRAMES)];
	clocksSet();
	board.asked |= board.late ? 0 : 1 << 4;
	board.late = 0;
	asks();
	arc68kRun(&board.cpu, &bus, arcCycles(&board.clock, MIDDLE * TICKS_LINE));
	board.asked |= 1 << 1;
	asks();
	arc68kRun(&board.cpu, &bus, arcCycles(&board.clock, TICKS_FRAME));
	show();
	saidTo(TICKS_FRAME);
	memset(sums, 0, sizeof(sums));
	arcStreamMix(&said[0], sums, MIX_HERTZ / FRAMES);
	arcStreamMix(&said[1], sums, MIX_HERTZ / FRAMES);
	arcSoundFinish(sums, MIX_HERTZ / FRAMES);
	arc68kFrame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
	board.okiAt -= arcClockFrame(&board.okiClock, TICKS_FRAME);
}

static void mode(void) {
}

const struct ArcBoard patapataBoard = { "Atlus's board with a wide picture", load, unload, power, frame, mode };
