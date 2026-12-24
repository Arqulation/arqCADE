/* Copyright (c) Yochizo
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's jaleco/argus.cpp and jaleco/argus_v.cpp (BSD-3-Clause). */

// NMK's boards for Jaleco of 1986 and 1987: a Z80, a second one with one or two YM2203s, one or two maps of 16x16 tiles, letters, and sprites whose dots can
// be mixed with what is under them. argus's rear map is in ROMs and 65,536 dots long; valtric can show its map in larger and larger squares; butasan has the
// letters and the rear map in two pages of RAM, and sprites up to 64 dots a side.

#include "argus.h"
#include "jalblend.h"
#include "opnsound.h"

#include <stdio.h>
#include <string.h>

enum {
	HERTZ = 27000000, TICKS_FRAME = 499986,  // 394 by 282 dots of 6 MHz, as were measured on a later board of theirs
	TICKS_MAME = 500000,                     // (MAME has 54 frames a second with 512 lines, which puts the second interrupt elsewhere)
	MAIN_HERTZ = 5000000, WIDTH = 256, HEIGHT = 224,
	PALETTE = 0xC00, MAP = 0x800, BANK = 0x4000, SPRITES = 0x600, SPRITES_BUTASAN = 0x680,
	COLORS = 0x380, CLEAR = 15,
	BACK_X = 0, BACK_Y = 2, BACK_STATUS = 4, FRONT_X = 8, FRONT_Y = 10, STATUS = 12, SQUARES = 13,
};
enum Kind { ARGUS, VALTRIC, BUTASAN };
enum Port { SYSTEM, P1, P2, DSW1, DSW2, PORTS };

static const struct Machine {
	char name[8];
	uint8_t kind, top;                       // the first line that is seen
	uint32_t second, secondMame;             // when the second interrupt comes
	struct OpnSoundWires sound;
} machines[] = {
	{ "argus", ARGUS, 16, 102834, 281250, { .chip = { 0x00, OPNSOUND_NONE }, .latch = 0xC000, .ram = 0x8000, .rom = 0x8000, .asks = true, .hertz = 5000000, .chipHertz = 1500000,
		.fm = 0.50, .psg = 0.15 } },
	{ "valtric", VALTRIC, 16, 102834, 281250, { .chip = { 0x00, 0x80 }, .latch = 0xC000, .ram = 0x8000, .rom = 0x8000, .asks = true, .hertz = 5000000, .chipHertz = 1500000,
		.fm = 0.50, .psg = 0.15 } },
	{ "butasan", BUTASAN, 8, 74466, 265625, { .chip = { 0x00, 0x80 }, .latch = 0xE000, .ram = 0xC000, .rom = 0xC000, .asks = true, .hertz = 5000000, .chipHertz = 1500000,
		.fm = 1.00, .psg = 0.30 } },
};

static struct {
	struct ArcZ80 cpu;
	struct ArcClock clock;
	int32_t square;                          // the side of valtric's, below 0 for those that show their last dot
	uint8_t regs[16];                        // from C300 on
	uint8_t bank, page, turned, late;
	uint8_t palette[PALETTE];                // (butasan: the front map in the first 0x400)
	uint8_t text[MAP], front[MAP], pages[2][0x1000];
	uint8_t work[0x2000];                    // E000 on, the sprites in it
} board;
static struct {
	const struct Machine* machine;
	const uint32_t* port[PORTS];
	const uint8_t *banks, *map, *patterns;
	unsigned bankCount;
	struct ArcTiles bodies, back, front, text;
} hw;
static struct ArcZ80Bus bus;
static uint32_t dots[JAL_SIDE * JAL_SIDE], colors[COLORS];

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arcZ80Now());
}

// --- The picture ---

static void colorsApart(unsigned to, unsigned from, unsigned count) {  // argus's: all the first bytes, then all the second ones
	for (unsigned i = 0; i < count; i++) {
		colors[to + i] = jalColor(board.palette[from + i], board.palette[from + i + (from ? 0x400 : 0x80)]);
	}
}

static void colorsPaired(unsigned to, unsigned from, unsigned count) {
	for (unsigned i = 0; i < count; i++) {
		colors[to + i] = jalColor(board.palette[from + 2 * i], board.palette[from + 2 * i + 1]);
	}
}

static void colorsTint(unsigned from, uint32_t with) {                 // the rear map's 256
	for (unsigned i = 0; i < 256; i++) {
		colors[from + i] = jalTint(colors[from + i], with, board.regs[STATUS] & 2);
	}
}

static void colorsMake(void) {
	switch (hw.machine->kind) {
	case ARGUS:
		colorsApart(0x000, 0x000, 0x80), colorsApart(0x080, 0x400, 0x100), colorsApart(0x180, 0x500, 0x100), colorsApart(0x280, 0x700, 0x100);
		colorsTint(0x080, jalColor(board.palette[0x7F], board.palette[0xFF]));
		break;
	case VALTRIC:
		colorsPaired(0x000, 0x000, 0x100), colorsPaired(0x100, 0x400, 0x100), colorsPaired(0x200, 0x600, 0x100);
		colorsTint(0x100, jalColor(board.palette[0x1FE], board.palette[0x1FF]));
		break;
	default:
		colorsPaired(0x100, 0x400 + 0x000, 0x100), colorsPaired(0x0C0, 0x400 + 0x200, 0x30), colorsPaired(0x000, 0x400 + 0x400, 0x40);
		for (unsigned i = 0; i < 0x40; i++) {                          // four times eight colors, each of them for two of the dots' numbers
			unsigned const at = 0x400 + 0x480 + (i >> 3) * 16 + (i & 7) * 2, to = 0x40 + (i >> 3) * 16 + (i & 7);
			colors[to] = colors[to + 8] = jalColor(board.palette[at], board.palette[at + 1]);
		}
		colorsPaired(0x0F0, 0x400 + 0x500, 0x10), colorsPaired(0x200, 0x400 + 0x600, 0x100);
		break;
	}
}

static struct JalCell cellOf(const uint8_t* two, unsigned base) {
	return (struct JalCell) { two[0] | (two[1] & 0xC0u) << 2, colors + base + (two[1] & 15) * 16, two[1] & 0x10, two[1] & 0x20 };
}

static struct JalCell textCell(unsigned column, unsigned row) {
	return hw.machine->kind == BUTASAN ? cellOf(board.pages[1] + ((row ^ 0x1F) * 32 + column) * 2, 0x200)
		: cellOf(board.text + (column * 32 + row) * 2, hw.machine->kind == ARGUS ? 0x280 : 0x200);
}

static struct JalCell backCell(unsigned column, unsigned row) {
	if (hw.machine->kind == BUTASAN) {
		return cellOf(board.pages[0] + ((column & 15) | (row ^ 15) << 4 | (column & 16) << 5) * 2, 0x100);
	}
	// A pattern of eight tiles above each other for every 16 by 128 dots
	const uint8_t* const where = hw.map + (((column * 32 + row) & 0x1FFFF) >> 3) * 2;
	return cellOf(hw.patterns + (where[0] << 4 | (where[1] & 7) << 12 | (row & 7) << 1), 0x080);
}

static struct JalCell frontCell(unsigned column, unsigned row) {
	if (hw.machine->kind == BUTASAN) {
		unsigned const tile = board.palette[(column & 15) | (row ^ 15) << 4 | (column & 16) << 5] | (board.regs[STATUS] & 2u) << 7;
		return (struct JalCell) { tile, colors + 0x0C0 + (tile >> 7 & 1) * 16, false, false };
	}
	const uint8_t* const two = board.front + (column * 32 + row) * 2;
	struct JalCell c = cellOf(two, hw.machine->kind == ARGUS ? 0x180 : 0x100);
	c.tile = hw.machine->kind == ARGUS ? two[0] : c.tile | (two[1] & 0x20u) << 5;
	c.flipX = c.flipX && hw.machine->kind == ARGUS, c.flipY = c.flipY && hw.machine->kind == ARGUS;
	return c;
}

static unsigned scroll(unsigned at) {
	return board.regs[at] | (unsigned) board.regs[at + 1] << 8;
}

static void bodiesDraw(unsigned behind) {          // argus has those that are behind the front map and those that aren't
	for (unsigned at = 0x1200; at < 0x1200 + SPRITES; at += 16) {
		const uint8_t* const o = board.work + at;
		bool const argus = hw.machine->kind == ARGUS;
		if ((o[15] || o[11] != 0xF0) && (!argus || (o[15] >> 3 & 1) == behind)) {
			struct JalCell const c = { o[14] | (o[13] & 0xC0u) << 2, colors + (o[15] & (argus ? 7 : 15)) * 16, o[13] & 0x10, o[13] & 0x20 };
			jalBody(dots, &hw.bodies, &c, CLEAR, o[12] - (o[13] & 1 ? 256 : 0), o[11] - (o[13] & 2 ? 0 : 256));
		}
	}
}

static void largeDraw(void) {                      // butasan's: how large they are goes by their place in the list
	for (unsigned at = 0; at < SPRITES_BUTASAN; at += 16) {
		const uint8_t* const o = board.work + 0x1000 + at;
		int const rows = at < 0x580 ? 1 : at < 0x620 ? 2 : 4, columns = at >= 0x580 ? rows : at < 0x100 || (at >= 0x300 && at < 0x400) ? 2 : 1;
		int const x = o[10] - (o[11] & 1 ? 256 : 0), y = 240 - (o[12] - (o[13] & 1 ? 256 : 0));
		struct JalCell c = { 0, colors + (o[9] & 15) * 16, o[8] & 1, o[8] & 4 };
		for (int i = 0; i < rows; i++) {
			for (int j = 0; j < columns; j++) {
				c.tile = (o[14] | (o[15] & 15u) << 8) + (uint32_t) ((c.flipY ? rows - 1 - i : i) * columns + (c.flipX ? columns - 1 - j : j));
				jalBody(dots, &hw.bodies, &c, 7, x + j * 16, y - i * 16);
			}
		}
	}
}

static void squaresDraw(void) {
	static uint32_t flat[JAL_SIDE * JAL_SIDE];
	int const side = board.square < 0 ? -board.square : board.square, in = board.square < 0 ? side - 1 : 0;
	if (side < 2) {
		return;
	}
	memcpy(flat, dots, sizeof(flat));
	for (int y = 0; y < JAL_SIDE; y++) {
		for (int x = 0; x < JAL_SIDE; x++) {
			int const fromX = x / side * side + in, fromY = y / side * side + in;
			dots[y * JAL_SIDE + x] = flat[(fromY < JAL_SIDE ? fromY : JAL_SIDE - 1) * JAL_SIDE + (fromX < JAL_SIDE ? fromX : JAL_SIDE - 1)];
		}
	}
}

static void draw(void) {
	unsigned const status = board.regs[STATUS], kind = hw.machine->kind;
	colorsMake();
	if (kind == VALTRIC && board.regs[SQUARES] != 0x80) {
		int const side = 15 - (board.regs[SQUARES] & 15);
		board.square = !side ? 0 : board.regs[SQUARES] & 0x80 ? -(side + 1) : side + 1;
	}
	if (kind == ARGUS || (kind == BUTASAN && board.regs[BACK_STATUS] & 1)) {
		jalMap(dots, &hw.back, kind == ARGUS ? 4096 : 32, 32, scroll(BACK_X), scroll(BACK_Y), JAL_NONE, backCell);
	} else {
		memset(dots, 0, sizeof(dots));
	}
	if (kind == ARGUS) {
		bodiesDraw(1);
	}
	if (status & 1) {
		jalMap(dots, &hw.front, 32, 32, scroll(FRONT_X), scroll(FRONT_Y), kind == VALTRIC ? JAL_NONE : CLEAR, frontCell);
	}
	if (kind == VALTRIC && status & 1) {
		squaresDraw();
	}
	if (kind == BUTASAN) {
		largeDraw();
	} else {
		bodiesDraw(0);
	}
	jalMap(dots, &hw.text, 32, 32, 0, 0, CLEAR, textCell);
	jalShow(dots, hw.machine->top, board.turned);
}

// --- The Z80's bus ---

static void bankSet(void) {
	arcZ80Map(&bus, 0x8000, 0xBFFF, board.bank < hw.bankCount ? hw.banks + board.bank * BANK : NULL, NULL);
}

static void pageSet(void) {
	if (hw.machine->kind == BUTASAN) {
		arcZ80Map(&bus, 0xD000, 0xD7FF, board.pages[board.page], board.pages[board.page]);
		arcZ80Map(&bus, 0xD800, 0xDFFF, board.pages[0] + 0x800, board.pages[board.page] + 0x800);
	}
}

static uint8_t readOther(uint16_t at) {
	if (at >= 0xC300 && at < 0xC310) {
		return board.regs[at & 15];
	}
	return at >= 0xC000 && at < 0xC000 + PORTS ? (uint8_t) *hw.port[at - 0xC000] : 0;
}

static void writeOther(uint16_t at, uint8_t data) {
	if (at >= 0xC300 && at < 0xC310) {
		board.regs[at & 15] = data;
		return;
	}
	switch (at) {
	case 0xC200: opnSoundSend(nowTicks(), data); break;
	case 0xC201: board.turned = data >> 7; break;
	case 0xC202: board.bank = data & 7, bankSet(); break;
	case 0xC203: board.page = data & 1, pageSet(); break;
	default: break;
	}
}

static uint8_t nothing(uint16_t port) {
	(void) port;
	return 0;
}

static void nowhere(uint16_t port, uint8_t data) {
	(void) port, (void) data;
}

static void taken(void) {
	board.cpu.irq = 0;
}

// --- Loading ---

static void clockSet(void) {
	board.clock.hertz = (uint64_t) MAIN_HERTZ * arcCpuPercent / 100, board.clock.base = HERTZ;
	board.clock.rest %= HERTZ;
}

static void stateLoaded(void) {
	clockSet();
	arcZ80Loaded(&board.cpu);
	board.bank &= 7, board.page &= 1, board.turned &= 1, board.late &= 1;
	board.square = board.square < -16 || board.square > 16 ? 0 : board.square;
	bankSet(), pageSet();
}

static void unload(void) {
	arcTilesFree(&hw.bodies), arcTilesFree(&hw.back), arcTilesFree(&hw.front), arcTilesFree(&hw.text);
	memset(&hw, 0, sizeof(hw));
}

static bool tilesLoad(void) {
	bool const one = hw.machine->kind == VALTRIC;  // one map only
	return jalTilesLoad(&hw.bodies, "gfx1", 16) && (one || jalTilesLoad(&hw.back, "gfx2", 16)) && jalTilesLoad(&hw.front, one ? "gfx2" : "gfx3", 16)
		&& jalTilesLoad(&hw.text, one ? "gfx3" : "gfx4", 8);
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "SYSTEM", "P1", "P2", "DSW1", "DSW2" };
	const struct ArcMemory *const program = arcMemory("maincpu"), *const map = arcMemory("vrom1"), *const patterns = arcMemory("vrom2");
	memset(&hw, 0, sizeof(hw));
	for (unsigned i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		hw.machine = strcmp(arcGame.set->machine, machines[i].name) ? hw.machine : &machines[i];
	}
	if (!hw.machine) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	if (!program || program->size < 0x10000 + BANK || (hw.machine->kind == ARGUS && (!map || map->size < 0x8000 || !patterns || patterns->size < 0x8000)) || !tilesLoad()
			|| !opnSoundLoad(&hw.machine->sound, arcMemory("audiocpu"), HERTZ)) {
		unload();
		snprintf(problem, size, "ROMs are missing");
		return false;
	}
	bool const butasan = hw.machine->kind == BUTASAN;
	hw.banks = program->data + 0x10000, hw.bankCount = (unsigned) (program->size - 0x10000) / BANK;
	hw.map = map ? map->data : NULL, hw.patterns = patterns ? patterns->data : NULL;
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.in = nothing, bus.out = nowhere, bus.acknowledge = taken;
	arcZ80Map(&bus, 0x0000, 0x7FFF, program->data, NULL);
	arcZ80Map(&bus, 0xC400, 0xCFFF, board.palette, board.palette);
	if (!butasan) {
		arcZ80Map(&bus, 0xD000, 0xD7FF, board.text, board.text);
		arcZ80Map(&bus, 0xD800, 0xDFFF, board.front, board.front);
	}
	arcZ80Map(&bus, 0xE000, 0xFFFF, board.work, board.work);
	bankSet(), pageSet();

	arcOutput.width = WIDTH, arcOutput.height = butasan ? 240 : HEIGHT;
	arcOutput.frameRate = (double) HERTZ / (arcMameLike ? TICKS_MAME : TICKS_FRAME), arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { board.work, sizeof(board.work), 0xE000 };
	arcWatched[1] = (struct ArcWork) { board.palette, PALETTE, 0xC400 };
	arcWatched[2] = (struct ArcWork) { butasan ? board.pages[1] : board.text, MAP, 0xD000 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clockSet();
	arcZ80Power(&board.cpu);
	board.cpu.event = INT64_MAX, board.cpu.vector = 0xFF;
	board.regs[STATUS] = 1, board.regs[SQUARES] = 0x0F, board.regs[BACK_STATUS] = 1;  // (as MAME has them before the program says anything)
	opnSoundPower();
	bankSet(), pageSet();
	board.late = arcMameLike;                      // (MAME's screens start at a blank that nobody is told of)
}

// From one blank's start to the next
static void frame(void) {
	uint32_t const whole = arcMameLike ? TICKS_MAME : TICKS_FRAME, second = arcMameLike ? hw.machine->secondMame : hw.machine->second;
	clockSet();
	if (!board.late) {
		board.cpu.irq = 1, board.cpu.vector = 0xD7;  // an RST 10
	}
	board.late = 0;
	arcZ80Run(&board.cpu, &bus, arcCycles(&board.clock, second));
	board.cpu.irq = 1, board.cpu.vector = 0xCF;      // an RST 8, as the picture begins
	arcZ80Run(&board.cpu, &bus, arcCycles(&board.clock, whole));
	draw();
	arcZ80Frame(&board.cpu, arcClockFrame(&board.clock, whole));
	opnSoundFrame(whole);
}

static void mode(void) {
}

const struct ArcBoard argusBoard = { "NMK's boards for Jaleco with two interrupts", load, unload, power, frame, mode };
