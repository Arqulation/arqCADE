/* Copyright (c) Philip Bennett, Carlos A. Lozano, Rob Rosenbrock, Phil Stroffolino, Ernesto Corvi, David Haywood, R. Belmont
 * Copyright (c) Nicola Salmoria, Paul Hampson, Quench
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's technos/ddragon.cpp, technos/ddragon_v.cpp and technos/chinagat.cpp (BSD-3-Clause). */

// Technos' boards of 1987 and 1988: a 6809 (Hitachi's 6309, whose own instructions no program uses) for the game and a second processor for the
// sprites, which is a 63701, a 6803, a Z80 or another 6809 by the board. The two pass their work through RAM that the first one only sees while the
// second is stopped, or that they share. The picture is a map of tiles of 16 by 16 dots, sprites of up to 32 by 32, and letters over them.

#include "ddragon.h"

#include <stdio.h>
#include <string.h>

#include "../cpu6801.h"
#include "../cpu6805.h"
#include "../cpu6809.h"
#include "../tiles.h"
#include "../ym2203.h"
#include "decosound.h"
#include "msmpair.h"
#include "msmplayer.h"

enum {
	CRYSTAL = 12000000, YM_HERTZ = 3579545, LINES = 272, TICKS_LINE = 768, TICKS_FRAME = LINES * TICKS_LINE, WIDTH = 256, HEIGHT = 240, TOP = 8, BOTTOM = TOP + HEIGHT,
	BLANK = (LINES - HEIGHT) * TICKS_LINE, SLICE = 96,       // ticks that the two processors go on by, one after the other
	RAM = 0x4000, SHARED = 0x2000, HUES = 512, PENS = 16, PALETTES = 16, BANK = 0x4000,
	VOICE_TICKS = 32 * 48,                                   // from one half byte to the next of an MSM5205
};
enum Port { P1, P2, SYSTEM, DSW1, DSW2, PORTS };
enum Tiles { LETTERS, OBJECTS, GROUND, TILE_SETS };
enum Sub { SUB_NONE, SUB_63701, SUB_6803, SUB_6809, SUB_Z80, SUB_SHARING };  // the last: another 6809 that shares the first one's RAM

struct Machine {
	const char* name;
	enum Sub sub;
	uint8_t mainTicks, subTicks;        // to a cycle
	uint16_t letters, ground, objects, objectsSize, low, high;  // where these are for the main processor; the colors' two bytes last
	bool largeLetters;                  // 16 bits: four of the tile's number, and four of its colors
	bool manyObjects;                   // five bits of a sprite's number, three of its colors
	bool guarded;                       // by a 68705
	bool plain;                         // it can't turn the picture, and has two banks
	bool wraps;                         // a sprite that is a little beyond the left or the upper edge comes in again at the other one
	struct DecoSound* sound;
	const char* const* ports;
};

static struct {
	struct Arc6809 main, sub;
	struct Arc6801 small;
	struct ArcZ80 z80;
	struct Arc6805 guard;
	struct ArcClock clock, subClock;
	struct MsmPair voices;
	struct MsmPlayer player;
	struct Ym2203 second;
	uint8_t ram[RAM];                   // the main processor's, at its addresses; the memory it shares with the other in the middle
	uint8_t own[0x1000];                // the other's
	uint8_t scroll[4];                  // across and down, the lower byte first
	uint8_t bank, subBank, turned;
	uint8_t nmi, subNmi;                // these lines are held
	uint8_t held, halted;               // the other processor
	uint8_t subPort, subDrives;         // its port 6
	uint8_t toGuard, fromGuard;
	uint8_t late;
	uint8_t spare[2];
} board;
static struct {
	const struct Machine* machine;
	const uint32_t* port[PORTS];
	const uint8_t *program, *sub;
	uint32_t programSize;
	struct ArcTiles tiles[TILE_SETS];
	unsigned drawn;                     // up to this line of the picture
	bool answered;                      // tstrike, whose guard's program belongs to another version: MAME answers in its place
	bool secondOpn, voices, player;     // what the sound's processor has besides
} hw;
static struct Arc6809Bus bus, subBus;
static struct Arc6801Bus smallBus;
static struct ArcZ80Bus z80Bus;
static struct Arc6805Bus guardBus;
static struct ArcStream fm, psg;
static uint16_t dots[WIDTH * 256], pens[TILE_SETS + 1][PALETTES][PENS];  // the last for the map, in which nothing shows through
static struct ArcCanvas canvas = { .dots = dots, .width = WIDTH, .height = 256 };

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, board.main.clock);
}

// --- The picture ---

static struct ArcCell groundCell(unsigned column, unsigned row) {
	const uint8_t* const at = board.ram + hw.machine->ground + 2 * ((column & 15) | (row & 15) << 4 | (column & 16) << 4 | (row & 16) << 5);
	return (struct ArcCell) { .tile = at[1] | (at[0] & 7u) << 8, .pens = pens[TILE_SETS][at[0] >> 3 & 7], .flipX = at[0] & 0x40, .flipY = at[0] & 0x80 };
}

static struct ArcCell letterCell(unsigned column, unsigned row) {
	const uint8_t* const at = board.ram + hw.machine->letters + 2 * (row * 32 + column);
	unsigned const bits = hw.machine->largeLetters ? 4 : 5;
	return (struct ArcCell) { .tile = at[1] | (at[0] & (hw.machine->largeLetters ? 15u : 7u)) << 8, .pens = pens[LETTERS][at[0] >> bits] };
}

static void objectsDraw(void) {
	enum { SHOWN = 0x80, FLIP_X = 8, FLIP_Y = 4, FAR_X = 2, FAR_Y = 1, SIZE = 5, RIGHT = 240, LOW = 240 };
	const struct Machine* const m = hw.machine;
	const uint8_t* const list = board.ram + m->objects;
	for (unsigned i = 0; i + SIZE <= m->objectsSize; i += SIZE) {
		const uint8_t* const s = list + i;
		uint8_t const how = s[1];
		if (!(how & SHOWN)) {
			continue;
		}
		int x = RIGHT - s[4] + (how & FAR_X ? 256 : 0), y = LOW - s[0] + (how & FAR_Y ? 256 : 0);
		if (m->wraps) {
			x += x < -7 && x > -16 ? 256 : 0, y += y < 1 && y > -8 ? 256 : 0;
		}
		bool const tall = how & 0x10, wide = how & 0x20;
		uint32_t const tile = (s[3] | (s[2] & (m->manyObjects ? 0x1Fu : 0x0Fu)) << 8) & ~(uint32_t) (how >> 4 & 3);
		const uint16_t* const colors = pens[OBJECTS][s[2] >> (m->manyObjects ? 5 : 4) & 7];
		for (unsigned k = 0; k < 4; k++) {  // left to right by two, and down by one
			if ((k < 2 && !wide) || (!(k & 1) && !tall)) {
				continue;
			}
			unsigned const n = (wide && k >= 2 ? 2u : 0u) + (tall && k & 1 ? 1u : 0u);
			arcDraw(&canvas, &hw.tiles[OBJECTS], tile + n, colors, how & FLIP_X, how & FLIP_Y, x - (k < 2 ? 16 : 0), y - (k & 1 ? 0 : 16));
		}
	}
}

// The picture up to this line (without it), as the registers and the RAM are now
static void drawTo(unsigned line) {
	unsigned const from = hw.drawn, to = line > BOTTOM ? BOTTOM : line;
	if (from >= to) {
		return;
	}
	hw.drawn = to;
	uint32_t hues[HUES];
	const uint8_t *const low = board.ram + hw.machine->low, *const high = board.ram + hw.machine->high;
	for (unsigned i = 0; i < HUES; i++) {
		hues[i] = ((low[i] & 15u) << 16 | (low[i] >> 4) << 8 | (high[i] & 15u)) * 17;
	}
	// (Turned round, the lines come from the canvas's other end.)
	canvas.left = 0, canvas.right = WIDTH, canvas.top = (int) (board.turned ? 256 - to : from), canvas.bottom = (int) (board.turned ? 256 - from : to);
	arcMap(&canvas, &hw.tiles[GROUND], 32, 32, board.scroll[0] | (unsigned) board.scroll[1] << 8, board.scroll[2] | (unsigned) board.scroll[3] << 8, false, false, groundCell);
	objectsDraw();
	arcMap(&canvas, &hw.tiles[LETTERS], 32, 32, 0, 0, false, false, letterCell);
	for (unsigned y = from; y < to; y++) {
		const uint16_t* const at = dots + (board.turned ? 255 - y : y) * WIDTH;
		uint32_t* const out = arcPicture + (y - TOP) * WIDTH;
		for (unsigned x = 0; x < WIDTH; x++) {
			out[x] = hues[at[board.turned ? WIDTH - 1 - x : x]];
		}
	}
}

static void changing(void) {            // before something is changed that is seen from the line on that is shown now
	unsigned const line = (unsigned) (nowTicks() / TICKS_LINE);
	if (line > LINES - HEIGHT) {
		drawTo(line - (LINES - BOTTOM));
	}
}

// --- The sound ---

static void secondTo(uint64_t ticks) {
	ym2203To(&board.second, arcCycles(&(struct ArcClock) { .hertz = YM_HERTZ, .base = CRYSTAL }, ticks), &fm, &psg);
}

static int64_t secondNow(void) {
	return arcCycles(&(struct ArcClock) { .hertz = YM_HERTZ, .base = CRYSTAL }, decoSoundNow());
}

static uint8_t playerRead(uint32_t address) {
	if (hw.secondOpn) {
		secondTo(decoSoundNow());
		return ym2203Read(&board.second, address & 1, secondNow());
	}
	return hw.voices ? msmPairIdle(&board.voices, decoSoundNow()) : 0;
}

static void playerWrite(uint32_t address, uint8_t data) {
	if (hw.secondOpn) {
		secondTo(decoSoundNow());
		ym2203Write(&board.second, address & 1, data, secondNow());
		return;
	}
	if (hw.voices) {
		msmPairWrite(&board.voices, decoSoundNow(), address & 7, data);
	} else if (hw.player) {
		msmPlayerWrite(&board.player, decoSoundNow(), data);
	}
}

// --- The other processor ---

static bool subStopped(void) {
	return board.held || board.halted;
}

static void mainAsked(bool asks) {      // the other processor's interrupt for the main one
	board.main.irq = asks;
}

static void subNmi(bool asks) {
	if (asks && !board.subNmi) {
		switch (hw.machine->sub) {
		case SUB_63701: case SUB_6803: arc6801Nmi(&board.small); break;
		case SUB_6809: arc6809Nmi(&board.sub); break;
		case SUB_Z80: board.z80.nmi = 1; break;
		default: break;
		}
	}
	board.subNmi = asks;
}

static void subReset(void) {
	switch (hw.machine->sub) {
	case SUB_63701: case SUB_6803: arc6801Reset(&board.small, &smallBus); break;
	case SUB_6809: arc6809Reset(&board.sub, &subBus); break;
	case SUB_Z80: arcZ80Reset(&board.z80); break;
	default: break;
	}
}

static int64_t* subClockOf(void) {
	switch (hw.machine->sub) {
	case SUB_63701: case SUB_6803: return &board.small.clock;
	case SUB_Z80: return &board.z80.clock;
	default: return &board.sub.clock;
	}
}

static void subTo(uint64_t ticks) {
	if (hw.machine->sub == SUB_NONE) {
		return;
	}
	int64_t const until = arcCycles(&board.subClock, ticks);
	int64_t* const clock = subClockOf();
	if (subStopped()) {
		if (hw.machine->sub == SUB_63701 || hw.machine->sub == SUB_6803) {
			uint8_t const held = board.small.held;
			board.small.held = 1;               // (its counter stands still with it)
			arc6801Run(&board.small, &smallBus, until);
			board.small.held = held;
		}
		*clock = *clock < until ? until : *clock;
		return;
	}
	switch (hw.machine->sub) {
	case SUB_63701: case SUB_6803: arc6801Run(&board.small, &smallBus, until); break;
	case SUB_Z80: arcZ80Run(&board.z80, &z80Bus, until); break;
	default: arc6809Run(&board.sub, &subBus, until); break;
	}
}

// Before the main processor does something that the other one sees. (A 6809 can't be run from another one's own call: the slices have to do.)
static void subToNow(void) {
	if (hw.machine->sub == SUB_63701 || hw.machine->sub == SUB_6803 || hw.machine->sub == SUB_Z80) {
		subTo(nowTicks());
	}
}

static void portWritten(uint8_t data, uint8_t letsGo, uint8_t asks) {  // two of its port's bits: a zero lets go of its NMI, a rise asks the main processor
	if (!(data & letsGo)) {
		subNmi(false);
	}
	if (!(board.subPort & asks) && data & asks) {
		mainAsked(true);
	}
	board.subPort = data;
}

static uint8_t smallRead(uint16_t a) {
	enum { INSIDE_END = 0x140, OWN_END = 0x1000 };
	if ((a & 0xFE00) == 0x8000) {
		return board.ram[SHARED + (a & 0x1FF)];
	}
	return a >= 0x100 && a < (smallBus.kind == ARC_63701 ? INSIDE_END : OWN_END) ? board.own[a] : 0xFF;
}

static void smallWrite(uint16_t a, uint8_t data) {
	enum { INSIDE_END = 0x140, OWN_END = 0x1000, PORT_6_DRIVES = 0x16, PORT_6 = 0x17 };
	if ((a & 0xFE00) == 0x8000) {
		board.ram[SHARED + (a & 0x1FF)] = data;
	} else if (a >= 0x100 && a < (smallBus.kind == ARC_63701 ? INSIDE_END : OWN_END)) {
		board.own[a] = data;
	} else if (smallBus.kind == ARC_63701 && a == PORT_6_DRIVES) {
		board.subDrives = data;
	} else if (smallBus.kind == ARC_63701 && a == PORT_6) {
		portWritten(data | (uint8_t) ~board.subDrives, 1, 2);
	}
}

static uint8_t smallIn(unsigned port) {
	(void) port;
	return 0xFF;
}

static void smallOut(unsigned port, uint8_t data, uint8_t driven) {
	(void) driven;
	if (port == 1 && smallBus.kind == ARC_6803) {
		portWritten(data, 8, 0x10);
	}
}

static uint8_t subRead(uint16_t a) {
	return a >= 0x20 && a < 0x100 ? board.own[a] : 0;
}

static void subWrite(uint16_t a, uint8_t data) {
	if (hw.machine->sub == SUB_SHARING) {
		if (a == 0x2000) {
			board.subBank = data & 7;
			arc6809Map(&subBus, 0x4000, 0x7FFF, hw.sub + 0x10000 + board.subBank * BANK, NULL);
		} else if (a == 0x2800) {
			board.sub.irq = 0;
		}
	} else if (a == 0x17) {
		portWritten(data, 1, 2);
	} else if (a >= 0x20 && a < 0x100) {
		board.own[a] = data;
	}
}

static uint8_t z80Read(uint16_t a) {
	(void) a;
	return 0;
}

static void z80Write(uint16_t a, uint8_t data) {
	(void) data;
	if (a == 0xD000) {
		subNmi(false);
	} else if (a == 0xE000) {
		mainAsked(true);
	}
}

// --- The guard ---

static void guardTo(uint64_t ticks) {
	enum { GUARD_TICKS = 12 };          // its crystal of 4 MHz by 4
	if (hw.machine->guarded) {
		arc6805Run(&board.guard, &guardBus, (int64_t) ticks / GUARD_TICKS);
	}
}

static uint8_t guardIn(unsigned port) {
	return port == 1 ? board.toGuard : 0xFF;
}

static void guardOut(unsigned port, uint8_t data, uint8_t driven) {
	(void) driven;
	if (!port) {
		board.fromGuard = data;
	}
}

static uint8_t guardRead(uint16_t a) {
	enum { FIRST_CHECK = 0x9ACE, OTHER_CHECK = 0x9AE4, EXPECTED = 0xBE1 };
	if (hw.answered) {
		uint16_t const pc = board.main.cpu.pc;
		return pc == FIRST_CHECK ? 0 : pc == OTHER_CHECK ? 0x63 : board.ram[EXPECTED];
	}
	guardTo(nowTicks());
	return (a & 0x3FFF) == 0x1401 || (a & 0x3FFF) == 1 ? board.fromGuard : 0xFF;
}

static void guardWrite(uint16_t a, uint8_t data) {
	if ((a & 0x3FFF) == 0x1400 || !(a & 0x3FFF)) {
		guardTo(nowTicks());
		data = (uint8_t) ((data & 0xF0) >> 4 | (data & 0x0F) << 4), data = (uint8_t) ((data & 0xCC) >> 2 | (data & 0x33) << 2);
		board.toGuard = (uint8_t) ((data & 0xAA) >> 1 | (data & 0x55) << 1);
	}
}

// --- The main processor's bus ---

static void bankSet(void) {
	enum { AFTER_GUARD = 5, THERE = 0x24000, GUARDS = 4 };
	uint32_t at = 0x10000 + board.bank * BANK;
	if (hw.machine->guarded && board.bank >= GUARDS) {
		at = board.bank == GUARDS ? hw.programSize : THERE + (board.bank - AFTER_GUARD) * (uint32_t) BANK;
	}
	bool const there = at + BANK <= hw.programSize;
	for (unsigned page = 0x40; page < 0x80; page++) {  // (where there is no ROM, or the guard, the calls below answer)
		bus.read[page] = there ? hw.program + at + (page - 0x40) * 256 : NULL;
	}
}

static void controlWrite(uint8_t data) {
	enum { SUB_RUNS = 8, SUB_WAITS = 0x10 };
	const struct Machine* const m = hw.machine;
	changing();
	board.scroll[1] = data & 1, board.scroll[3] = data >> 1 & 1;
	if (m->plain) {
		board.bank = data >> 5 & 1;
	} else {
		board.turned = m->guarded ? 0 : !(data & 4);
		subToNow();
		if (board.held && data & SUB_RUNS) {
			subReset();
		}
		board.held = !(data & SUB_RUNS), board.halted = (data & SUB_WAITS) != 0;
		board.bank = data >> 5;
	}
	bankSet();
}

static void linesWrite(unsigned n, uint8_t data) {
	switch (n) {
	case 0: board.nmi = 0; break;
	case 1: board.main.firq = 0; break;
	case 2: mainAsked(false); break;
	case 3: decoSoundLatch(nowTicks(), data); break;
	case 4:
		subToNow();
		subNmi(true);
		break;
	default: break;
	}
}

static uint8_t systemRead(void) {       // with the blank's bit, and on most whether the other processor is stopped
	enum { BLANK_BIT = 8, RUNS_BIT = 0x10, SHARING_BLANK = 1 };
	uint8_t const data = (uint8_t) *hw.port[SYSTEM];
	bool const blank = nowTicks() < BLANK;
	if (hw.machine->sub == SUB_SHARING) {
		return (uint8_t) ((data & ~SHARING_BLANK) | (blank ? SHARING_BLANK : 0));
	}
	return (uint8_t) ((data & ~(BLANK_BIT | RUNS_BIT)) | (blank ? BLANK_BIT : 0) | (hw.machine->sub != SUB_NONE && subStopped() ? 0 : RUNS_BIT));
}

static uint8_t readOther(uint16_t a) {
	if (a >= BANK) {
		return a < 2 * BANK && hw.machine->guarded ? guardRead(a) : 0;
	}
	if (hw.machine->sub == SUB_SHARING) {
		switch (a) {
		case 0x3F00: return systemRead();
		case 0x3F01: return (uint8_t) *hw.port[DSW1];
		case 0x3F02: return (uint8_t) *hw.port[DSW2];
		case 0x3F03: return (uint8_t) *hw.port[P1];
		case 0x3F04: return (uint8_t) *hw.port[P2];
		default: return a >= 0x3E00 && a < 0x3F00 ? 0 : board.ram[a];
		}
	}
	if ((a & ~0x7FFu) == SHARED) {
		subToNow();
		return subStopped() ? board.ram[SHARED + (a & 0x1FF)] : 0xFF;
	}
	switch (a) {
	case 0x3800: return (uint8_t) *hw.port[P1];
	case 0x3801: return (uint8_t) *hw.port[P2];
	case 0x3802: subToNow(); return systemRead();
	case 0x3803: return (uint8_t) *hw.port[DSW1];
	case 0x3804: return (uint8_t) *hw.port[DSW2];
	case 0x380B: case 0x380C: case 0x380D: case 0x380E: case 0x380F: linesWrite(a - 0x380Bu, 0xFF); return 0xFF;
	default: return a >= 0x3800 && a < 0x3C00 ? 0 : board.ram[a];
	}
}

static void memoryWrite(uint16_t a, uint8_t data) {
	if (board.ram[a] != data) {
		changing();
		board.ram[a] = data;
	}
}

static void sharingWrite(uint16_t a, uint8_t data) {
	switch (a) {
	case 0x3E00: decoSoundLatch(nowTicks(), data); break;
	case 0x3E01: linesWrite(0, 0); break;
	case 0x3E02: linesWrite(1, 0); break;
	case 0x3E03: linesWrite(2, 0); break;
	case 0x3E04: board.sub.irq = 1; break;
	case 0x3E06: changing(); board.scroll[2] = data; break;
	case 0x3E07: changing(); board.scroll[0] = data; break;
	case 0x3F00:
		changing();
		board.scroll[1] = data & 1, board.scroll[3] = data >> 1 & 1, board.turned = !(data & 4);
		break;
	case 0x3F01:
		board.bank = data & 7;
		bankSet();
		break;
	default:
		if (a < 0x3E00) {
			memoryWrite(a, data);
		}
	}
}

static void writeOther(uint16_t a, uint8_t data) {
	if (a >= BANK) {
		if (a < 2 * BANK && hw.machine->guarded && board.bank == 4) {
			guardWrite(a, data);
		}
	} else if (hw.machine->sub == SUB_SHARING) {
		sharingWrite(a, data);
	} else if ((a & ~0x7FFu) == SHARED) {
		subToNow();
		if (subStopped()) {
			board.ram[SHARED + (a & 0x1FF)] = data;
		}
	} else if (a >= 0x3800 && a < 0x3C00) {
		switch (a) {
		case 0x3808: controlWrite(data); break;
		case 0x3809: changing(); board.scroll[0] = data; break;
		case 0x380A: changing(); board.scroll[2] = data; break;
		case 0x380B: case 0x380C: case 0x380D: case 0x380E: case 0x380F: linesWrite(a - 0x380Bu, data); break;
		default: break;
		}
	} else {
		memoryWrite(a, data);
	}
}

// --- What differs from board to board ---

#define PLACES(list) .places = list, .count = sizeof(list) / sizeof(list[0])
static const struct DecoPlace firstPlaces[] = { { 0x1000, 0x1000, DECO_LATCH }, { 0x1800, 0x1800, DECO_BOARD }, { 0x2800, 0x2801, DECO_OPM }, { 0x3800, 0x3807, DECO_BOARD } };
static const struct DecoPlace secondPlaces[] = { { 0x8800, 0x8801, DECO_OPM }, { 0x9800, 0x9800, DECO_OKI }, { 0xA000, 0xA000, DECO_LATCH } };
static const struct DecoPlace playerPlaces[] = { { 0x8800, 0x8801, DECO_OPM }, { 0x9800, 0x9800, DECO_BOARD }, { 0xA000, 0xA000, DECO_LATCH } };
static const struct DecoPlace pairPlaces[] = { { 0x8800, 0x8801, DECO_OPN }, { 0x8804, 0x8805, DECO_BOARD }, { 0xA000, 0xA000, DECO_LATCH } };
static struct DecoSound firstSound = { .cpu = DECO_6809, .hertz = CRYSTAL / 8, .programFrom = 0x8000, .ramSize = 0x1000, PLACES(firstPlaces), .opm = YM_HERTZ, .opmGain = 0.35,
	.opmAsks = true, .latchIrq = true, .chipsFast = true, .read = playerRead, .write = playerWrite };
static struct DecoSound secondSound = { .cpu = DECO_Z80, .hertz = YM_HERTZ, .ramFrom = 0x8000, .ramSize = 0x800, PLACES(secondPlaces), .opm = YM_HERTZ, .opmGain = 0.35, .opmAsks = true,
	.oki = { 1056000 }, .okiGain = { 0.20 }, .latchNmi = true };
static struct DecoSound sharingSound = { .cpu = DECO_Z80, .hertz = YM_HERTZ, .ramFrom = 0x8000, .ramSize = 0x800, PLACES(secondPlaces), .opm = YM_HERTZ, .opmGain = 0.80, .opmAsks = true,
	.oki = { 1065000 }, .okiGain = { 0.80 }, .latchNmi = true };
static struct DecoSound playerSound = { .cpu = DECO_Z80, .hertz = YM_HERTZ, .ramFrom = 0x8000, .ramSize = 0x800, PLACES(playerPlaces), .opm = YM_HERTZ, .opmGain = 0.80, .opmAsks = true,
	.latchNmi = true, .read = playerRead, .write = playerWrite };
static struct DecoSound pairSound = { .cpu = DECO_Z80, .hertz = YM_HERTZ, .ramFrom = 0x8000, .ramSize = 0x800, PLACES(pairPlaces), .opn = YM_HERTZ, .fmGain = 0.80, .psgGain = 0.50,
	.opnAsks = true, .latchNmi = true, .read = playerRead, .write = playerWrite };

static const char* const firstPorts[PORTS] = { "P1", "P2", "EXTRA", "DSW0", "DSW1" };
static const char* const sharingPorts[PORTS] = { "P1", "P2", "SYSTEM", "DSW1", "DSW2" };
#define FIRST .mainTicks = 4, .letters = 0x1800, .ground = 0x3000, .objects = 0x2800, .objectsSize = 0x800, .ports = firstPorts
#define SHARING .sub = SUB_SHARING, .mainTicks = 8, .subTicks = 8, .letters = 0x2000, .ground = 0x2800, .objects = 0x3800, .objectsSize = 0x180, .low = 0x3000, .high = 0x3400, \
	.largeLetters = true, .wraps = true, .ports = sharingPorts
static const struct Machine machines[] = {
	{ .name = "ddragon", FIRST, .low = 0x1000, .high = 0x1200, .sub = SUB_63701, .subTicks = 8, .sound = &firstSound },
	{ .name = "ddragonbl", FIRST, .low = 0x1000, .high = 0x1200, .sub = SUB_6809, .subTicks = 8, .sound = &firstSound },
	{ .name = "ddragonbla", FIRST, .low = 0x1000, .high = 0x1200, .sub = SUB_6803, .subTicks = 8, .sound = &firstSound },
	{ .name = "darktowr", FIRST, .low = 0x1000, .high = 0x1200, .sub = SUB_63701, .subTicks = 8, .guarded = true, .sound = &firstSound },
	{ .name = "toffy", FIRST, .low = 0x1000, .high = 0x1200, .plain = true, .sound = &firstSound },
	{ .name = "ddragon2", FIRST, .low = 0x3C00, .high = 0x3E00, .sub = SUB_Z80, .subTicks = 3, .manyObjects = true, .sound = &secondSound },
	{ .name = "chinagat", SHARING, .sound = &sharingSound },
	{ .name = "saiyugoub1", SHARING, .sound = &playerSound },
	{ .name = "saiyugoub2", SHARING, .sound = &pairSound },
};

// --- Loading ---

static bool lettersLoad(void) {
	const struct ArcMemory* const from = arcMemory("chars");
	struct ArcLayout l = { .width = 8, .height = 8, .planes = 4, .step = 32 * 8, .plane = { 0, 2, 4, 6 }, .count = from ? (uint32_t) (from->size / 32) : 0 };
	for (unsigned i = 0; i < 8; i++) {
		l.x[i] = i / 2 * 64 + 1 - i % 2, l.y[i] = i * 8;
	}
	return from && arcTilesLoad(&hw.tiles[LETTERS], from, &l);
}

static bool tilesLoad(enum Tiles set, const char* tag) {
	const struct ArcMemory* const from = arcMemory(tag);
	if (!from) {
		return false;
	}
	uint32_t const half = (uint32_t) (from->size / 2) * 8;
	struct ArcLayout l = { .width = 16, .height = 16, .planes = 4, .step = 64 * 8, .count = half / (64 * 8), .plane = { half, half + 4, 0, 4 } };
	for (unsigned i = 0; i < 16; i++) {
		l.x[i] = i / 4 * 16 * 8 + 3 - i % 4, l.y[i] = i * 8;
	}
	return arcTilesLoad(&hw.tiles[set], from, &l);
}

static void pensMake(void) {
	static const uint16_t from[TILE_SETS + 1] = { [LETTERS] = 0, [OBJECTS] = 128, [GROUND] = 256, [TILE_SETS] = 256 };
	for (unsigned i = 0; i < (TILE_SETS + 1) * PALETTES * PENS; i++) {
		unsigned const dot = i % PENS, palette = i / PENS % PALETTES, set = i / (PALETTES * PENS);
		pens[set][palette][dot] = dot || set == TILE_SETS ? (uint16_t) ((from[set] + palette * PENS + dot) % HUES) : ARC_CLEAR;
	}
}

static uint8_t crossed(uint8_t data, const uint8_t from[8]) {  // from: which bit each has, the highest first
	uint8_t out = 0;
	for (unsigned i = 0; i < 8; i++) {
		out = (uint8_t) (out << 1 | (data >> from[i] & 1));
	}
	return out;
}

static void uncross(const char* tag, const uint8_t first[8], const uint8_t second[8]) {  // toffy's ROMs, whose halves may have other wires
	struct ArcMemory* const m = arcMemory(tag);
	for (uint32_t i = 0; m && i < m->size; i++) {
		m->data[i] = crossed(m->data[i], i < m->size / 2 ? first : second);
	}
}

static void toffyUncross(void) {
	static const uint8_t program[8] = { 6, 7, 5, 4, 3, 2, 1, 0 }, letters[8] = { 7, 6, 5, 3, 4, 2, 1, 0 }, objects[8] = { 7, 6, 5, 4, 3, 2, 0, 1 };
	static const uint8_t ground[2][8] = { { 7, 6, 1, 4, 3, 2, 5, 0 }, { 7, 6, 2, 4, 3, 5, 1, 0 } };
	uncross("maincpu", program, program);
	uncross("chars", letters, letters);
	uncross("sprites", objects, objects);
	uncross("tiles", ground[0], ground[1]);
}

static void clocksSet(void) {
	const struct Machine* const m = hw.machine;
	board.clock.hertz = (uint64_t) CRYSTAL / m->mainTicks * arcCpuPercent / 100, board.clock.base = CRYSTAL;
	board.subClock.hertz = m->subTicks ? (uint64_t) CRYSTAL / m->subTicks * arcCpuPercent / 100 : 0, board.subClock.base = CRYSTAL;
}

static void stateLoaded(void) {
	const struct Machine* const m = hw.machine;
	arc6809Loaded(&board.main);
	arc6809Loaded(&board.sub);
	if (m->sub == SUB_63701 || m->sub == SUB_6803) {
		arc6801Loaded(&board.small);
	} else if (m->sub == SUB_Z80) {
		arcZ80Loaded(&board.z80);
	}
	if (m->guarded) {
		arc6805Loaded(&board.guard);
	}
	if (hw.secondOpn) {
		ym2203Loaded(&board.second);
		arcStreamLoaded(&fm);
		arcStreamLoaded(&psg);
	}
	if (hw.voices) {
		msmPairLoaded(&board.voices);
	}
	if (hw.player) {
		msmPlayerLoaded(&board.player, CRYSTAL);
	}
	clocksSet();
	board.clock.rest %= CRYSTAL, board.subClock.rest %= CRYSTAL;
	board.bank &= 7, board.subBank &= 7;
	bankSet();
	if (m->sub == SUB_SHARING) {
		arc6809Map(&subBus, 0x4000, 0x7FFF, hw.sub + 0x10000 + board.subBank * BANK, NULL);
	}
}

static void unload(void) {
	for (unsigned i = 0; i < TILE_SETS; i++) {
		arcTilesFree(&hw.tiles[i]);
	}
	memset(&hw, 0, sizeof(hw));
}

static bool subLoad(void) {
	enum { SMALL = 0x4000, WHOLE = 0x10000, BANKED = 0x10000 + 6 * BANK };
	const struct Machine* const m = hw.machine;
	const struct ArcMemory* const program = arcMemory("sub");
	if (m->sub == SUB_NONE) {
		return true;
	} else if (!program || program->size < (m->sub == SUB_SHARING ? BANKED : SMALL)) {
		return false;
	}
	// (Its program, at its highest addresses, is alone in its region, or at those addresses of a larger one.)
	const uint8_t* const top = program->size >= WHOLE ? program->data + WHOLE - SMALL : program->data;
	hw.sub = program->data;
	switch (m->sub) {
	case SUB_63701:
		smallBus = (struct Arc6801Bus) { .kind = ARC_63701, .program = top, .size = SMALL, .read = smallRead, .write = smallWrite, .in = smallIn, .out = smallOut };
		return true;
	case SUB_6803:
		smallBus = (struct Arc6801Bus) { .kind = ARC_6803, .read = smallRead, .write = smallWrite, .in = smallIn, .out = smallOut };
		for (unsigned i = 0; i < SMALL / 256; i++) {
			smallBus.pages[0xC0 + i] = top + i * 256;
		}
		return true;
	case SUB_Z80:
		z80Bus = (struct ArcZ80Bus) { .readOther = z80Read, .writeOther = z80Write };
		arcZ80Map(&z80Bus, 0x0000, 0xBFFF, program->data, NULL);
		arcZ80Map(&z80Bus, 0xC000, 0xC3FF, board.ram + SHARED, board.ram + SHARED);
		return program->size >= WHOLE;
	case SUB_6809:
		subBus = (struct Arc6809Bus) { .readOther = subRead, .writeOther = subWrite };
		arc6809Map(&subBus, 0x0100, 0x0FFF, board.own + 0x100, board.own + 0x100);
		arc6809Map(&subBus, 0x8000, 0x81FF, board.ram + SHARED, board.ram + SHARED);
		arc6809Map(&subBus, 0xC000, 0xFFFF, top, NULL);
		return true;
	default:
		subBus = (struct Arc6809Bus) { .readOther = subRead, .writeOther = subWrite };
		arc6809Map(&subBus, 0x0000, SHARED - 1, board.ram, board.ram);
		arc6809Map(&subBus, 0x8000, 0xFFFF, program->data + 0x8000, NULL);
		return true;
	}
}

static bool soundLoad(void) {
	const struct ArcMemory* const program = arcMemory("soundcpu");
	struct DecoSound* const s = hw.machine->sound;
	if (!program || program->size < (s->cpu == DECO_6809 ? 0x10000 : 0x8000)) {
		return false;
	}
	s->program = program->data, s->samples[0] = arcMemory("oki");
	hw.secondOpn = s == &pairSound;
	if (s == &firstSound && !hw.machine->plain) {
		const struct ArcMemory *const first = arcMemory("adpcm1"), *const second = arcMemory("adpcm2");
		if (!first || !second) {
			return false;
		}
		hw.voices = true;
		msmPairLoad(&(struct MsmPairWiring) { { first->data, second->data }, { (uint32_t) first->size, (uint32_t) second->size }, VOICE_TICKS, 1.0 });
	}
	if (s == &playerSound) {
		const struct ArcMemory *const small = arcMemory("mcu"), *const samples = arcMemory("adpcm");
		if (!small || small->size < 0x400 || !samples || samples->size < 0x40000) {
			return false;
		}
		hw.player = true;
		msmPlayerLoad(small->data, samples->data, 0x40000);
	}
	decoSoundLoad(s, CRYSTAL);
	return true;
}

static bool load(char* problem, size_t size) {
	enum { PROGRAM = 0x20000, SHARING_PROGRAM = 0x28000, GUARD = 0x800 };
	memset(&hw, 0, sizeof(hw));
	for (unsigned i = 0; i < sizeof(machines) / sizeof(machines[0]) && !hw.machine; i++) {
		hw.machine = !strcmp(machines[i].name, arcGame.set->machine) ? &machines[i] : NULL;
	}
	const struct Machine* const m = hw.machine;
	if (!m) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	if (!strcmp(arcGame.set->init, "toffy")) {
		toffyUncross();
	}
	const struct ArcMemory *const program = arcMemory("maincpu"), *const guard = arcMemory("mcu");
	if (!program || program->size < (m->sub == SUB_SHARING ? SHARING_PROGRAM : PROGRAM) || (m->guarded && (!guard || guard->size < GUARD)) || !lettersLoad()
		|| !tilesLoad(OBJECTS, "sprites") || !tilesLoad(GROUND, "tiles") || !subLoad() || !soundLoad()) {
		unload();
		snprintf(problem, size, "a memory is missing or too small");
		return false;
	}
	pensMake();
	hw.program = program->data, hw.programSize = program->size;
	hw.answered = !strcmp(arcGame.wiredAs->name, "tstrike");
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(m->ports[i]);
	}
	bus = (struct Arc6809Bus) { .readOther = readOther, .writeOther = writeOther };
	arc6809Map(&bus, 0x0000, m->sub == SUB_SHARING ? SHARED - 1 : m->low < 0x3000 ? m->low - 1 : m->letters - 1, board.ram, board.ram);
	arc6809Map(&bus, 0x8000, 0xFFFF, hw.program + 0x8000, NULL);
	guardBus = (struct Arc6805Bus) { .program = guard ? guard->data : NULL, .in = guardIn, .out = guardOut };

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) CRYSTAL / TICKS_FRAME;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { board.ram, 0x1000, 0 };
	arcWatched[1] = (struct ArcWork) { board.ram + m->letters, 0x800, 0 };
	arcWatched[2] = (struct ArcWork) { board.ram + m->ground, 0x800, 0 };
	arcWatched[3] = (struct ArcWork) { board.ram + m->objects, 0x800, 0 };
	arcWatched[4] = (struct ArcWork) { board.ram + m->low, 0x180, 0 };
	arcWatched[5] = (struct ArcWork) { board.ram + m->high, 0x180, 0 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	if (hw.secondOpn) {
		arcStreamPart(&fm);
		arcStreamPart(&psg);
	}
	return true;
}

// --- Running ---

static void power(void) {
	const struct Machine* const m = hw.machine;
	memset(&board, 0, sizeof(board));
	clocksSet();
	bankSet();
	arc6809Power(&board.main, &bus);
	switch (m->sub) {
	case SUB_63701: case SUB_6803: arc6801Power(&board.small, &smallBus); break;
	case SUB_Z80: arcZ80Power(&board.z80); break;
	case SUB_SHARING: arc6809Map(&subBus, 0x4000, 0x7FFF, hw.sub + 0x10000, NULL);  // falls through
	case SUB_6809: arc6809Power(&board.sub, &subBus); break;
	case SUB_NONE: break;
	}
	if (m->guarded) {
		arc6805Power(&board.guard, &guardBus);
		board.fromGuard = 0xFF;
	}
	decoSoundPower();
	if (hw.voices) {
		msmPairPower(&board.voices, CRYSTAL, true);
	}
	if (hw.player) {
		msmPlayerPower(&board.player, CRYSTAL, 0.60);
	}
	if (hw.secondOpn) {
		ym2203Power(&board.second);
		arcStreamSet(&fm, (double) YM_HERTZ / YM2203_FM, arcOutput.soundRate, 0.80);
		arcStreamSet(&psg, (double) YM_HERTZ / YM2203_PSG, arcOutput.soundRate, 0.50);
	}
	board.late = arcMameLike;           // (MAME's counter of lines starts with the first picture, after the blank that it begins in)
}

static void lineReached(unsigned line) {  // by MAME's count, from the picture's first one on: the fast interrupt every 16 lines, and NMI at the blank
	enum { NMI_LINE = 240, LAST = 264 };
	if ((line && line <= NMI_LINE && line % 16 == 0) || line == LAST) {
		board.main.firq = 1;
	}
	if (line == NMI_LINE && !board.nmi) {
		arc6809Nmi(&board.main);
		board.nmi = 1;
	}
}

static void frame(void) {
	const struct Machine* const m = hw.machine;
	clocksSet();
	hw.drawn = TOP;
	for (unsigned i = 0; i < LINES; i++) {  // from one blank's start to the next
		unsigned const line = (i + HEIGHT) % LINES;
		board.late = board.late && line;
		if (!board.late) {
			lineReached(line);
		}
		for (uint64_t at = (uint64_t) i * TICKS_LINE + SLICE; at <= (uint64_t) (i + 1) * TICKS_LINE; at += SLICE) {
			arc6809Run(&board.main, &bus, arcCycles(&board.clock, at));
			subTo(at);
		}
		decoSoundTo((uint64_t) (i + 1) * TICKS_LINE);
	}
	drawTo(BOTTOM);
	guardTo(TICKS_FRAME);
	if (hw.secondOpn) {
		secondTo(TICKS_FRAME);
	}

	static int32_t sums[2 * ARC_SOUND_MAX];
	unsigned const n = decoSoundFrame(TICKS_FRAME, sums);
	if (hw.voices) {
		msmPairFrame(&board.voices, TICKS_FRAME, sums, n);
	}
	if (hw.player) {
		msmPlayerFrame(&board.player, TICKS_FRAME, sums, n);
	}
	if (hw.secondOpn) {
		arcStreamMix(&fm, sums, n);
		arcStreamMix(&psg, sums, n);
	}
	arcSoundFinish(sums, n);

	board.main.clock -= arcClockFrame(&board.clock, TICKS_FRAME);
	if (m->sub != SUB_NONE) {
		int64_t const cycles = arcClockFrame(&board.subClock, TICKS_FRAME);
		if (m->sub == SUB_63701 || m->sub == SUB_6803) {
			arc6801Frame(&board.small, cycles);
		} else if (m->sub == SUB_Z80) {
			arcZ80Frame(&board.z80, cycles);
		} else {
			board.sub.clock -= cycles;
		}
	}
	board.guard.clock -= m->guarded ? TICKS_FRAME / 12 : 0;
}

static void mode(void) {
}

const struct ArcBoard ddragonBoard = { "Technos' boards of 1987 and 1988", load, unload, power, frame, mode };
