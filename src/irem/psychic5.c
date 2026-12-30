/* Copyright (c) Jarek Parchanski
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's jaleco/psychic5.cpp (BSD-3-Clause). */

// NMK's boards for Jaleco of 1987 and 1988, psychic5's and bombsa's: a Z80, a second one with two YM2203s, one map of 16x16 tiles, letters, and 96 sprites of 16 or
// 32 dots a side. Two pages lie at the same place of the Z80's memory: one is the map, the other has the switches, the colors, the scroll and the letters.
// psychic5 can mix its sprites with the map, and has something that wipes the map away on its title, which nobody has looked at: it's guessed from two sprites.

#include "psychic5.h"
#include "jalblend.h"
#include "opnsound.h"

#include <stdio.h>
#include <string.h>

enum {
	HERTZ = 6000000, TICKS_LINE = 394, LINES = 282, TICKS_FRAME = TICKS_LINE * LINES,  // a dot each
	WIDTH = 256, HEIGHT = 224, TOP = 16, SECOND = (LINES - 240) * TICKS_LINE,          // (the second interrupt: at the first line, of which 16 aren't seen)
	PAGE = 0x2000, BANK = 0x4000, SPRITES = 0x600, CLEAR = 15, COLORS = 0x300,
};
enum Port { SYSTEM, P1, P2, DSW1, DSW2, PORTS };

static const struct Machine {
	char name[9];
	bool mixes;                              // psychic5
	uint16_t pages, ram, list, parts;        // where the two pages are, the RAM, the sprites in it, and the latch and what follows it
	uint16_t bodyColors, backColors, textColors, scroll, text;  // in the second page
	uint16_t bodyBase, backBase, textBase;   // whose first color is which
	uint8_t columns;                         // of the map
	struct OpnSoundWires sound;
} machines[] = {
	{ "psychic5", true, 0xC000, 0xE000, 0x1200, 0xF000, 0x400, 0x800, 0xA00, 0x308, 0x1000, 0x000, 0x100, 0x200, 64,
		{ .chip = { 0x00, 0x80 }, .latch = 0xE000, .ram = 0xC000, .rom = 0x8000, .asks = true, .hertz = 5000000, .chipHertz = 1500000, .fm = 0.50, .psg = 0.15 } },
	{ "bombsa", false, 0xE000, 0xC000, 0x1200, 0xD000, 0x1400, 0x1000, 0x1200, 0x308, 0x800, 0x200, 0x000, 0x100, 128,
		{ .chip = { 0x00, 0x80 }, .latch = 0xE000, .ram = 0xC000, .rom = 0xC000, .asks = true, .hertz = 5000000, .chipHertz = 1500000, .fm = 1.00, .psg = 0.30 } },
};

static struct {
	struct ArcZ80 cpu;
	struct ArcClock clock;
	uint8_t bank, page, turned, title, late;
	uint8_t wipe, edges[3];                  // how far the title is: of its 17 steps, and where the sprites were
	uint8_t spare[7];
	uint8_t pages[2][PAGE];
	uint8_t ram[0x2000];
} board;
static struct {
	const struct Machine* machine;
	const uint32_t* port[PORTS];
	const uint8_t* banks;
	unsigned bankMost;
	struct ArcTiles bodies, back, text;
} hw;
static struct ArcZ80Bus bus;
static uint32_t dots[JAL_SIDE * JAL_SIDE], colors[COLORS];

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arcZ80Now());
}

// --- The picture ---

static void colorsPaired(unsigned to, unsigned from) {
	for (unsigned i = 0; i < 256; i++) {
		uint8_t const low = board.pages[1][from + 2 * i], high = board.pages[1][from + 2 * i + 1];
		colors[to + i] = jalColor(low, hw.machine->mixes ? high : high & 0xF0);  // (its lower half is how a color mixes with what is behind it)
	}
}

static struct JalCell cellOf(const uint8_t* two, unsigned base) {
	return (struct JalCell) { two[0] | (two[1] & 0xC0u) << 2, colors + base + (two[1] & 15) * 16, two[1] & 0x10, two[1] & 0x20 };
}

static struct JalCell backCell(unsigned column, unsigned row) {
	return cellOf(board.pages[0] + (column * 32 + row) * 2, hw.machine->backBase);
}

static struct JalCell textCell(unsigned column, unsigned row) {
	return cellOf(board.pages[1] + hw.machine->text + (column * 32 + row) * 2, hw.machine->textBase);
}

static void bodiesDraw(void) {
	for (unsigned at = 0; at < SPRITES; at += 16) {
		const uint8_t* const o = board.ram + hw.machine->list + at;
		int const x = o[12] - (o[13] & 1 ? 256 : 0), y = o[11] - (o[13] & 4 ? 256 : 0), side = o[13] & 8 ? 2 : 1;
		struct JalCell c = { 0, colors + hw.machine->bodyBase + (o[15] & 15) * 16, o[13] & 0x10, o[13] & 0x20 };
		for (int i = 0; i < side * side && !(o[13] & 2); i++) {      // (down first)
			int const right = i >> 1, down = i & 1;
			c.tile = (o[14] | (o[13] & 0xC0u) << 2) + (uint32_t) (side == 2 ? (c.flipX ? 1 - right : right) * 2 + (c.flipY ? 1 - down : down) : 0);
			jalBody(dots, &hw.bodies, &c, CLEAR, x + right * 16, y + down * 16);
		}
	}
}

// What of the map the title shows: the step goes on when a sprite moves, or has come to line or column 240
static void wipeStep(int* left, int* top, int* right, int* bottom) {
	uint8_t const before[3] = { board.edges[0], board.edges[1], board.edges[2] };
	const uint8_t* const o = board.ram + hw.machine->list;
	if (!(board.title & 1)) {
		board.wipe = 0, board.edges[0] = board.edges[1] = board.edges[2] = 0;
		return;
	}
	board.edges[0] = o[11], board.edges[1] = o[12], board.edges[2] = o[128 + 11];
	uint8_t const y = board.edges[0], x = board.edges[1], other = board.edges[2];
	bool on = false;
	switch (board.wipe) {
	case 0: case 4: on = before[0] != y; break;
	case 2: case 6: on = before[2] != other; break;
	case 8: case 10: case 12: case 14: on = before[1] != x; break;
	case 1: case 5: on = y == 0xF0; break;
	case 3: case 7: on = other == 0xF0; break;
	case 9: case 11: on = x == 0xF0; break;
	default: on = board.wipe < 16 && before[1] == 0xF0; break;
	}
	bool const last = board.wipe == 13 || board.wipe >= 15;
	board.wipe = (uint8_t) (board.wipe + on);
	board.wipe = last && y ? 0 : board.wipe;
	switch (board.wipe) {
	case 1: *top = y; break;
	case 3: *bottom = other; break;
	case 5: *bottom = y; break;
	case 7: *top = other; break;
	case 9: case 15: *left = x; break;
	case 11: case 13: *right = x; break;
	case 0: case 4: case 8: case 12: case 16: *left = *right = *top = *bottom = 0; break;
	default: break;
	}
}

static void backDraw(void) {
	const uint8_t* const o = board.pages[1] + hw.machine->scroll;
	int left = 0, top = 0, right = JAL_SIDE - 1, bottom = JAL_SIDE - 1;
	if (hw.machine->mixes) {
		wipeStep(&left, &top, &right, &bottom);
	}
	jalMap(dots, &hw.back, hw.machine->columns, 32, o[0] | (unsigned) o[1] << 8, o[2] | (unsigned) o[3] << 8, JAL_NONE, backCell);
	if (!left && !top && right == JAL_SIDE - 1 && bottom == JAL_SIDE - 1) {
		return;
	}
	for (int y = 0; y < JAL_SIDE; y++) {
		for (int x = 0; x < JAL_SIDE; x++) {
			dots[y * JAL_SIDE + x] = x >= left && x <= right && y >= top && y <= bottom ? dots[y * JAL_SIDE + x] : 0;
		}
	}
}

static void draw(void) {
	const struct Machine* const m = hw.machine;
	uint8_t const status = board.pages[1][m->scroll + 4];
	colorsPaired(m->bodyBase, m->bodyColors), colorsPaired(m->backBase, m->backColors), colorsPaired(m->textBase, m->textColors);
	bool const tint = m->mixes && (status & 2 || !(board.title & 1));  // (on the title the colors are right without)
	for (unsigned i = 0; i < 256 && tint; i++) {
		uint32_t const with = jalColor(board.pages[1][m->bodyColors + 0x1FE], board.pages[1][m->bodyColors + 0x1FF]);
		colors[m->backBase + i] = jalTint(colors[m->backBase + i], with, status & 2);
	}
	for (unsigned i = 0; i < JAL_SIDE * JAL_SIDE; i++) {
		dots[i] = m->mixes ? 0 : colors[0xFF];
	}
	if (status & 1) {
		backDraw();
	}
	if (!m->mixes || !(board.title & 1)) {
		bodiesDraw();
	}
	jalMap(dots, &hw.text, 32, 32, 0, 0, CLEAR, textCell);
	jalShow(dots, TOP, board.turned);
}

// --- The Z80's bus ---

static void bankSet(void) {
	arcZ80Map(&bus, 0x8000, 0xBFFF, hw.banks + (board.bank & hw.bankMost) * BANK, NULL);
}

static void pageSet(void) {
	uint16_t const at = hw.machine->pages;
	arcZ80Map(&bus, at, (uint16_t) (at + PAGE - 1), board.pages[board.page], board.pages[board.page]);
	if (board.page) {
		arcZ80Map(&bus, at, (uint16_t) (at + 0xFF), NULL, NULL);    // the switches
	}
	arcZ80Map(&bus, hw.machine->parts, (uint16_t) (hw.machine->parts + 0xFF), NULL, NULL);
}

static uint8_t readOther(uint16_t at) {
	if (at >= hw.machine->pages && at < hw.machine->pages + PORTS) {
		return (uint8_t) *hw.port[at - hw.machine->pages];
	}
	switch (at - hw.machine->parts) {
	case 2: return board.bank;
	case 3: return board.page;
	default: return !hw.machine->mixes && at >= 0xD000 && at < 0xD100 ? board.ram[at & 0x1FFF] : 0;
	}
}

static void writeOther(uint16_t at, uint8_t data) {
	if (!hw.machine->mixes && at >= 0xD000 && at < 0xD100) {
		board.ram[at & 0x1FFF] = data;                   // (there is RAM below them)
	}
	switch (at - hw.machine->parts) {
	case 0: opnSoundSend(nowTicks(), data); break;
	case 1: board.turned ^= data >> 7; break;            // (the bit turns the picture the other way round)
	case 2: board.bank = data, bankSet(); break;
	case 3: board.page = data & 1, pageSet(); break;
	case 5: board.title = hw.machine->mixes ? data : 0; break;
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
	board.clock.hertz = (uint64_t) HERTZ * arcCpuPercent / 100, board.clock.base = HERTZ;
	board.clock.rest %= HERTZ;
}

static void stateLoaded(void) {
	clockSet();
	arcZ80Loaded(&board.cpu);
	board.page &= 1, board.turned &= 1, board.late &= 1;
	board.wipe = board.wipe > 16 ? 0 : board.wipe;
	bankSet(), pageSet();
}

static void unload(void) {
	arcTilesFree(&hw.bodies), arcTilesFree(&hw.back), arcTilesFree(&hw.text);
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "SYSTEM", "P1", "P2", "DSW1", "DSW2" };
	const struct ArcMemory *const program = arcMemory("maincpu"), *const banks = arcMemory("bankrom");
	memset(&hw, 0, sizeof(hw));
	for (unsigned i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		hw.machine = strcmp(arcGame.set->machine, machines[i].name) ? hw.machine : &machines[i];
	}
	if (!hw.machine) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	if (!program || program->size < 0x8000 || !banks || banks->size < BANK || !jalTilesLoad(&hw.bodies, "gfx1", 16) || !jalTilesLoad(&hw.back, "gfx2", 16)
			|| !jalTilesLoad(&hw.text, "gfx3", 8) || !opnSoundLoad(&hw.machine->sound, arcMemory("audiocpu"), HERTZ)) {
		unload();
		snprintf(problem, size, "ROMs are missing");
		return false;
	}
	hw.banks = banks->data, hw.bankMost = (unsigned) banks->size / BANK - 1;
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.in = nothing, bus.out = nowhere, bus.acknowledge = taken;
	arcZ80Map(&bus, 0x0000, 0x7FFF, program->data, NULL);
	arcZ80Map(&bus, hw.machine->ram, (uint16_t) (hw.machine->ram + 0x1FFF), board.ram, board.ram);
	bankSet(), pageSet();

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) HERTZ / TICKS_FRAME, arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { board.ram, sizeof(board.ram), hw.machine->ram };
	arcWatched[1] = (struct ArcWork) { board.pages[0], PAGE / 2, hw.machine->pages };
	arcStatePart(&board, sizeof(board), stateLoaded);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clockSet();
	arcZ80Power(&board.cpu);
	board.cpu.event = INT64_MAX, board.cpu.vector = 0xFF;
	board.bank = 0xFF;
	opnSoundPower();
	bankSet(), pageSet();
	board.late = arcMameLike;                            // (MAME's screens start at a blank that nobody is told of)
}

// From one blank's start to the next
static void frame(void) {
	clockSet();
	if (!board.late) {
		board.cpu.irq = 1, board.cpu.vector = 0xD7;      // an RST 10
	}
	board.late = 0;
	arcZ80Run(&board.cpu, &bus, arcCycles(&board.clock, SECOND));
	board.cpu.irq = 1, board.cpu.vector = 0xCF;          // an RST 8
	arcZ80Run(&board.cpu, &bus, arcCycles(&board.clock, TICKS_FRAME));
	draw();
	arcZ80Frame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
	opnSoundFrame(TICKS_FRAME);
}

static void mode(void) {
}

const struct ArcBoard psychic5Board = { "NMK's boards for Jaleco with two pages", load, unload, power, frame, mode };
