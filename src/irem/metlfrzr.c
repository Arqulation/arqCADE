/* Copyright (c) Angelo Salese
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's seibu/metlfrzr.cpp (BSD-3-Clause). */

// Seibu's board of metlfrzr (1989), a later one of darkmist's kind: an encrypted Z80, one map of 64 by 32 tiles of 8 dots, whose first eight rows can
// stand still, 128 sprites of 16 dots, 512 colors, and a T5182 with a YM2151.

#include "metlfrzr.h"
#include "../tiles.h"
#include "t5182.h"

#include <stdio.h>
#include <string.h>

enum {
	HERTZ = 6000000, SOUND_HERTZ = 14318181 / 4, LINES = 256, LINE = 1000, TICKS_FRAME = LINES * LINE, BASE_HERTZ = 60 * TICKS_FRAME,
	WIDTH = 256, HEIGHT = 224, TOP = 16, BLANK = 16,  // lines from the blank's start to line 0, where the Z80 is asked again
	ENCRYPTED = 0x8000, BANK = 0x4000, BANKS = 4, BANKED = 0x10000, COLORS = 512, COLORS_MAP = 256, CLEAR = 15, BODIES_AT = 0xE00, BODIES = 0x200, PANEL = 64,
	STILL = 0x02, TILES_BIT = 0x10, TURNED = 0x80,
	RST_08 = 0xCF, RST_10 = 0xD7,
};
enum Port { P1, P2, START, DSW1, DSW2, PORTS };

static struct {
	struct ArcZ80 cpu;
	struct ArcClock clock;
	uint8_t work[0x1000], more[0x1800];      // F000, where the sprites are too; and D800 to EFFF
	uint8_t video[0x1000];
	uint8_t colors[2][COLORS];
	uint8_t regs[0x20];
	uint8_t control, late, spare[6];
} board;
static struct {
	const uint32_t* port[PORTS];
	uint8_t* program;
	struct ArcTiles tiles[2], bodies[2];
	uint16_t pens[COLORS];
	uint8_t opcodes[ENCRYPTED];
} hw;
static struct ArcZ80Bus bus;

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arcZ80Now());
}

// --- The picture ---

static struct ArcCell cellOf(unsigned column, unsigned row) {
	const uint8_t* const c = &board.video[2 * (column * 32 + row)];
	return (struct ArcCell) { c[0] | (c[1] & 0xF0u) << 4, hw.pens + COLORS_MAP + (c[1] & 15) * 16, false, false };
}

static void draw(void) {
	if (arcPictureSkipped) {
		return;
	}
	static uint16_t dots[WIDTH * HEIGHT];
	uint32_t colors[COLORS + 1];
	struct ArcCanvas canvas = { .dots = dots, .width = WIDTH, .height = HEIGHT };
	const struct ArcTiles* const tiles = &hw.tiles[board.control & TILES_BIT ? 1 : 0];
	unsigned const scroll = board.regs[0x17] | (board.regs[0x06] & 1u) << 8;
	for (unsigned i = 0; i < COLORS; i++) {
		unsigned const low = board.colors[0][i], high = board.colors[1][i];
		colors[i] = (low & 15) * 0x11u << 16 | (low >> 4) * 0x11u << 8 | (high & 15) * 0x11u;
	}
	colors[COLORS] = 0;                          // (black, where nothing is)
	arcCanvasStart(&canvas, COLORS);
	canvas.bottom = PANEL - TOP;
	arcMap(&canvas, tiles, 64, 32, board.control & STILL ? 0 : scroll, TOP, false, false, cellOf);
	canvas.top = PANEL - TOP, canvas.bottom = HEIGHT;
	arcMap(&canvas, tiles, 64, 32, scroll, TOP, false, false, cellOf);
	canvas.top = 0;
	for (int i = BODIES - 4; i >= 0; i -= 4) {   // the first one lies on top
		const uint8_t* const s = &board.work[BODIES_AT + i];
		arcDraw(&canvas, &hw.bodies[s[1] >> 6 & 1], s[0] | (s[1] & 0x30u) << 4, hw.pens + (s[1] & 15) * 16, false, false, s[3] - (s[1] & 0x80 ? 256 : 0), s[2] - TOP);
	}
	for (unsigned i = 0; i < WIDTH * HEIGHT; i++) {
		// (where the program puts things while it turns the picture isn't known: here it is the same picture the other way round)
		arcPicture[i] = colors[dots[board.control & TURNED && !arcMameLike ? WIDTH * HEIGHT - 1 - i : i]];
	}
}

// --- The Z80's bus ---

static uint8_t readOther(uint16_t at) {
	if (at >= 0xD400 && at < 0xD480) {
		return t5182Read(nowTicks(), at & 0x7F);
	}
	switch (at) {
	case 0xD600: return (uint8_t) *hw.port[P1];
	case 0xD601: return (uint8_t) *hw.port[P2];
	case 0xD602: return (uint8_t) *hw.port[START];
	case 0xD603: return (uint8_t) *hw.port[DSW1];
	case 0xD604: return (uint8_t) *hw.port[DSW2];
	case 0xD711: return t5182Busy(nowTicks());
	default: return 0;
	}
}

static void bankSet(void) {
	arcZ80Map(&bus, 0x8000, 0xBFFF, hw.program + BANKED + (board.control >> 2 & (BANKS - 1)) * BANK, NULL);
}

static void writeOther(uint16_t at, uint8_t data) {
	if (at >= 0xD400 && at < 0xD480) {
		t5182Write(nowTicks(), at & 0x7F, data);
	} else if (at >= 0xD600 && at < 0xD620) {
		board.regs[at - 0xD600] = data;
	} else {
		switch (at) {
		case 0xD700:                             // (and the coins' locks)
			board.control = data;
			bankSet();
			break;
		case 0xD710: t5182Ask(nowTicks()); break;
		case 0xD712: case 0xD713: t5182Hold(nowTicks(), at == 0xD713); break;
		default: break;
		}
	}
}

static void taken(void) {
	board.cpu.irq = 0;
}

// --- The board's side ---

static void clockSet(void) {
	board.clock.hertz = (uint64_t) HERTZ * arcCpuPercent / 100, board.clock.base = BASE_HERTZ;
}

static void stateLoaded(void) {
	clockSet();
	board.clock.rest %= BASE_HERTZ;
	arcZ80Loaded(&board.cpu);
	board.late &= 1;
	bankSet();
}

static void unload(void) {
	for (unsigned i = 0; i < 2; i++) {
		arcTilesFree(&hw.tiles[i]), arcTilesFree(&hw.bodies[i]);
	}
	memset(&hw, 0, sizeof(hw));
}

static bool tilesLoad(struct ArcTiles* to, const char* tag, bool body) {
	const struct ArcMemory* const m = arcMemory(tag);
	unsigned const side = body ? 16 : 8;
	struct ArcLayout l = { .width = (uint8_t) side, .height = (uint8_t) side, .planes = 4, .step = side * side * 4, .plane = { 0, 4, 8, 12 } };
	for (unsigned i = 0; i < side; i++) {
		l.x[i] = body ? (i & 3) + (i & 4) * 4 + (i & 8) * 64 : 3 - (i & 3) + (i & 4 ? 0 : 16), l.y[i] = i * 32;
	}
	l.count = m ? m->size * 8 / l.step : 0;
	return l.count && arcTilesLoad(to, m, &l);
}

static uint8_t crossed(uint8_t data) {           // bits 5 and 1 change places
	return (uint8_t) ((data & 0xDD) | (data & 0x20) >> 4 | (data & 0x02) << 4);
}

// The program's first half is encrypted, opcodes and data each their own way
static void decrypt(void) {
	for (unsigned at = 0; at < ENCRYPTED; at++) {
		bool const a1 = at & 0x02, a3 = at & 0x08, a5 = at & 0x20, a9 = at & 0x200, a10 = at & 0x400;
		uint8_t code = hw.program[at], data = code;
		code ^= a5 && !a3 ? 0x40 : 0;
		code ^= a10 && !a9 && a3 ? 0x20 : 0;
		code ^= a10 != a9 && a1 ? 0x02 : 0;
		data ^= a5 ? 0x40 : 0;
		hw.opcodes[at] = a9 || !a5 || a3 ? crossed(code) : code;
		hw.program[at] = a9 || !a5 ? crossed(data) : data;
	}
}

static bool load(char* problem, size_t size) {
	static const char* const portNames[PORTS] = { "P1", "P2", "START", "DSW1", "DSW2" };
	memset(&hw, 0, sizeof(hw));
	struct ArcMemory* const program = (struct ArcMemory*) arcMemory("maincpu");
	if (!program || program->size < BANKED + BANKS * BANK || !tilesLoad(&hw.tiles[0], "tiles1", false) || !tilesLoad(&hw.tiles[1], "tiles2", false)
		|| !tilesLoad(&hw.bodies[0], "sprites1", true) || !tilesLoad(&hw.bodies[1], "sprites2", true) || !t5182Load(SOUND_HERTZ, BASE_HERTZ, 0.5)) {
		unload();
		snprintf(problem, size, "ROMs are missing, of the set or of its sound chip (t5182.zip, which belongs beside the game's zip)");
		return false;
	}
	hw.program = program->data;
	decrypt();
	for (unsigned i = 0; i < COLORS; i++) {
		hw.pens[i] = i % 16 == CLEAR ? ARC_CLEAR : (uint16_t) i;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(portNames[i]);
	}
	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.acknowledge = taken;
	arcZ80Map(&bus, 0x0000, ENCRYPTED - 1, hw.program, NULL);
	for (unsigned page = 0; page < ENCRYPTED >> 8; page++) {
		bus.fetch[page] = hw.opcodes + (page << 8);
	}
	arcZ80Map(&bus, 0xC000, 0xCFFF, board.video, board.video);
	arcZ80Map(&bus, 0xD000, 0xD1FF, board.colors[0], board.colors[0]);
	arcZ80Map(&bus, 0xD200, 0xD3FF, board.colors[1], board.colors[1]);
	arcZ80Map(&bus, 0xD800, 0xEFFF, board.more, board.more);
	arcZ80Map(&bus, 0xF000, 0xFFFF, board.work, board.work);
	bankSet();

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.aspect = 4.0 / 3.0, arcOutput.frameRate = (double) BASE_HERTZ / TICKS_FRAME;
	arcWork = (struct ArcWork) { board.work, sizeof(board.work), 0xF000 };
	arcWatched[0] = arcWork;
	arcWatched[1] = (struct ArcWork) { board.more, sizeof(board.more), 0xD800 };
	arcWatched[2] = (struct ArcWork) { board.video, sizeof(board.video), 0xC000 };
	arcWatched[3] = (struct ArcWork) { board.colors[0], sizeof(board.colors[0]), 0xD000 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	return true;
}

static void power(void) {
	memset(&board, 0, sizeof(board));
	board.late = arcMameLike;                    // (MAME's screens start at a blank that nobody is told of)
	clockSet();
	bankSet();
	t5182Power();
	arcZ80Power(&board.cpu);
}

static void ask(uint8_t restart) {
	board.cpu.irq = 1, board.cpu.vector = restart;
}

// From one blank's start to the next
static void frame(void) {
	clockSet();
	if (!board.late) {
		ask(RST_10);
	}
	board.late = 0;
	arcZ80Run(&board.cpu, &bus, arcCycles(&board.clock, BLANK * LINE));
	ask(RST_08);
	arcZ80Run(&board.cpu, &bus, arcCycles(&board.clock, TICKS_FRAME));
	draw();
	arcZ80Frame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
	t5182Frame(TICKS_FRAME);
}

static void mode(void) {
}

const struct ArcBoard metlfrzrBoard = { "Seibu's board of metlfrzr", load, unload, power, frame, mode };
