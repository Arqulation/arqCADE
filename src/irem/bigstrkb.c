/* Copyright (c) David Haywood, Angelo Salese, Pierpaolo Prazzoli
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's jaleco/bigstrkb.cpp and bestleag.cpp (BSD-3-Clause). */

// Two makers' copies of a game for the Mega System 1, on boards of their own: a 68000, two maps of 128 by 64 large tiles, one of small ones before
// all, and a list of sprites. bigstrkb has two MSM6295s, bestleag one with more samples than it can reach.

#include "bigstrkb.h"
#include "../tiles.h"
#include "msm6295.h"

#include <stdio.h>
#include <string.h>

enum {
	WIDTH = 256, LINES = 256, HEIGHT = 224, TOP = 16, TICKS_FRAME = LINES * WIDTH, BASE_HERTZ = 60 * TICKS_FRAME,  // (MAME's guess, for want of a measurement)
	MAIN_HERTZ = 12000000, OKI_CLOCKS = 132, RATE = 48000,
	WORK = 0x10000, MAP = 0x2000, COLORS = 0x800, LIST = 0x800, REGISTERS = 8, CLEAR = 15, SMALL_PENS = 0x200, BODY_PENS = 0x300,
	BANK = 0x40000,
};
enum Port { P1, P2, SYSTEM, SWITCHES1, SWITCHES2, PORTS };
enum Map { SMALL, REAR, FRONT, MAPS };
enum Kind { BIGSTRKB, BESTLEAG, BESTLEAW };  // (the last one's program has its scroll places in another order)

static struct {
	struct Arc68k cpu;
	struct ArcClock clock;
	struct Msm6295 oki[2];
	uint64_t okiAt, okiRest, mixRest;
	uint16_t work[WORK], map[MAPS][MAP], palette[COLORS], list[LIST];
	uint16_t across[REGISTERS], down[REGISTERS];  // (bestleag has one row of them)
	uint8_t bank, late;
	uint8_t spare[6];
} board;
static uint16_t more[3][0x8000];     // RAM that bigstrkb's program tests and its picture leaves over: at 0D0000, 0F0000 and 1F0000
static struct {
	enum Kind kind;
	uint32_t okiHertz;
	const uint32_t* port[PORTS];
	uint16_t* program;
	const struct ArcMemory* samples[2];
	struct ArcTiles small, large, bodies;
} hw;
static struct Arc68kBus bus;
static struct ArcStream spoken[2];
static uint16_t dots[LINES * WIDTH], pens[COLORS / 16][16];
static struct ArcCanvas canvas = { dots, WIDTH, LINES, 0, TOP, WIDTH, TOP + HEIGHT };

static inline void put(uint16_t* to, uint16_t data, uint16_t mask) {
	*to = (uint16_t) ((*to & ~mask) | (data & mask));
}

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arc68kNow());
}

// --- The picture ---

static struct ArcCell smallCell(unsigned column, unsigned row) {
	unsigned const w = board.map[SMALL][column * 32 + row];
	unsigned const tile = (w & 0x0FFF) | (hw.kind == BIGSTRKB ? 0 : 0x8000);
	return (struct ArcCell) { tile, pens[SMALL_PENS / 16 + (w >> 12)], false, false };
}

static unsigned largeAt(const uint16_t* map, unsigned column, unsigned row) {
	return map[(row >> 4) * 0x800 + (column >> 4) * 0x100 + (column & 15) * 16 + (row & 15)];
}

static struct ArcCell rearCell(unsigned column, unsigned row) {
	unsigned const w = largeAt(board.map[REAR], column, row);
	return (struct ArcCell) { w & 0x0FFF, pens[w >> 12], false, false };
}

static struct ArcCell frontCell(unsigned column, unsigned row) {
	unsigned const w = largeAt(board.map[FRONT], column, row);
	return (struct ArcCell) { (w & 0x0FFF) | (hw.kind == BIGSTRKB ? 0x2000 : 0x1000), pens[16 + (w >> 12)], false, false };
}

static void bodyDraw(unsigned tile, unsigned color, bool flip, int x, int y) {
	arcDraw(&canvas, &hw.bodies, tile, pens[BODY_PENS / 16 + color], flip, false, x, y);
}

static void bodiesDraw(void) {
	if (hw.kind == BIGSTRKB) {
		for (const uint16_t* s = board.list; s < board.list + 0x400; s += 8) {
			bodyDraw(s[0], s[1] & 15, s[1] & 0x100, s[2] - 126, 0xFFFF - s[3] - 16);
		}
		return;
	}
	for (const uint16_t* s = board.list + 11; s < board.list + LIST - 3 && !(s[0] & 0x2000); s += 4) {
		unsigned const tile = s[3] & 0x0FFF, color = s[2] >> 12 & (board.across[0] & 0x1000 ? 7 : 15);
		bool const flip = s[0] & 0x4000;
		int const x = (s[2] & 0x1FF) - 20, y = 0xFF - (s[0] & 0xFF) - 15;
		for (int across = x; across >= x - 512; across -= 512) {
			bodyDraw(tile, color, flip, across + (flip ? 16 : 0), y);
			bodyDraw(tile + 1, color, flip, across + (flip ? 0 : 16), y);
		}
	}
}

static void mapDraw(enum Map which, unsigned x, unsigned y) {
	if (which == SMALL) {
		arcMap(&canvas, &hw.small, hw.kind == BIGSTRKB ? 64 : 256, 32, x, y, false, false, smallCell);
	} else {
		arcMap(&canvas, &hw.large, 128, 64, x, y, false, false, which == REAR ? rearCell : frontCell);
	}
}

static void draw(void) {
	static uint32_t hues[COLORS];
	const uint16_t* const r = board.across;
	for (unsigned i = 0; i < COLORS; i++) {
		unsigned const c = board.palette[i];
		unsigned const red = (c >> 11 & 30) | (c >> 3 & 1), green = (c >> 7 & 30) | (c >> 2 & 1), blue = (c >> 3 & 30) | (c >> 1 & 1);
		hues[i] = (red << 3 | red >> 2) << 16 | (green << 3 | green >> 2) << 8 | (blue << 3 | blue >> 2);
	}
	unsigned x[MAPS] = { 0 }, y[MAPS] = { 0 };
	switch (hw.kind) {
	case BIGSTRKB: x[REAR] = r[0] + 242u, x[FRONT] = r[1] + 242u, y[REAR] = board.down[0], y[FRONT] = board.down[1]; break;
	case BESTLEAG: x[REAR] = (r[0] & 0x0FFFu) + (r[4] & 7u) - 3, y[REAR] = r[1], x[SMALL] = r[2], y[SMALL] = r[3], x[FRONT] = r[4] & 0xFFF8, y[FRONT] = r[5]; break;
	case BESTLEAW: x[REAR] = r[4], y[REAR] = r[5], x[SMALL] = r[0], y[SMALL] = r[1], x[FRONT] = r[2], y[FRONT] = r[3]; break;
	}
	mapDraw(REAR, x[REAR], y[REAR]), mapDraw(FRONT, x[FRONT], y[FRONT]);
	bodiesDraw();
	mapDraw(SMALL, x[SMALL], y[SMALL]);
	arcCanvasShow(&canvas, 0, TOP, hues);
}

// --- Sound ---

static inline uint8_t okiByte(const struct ArcMemory* m, uint32_t at) {
	at += board.bank * (uint32_t) BANK;
	return at < m->size ? m->data[at] : 0;
}
#define MSM6295_NAME(x) bigstrkbOki##x
#define MSM6295_BUS const struct ArcMemory
#define MSM6295_ROM(m, s, a) okiByte((m), (a))
#include "msm6295.inc"

static void okiTo(uint64_t ticks) {
	uint64_t const each = (uint64_t) OKI_CLOCKS * BASE_HERTZ;
	board.okiRest += ticks > board.okiAt ? (ticks - board.okiAt) * hw.okiHertz : 0;
	board.okiAt = ticks > board.okiAt ? ticks : board.okiAt;
	for (; board.okiRest >= each; board.okiRest -= each) {
		for (unsigned i = 0; i < 2 && hw.samples[i]; i++) {
			int32_t level;
			if (!bigstrkbOkiRun(hw.samples[i], &board.oki[i], &level, 1)) {
				level = 0;
			}
			arcStreamAdd(&spoken[i], level, level);
		}
	}
}

static uint8_t okiRead(unsigned which) {
	okiTo(nowTicks());
	return bigstrkbOkiRead(&board.oki[which]);
}

static void okiWrite(unsigned which, uint8_t data) {
	okiTo(nowTicks());
	bigstrkbOkiWrite(hw.samples[which], &board.oki[which], data);
}

// --- The bus ---

static void taken(int level) {
	(void) level;
	arc68kIrq(&board.cpu, 0);
}

static uint16_t readOther(uint32_t address, uint16_t mask) {
	(void) mask;
	if (hw.kind != BIGSTRKB) {
		switch (address) {
		case 0x300010: return (uint16_t) *hw.port[SYSTEM];
		case 0x300012: return (uint16_t) *hw.port[P1];
		case 0x300014: return (uint16_t) *hw.port[P2];
		case 0x300016: return (uint16_t) *hw.port[SWITCHES1];
		case 0x300018: return (uint16_t) *hw.port[SWITCHES2];
		case 0x30001E: return okiRead(0);
		default: return address >= 0x0F8000 && address < 0x0F800C ? board.across[(address & 15) >> 1] : 0;
		}
	}
	switch (address) {
	case 0x700000: return (uint16_t) *hw.port[SWITCHES1];
	case 0x700002: return (uint16_t) *hw.port[SWITCHES2];
	case 0x700004: return (uint16_t) *hw.port[SYSTEM];
	case 0x70000A: return (uint16_t) *hw.port[P2];
	case 0x70000C: return (uint16_t) *hw.port[P1];
	case 0xE00000: return okiRead(0);
	case 0xE00002: return okiRead(1);
	default: return 0;
	}
}

static void writeOther(uint32_t address, uint16_t data, uint16_t mask) {
	bool const low = mask & 0x00FF;
	if (hw.kind != BIGSTRKB) {
		if (address >= 0x0F8000 && address < 0x0F800C) {
			put(&board.across[(address & 15) >> 1], data, mask);
		} else if (address == 0x30001C) {
			okiTo(nowTicks());
			board.bank = (uint8_t) ((data - 1) & 3);
		} else if (address == 0x30001E && low) {
			okiWrite(0, (uint8_t) data);
		}
	} else if (address >= 0x700020 && address < 0x700028) {
		put(&board.across[(address & 7) >> 1], data, mask);
	} else if (address >= 0x700030 && address < 0x700038) {
		put(&board.down[(address & 7) >> 1], data, mask);
	} else if ((address == 0xE00000 || address == 0xE00002) && low) {
		okiWrite(address >> 1 & 1, (uint8_t) data);
	}
}

// --- Loading ---

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) MAIN_HERTZ * arcCpuPercent / 100, board.clock.base = BASE_HERTZ;
	board.clock.rest %= BASE_HERTZ;
}

static void stateLoaded(void) {
	clocksSet();
	board.late &= 1, board.bank &= 3;
	board.okiAt = 0, board.okiRest %= (uint64_t) OKI_CLOCKS * BASE_HERTZ, board.mixRest %= BASE_HERTZ;
	arc68kLoaded(&board.cpu);
	bigstrkbOkiLoaded(&board.oki[0]), bigstrkbOkiLoaded(&board.oki[1]);
	arcStreamLoaded(&spoken[0]), arcStreamLoaded(&spoken[1]);
}

// A quarter of the ROMs for each bit of a dot's number: the highest in the first one, or with `last` in the last
static bool tilesLoad(struct ArcTiles* to, const char* tag, unsigned side, bool last, bool mixed) {
	static const uint8_t rows[8] = { 0, 2, 4, 6, 1, 3, 5, 7 };
	const struct ArcMemory* const rom = arcMemory(tag);
	if (!rom || rom->size < 0x1000) {
		return false;
	}
	uint32_t const quarter = (uint32_t) rom->size / 4;
	struct ArcLayout l = { .width = (uint8_t) side, .height = (uint8_t) side, .planes = 4, .step = side * side, .count = quarter * 8 / (side * side) };
	for (unsigned i = 0; i < 4; i++) {
		l.plane[i] = (last ? 3 - i : i) * quarter * 8;
	}
	for (unsigned i = 0; i < side; i++) {  // (bestleag's: the right half of a large tile after the left one's 16 lines)
		l.x[i] = last && i >= 8 ? 128 + i - 8 : i;
		l.y[i] = last || side == 8 ? (mixed ? rows[i] : i) * 8 : i * 16;
	}
	return arcTilesLoad(to, rom, &l);
}

static void unload(void) {
	arcTilesFree(&hw.small), arcTilesFree(&hw.large), arcTilesFree(&hw.bodies);
	memset(&hw, 0, sizeof(hw));
}

static void busSet(void) {
	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.acknowledge = taken;
	if (hw.kind != BIGSTRKB) {
		arc68kMap(&bus, 0x000000, 0x03FFFF, hw.program, NULL);
		arc68kMap(&bus, 0x0E0000, 0x0E3FFF, board.map[REAR], board.map[REAR]);
		arc68kMap(&bus, 0x0E8000, 0x0EBFFF, board.map[FRONT], board.map[FRONT]);
		arc68kMap(&bus, 0x0F0000, 0x0F3FFF, board.map[SMALL], board.map[SMALL]);
		arc68kMap(&bus, 0x100000, 0x100FFF, board.palette, board.palette);
		arc68kMap(&bus, 0x200000, 0x200FFF, board.list, board.list);
		arc68kMap(&bus, 0xFE0000, 0xFFFFFF, board.work, board.work);
		return;
	}
	arc68kMap(&bus, 0x000000, 0x07FFFF, hw.program, NULL);
	arc68kMap(&bus, 0x0D0000, 0x0DFFFF, more[0], more[0]);
	arc68kMap(&bus, 0x0E0000, 0x0E3FFF, board.map[REAR], board.map[REAR]);
	arc68kMap(&bus, 0x0E8000, 0x0EBFFF, board.map[FRONT], board.map[FRONT]);
	arc68kMap(&bus, 0x0EC000, 0x0EFFFF, board.map[SMALL], board.map[SMALL]);
	arc68kMap(&bus, 0x0F0000, 0x0FFFFF, more[1], more[1]);
	arc68kMap(&bus, 0x0F8000, 0x0F8FFF, board.palette, board.palette);
	arc68kMap(&bus, 0x1F0000, 0x1FFFFF, more[2], more[2]);
	arc68kMap(&bus, 0x1F8000, 0x1F8FFF, board.list, board.list);
	for (uint32_t at = 0xF00000; at < 0x1000000; at += 0x20000) {  // (MAME has a whole megabyte here. The program uses the last 64 KiB.)
		arc68kMap(&bus, at, at + 0x1FFFF, board.work, board.work);
	}
}

static bool load(char* problem, size_t size) {
	static const char* const names[2][PORTS] = { { "P1", "P2", "SYSTEM", "DSW0", "DSW1" }, { "P1", "P2", "SYSTEM", "DSWA", "DSWB" } };
	const char* const name = arcGame.set->machine;
	memset(&hw, 0, sizeof(hw));
	bool const first = !strcmp(name, "bigstrkb");
	if (!first && strcmp(name, "bestleag")) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", name);
		return false;
	}
	hw.kind = first ? BIGSTRKB : !strcmp(arcGame.wiredAs->name, "bestleaw") ? BESTLEAW : BESTLEAG;
	hw.okiHertz = first ? 4000000 : 1000000;     // (the second was set by ear in MAME)
	struct ArcMemory* const program = (struct ArcMemory*) arcMemory("maincpu");
	hw.samples[0] = arcMemory(first ? "oki1" : "oki"), hw.samples[1] = first ? arcMemory("oki2") : NULL;
	bool good = program && program->size >= (first ? 0x80000 : 0x40000) && hw.samples[0] && (hw.samples[1] || !first);
	good = good && tilesLoad(&hw.small, first ? "fgtiles" : "gfx1", 8, !first, !first) && tilesLoad(&hw.large, first ? "bgtiles" : "gfx1", 16, !first, false)
		&& tilesLoad(&hw.bodies, first ? "sprites" : "gfx2", 16, !first, false);
	if (!good) {
		unload();
		snprintf(problem, size, "ROMs are missing");
		return false;
	}
	hw.program = (uint16_t*) (void*) program->data;
	arcWordsToHost(program->data, program->size);
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(names[!first][i]);
	}
	for (unsigned i = 0; i < COLORS; i++) {
		pens[i >> 4][i & 15] = (uint16_t) ((i & 15) == CLEAR && i >= 0x100 ? ARC_CLEAR : i);  // (the rear map covers everything)
	}
	busSet();
	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.aspect = 4.0 / 3.0, arcOutput.frameRate = 60;
	arcOutput.soundRate = RATE;
	arcWork = (struct ArcWork) { ARC_BIG(board.work), sizeof(board.work), 0xFE0000 };
	arcWatched[0] = arcWork;
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.map[REAR], sizeof(board.map[REAR]), 0x0E0000 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) board.map[FRONT], sizeof(board.map[FRONT]), 0x0E8000 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) board.map[SMALL], sizeof(board.map[SMALL]), first ? 0x0EC000 : 0x0F0000 };
	arcWatched[4] = (struct ArcWork) { (uint8_t*) board.list, 0x800, first ? 0x1F8000 : 0x200000 };
	arcWatched[5] = (struct ArcWork) { (uint8_t*) board.palette, 0x800, first ? 0x0F8000 : 0x100000 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&spoken[0]);
	if (first) {
		arcStreamPart(&spoken[1]);
		arcStatePart(more, sizeof(more), NULL);
	}
	return true;
}

// --- Running ---

static void power(void) {
	double const rate = (double) hw.okiHertz / OKI_CLOCKS;
	memset(&board, 0, sizeof(board)), memset(more, 0, sizeof(more));
	board.late = arcMameLike;                        // (MAME's screens start at a blank that nobody is told of)
	clocksSet();
	for (unsigned i = 0; i < 2; i++) {
		bigstrkbOkiPower(&board.oki[i], true);
		arcStreamSet(&spoken[i], rate, RATE, hw.kind == BIGSTRKB ? 16 * 0.30 : 16);
	}
	arc68kPower(&board.cpu, &bus);
}

// From one blank's start to the next
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	clocksSet();
	if (!board.late) {
		arc68kIrq(&board.cpu, 6);                // (until it is taken)
	}
	board.late = 0;
	arc68kRun(&board.cpu, &bus, arcCycles(&board.clock, TICKS_FRAME));
	draw();
	arc68kFrame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));

	uint64_t const due = (uint64_t) TICKS_FRAME * RATE + board.mixRest;
	unsigned const n = (unsigned) (due / BASE_HERTZ);
	board.mixRest = due % BASE_HERTZ;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	okiTo(TICKS_FRAME);
	board.okiAt = 0;
	for (unsigned i = 0; i < 2 && hw.samples[i]; i++) {
		arcStreamMix(&spoken[i], sums, n);
	}
	arcSoundFinish(sums, n);
}

static void mode(void) {
}

const struct ArcBoard bigstrkbBoard = { "Copies of a Mega System 1 game", load, unload, power, frame, mode };
