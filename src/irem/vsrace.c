/* Copyright (c) Nicola Salmoria
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's vsystem/f1gp.cpp and vsystem/crshrace.cpp (BSD-3-Clause). */

// Video System's boards of 1991 to 1993 for races: a 68000 (f1gp and f1gp2 have a second one, for a serial line to a second cabinet), a large map that
// Konami's 053936 turns and zooms, a front map of 8 by 8 dots with 256 colors, and sprites: two pairs of VS8904 and VS8905 on f1gp, a VS9108 on the later
// two. The tiles of f1gp's large map are in a RAM. The sound's side is in vssound.c; f1gpbl, a copy, has an MSM6295 for the main processor instead, and
// turns the map with registers of its own.
//
// Nothing hangs on the serial line here. How the picture is turned round for a second player isn't known, and is left out as in MAME.

#include "vsrace.h"
#include "../konami/k053936.h"
#include "msm6295.h"
#include "vsserial.h"
#include "vssound.h"
#include "vsspr.h"

#include <stdio.h>
#include <string.h>

enum {
	WIDTH = 320, LINES = 256, RATE = 60, TICKS_FRAME = LINES * 400, HERTZ = RATE * TICKS_FRAME, SLICES = 100,
	OKI_HERTZ = 1000000, OKI_STEP = 22,                  // (six of the output's samples to one of the MSM6295's)
	COLORS = 0x800, CLEAR = 15, NOTHING = 0xFF,
};
enum Kind { F1GP, F1GP2, F1GPBL, CRSHRACE };
enum Port { FIRST, SECOND, THIRD, DSW_A, DSW_B, DSW_C, PORTS };
static const struct Machine {
	const char* name;
	uint32_t hertz;
	uint16_t top, height;                                // the first line that is seen, and how many are
	uint16_t turningPens, bodyPens;
	int right, down;                                     // where the 053936 begins
} machines[] = {
	[F1GP] = { "f1gp", 10000000, 8, 240, 0x300, 0x100, -58, -2 }, [F1GP2] = { "f1gp2", 10000000, 0, 224, 0x100, 0x200, -48, -21 },
	[F1GPBL] = { "f1gpbl", 10000000, 8, 240, 0x300, 0x100, 0, 0 }, [CRSHRACE] = { "crshrace", 16000000, 0, 224, 0x100, 0x200, -48, -21 },
};

static struct {
	struct Arc68k cpu, second;
	struct ArcClock clock, secondClock, okiClock;
	struct Msm6295 oki;
	int64_t okiAt, mixAt;
	struct VsSerial serial;
	struct K053936 turned;
	uint16_t work[0x8000], secondWork[0x2000], shared[0x800];
	uint16_t front[0x800], map[0x1000], palette[COLORS];
	uint16_t tiles[0x20000];                             // f1gp's and f1gpbl's: of the large map
	uint16_t bodies[0x1000], looks[0x8000];              // the sprites, and the table of their tiles' numbers: f1gp has two of 1000h words
	uint16_t laterBodies[0x1000], laterLooks[0x8000];    // crshrace's, as they were at the last blank (f1gpbl has two small RAMs in the first)
	uint16_t scroll[2], copyScroll, copyTurn[5];
	uint8_t bank, control, asks, late;                   // asks: of the second 68000's interrupts, the blank's
	uint8_t spare[4];
} board;
static struct {
	enum Kind kind;
	const struct Machine* machine;
	const uint32_t* port[PORTS];
	const struct ArcMemory *front, *samples;
	struct ArcTiles turning, bodies[2];
} hw;
static struct Arc68kBus bus, secondBus;
static struct ArcStream spoken;
static uint16_t dots[LINES * WIDTH], numbers[COLORS];
static uint8_t there[LINES * WIDTH];
static uint8_t unpacked[0x800][256], isUnpacked[0x800];  // the tiles in the RAM, as far as this picture has them

static void put(uint16_t* to, uint16_t data, uint16_t mask) {
	*to = (uint16_t) ((*to & ~mask) | (data & mask));
}

// --- The picture ---

static void cell(unsigned column, unsigned row, struct K053936Cell* c) {
	unsigned const word = board.map[row * 64 + column];
	c->color = hw.machine->turningPens + (word >> 12) * 16u;
	if (hw.kind == F1GP2 || hw.kind == CRSHRACE) {
		unsigned const tile = hw.kind == F1GP2 ? (word & 0x7FF) + board.bank * 0x800u : (word & 0xFFF) + board.bank * 0x1000u;
		c->dots = hw.turning.dots + (size_t) (tile % hw.turning.count) * 256;
		return;
	}
	unsigned const tile = word & 0x7FF;
	if (!isUnpacked[tile]) {
		for (unsigned i = 0; i < 256; i++) {
			unpacked[tile][i] = board.tiles[tile * 64 + i / 4] >> (12 - i % 4 * 4) & 15;
		}
		isUnpacked[tile] = 1;
	}
	c->dots = unpacked[tile];
}

static void turningDraw(bool solid) {
	struct K053936Wiring const wiring = { .columns = 64, .rows = 64, .right = hw.machine->right, .down = hw.machine->down, .endless = true, .clear = CLEAR,
		.cell = cell };
	struct KonamiPicture picture = { .width = WIDTH, .height = LINES, .from = hw.machine->top, .to = hw.machine->top + hw.machine->height, .dots = dots,
		.marks = there };
	k053936Draw(&board.turned, &wiring, &picture, solid, 0);
}

static void copyTurningDraw(void) {                      // f1gpbl's
	const uint16_t* const r = board.copyTurn;
	uint32_t const across = (uint32_t) (int16_t) r[1] << 5, along = (uint32_t) (int16_t) r[3] << 5;
	for (unsigned y = 0; y < LINES; y++) {
		uint32_t u = ((uint32_t) r[0] + 328) << 13, v = (uint32_t) r[2] << 13;
		u -= y * across, v += y * along;
		for (unsigned x = 0; x < WIDTH; x++, u += along, v += across) {
			struct K053936Cell c;
			cell(u >> 20 & 63, v >> 20 & 63, &c);
			dots[y * WIDTH + x] = (uint16_t) (c.color + c.dots[(v >> 16 & 15) * 16 + (u >> 16 & 15)]);
		}
	}
}

static void frontDraw(unsigned scrollX, unsigned scrollY, bool solid) {
	unsigned const count = (unsigned) (hw.front->size / 64);
	for (unsigned y = hw.machine->top; y < hw.machine->top + (unsigned) hw.machine->height; y++) {
		unsigned const row = (y + scrollY) & 255;
		for (unsigned x = 0; x < WIDTH; x++) {
			unsigned const at = (x + scrollX) & 511, word = board.front[(row >> 3) * 64 + (at >> 3)];
			bool const turned = word >> 15 && hw.kind != CRSHRACE;
			unsigned const tile = hw.kind == CRSHRACE ? word : word & 0x7FFF;
			uint8_t const dot = hw.front->data[(size_t) (tile % count) * 64 + ((row & 7) ^ (turned ? 7 : 0)) * 8 + (at & 7)];
			if (dot != NOTHING || solid) {
				dots[y * WIDTH + x] = dot, there[y * WIDTH + x] |= VS_FRONT;
			}
		}
	}
}

static uint32_t firstTile(uint32_t number) {
	return board.looks[number & 0x1FFF];
}

static uint32_t secondTile(uint32_t number) {
	return board.looks[0x2000 + (number & 0x1FFF)];
}

static uint32_t f1gp2Tile(uint32_t number) {
	return board.looks[number & 0x3FFF];
}

static uint32_t crshraceTile(uint32_t number) {
	return board.laterLooks[number & 0x7FFF];
}

static void bodiesDraw(struct ArcCanvas* c) {            // the VS9108's
	bool const later = hw.kind == CRSHRACE;
	struct VsSprites2 const all = { later ? board.laterBodies : board.bodies, 512, &hw.bodies[0], numbers + hw.machine->bodyPens, 31,
		later ? crshraceTile : f1gp2Tile, 0, 0, 0, 0, NULL };
	vsSprites2Draw(c, NULL, &all);
}

static void pairDraw(struct ArcCanvas* c, unsigned pair, bool behind) {
	struct VsSprites const s = { .words = board.bodies + pair * 0x200, .tiles = &hw.bodies[pair], .pens = numbers + (pair ? 0x200 : 0x100),
		.tile = pair ? secondTile : firstTile };
	vsSpritesDraw(c, there, &s, VS_ALL, behind, false);
}

static void copyBodiesDraw(struct ArcCanvas* c) {        // f1gpbl's: a list that ends with a sign, each sprite's line in the entry before it
	const uint16_t* const list = board.bodies;
	unsigned last = 0x1000 - 4;
	for (unsigned at = 4; at < 0x1000; at += 4) {
		if (list[at - 1] == 0xFFFF) {
			last = at - 4;
			break;
		}
	}
	for (unsigned at = last; at >= 4; at -= 4) {
		int const x = (list[at + 2] & 0x3FF) - 48, y = 241 - (list[at - 1] & 0x3FF);
		unsigned const code = list[at] & 0x3FFF, look = list[at + 1], pair = code >> 13;
		const struct ArcTiles* const tiles = &hw.bodies[pair];
		struct VsCell const s = { tiles->dots + (size_t) ((code & 0x1FFF) % tiles->count) * 256, numbers + (pair ? 0x200 : 0x100) + (look & 15) * 16,
			look >> 11 & 1, look >> 15, 32, 32 };
		vsCellDraw(c, there, &s, x, y, true), vsCellDraw(c, there, &s, x - 512, y, true);
	}
}

static void draw(void) {
	if (arcPictureSkipped) {
		return;
	}
	static uint32_t hues[COLORS];
	int const top = hw.machine->top, bottom = top + hw.machine->height;
	struct ArcCanvas canvas = { dots, WIDTH, LINES, 0, top, WIDTH, bottom };
	unsigned const how = board.control & 7;
	for (unsigned i = 0; i < COLORS; i++) {
		unsigned const c = board.palette[i], high = c >> 10 & 31, middle = c >> 5 & 31, low = c & 31;
		unsigned const red = hw.kind == CRSHRACE ? low : high, green = hw.kind == CRSHRACE ? high : middle, blue = hw.kind == CRSHRACE ? middle : low;
		hues[i] = (red << 3 | red >> 2) << 16 | (green << 3 | green >> 2) << 8 | (blue << 3 | blue >> 2);
	}
	memset(there, 0, sizeof(there)), memset(isUnpacked, 0, sizeof(isUnpacked));
	arcCanvasStart(&canvas, hw.kind == CRSHRACE ? 0x1FF : 0);
	if (hw.kind == F1GP) {
		turningDraw(true), frontDraw(board.scroll[0], board.scroll[1], false);
		pairDraw(&canvas, 0, board.control == 0), pairDraw(&canvas, 1, true);  // (which bits put the first pair before the front map isn't known)
	} else if (hw.kind == F1GPBL) {
		copyTurningDraw(), frontDraw(0, board.copyScroll + 8u, false), copyBodiesDraw(&canvas);
	} else if (how & 4 || (hw.kind == F1GP2 && how == 3)) {
		memset(arcPicture, 0, sizeof(arcPicture[0]) * (size_t) (WIDTH * hw.machine->height));
		return;
	} else if (hw.kind == F1GP2) {
		if (how == 2) {
			frontDraw(board.scroll[0] + 80u, board.scroll[1] + 26u, true), turningDraw(false), bodiesDraw(&canvas);
		} else if (how == 1) {
			turningDraw(true), frontDraw(board.scroll[0] + 80u, board.scroll[1] + 26u, false), bodiesDraw(&canvas);
		} else {
			turningDraw(true), bodiesDraw(&canvas), frontDraw(board.scroll[0] + 80u, board.scroll[1] + 26u, false);
		}
	} else if ((board.control & 0xFB) == 0) {
		bodiesDraw(&canvas), frontDraw(0, 0, false), turningDraw(false);
	} else if ((board.control & 0xFB) <= 2) {
		frontDraw(0, 0, false), turningDraw(false), bodiesDraw(&canvas);
	}
	arcCanvasShow(&canvas, 0, top, hues);
}

// --- f1gpbl's sound ---

static inline uint8_t okiByte(const struct ArcMemory* m, uint32_t at) {
	return at < m->size ? m->data[at] : 0;
}
#define MSM6295_NAME(x) vsraceOki##x
#define MSM6295_BUS const struct ArcMemory
#define MSM6295_ROM(m, s, a) okiByte((m), (a))
#include "msm6295.inc"

static void okiTo(uint64_t ticks) {
	int64_t const until = arcCycles(&board.okiClock, ticks), each = vsraceOkiDivider(&board.oki);
	for (; board.okiAt + each <= until; board.okiAt += each) {
		int32_t loud = 0;
		if (!vsraceOkiRun(hw.samples, &board.oki, &loud, 1)) {
			loud = 0;
		}
		arcStreamAdd(&spoken, loud, loud);
	}
}

static void okiFrame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	okiTo(TICKS_FRAME);
	unsigned const n = (unsigned) ((arcCycles(&board.okiClock, TICKS_FRAME) - board.mixAt) / OKI_STEP);
	board.mixAt += (int64_t) n * OKI_STEP;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&spoken, sums, n);
	arcSoundFinish(sums, n);
	int64_t const passed = arcClockFrame(&board.okiClock, TICKS_FRAME);
	board.okiAt -= passed, board.mixAt -= passed;
}

// --- The second 68000 and its serial line ---

static void secondIrq(int64_t cycle) {
	arc68kIrq(&board.second, vsSerialAsks(&board.serial, cycle) ? 3 : board.asks ? 1 : 0);
}

static void secondTaken(int level) {                     // (the 6850 asks until it is served)
	board.asks = level == 1 ? 0 : board.asks;
	secondIrq(arc68kNow());
}

static uint16_t secondRead(uint32_t address, uint16_t mask) {
	if (address != 0xFFF030 || !(mask & 0xFF)) {
		return 0;
	}
	return vsSerialStatus(&board.serial, arc68kNow());
}

static void secondWrite(uint32_t address, uint16_t data, uint16_t mask) {
	if (!(mask & 0xFF)) {
		return;
	} else if (address == 0xFFF030) {
		vsSerialControl(&board.serial, (uint8_t) data, arc68kNow());
	} else if (address == 0xFFF032) {
		vsSerialSend(&board.serial, arc68kNow());
	}
	arc68kStop();
}

static void secondTo(uint64_t ticks) {
	int64_t const until = arcCycles(&board.secondClock, ticks);
	do {
		int64_t const empty = board.serial.emptyAt;
		secondIrq(board.second.clock);
		arc68kRun(&board.second, &secondBus, empty > board.second.clock && empty < until ? empty : until);
	} while (board.second.clock < until);
}

// --- The main 68000's bus ---

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arc68kNow());
}

static void taken(int level) {
	(void) level;
	arc68kIrq(&board.cpu, 0);
}

static uint16_t* wordAt(uint32_t address) {              // of the memories that don't fill a page
	if ((address & 0xFEFC00) == 0xF00000 && (hw.kind == F1GP || hw.kind == F1GPBL)) {
		return (hw.kind == F1GP ? board.bodies : board.laterBodies) + (address >> 7 & 0x200) + (address >> 1 & 0x1FF);
	} else if (hw.kind == F1GPBL) {
		return address == 0xFFF00A ? &board.copyScroll : address >= 0xFFF800 && address < 0xFFF80A ? &board.copyTurn[address >> 1 & 7] : NULL;
	}
	return NULL;
}

static uint16_t readOther(uint32_t address, uint16_t mask) {
	(void) mask;
	const uint16_t* const word = wordAt(address);
	if (word) {
		return *word;
	}
	bool const last = hw.kind == CRSHRACE, copy = hw.kind == F1GPBL;
	switch (address) {
	case 0xFFF000: return (uint16_t) *hw.port[FIRST];
	case 0xFFF002: return (uint16_t) *hw.port[SECOND];
	case 0xFFF004: return (uint16_t) *hw.port[DSW_A];
	case 0xFFF006: return (uint16_t) (last ? (*hw.port[DSW_C] & 0x7FFF) | (vsSoundWaits(nowTicks()) ? 0x8000 : 0) : *hw.port[DSW_B]);
	case 0xFFF008: return !last && !copy && vsSoundWaits(nowTicks()) ? 0xFF : 0;
	case 0xFFF00A: return (uint16_t) (last ? *hw.port[DSW_B] : hw.kind == F1GP2 ? *hw.port[DSW_C] : 0);
	case 0xFFF00E:
		if (copy) {
			okiTo(nowTicks());
			return vsraceOkiRead(&board.oki);
		}
		return (uint16_t) (last ? *hw.port[THIRD] : 0);
	case 0xFFF050: return (uint16_t) (hw.kind == F1GP || copy ? *hw.port[DSW_C] : 0);
	default: return 0;
	}
}

static void writeOther(uint32_t address, uint16_t data, uint16_t mask) {
	bool const low = mask & 0x00FF, last = hw.kind == CRSHRACE, copy = hw.kind == F1GPBL;
	uint32_t const turned = hw.kind == F1GP ? 0xFFF040 : 0xFFF020, scroll = hw.kind == F1GP ? 0xFFF002 : 0xFFF044;
	uint16_t* const word = wordAt(address);
	if (word) {
		put(word, data, mask);
	} else if (address == 0xFFC000 && last && low) {
		board.bank = (uint8_t) data;
	} else if (copy) {
		if (address == 0xFFF00E && low) {
			okiTo(nowTicks());
			vsraceOkiWrite(hw.samples, &board.oki, (uint8_t) data);
		}
	} else if (address == 0xFFF000) {
		board.control = low ? (uint8_t) data & 0xDF : board.control;
		board.bank = hw.kind == F1GP2 && mask & 0xFF00 ? (uint8_t) (data >> 8) : board.bank;
	} else if (address == 0xFFF008) {
		if (low) {
			vsSoundSend(nowTicks(), (uint8_t) data);
		}
	} else if (address >= turned && address < turned + 0x20) {
		put(&board.turned.registers[address >> 1 & 15], data, mask);
	} else if ((address == scroll || address == scroll + 2) && !last) {
		put(&board.scroll[(address - scroll) >> 1], data, mask);
	}
}

// --- Loading ---

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) hw.machine->hertz * arcCpuPercent / 100, board.secondClock.hertz = hw.machine->hertz, board.okiClock.hertz = OKI_HERTZ;
	board.clock.base = board.secondClock.base = board.okiClock.base = HERTZ;
	board.clock.rest %= HERTZ, board.secondClock.rest %= HERTZ, board.okiClock.rest %= HERTZ;
}

static void stateLoaded(void) {
	clocksSet();
	board.late &= 1, board.asks &= 1;
	arc68kLoaded(&board.cpu), arc68kLoaded(&board.second);
	vsSerialLoaded(&board.serial);
	board.okiAt = board.okiAt <= 0 && board.okiAt > -165 ? board.okiAt : 0, board.mixAt = board.mixAt <= 0 && board.mixAt > -OKI_STEP ? board.mixAt : 0;
	vsraceOkiLoaded(&board.oki);
	arcStreamLoaded(&spoken);
}

static bool tilesLoad(struct ArcTiles* to, const char* tag, bool lowFirst) {
	const struct ArcMemory* const rom = arcMemory(tag);
	if (!rom || rom->size < 128) {
		return false;
	}
	struct ArcLayout l = { .width = 16, .height = 16, .planes = 4, .plane = { 0, 1, 2, 3 }, .step = 1024, .count = (uint32_t) rom->size / 128 };
	for (unsigned i = 0; i < 16; i++) {
		l.x[i] = (i ^ lowFirst) * 4, l.y[i] = i * 64;
	}
	return arcTilesLoad(to, rom, &l);
}

static uint8_t* wordsOf(const char* tag, uint32_t least) {  // of a ROM, for the 68000
	struct ArcMemory* const m = arcMemory(tag);
	if (!m || m->size < least) {
		return NULL;
	}
	arcWordsToHost(m->data, m->size);
	return m->data;
}

static void unload(void) {
	arcTilesFree(&hw.turning), arcTilesFree(&hw.bodies[0]), arcTilesFree(&hw.bodies[1]);
	memset(&hw, 0, sizeof(hw));
}

static void busSet(const uint8_t* program, const uint8_t* more, const uint8_t* tiles, const uint8_t* second) {
	memset(&bus, 0, sizeof(bus)), memset(&secondBus, 0, sizeof(secondBus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.acknowledge = taken;
	secondBus.readOther = secondRead, secondBus.writeOther = secondWrite, secondBus.acknowledge = secondTaken;
	arc68kMap(&bus, 0xFFD000, 0xFFDFFF, board.front, board.front), arc68kMap(&bus, 0xFFE000, 0xFFEFFF, board.palette, board.palette);
	if (hw.kind == CRSHRACE) {
		arc68kMap(&bus, 0x000000, 0x07FFFF, program, NULL), arc68kMap(&bus, 0x300000, 0x3FFFFF, more, NULL);
		arc68kMap(&bus, 0x400000, 0x4FFFFF, tiles, NULL), arc68kMap(&bus, 0x500000, 0x5FFFFF, tiles, NULL);
		arc68kMap(&bus, 0xA00000, 0xA0FFFF, board.looks, board.looks), arc68kMap(&bus, 0xD00000, 0xD01FFF, board.map, board.map);
		arc68kMap(&bus, 0xE00000, 0xE01FFF, board.bodies, board.bodies), arc68kMap(&bus, 0xFE0000, 0xFEFFFF, board.work, board.work);
		return;
	}
	arc68kMap(&bus, 0x000000, 0x03FFFF, program, NULL), arc68kMap(&bus, 0x100000, 0x2FFFFF, more, NULL);
	arc68kMap(&bus, 0xFF8000, 0xFFBFFF, board.work, board.work), arc68kMap(&bus, 0xFFC000, 0xFFCFFF, board.shared, board.shared);
	if (hw.kind == F1GP2) {
		arc68kMap(&bus, 0xA00000, 0xA07FFF, board.looks, board.looks), arc68kMap(&bus, 0xD00000, 0xD01FFF, board.map, board.map);
		arc68kMap(&bus, 0xE00000, 0xE00FFF, board.bodies, board.bodies);
	} else {
		arc68kMap(&bus, 0xA00000, 0xBFFFFF, tiles, NULL), arc68kMap(&bus, 0xC00000, 0xC3FFFF, board.tiles, board.tiles);
		for (uint32_t at = 0xD00000; at < 0xD08000; at += 0x2000) {
			arc68kMap(&bus, at, at + 0x1FFF, board.map, board.map);
		}
		arc68kMap(&bus, 0xE00000, 0xE07FFF, board.looks, board.looks);
	}
	if (hw.kind == F1GPBL) {
		arc68kMap(&bus, 0x800000, 0x801FFF, board.bodies, board.bodies);
	}
	arc68kMap(&secondBus, 0x000000, 0x01FFFF, second, NULL), arc68kMap(&secondBus, 0xFF8000, 0xFFBFFF, board.secondWork, board.secondWork);
	arc68kMap(&secondBus, 0xFFC000, 0xFFCFFF, board.shared, board.shared);
}

static bool load(char* problem, size_t size) {
	static const char* const raceNames[PORTS] = { "INPUTS", "WHEEL", NULL, "DSW1", "DSW2", "DSW3" };
	static const char* const lastNames[PORTS] = { "P1", "P2", "P3", "DSW0", "DSW1", "DSW2" };
	static const struct VsSoundWires sounds[2] = {
		{ .chip = 0x18, .bank = 0x00, .latch = 0x14, .heard = 0x14, .banks = 2, .hertz = 5000000, .chipHertz = 8000000, .fm = 1, .psg = 0.75 },
		{ .chip = 0x08, .bank = 0x00, .latch = 0x04, .heard = 0x04, .banks = 4, .hertz = 4000000, .chipHertz = 8000000, .fm = 1, .psg = 0.75 },
	};
	const char* const name = arcGame.set->machine;
	memset(&hw, 0, sizeof(hw));
	for (unsigned i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		if (!strcmp(name, machines[i].name)) {
			hw.kind = (enum Kind) i, hw.machine = &machines[i];
		}
	}
	if (!hw.machine) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", name);
		return false;
	}
	bool const last = hw.kind == CRSHRACE, copy = hw.kind == F1GPBL, packed = last || hw.kind == F1GP2;
	uint8_t* const program = wordsOf("maincpu", last ? 0x80000 : 0x40000);
	uint8_t* const more = wordsOf("user1", last ? 0x100000 : 0x200000);
	uint8_t* const tiles = hw.kind == F1GP2 ? more : wordsOf("user2", last ? 0x100000 : 0x200000);
	uint8_t* const second = last ? program : wordsOf("sub", 0x20000);
	const struct ArcMemory* const talker = copy ? NULL : arcMemory("audiocpu");
	hw.front = arcMemory(last ? "chars" : "fgtiles"), hw.samples = copy ? arcMemory("oki") : NULL;
	if (!program || !more || !tiles || !second || !hw.front || hw.front->size < 64 || (copy ? !hw.samples : !talker || talker->size < 0x20000)
			|| (packed && !tilesLoad(&hw.turning, last ? "tiles" : "roztiles", false)) || !tilesLoad(&hw.bodies[0], last ? "sprites" : "sprites1", true)
			|| (!packed && !tilesLoad(&hw.bodies[1], "sprites2", true))) {
		unload();
		snprintf(problem, size, "ROMs are missing");
		return false;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		const char* const tag = last ? lastNames[i] : raceNames[i];
		hw.port[i] = tag ? arcPort(tag) : NULL;
	}
	for (unsigned i = 0; i < COLORS; i++) {
		numbers[i] = (uint16_t) i;
	}
	busSet(program, more, tiles, second);
	arcOutput.width = WIDTH, arcOutput.height = hw.machine->height;
	arcOutput.aspect = 4.0 / 3.0, arcOutput.frameRate = RATE;
	arcWork = (struct ArcWork) { ARC_BIG(board.work), last ? 0x10000 : 0x4000, last ? 0xFE0000 : 0xFF8000 };
	arcWatched[0] = arcWork;
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.front, sizeof(board.front), 0xFFD000 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) board.map, sizeof(board.map), 0xD00000 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) board.palette, sizeof(board.palette), 0xFFE000 };
	if (last) {
		arcWatched[4] = (struct ArcWork) { (uint8_t*) board.bodies, sizeof(board.bodies), 0xE00000 };
	} else {
		arcWatched[4] = (struct ArcWork) { (uint8_t*) board.shared, sizeof(board.shared), 0xFFC000 };
	}
	arcStatePart(&board, sizeof(board), stateLoaded);
	if (copy) {
		arcOutput.soundRate = (double) OKI_HERTZ / OKI_STEP;
		arcStreamPart(&spoken);
	} else {
		vsSoundLoad(&sounds[last], talker->data, talker->data + (last ? 0 : 0x8000), HERTZ);
	}
	return true;
}

static void power(void) {
	memset(&board, 0, sizeof(board));
	board.late = arcMameLike;                            // (MAME's screens start at a blank that nobody is told of)
	vsSerialPower(&board.serial);
	clocksSet();
	if (hw.kind == F1GPBL) {
		vsraceOkiPower(&board.oki, true);
		arcStreamSet(&spoken, (double) OKI_HERTZ / vsraceOkiDivider(&board.oki), arcOutput.soundRate, 16);
	} else {
		vsSoundPower();
	}
	arc68kPower(&board.cpu, &bus);
	if (hw.kind != CRSHRACE) {
		arc68kPower(&board.second, &secondBus);
	}
}

static void frame(void) {                                // from one blank's start to the next
	bool const two = hw.kind != CRSHRACE;
	clocksSet();
	if (!board.late) {
		if (!two) {
			memcpy(board.laterBodies, board.bodies, sizeof(board.bodies));
			memcpy(board.laterLooks, board.looks, sizeof(board.looks));
		}
		arc68kIrq(&board.cpu, 1);
		board.asks = two;
	}
	board.late = 0;
	for (unsigned i = 1; i <= (two ? SLICES : 1); i++) {
		uint64_t const until = two ? (uint64_t) TICKS_FRAME * i / SLICES : TICKS_FRAME;
		arc68kRun(&board.cpu, &bus, arcCycles(&board.clock, until));
		if (two) {
			secondTo(until);
		}
	}
	draw();
	arc68kFrame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
	if (two) {
		int64_t const passed = arcClockFrame(&board.secondClock, TICKS_FRAME);
		arc68kFrame(&board.second, passed);
		vsSerialFrame(&board.serial, passed);
	}
	if (hw.kind == F1GPBL) {
		okiFrame();
	} else {
		vsSoundFrame(TICKS_FRAME);
	}
}

static void mode(void) {
}

const struct ArcBoard f1gpBoard = { "Video System's boards of f1gp", load, unload, power, frame, mode };
const struct ArcBoard crshraceBoard = { "Video System's board of crshrace", load, unload, power, frame, mode };
