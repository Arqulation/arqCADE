/* Copyright (c) Nicola Salmoria, Brad Oliver, Steve Ellenoff, Bryan McPhail, Takahiro Nogi
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's technos/mystston.cpp, technos/matmania.cpp, technos/dogfgt.cpp, technos/bogeyman.cpp, technos/ssozumo.cpp and technos/tagteam.cpp
 * (BSD-3-Clause). */

// Technos' boards of 1983 to 1986 with a 6502 and the picture that Data East's have too: letters in front, tiles of 16 by 16 dots behind them, and
// sprites whose list is in the work RAM. Two AYs play, which some boards give a second 6502 for, together with a converter for voices. maniach has
// a 6809 and a YM3526 instead, and a 68705 as its guard; dogfgt a second 6502 that shares its RAM, and a picture of single dots in front.

#include "mystston.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../cpu6502.h"
#include "../cpu6809.h"
#include "../dac.h"
#include "../psg.h"
#include "../taitoguard.h"
#include "../tiles.h"
#include "../ym3526.h"

enum {
	CRYSTAL = 12000000, LINES = 272, TICKS_LINE = 768, TICKS_FRAME = LINES * TICKS_LINE, TOP = 8, HEIGHT = 240, BOTTOM = TOP + HEIGHT, WIDTH = 256,
	TICKS_DOT = 2, PSG_HERTZ = CRYSTAL / 8 / PSG_CLOCKS, PSG_STEPS = 4, TICKS_SAMPLE = 8 * PSG_CLOCKS * PSG_STEPS,  // of an AY, and of the sound
	OPL_HERTZ = CRYSTAL / 4, GUARD_HERTZ = CRYSTAL / 4 / 4,
	RAM = 0x5000, WORK = 0x700, PLANE = 0x2000, HUES = 0x110, PENS = 8, COLORS = 32,
};
enum Port { P1, P2, DSW1, DSW2, DSW3, PORTS };
enum Tiles { FRONT, BACK, OBJECTS, TILE_SETS };
enum Asks { AT_BLANK, OFTEN, UNTIL_SEEN };             // when the main 6502 is interrupted: once a picture, or every 16 lines; and until its program answers
enum Player { MAIN_ITSELF, BY_6502, BY_6809 };

struct Range {
	uint16_t from, to;
};
struct Machine {
	const char* name;
	const char* ports[PORTS];
	const struct Range* ram;
	uint16_t rom;
	uint8_t (*read)(uint16_t address);
	void (*write)(uint16_t address, uint8_t data);
	enum Asks asks;
	uint16_t dot;                  // where in its line that is
	bool coinNmi;
	enum Player player;
	bool nmiOften;                 // for the second 6502, every 16 lines, when it has allowed it
	uint32_t soundHertz;
	bool yamaha;                   // its AYs are YM2149
	float psgGain, dacGain;
	uint8_t table;                 // the bit of its second DIP switches that turns the picture round
	bool (*pictures)(void);
	void (*draw)(void);
	uint16_t watched[3];           // for the comparison with MAME: letters, what else belongs to them, and the tiles behind; 0 for none
};

static struct {
	struct Arc6502 main, second;
	struct Arc6809 player;
	struct ArcClock clock, soundClock, stepClock, guardClock;
	struct Psg psg[2];
	struct ArcDac dac;
	struct Ym3526 opl;
	struct TaitoGuard guard;
	uint8_t ram[RAM];              // the main processor's, at its addresses
	uint8_t secondRam[0x1000];
	uint8_t dots[3 * PLANE];       // dogfgt: three planes
	uint8_t colors[0x30];
	uint8_t latch, nmi;            // for the second processor; and whether that is let have its NMIs
	uint8_t scroll[4], page, bank, turned;
	uint8_t select, value;         // the AYs' pins, where the main processor works them
	uint8_t plane, coins, late;
	uint8_t spare[4];
} board;
static struct {
	const struct Machine* machine;
	const uint32_t* port[PORTS];
	const uint8_t *program, *second;
	struct ArcTiles tiles[TILE_SETS];
	uint32_t hues[HUES];
} hw;
static struct Arc6502Bus bus, secondBus;
static struct Arc6809Bus playerBus;
static struct PsgWiring wiring[2];
static struct TaitoGuardWiring guardWiring;
static struct ArcStream notes[2], spoken;
static uint16_t dots[WIDTH * WIDTH], pens[TILE_SETS][COLORS][PENS];
static struct ArcCanvas canvas = { .dots = dots, .width = WIDTH, .height = WIDTH };

// --- The time ---

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, board.main.clock);
}

static uint64_t playerTicks(void) {
	return arcTicks(&board.soundClock, hw.machine->player == BY_6809 ? board.player.clock : board.second.clock);
}

static bool blank(void) {
	return nowTicks() < (LINES - HEIGHT) * TICKS_LINE;
}

// --- The sound ---

static void psgTime(unsigned n, uint64_t ticks) {
	psgTo(&board.psg[n], &wiring[n], arcCycles(&board.stepClock, ticks), &notes[n]);
}

static void psgPins(unsigned n, bool address, uint8_t data, uint64_t ticks) {
	psgTime(n, ticks);
	if (address) {
		psgAddress(&board.psg[n], data);
	} else {
		psgWrite(&board.psg[n], &wiring[n], data);
	}
}

// Where the main processor has the AYs on a latch: each takes what is there when its BDIR falls, bit 5 or bit 7, and the bit below says what it is
static void selectWrite(uint8_t data) {
	uint8_t const fell = board.select & ~data;
	for (unsigned n = 0; n < 2; n++) {
		if (fell >> (5 + 2 * n) & 1) {
			psgPins(n, board.select >> (4 + 2 * n) & 1, board.value, nowTicks());
		}
	}
	board.select = data;
}

static void dacWrite(uint8_t data) {
	arcDacTo(&board.dac, TICKS_SAMPLE, (int64_t) playerTicks(), &spoken);
	arcDacWrite(&board.dac, data);
}

static void playerIrq(bool asks) {
	board.second.cpu.irq = asks, board.player.irq = asks;
}

static uint8_t secondRead(uint16_t a) {
	if (a == 0x2007) {
		playerIrq(false);
		return board.latch;
	}
	return 0;
}

static void secondWrite(uint16_t a, uint8_t data) {
	switch (a) {
	case 0x2000: case 0x2001: case 0x2002: case 0x2003: psgPins(a >> 1 & 1, a & 1, data, playerTicks()); break;
	case 0x2004: dacWrite(data); break;
	case 0x2005: board.nmi = data & 1; break;
	default: break;
	}
}

static uint8_t playerRead(uint16_t a) {
	if (a == 0x2004) {
		playerIrq(false);
		return board.latch;
	}
	return 0;
}

static void playerWrite(uint16_t a, uint8_t data) {
	enum { OPL_CLOCKS = OPL_HERTZ / 1500000 };
	if (a == 0x2000 || a == 0x2001) {
		ym3526To(&board.opl, board.player.clock * OPL_CLOCKS, &notes[0]);
		ym3526Write(&board.opl, a & 1, data);
	} else if (a == 0x2002) {
		dacWrite(data);
	}
}

static void playerRun(int64_t until) {
	enum { OPL_CLOCKS = OPL_HERTZ / 1500000, STEP = 64 };
	while (board.player.clock < until) {
		int64_t const clock = board.player.clock, next = (ym3526Next(&board.opl) + OPL_CLOCKS - 1) / OPL_CLOCKS;
		int64_t const stop = next > clock && next < clock + STEP ? next : clock + STEP;
		arc6809Run(&board.player, &playerBus, stop < until ? stop : until);
		ym3526To(&board.opl, board.player.clock * OPL_CLOCKS, &notes[0]);
		board.player.firq = ym3526Irq(&board.opl);
	}
}

static void secondTo(uint64_t ticks) {
	int64_t const until = arcCycles(&board.soundClock, ticks);
	if (hw.machine->player == BY_6809) {
		playerRun(until);
	} else if (hw.second) {
		arc6502Run(&board.second, &secondBus, until);
	}
}

static void latchWrite(uint8_t data) {
	secondTo(nowTicks());
	board.latch = data;
	playerIrq(true);
}

// --- What the boards have in common ---

static uint8_t port(unsigned n) {
	return (uint8_t) *hw.port[n];
}

static uint8_t portBlank(unsigned n, bool high) {    // one whose uppermost bit says that it is the blank
	enum { BLANK = 0x80 };
	return (uint8_t) ((port(n) & ~BLANK) | (blank() == high ? BLANK : 0));
}

static void colorWrite(unsigned at, uint8_t data) {  // a color's red, green and blue are 16 bytes apart
	board.colors[at] = data;
}

static uint32_t nibbles(unsigned red, unsigned green, unsigned blue) {
	static const uint8_t bright[16] = { 0x00, 0x0E, 0x1F, 0x2D, 0x43, 0x51, 0x62, 0x70, 0x8F, 0x9D, 0xAE, 0xBC, 0xD2, 0xE0, 0xF1, 0xFF };
	return (uint32_t) bright[red & 15] << 16 | (uint32_t) bright[green & 15] << 8 | bright[blue & 15];
}

static uint32_t eighths(uint8_t data) {              // three bits of red, three of green and two of blue, through resistors of 1, 0.47 and 0.22 kilohms
	static const uint8_t bright[8] = { 0x00, 0x21, 0x47, 0x68, 0x97, 0xB8, 0xDE, 0xFF };
	return (uint32_t) bright[data & 7] << 16 | (uint32_t) bright[data >> 3 & 7] << 8 | bright[data >> 6 << 1];
}

static uint32_t evenly(uint8_t data) {               // the same bits, as MAME takes them where nobody has looked at the resistors
	unsigned const red = data & 7, green = data >> 3 & 7, blue = data >> 6;
	return (red << 5 | red << 2 | red >> 1) << 16 | (green << 5 | green << 2 | green >> 1) << 8 | blue * 0x55;
}

static void huesNibbles(void) {                      // matmania and ssozumo: the sprites' colors are in RAM, the others in PROMs
	enum { FROM_RAM = 64 };
	for (unsigned i = 0; i < 16; i++) {
		hw.hues[FROM_RAM + i] = nibbles(board.colors[i], board.colors[16 + i], board.colors[32 + i]);
	}
}

// --- The picture ---

enum { ATTRIBUTE, CODE, DOWN, LEFT };                // a sprite's bytes
static const uint8_t* cellsAt;                       // the map that is drawn, and where its upper bits are
static const uint8_t* moreAt;

// Tiles in columns from the right to the left, each of 32, whose lower half is upside down
static struct ArcCell backCell(unsigned column, unsigned row) {
	unsigned const at = (15 - column) * 32 + row;
	uint8_t const more = moreAt[at];
	uint32_t const above = hw.machine->player == BY_6809 ? (more & 3u) << 8 : (more & 8u) << 5;
	return (struct ArcCell) { .tile = cellsAt[at] | above, .pens = pens[BACK][more >> 4 & 3], .flipY = row & 16 };
}

static struct ArcCell letterCell(unsigned column, unsigned row) {
	unsigned const at = (31 - column) * 32 + row;
	uint8_t const more = moreAt[at];
	return (struct ArcCell) { .tile = cellsAt[at] | (more & 7u) << 8, .pens = pens[FRONT][hw.machine->coinNmi ? board.bank : more >> 4 & 3] };
}

static void backDraw(const uint8_t* cells) {
	cellsAt = cells, moreAt = cells + 0x200;
	arcMap(&canvas, &hw.tiles[BACK], 16, 32, 0, board.scroll[0], false, false, backCell);
}

static void lettersDraw(const uint8_t* cells) {
	cellsAt = cells, moreAt = cells + 0x400;
	arcMap(&canvas, &hw.tiles[FRONT], 32, 32, 0, 0, false, false, letterCell);
}

static void spritesDraw(unsigned bytes, unsigned banks, unsigned right) {  // which bits of the attribute are the number's
	const uint8_t* const s = board.ram + 0x780;
	for (unsigned i = 0; i < bytes; i += 4) {
		uint8_t const how = s[i + ATTRIBUTE];
		if (how & 1) {
			arcDraw(&canvas, &hw.tiles[OBJECTS], s[i + CODE] | (how & banks) << 4, pens[OBJECTS][how >> 3 & 1], how & 4, how & 2,
				(int) right - s[i + LEFT], (240 - s[i + DOWN]) & 0xFF);
		}
	}
}

static void show(void) {
	if (arcPictureSkipped) {
		return;
	}
	bool const table = hw.machine->table && port(DSW2) & hw.machine->table;
	unsigned const turn = board.turned != table ? WIDTH - 1 : 0;
	uint32_t* to = arcPicture;
	for (unsigned y = TOP; y < BOTTOM; y++) {
		for (unsigned x = 0; x < WIDTH; x++) {
			*to++ = hw.hues[dots[(y ^ turn) * WIDTH + (x ^ turn)]];
		}
	}
}

// --- matmania and maniach ---

static const struct Range matmaniaRam[] = { { 0x0000, 0x07FF }, { 0x1000, 0x17FF }, { 0x2000, 0x27FF }, { 0, 0 } };

static uint8_t guardStatus(void) {
	taitoGuardRun(arcCycles(&board.guardClock, nowTicks()));
	return (uint8_t) ((board.guard.fromFull ? 0 : 1) | (board.guard.toFull ? 0 : 2));
}

static uint8_t matmaniaRead(uint16_t a) {
	bool const guarded = hw.machine->player == BY_6809;
	switch (a) {
	case 0x3000: return port(P1);
	case 0x3010: return port(P2);
	case 0x3020: return port(DSW2);
	case 0x3030: return portBlank(DSW1, false);
	case 0x3040:
		if (guarded) {
			taitoGuardRun(arcCycles(&board.guardClock, nowTicks()));
			return taitoGuardRead();
		}
		return 0;
	case 0x3041: return guarded ? guardStatus() : 0;
	default: return 0;
	}
}

static void matmaniaWrite(uint16_t a, uint8_t data) {
	if (a >= 0x3050 && a < 0x3080) {
		colorWrite(a - 0x3050u, data);
	} else if (a == 0x3000) {
		board.page = data & 1;
	} else if (a == 0x3010) {
		latchWrite(data);
	} else if (a == 0x3020) {
		board.scroll[0] = data;
	} else if (a == 0x3040 && hw.machine->player == BY_6809) {
		taitoGuardRun(arcCycles(&board.guardClock, nowTicks()));
		taitoGuardWrite(data);
	}
}

static void matmaniaDraw(void) {
	huesNibbles();
	backDraw(board.ram + (board.page ? 0x2400 : 0x2000));
	spritesDraw(0x60, 0xF0, 239);
	lettersDraw(board.ram + 0x1000);
}

// --- ssozumo ---

static const struct Range ssozumoRam[] = { { 0x0000, 0x07FF }, { 0x2000, 0x27FF }, { 0x3000, 0x37FF }, { 0, 0 } };

static uint8_t ssozumoRead(uint16_t a) {
	switch (a) {
	case 0x4000: return port(P1);
	case 0x4010: return port(P2);
	case 0x4020: return port(DSW2);
	case 0x4030: return portBlank(DSW1, false);
	default: return a >= 0x4050 && a < 0x4080 ? board.colors[a - 0x4050] : 0;
	}
}

static void ssozumoWrite(uint16_t a, uint8_t data) {
	if (a >= 0x4050 && a < 0x4080) {
		colorWrite(a - 0x4050u, data);
	} else if (a == 0x4000) {
		board.turned = data >> 7, board.bank = data & 3;
	} else if (a == 0x4010) {
		latchWrite(data);
	} else if (a == 0x4020) {
		board.scroll[0] = data;
	}
}

static void ssozumoDraw(void) {
	huesNibbles();
	backDraw(board.ram + 0x3000);
	lettersDraw(board.ram + 0x2000);
	spritesDraw(0x80, 0xF0, 239);
}

// --- mystston ---

static const struct Range myststonRam[] = { { 0x0000, 0x1FFF }, { 0, 0 } };

static uint8_t myststonRead(uint16_t a) {
	if (a < 0x2000 || a >= 0x4000) {
		return 0;
	}
	switch (a >> 4 & 7) {
	case 0: return port(P1);
	case 1: return port(P2);
	case 2: return port(DSW1);
	case 3: return portBlank(DSW2, false);
	case 6: case 7: return board.colors[a & 0x1F];
	default: return 0;
	}
}

static void myststonWrite(uint16_t a, uint8_t data) {
	if (a < 0x2000 || a >= 0x4000) {
		return;
	}
	switch (a >> 4 & 7) {
	case 0: board.page = data >> 2 & 1, board.bank = (uint8_t) ((data & 1) << 1 | (data >> 1 & 1)), board.turned = data >> 7; break;
	case 1: board.main.cpu.irq = 0; break;
	case 2: board.scroll[0] = data; break;
	case 3: board.value = data; break;
	case 4: selectWrite(data); break;
	case 6: case 7: colorWrite(a & 0x1F, data); break;
	default: break;
	}
}

static struct ArcCell myststonCell(unsigned column, unsigned row) {
	unsigned const at = (15 - column) * 32 + row;
	return (struct ArcCell) { .tile = cellsAt[at] | (moreAt[at] & 1u) << 8, .pens = pens[BACK][0], .flipY = row & 16 };
}

// Its colors go through 4.7, 3.3 and 1.5 kilohms (blue: the latter two), with 4.7 to the supply
static uint32_t myststonHue(uint8_t data) {
	static const struct ArcWire wires[3] = {
		{ .count = 3, .ohms = { 4700, 3300, 1500 }, .up = 4700 }, { .count = 3, .ohms = { 4700, 3300, 1500 }, .up = 4700 },
		{ .count = 2, .ohms = { 3300, 1500 }, .up = 4700 },
	};
	static uint8_t bright[3][256];
	static bool made;
	if (!made) {
		arcWires(wires, 3, bright);
		made = true;
	}
	return (uint32_t) bright[0][data & 7] << 16 | (uint32_t) bright[1][data >> 3 & 7] << 8 | bright[2][data >> 6];
}

static void myststonDraw(void) {
	for (unsigned i = 0; i < 32; i++) {
		hw.hues[i] = myststonHue(board.colors[i]);
	}
	cellsAt = board.ram + 0x1800 + 0x400 * board.page, moreAt = cellsAt + 0x200;
	arcMap(&canvas, &hw.tiles[BACK], 16, 32, 0, board.scroll[0], false, false, myststonCell);
	spritesDraw(0x60, 0x10, 240);
	lettersDraw(board.ram + 0x1000);
}

// --- bogeyman ---

static const struct Range bogeymanRam[] = { { 0x0000, 0x21FF }, { 0x2800, 0x2BFF }, { 0, 0 } };

static uint8_t bogeymanRead(uint16_t a) {
	switch (a) {
	case 0x3800: return port(P1);
	case 0x3801: return portBlank(P2, true);
	case 0x3802: return port(DSW1);
	case 0x3803: return port(DSW2);
	default: return a >= 0x3000 && a < 0x3010 ? board.colors[a & 15] : 0;
	}
}

static void bogeymanWrite(uint16_t a, uint8_t data) {
	if (a >= 0x3000 && a < 0x3010) {
		colorWrite(a & 15, data);
	} else if (a == 0x3800) {
		board.turned = ~data & 1;
		selectWrite(data);
	} else if (a == 0x3801) {
		board.value = data;
	}
}

static void bogeymanPort(unsigned n, uint8_t data) {
	board.bank = n ? board.bank : data & 1;
}

static struct ArcCell bogeymanLetter(unsigned column, unsigned row) {
	unsigned const at = row * 32 + column;
	return (struct ArcCell) { .tile = cellsAt[at] | (moreAt[at] & 3u) << 8, .pens = pens[FRONT][board.bank] };
}

static struct ArcCell bogeymanCell(unsigned column, unsigned row) {
	unsigned const at = row * 16 + column;
	uint8_t const more = moreAt[at];
	return (struct ArcCell) { .tile = cellsAt[at] | (more & 1u) << 8, .pens = pens[BACK][more >> 1 & 7] };
}

static void bogeymanDraw(void) {
	for (unsigned i = 0; i < 16; i++) {
		hw.hues[i] = evenly((uint8_t) ~board.colors[i]);
	}
	cellsAt = board.ram + 0x2000, moreAt = cellsAt + 0x100;
	arcMap(&canvas, &hw.tiles[BACK], 16, 16, 0, 0, false, false, bogeymanCell);
	const uint8_t* const s = board.ram + 0x2800;
	for (unsigned i = 0; i < 0x400; i += 4) {
		uint8_t const how = s[i + ATTRIBUTE];
		for (int k = 0; how & 1 && k < (how & 0x10 ? 2 : 1); k++) {
			arcDraw(&canvas, &hw.tiles[OBJECTS], (s[i + CODE] | (how & 0x40u) << 2) + (unsigned) k, pens[OBJECTS][how >> 3 & 1], !(how & 4), how & 2,
				s[i + LEFT], ((240 - s[i + DOWN]) & 0xFF) + (how & 0x10 ? 16 * k - 16 : 0));
		}
	}
	cellsAt = board.ram + 0x1800, moreAt = cellsAt + 0x400;
	arcMap(&canvas, &hw.tiles[FRONT], 32, 32, 0, 0, false, false, bogeymanLetter);
}

// --- dogfgt ---

static const struct Range dogfgtRam[] = { { 0x0000, 0x07FF }, { 0, 0 } };

static uint8_t dogfgtRead(uint16_t a) {
	if (a >= 0x2000 && a < 0x4000) {
		return board.plane < 3 ? board.dots[board.plane * PLANE + a - 0x2000] : 0;
	}
	switch (a) {
	case 0x1800: return port(P1);
	case 0x1810: return port(P2);
	case 0x1820: return port(DSW1);
	case 0x1830: return portBlank(DSW2, false);
	default: return 0;
	}
}

static void dogfgtWrite(uint16_t a, uint8_t data) {
	if (a >= 0x2000 && a < 0x4000) {
		if (board.plane < 3) {
			board.dots[board.plane * PLANE + a - 0x2000] = data;
		}
	} else if ((a >= 0xF80 && a < 0xFE0) || (a >= 0x1000 && a < 0x1800)) {
		board.ram[a] = data;
	} else if (a >= 0x1820 && a < 0x1824) {
		board.scroll[a & 3] = data;
	} else if (a >= 0x1870 && a < 0x1880) {
		colorWrite(a & 15, data);
	} else if (a == 0x1800) {
		board.bank = (uint8_t) ((data & 1) << 1 | (data >> 1 & 1)), board.turned = (uint8_t) (data >> 7 ^ (~port(DSW3) & 1));
	} else if (a == 0x1810) {
		if (data & 4) {
			secondTo(nowTicks());
			board.second.cpu.irq = 1;
		}
	} else if (a == 0x1824) {
		board.plane = data;
	} else if (a == 0x1830) {
		board.value = data;
	} else if (a == 0x1840) {
		selectWrite(data);
	}
}

static void dogfgtSecondWrite(uint16_t a, uint8_t data) {
	(void) data;
	if (a == 0x4000) {
		board.second.cpu.irq = 0;
	}
}

static struct ArcCell dogfgtCell(unsigned column, unsigned row) {
	unsigned const at = row * 32 + column;
	return (struct ArcCell) { .tile = cellsAt[at], .pens = pens[BACK][cellsAt[0x400 + at] & 3] };
}

static void dogfgtDraw(void) {
	enum { DOTS_FROM = 16 + 32 };
	for (unsigned i = 0; i < 16; i++) {
		hw.hues[i] = evenly(board.colors[i]);
	}
	cellsAt = board.ram + 0x1000;
	arcMap(&canvas, &hw.tiles[BACK], 32, 32, (board.scroll[0] | (board.scroll[1] & 1u) << 8) + 256, board.scroll[2] | (board.scroll[3] & 1u) << 8,
		false, false, dogfgtCell);
	const uint8_t* const s = board.ram + 0xF80;
	for (unsigned i = 0; i < 0x60; i += 4) {
		uint8_t const how = s[i + ATTRIBUTE];
		if (how & 1) {
			arcDraw(&canvas, &hw.tiles[OBJECTS], s[i + CODE] | (how & 0x30u) << 4, pens[OBJECTS][how >> 3 & 1], how & 4, how & 2, s[i + LEFT],
				(241 - s[i + DOWN]) & 0xFF);
		}
	}
	for (unsigned at = 0; at < PLANE; at++) {        // in columns of eight dots
		uint8_t const *const low = board.dots + at, *const middle = low + PLANE, *const high = middle + PLANE;
		if (*low | *middle | *high) {
			uint16_t* const to = dots + (at & 0xFF) * WIDTH + (at >> 8) * 8;
			for (unsigned x = 0; x < 8; x++) {
				unsigned const dot = (*low >> x & 1) | (*middle >> x & 1) << 1 | (*high >> x & 1) << 2;
				to[x] = dot ? (uint16_t) (DOTS_FROM + 8 * board.bank + dot) : to[x];
			}
		}
	}
}

// --- tagteam ---

static const struct Range tagteamRam[] = { { 0x0000, 0x07FF }, { 0x4800, 0x4FFF }, { 0, 0 } };

static uint16_t crossed(uint16_t a) {                // the same map with rows and columns the other way round
	return (uint16_t) (0x4800 | (a & 0x400) | (a & 0x1F) << 5 | (a >> 5 & 0x1F));
}

static uint8_t tagteamRead(uint16_t a) {
	switch (a) {
	case 0x2000: return port(P2);
	case 0x2001: return port(P1);
	case 0x2002: return portBlank(DSW1, false);
	case 0x2003: return port(DSW2);
	default: return a >= 0x4000 && a < 0x4800 ? board.ram[crossed(a)] : 0;
	}
}

static void tagteamWrite(uint16_t a, uint8_t data) {
	if (a >= 0x4000 && a < 0x4800) {
		board.ram[crossed(a)] = data;
	} else if (a == 0x2000) {
		board.turned = data & 1;
	} else if (a == 0x2001) {
		board.bank = data >> 7;
	} else if (a == 0x2002) {
		latchWrite(data);
	} else if (a == 0x2003) {
		board.main.cpu.irq = 0;
	}
}

static struct ArcCell tagteamCell(unsigned column, unsigned row) {
	unsigned const at = row * 32 + 31 - column;
	return (struct ArcCell) { .tile = cellsAt[at] | (uint32_t) moreAt[at] << 8, .pens = pens[BACK][board.bank << 1] };
}

static void tagteamDraw(void) {
	const uint8_t* const s = board.ram + 0x4800;     // the sprites lie between the letters
	cellsAt = s, moreAt = s + 0x400;
	arcMap(&canvas, &hw.tiles[BACK], 32, 32, 0, 0, false, false, tagteamCell);
	for (unsigned i = 0; i < 0x20; i += 4) {
		uint8_t const how = s[i + ATTRIBUTE];
		uint32_t const bank = (how & 0x30u) << 12;
		if (how & 1) {
			int const x = 240 - s[i + LEFT], y = 240 - s[i + DOWN];
			arcDraw(&canvas, &hw.tiles[OBJECTS], s[i + CODE] | bank, pens[OBJECTS][board.bank << 1 | 1], how & 4, how & 2, x, y);
			arcDraw(&canvas, &hw.tiles[OBJECTS], s[i + 0x20] | bank, pens[OBJECTS][board.bank], how & 4, how & 2, x, y + 256);
		}
	}
}

// --- Loading the pictures ---

// Three planes one after the other, the highest last or first. A tile of 16 dots is two halves of 16 bytes, on most boards the right one first
enum { USUAL = 0, LEFT_FIRST = 1, BITS_BACK = 2, HIGH_FIRST = 4 };
static bool planesLoad(enum Tiles set, const char* tag, unsigned side, unsigned how) {
	const struct ArcMemory* const from = arcMemory(tag);
	if (!from) {
		return false;
	}
	uint32_t const plane = (uint32_t) (from->size / 3) * 8, step = side * side;
	struct ArcLayout l = { .width = (uint8_t) side, .height = (uint8_t) side, .planes = 3, .step = step, .count = plane / step };
	for (unsigned i = 0; i < 3; i++) {
		l.plane[i] = (how & HIGH_FIRST ? i : 2 - i) * plane;
	}
	for (unsigned i = 0; i < side; i++) {
		bool const second = side > 8 && (i < 8) != ((how & LEFT_FIRST) != 0);
		l.x[i] = (second ? 16 * 8 : 0) + (how & BITS_BACK ? 7 - (i & 7) : i & 7), l.y[i] = i * 8;
	}
	return arcTilesLoad(&hw.tiles[set], from, &l);
}

static void pensMake(enum Tiles set, unsigned from, unsigned colors, bool seen) {  // seen: nothing shows through its first color
	for (unsigned c = 0; c < colors; c++) {
		for (unsigned i = 0; i < PENS; i++) {
			pens[set][c][i] = i || seen ? (uint16_t) (from + c * PENS + i) : ARC_CLEAR;
		}
	}
}

static bool promNibbles(void) {
	enum { COUNT = 64 };
	const struct ArcMemory* const proms = arcMemory("proms");
	if (!proms || proms->size < 2 * COUNT) {
		return false;
	}
	for (unsigned i = 0; i < COUNT; i++) {
		hw.hues[i] = nibbles(proms->data[i], proms->data[i] >> 4, proms->data[COUNT + i]);
	}
	pensMake(FRONT, 0, 4, false);
	pensMake(BACK, 32, 4, true);
	pensMake(OBJECTS, 64, 2, false);
	return true;
}

static bool matmaniaPictures(void) {
	return promNibbles() && planesLoad(FRONT, "chars", 8, USUAL) && planesLoad(BACK, "tiles", 16, USUAL)
		&& planesLoad(OBJECTS, "sprites", 16, hw.machine->player == BY_6809 ? HIGH_FIRST : USUAL);
}

static bool ssozumoPictures(void) {
	return promNibbles() && planesLoad(FRONT, "fgtiles", 8, USUAL) && planesLoad(BACK, "bgtiles", 16, USUAL) && planesLoad(OBJECTS, "sprites", 16, USUAL);
}

static bool myststonPictures(void) {
	const struct ArcMemory* const proms = arcMemory("proms");
	if (!proms || proms->size < 32) {
		return false;
	}
	for (unsigned i = 0; i < 32; i++) {
		hw.hues[32 + i] = myststonHue(proms->data[i]);
	}
	pensMake(FRONT, 32, 4, false);
	pensMake(BACK, 16, 1, true);
	pensMake(OBJECTS, 0, 2, false);
	return planesLoad(FRONT, "fgtiles_sprites", 8, USUAL) && planesLoad(BACK, "bgtiles", 16, USUAL) && planesLoad(OBJECTS, "fgtiles_sprites", 16, USUAL);
}

// Two parts of a set of tiles, whose planes don't lie alike
static bool tilesJoin(struct ArcTiles* to, struct ArcTiles* more) {
	size_t const had = (size_t) to->count * to->width * to->height, added = (size_t) more->count * more->width * more->height;
	uint8_t* const dots = realloc(to->dots, had + added);
	if (dots) {
		memcpy(dots + had, more->dots, added);
		to->dots = dots, to->count += more->count;
	}
	arcTilesFree(more);
	return dots;
}

// Four dots of a line to a byte, two planes in it and the third 0x8000 further on, in the upper bits for the first half of the tiles and in the
// lower for the second
static bool bogeymanLoad(enum Tiles set, const char* tag, unsigned side, unsigned banks) {
	enum { HALF = 0x2000 * 8, THIRD = 0x8000 * 8, SECOND = 0x1000 * 8, BANK = 0x4000 * 8 };
	const struct ArcMemory* const from = arcMemory(tag);
	bool good = from;
	for (unsigned k = 0; k < 2 * banks && good; k++) {
		uint32_t const at = k / 2 * BANK;
		struct ArcLayout l = { .width = (uint8_t) side, .height = (uint8_t) side, .planes = 3, .count = SECOND / (side * side), .step = side * side };
		l.plane[0] = at + THIRD + (k & 1 ? 0 : 4), l.plane[1] = at + (k & 1 ? SECOND : 0), l.plane[2] = l.plane[1] + 4;
		for (unsigned i = 0; i < side; i++) {
			l.x[i] = (i & 4 ? 0 : HALF) + 3 - (i & 3) + (i & 8) * 8, l.y[i] = (i & 7) * 8 + (i & 8) * 16;
		}
		struct ArcTiles part = { 0 };
		good = arcTilesLoad(k ? &part : &hw.tiles[set], from, &l) && (!k || tilesJoin(&hw.tiles[set], &part));
	}
	return good;
}

static bool bogeymanPictures(void) {
	enum { COUNT = 0x100 };
	const struct ArcMemory* const proms = arcMemory("proms");
	if (!proms || proms->size < 2 * COUNT) {
		return false;
	}
	for (unsigned i = 0; i < COUNT; i++) {
		hw.hues[16 + i] = eighths((uint8_t) ((proms->data[i] & 15) | proms->data[COUNT + i] << 4));
	}
	pensMake(FRONT, 16, 2, false);
	pensMake(BACK, 16 + 128, 8, true);
	pensMake(OBJECTS, 0, 2, false);
	return bogeymanLoad(FRONT, "chars", 8, 1) && bogeymanLoad(BACK, "tiles", 16, 2) && planesLoad(OBJECTS, "sprites", 16, USUAL);
}

static bool dogfgtPictures(void) {
	const struct ArcMemory* const proms = arcMemory("proms");
	if (!proms || proms->size < 64) {
		return false;
	}
	for (unsigned i = 0; i < 64; i++) {
		hw.hues[16 + i] = eighths(proms->data[i]);
	}
	pensMake(BACK, 16, 4, true);
	pensMake(OBJECTS, 0, 2, false);
	return planesLoad(BACK, "tiles", 16, BITS_BACK) && planesLoad(OBJECTS, "sprites", 16, BITS_BACK | LEFT_FIRST);
}

// What some bits of the PROM leave on a color's wire behind their resistors, of 255. (A high output has some 50 ohms of its own.)
static int wireLevel(unsigned bits, unsigned count) {
	static const double ohms[3] = { 4700, 3300, 1500 };
	double through = 0, volts = 0;
	for (unsigned i = 0; i < count; i++) {
		bool const high = bits >> i & 1;
		double const each = 1 / (ohms[3 - count + i] + (high ? 50 : 0));
		through += each, volts += (high ? 4.0 : 0.05) * each;
	}
	return (int) (volts / through * 255 / 5 + 0.4);
}

static uint32_t limited(int value) {
	return value < 0 ? 0 : value > 255 ? 255 : (uint32_t) value;
}

// As MAME has them: the darkest of these colors becomes black and the brightest white, and the others go along
static void tagteamHues(const uint8_t* prom) {
	enum { COUNT = 32, RED = 299, GREEN = 587, BLUE = 114, WHOLE = 1000 };
	int level[COUNT][3], bright[COUNT], least = 255 * WHOLE, most = 0;
	for (unsigned i = 0; i < COUNT; i++) {
		level[i][0] = wireLevel(prom[i] & 7, 3), level[i][1] = wireLevel(prom[i] >> 3 & 7, 3), level[i][2] = wireLevel(prom[i] >> 6, 2);
		bright[i] = RED * level[i][0] + GREEN * level[i][1] + BLUE * level[i][2];
		least = bright[i] < least ? bright[i] : least, most = bright[i] > most ? bright[i] : most;
	}
	for (unsigned i = 0; i < COUNT; i++) {
		int const u = (level[i][2] - bright[i] / WHOLE) * 492 / WHOLE, v = (level[i][0] - bright[i] / WHOLE) * 877 / WHOLE;
		int const to = most > least ? (bright[i] - least) * 256 / (most - least) : 0;
		hw.hues[i] = limited(to + 1140 * v / WHOLE) << 16 | limited(to - 395 * u / WHOLE - 581 * v / WHOLE) << 8 | limited(to + 2032 * u / WHOLE);
	}
}

static bool tagteamPictures(void) {
	const struct ArcMemory* const proms = arcMemory("proms");
	if (!proms || proms->size < 32) {
		return false;
	}
	tagteamHues(proms->data);
	pensMake(BACK, 0, 4, true);
	pensMake(OBJECTS, 0, 4, false);
	return planesLoad(BACK, "gfx", 8, USUAL) && planesLoad(OBJECTS, "gfx", 16, USUAL);
}

// --- The machines ---

#define PORTS_OF(...) .ports = { __VA_ARGS__ }
static const struct Machine machines[] = {
	{ .name = "matmania", PORTS_OF("IN0", "IN1", "DSW1", "DSW2"), .ram = matmaniaRam, .rom = 0x4000, .read = matmaniaRead, .write = matmaniaWrite,
		.asks = AT_BLANK, .player = BY_6502, .nmiOften = true, .soundHertz = 1000000, .psgGain = 0.3f, .dacGain = 0.4f,
		.pictures = matmaniaPictures, .draw = matmaniaDraw, .watched = { 0x1000, 0x1400, 0x2000 } },
	{ .name = "maniach", PORTS_OF("IN0", "IN1", "DSW1", "DSW2"), .ram = matmaniaRam, .rom = 0x4000, .read = matmaniaRead, .write = matmaniaWrite,
		.asks = AT_BLANK, .player = BY_6809, .soundHertz = 1500000, .psgGain = 1.0f, .dacGain = 0.4f,
		.pictures = matmaniaPictures, .draw = matmaniaDraw, .watched = { 0x1000, 0x1400, 0x2000 } },
	{ .name = "ssozumo", PORTS_OF("P1", "P2", "DSW1", "DSW2"), .ram = ssozumoRam, .rom = 0x6000, .read = ssozumoRead, .write = ssozumoWrite,
		.asks = AT_BLANK, .coinNmi = true, .player = BY_6502, .nmiOften = true, .soundHertz = 975000, .yamaha = true, .psgGain = 0.3f, .dacGain = 0.3f,
		.pictures = ssozumoPictures, .draw = ssozumoDraw, .watched = { 0x2000, 0x2400, 0x3000 } },
	{ .name = "mystston", PORTS_OF("IN0", "IN1", "DSW0", "DSW1"), .ram = myststonRam, .rom = 0x4000, .read = myststonRead, .write = myststonWrite,
		.asks = UNTIL_SEEN, .dot = 256, .coinNmi = true, .player = MAIN_ITSELF, .psgGain = 0.3f, .table = 0x20,
		.pictures = myststonPictures, .draw = myststonDraw, .watched = { 0x1000, 0x1400, 0x1800 } },
	{ .name = "bogeyman", PORTS_OF("P1", "P2", "DSW1", "DSW2"), .ram = bogeymanRam, .rom = 0x4000, .read = bogeymanRead, .write = bogeymanWrite,
		.asks = OFTEN, .player = MAIN_ITSELF, .yamaha = true, .psgGain = 0.3f,
		.pictures = bogeymanPictures, .draw = bogeymanDraw, .watched = { 0x1800, 0x1C00, 0x2000 } },
	{ .name = "dogfgt", PORTS_OF("P1", "P2", "DSW1", "DSW2", "DSW3"), .ram = dogfgtRam, .rom = 0x8000, .read = dogfgtRead, .write = dogfgtWrite,
		.asks = OFTEN, .player = MAIN_ITSELF, .soundHertz = 1500000, .yamaha = true, .psgGain = 0.3f,
		.pictures = dogfgtPictures, .draw = dogfgtDraw, .watched = { 0, 0, 0x1000 } },
	{ .name = "tagteam", PORTS_OF("P1", "P2", "DSW1", "DSW2"), .ram = tagteamRam, .rom = 0x8000, .read = tagteamRead, .write = tagteamWrite,
		.asks = UNTIL_SEEN, .coinNmi = true, .player = BY_6502, .nmiOften = true, .soundHertz = 1000000, .psgGain = 0.25f, .dacGain = 0.25f,
		.pictures = tagteamPictures, .draw = tagteamDraw, .watched = { 0x4800, 0x4C00, 0 } },
};

// --- Loading ---

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) CRYSTAL / 8 * arcCpuPercent / 100;
	board.soundClock.hertz = hw.machine->soundHertz, board.stepClock.hertz = PSG_HERTZ, board.guardClock.hertz = GUARD_HERTZ;
	board.clock.base = board.soundClock.base = board.stepClock.base = board.guardClock.base = CRYSTAL;
}

static void stateLoaded(void) {
	arc6502Loaded(&board.main);
	arc6502Loaded(&board.second);
	arc6809Loaded(&board.player);
	clocksSet();
	board.clock.rest %= CRYSTAL, board.soundClock.rest %= CRYSTAL, board.stepClock.rest %= CRYSTAL, board.guardClock.rest %= CRYSTAL;
	board.main.event = board.second.event = INT64_MAX;
	for (unsigned n = 0; n < 2; n++) {
		psgLoaded(&board.psg[n]);
		arcStreamLoaded(&notes[n]);
	}
	arcDacLoaded(&board.dac, TICKS_SAMPLE);
	arcStreamLoaded(&spoken);
	ym3526Loaded(&board.opl);
	if (hw.machine->player == BY_6809) {
		taitoGuardLoaded();
	}
	board.page &= 1, board.bank &= 3, board.turned &= 1, board.nmi &= 1;
}

static void unload(void) {
	for (unsigned i = 0; i < TILE_SETS; i++) {
		arcTilesFree(&hw.tiles[i]);
	}
	memset(&hw, 0, sizeof(hw));
}

static uint8_t nobodyRead(uint16_t a) {
	(void) a;
	return 0;
}

static void interruptTaken(void) {
	if (hw.machine->asks != UNTIL_SEEN) {
		board.main.cpu.irq = 0;
	}
}

static void busesMake(void) {
	const struct Machine* const m = hw.machine;
	memset(&bus, 0, sizeof(bus));
	memset(&secondBus, 0, sizeof(secondBus));
	memset(&playerBus, 0, sizeof(playerBus));
	bus.readOther = m->read, bus.writeOther = m->write, bus.acknowledge = interruptTaken, bus.kind = secondBus.kind = ARC_6502;
	for (const struct Range* r = m->ram; r->to; r++) {
		arc6502Map(&bus, r->from, r->to, board.ram + r->from, board.ram + r->from);
	}
	arc6502Map(&bus, m->rom, 0xFFFF, hw.program + m->rom, NULL);
	if (m->player == BY_6809) {
		playerBus.readOther = playerRead, playerBus.writeOther = playerWrite;
		arc6809Map(&playerBus, 0x0000, 0x0FFF, board.secondRam, board.secondRam);
		arc6809Map(&playerBus, 0x4000, 0xFFFF, hw.second + 0x4000, NULL);
	} else if (m->player == BY_6502) {
		secondBus.readOther = secondRead, secondBus.writeOther = secondWrite;
		arc6502Map(&secondBus, 0x0000, 0x03FF, board.secondRam, board.secondRam);
		arc6502Map(&secondBus, 0x4000, 0xFFFF, hw.second + 0x4000, NULL);
	} else if (hw.second) {
		secondBus.readOther = nobodyRead, secondBus.writeOther = dogfgtSecondWrite;
		arc6502Map(&secondBus, 0x0000, 0x07FF, board.secondRam, board.secondRam);
		arc6502Map(&secondBus, 0x2000, 0x27FF, board.ram, board.ram);
		arc6502Map(&secondBus, 0x8000, 0xFFFF, hw.second + 0x8000, NULL);
	}
}

static bool load(char* problem, size_t size) {
	memset(&hw, 0, sizeof(hw));
	for (unsigned i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		hw.machine = !strcmp(arcGame.set->machine, machines[i].name) ? &machines[i] : hw.machine;
	}
	const struct Machine* const m = hw.machine;
	const struct ArcMemory* const program = arcMemory("maincpu");
	const struct ArcMemory* const second = arcMemory(m && m->player == MAIN_ITSELF ? "subcpu" : "audiocpu"), *const guard = arcMemory("mcu:mcu");
	bool const guarded = m && m->player == BY_6809;
	if (!m || !program || program->size < 0x10000 || (m->soundHertz && (!second || second->size < 0x10000)) || (guarded && (!guard || guard->size < 0x800))
		|| !m->pictures()) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	hw.program = program->data, hw.second = second ? second->data : NULL;
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(m->ports[i] ? m->ports[i] : "-");
	}
	busesMake();
	wiring[0] = wiring[1] = (struct PsgWiring) { .yamaha = m->yamaha, .steps = PSG_STEPS };
	wiring[0].out = m->draw == bogeymanDraw ? bogeymanPort : NULL;
	if (guarded) {
		guardWiring = (struct TaitoGuardWiring) { .program = guard->data };
		taitoGuardWire(&board.guard, &guardWiring);
	}

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) CRYSTAL / TICKS_FRAME, arcOutput.soundRate = (double) CRYSTAL / TICKS_SAMPLE;
	arcOutput.aspect = 4.0 / 3.0;
	static uint8_t none[0x400];
	arcWork = arcWatched[0] = (struct ArcWork) { board.ram, WORK, 0 };
	for (unsigned i = 0; i < 3; i++) {
		arcWatched[1 + i] = (struct ArcWork) { m->watched[i] ? board.ram + m->watched[i] : none, i < 2 ? 0x400 : 0x200, 0 };
	}
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&notes[0]);
	arcStreamPart(&notes[1]);
	arcStreamPart(&spoken);
	return true;
}

// --- Running ---

static void power(void) {
	const struct Machine* const m = hw.machine;
	memset(&board, 0, sizeof(board));
	clocksSet();
	arc6502Power(&board.main, &bus);
	board.main.event = board.second.event = INT64_MAX;
	if (m->player == BY_6809) {
		arc6809Power(&board.player, &playerBus);
		taitoGuardPower();
	} else if (hw.second) {
		arc6502Power(&board.second, &secondBus);
		board.second.event = INT64_MAX;
	}
	ym3526Power(&board.opl);
	arcDacPower(&board.dac);
	double const rate = arcOutput.soundRate;
	for (unsigned n = 0; n < 2; n++) {
		psgPower(&board.psg[n]);
		arcStreamSet(&notes[n], m->player == BY_6809 ? (double) OPL_HERTZ / YM3526_SAMPLE : rate, rate, m->player == BY_6809 ? m->psgGain : m->psgGain * 0.5);
	}
	arcStreamSet(&spoken, rate, rate, m->dacGain);
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

static void coinsLook(void) {
	enum { COINS = 0xC0 };
	uint8_t const now = (uint8_t) ~port(P1) & COINS;
	if (hw.machine->coinNmi && now && !board.coins) {
		board.main.cpu.nmi = true;
	}
	board.coins = now;
}

static void lineReached(unsigned line) {
	const struct Machine* const m = hw.machine;
	bool const often = line < 256 && line % 16 == 8;
	if (m->asks == AT_BLANK ? line == BOTTOM : often) {
		board.main.cpu.irq = 1;
	}
	if (often && m->nmiOften && board.nmi) {
		board.second.cpu.nmi = true;
	}
}

// From one blank's start to the next
static void frame(void) {
	const struct Machine* const m = hw.machine;
	clocksSet();
	coinsLook();
	for (unsigned i = 0; i < LINES; i++) {
		uint64_t const at = i * TICKS_LINE + m->dot * TICKS_DOT;
		arc6502Run(&board.main, &bus, arcCycles(&board.clock, at));
		secondTo(at);
		if (!board.late) {
			lineReached((i + BOTTOM + (m->dot ? 1 : 0)) % LINES);
		}
		board.late = 0;
	}
	arc6502Run(&board.main, &bus, arcCycles(&board.clock, TICKS_FRAME));
	secondTo(TICKS_FRAME);
	arcCanvasStart(&canvas, 0);
	m->draw();
	show();

	static int32_t sums[2 * ARC_SOUND_MAX];
	arcDacTo(&board.dac, TICKS_SAMPLE, TICKS_FRAME, &spoken);
	unsigned n = spoken.count;
	if (m->player == BY_6809) {
		ym3526To(&board.opl, (int64_t) TICKS_FRAME * OPL_HERTZ / CRYSTAL, &notes[0]);
	} else {
		for (unsigned k = 0; k < 2; k++) {
			psgTime(k, TICKS_FRAME);
			n = notes[k].count < n ? notes[k].count : n;
		}
	}
	n--;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&notes[0], sums, n);
	arcStreamMix(&notes[1], sums, n);
	arcStreamMix(&spoken, sums, n);
	arcSoundFinish(sums, n);

	arc6502Frame(&board.main, arcClockFrame(&board.clock, TICKS_FRAME));
	int64_t const cycles = arcClockFrame(&board.soundClock, TICKS_FRAME), steps = arcClockFrame(&board.stepClock, TICKS_FRAME);
	arcDacFrame(&board.dac, TICKS_FRAME);
	if (m->player == BY_6809) {
		int64_t const guard = arcClockFrame(&board.guardClock, TICKS_FRAME);
		taitoGuardRun(guard);
		board.guard.cpu.clock -= guard;
		board.player.clock -= cycles;
		ym3526Frame(&board.opl, (int64_t) TICKS_FRAME * OPL_HERTZ / CRYSTAL);
	} else {
		psgFrame(&board.psg[0], steps);
		psgFrame(&board.psg[1], steps);
	}
	if (m->player != BY_6809 && hw.second) {
		arc6502Frame(&board.second, cycles);
	}
}

static void mode(void) {
}

const struct ArcBoard myststonBoard = { "Technos' boards of 1983 to 1986 with a 6502", load, unload, power, frame, mode };
