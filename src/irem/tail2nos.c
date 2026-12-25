/* Copyright (c) Nicola Salmoria
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's vsystem/tail2nos.cpp (BSD-3-Clause). */

// Video System's board of 1989 for a race: a 68000, a map whose tiles are in a RAM and which Konami's 051316 turns and zooms, 96 sprites of 16 by 32
// dots, and a front map of 64 by 32 tiles of 8 by 8. The sound's side, with a YM2608, is in vssound.c, and the line to a second cabinet, on which
// nothing hangs here, in vsserial.h.

#include "tail2nos.h"
#include "../konami/k051316.h"
#include "vsserial.h"
#include "vssound.h"

#include <stdio.h>
#include <string.h>

enum {
	WIDTH = 320, HEIGHT = 240, TOP = 8, LINES = 256, TICKS_LINE = 512, TICKS_FRAME = TICKS_LINE * LINES, HERTZ = 60 * TICKS_FRAME,
	MAIN_HERTZ = 10000000, WORK = 0x2000, PAGE = 0x800, TILES = 0x400, TILE_WORDS = 64, BODIES = 96, COLORS = 0x800, CLEAR = 15,
};
enum Port { IN0, IN1, SWITCHES, PEDAL0, PEDAL1, PORTS };
enum { PALETTE = 0x20, SHOWN = 0x10, TURNED = 0x80 };     // of the byte that says how the picture is made; bits 0 and 2 choose the front map's tiles

static struct {
	struct Arc68k cpu;
	struct ArcClock clock;
	struct VsSerial serial;
	struct K051316 turning;
	uint16_t tiles[TILES * TILE_WORDS];                  // of the 051316's map
	uint16_t work[WORK], bodies[PAGE], front[PAGE], palette[PAGE];
	uint8_t how, asks, late;
	uint8_t spare[5];
} board;
static struct {
	const uint32_t* port[PORTS];
	uint16_t *program, *more[2];
	struct ArcTiles letters, bodies;
} hw;
static uint8_t unpacked[TILES][256], isStale[TILES];     // a byte to a dot of those tiles, and which of them are to be made again
static struct Arc68kBus bus;
static uint16_t dots[LINES * WIDTH], pens[COLORS / 16][16];
static uint8_t marks[LINES * WIDTH];

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arc68kNow());
}

static inline void put(uint16_t* to, uint16_t data, uint16_t mask) {
	*to = (uint16_t) ((*to & ~mask) | (data & mask));
}

// --- The picture ---

static void turningCell(struct K051316Cell* c) {
	c->code |= (c->color & 3) << 8;
	c->color = 32 + (c->color >> 3 & 7);
}

static const struct K051316Wiring wiring = {
	.tiles = { .dots = unpacked[0], .count = TILES, .width = 16, .height = 16 }, .bits = 4, .right = 7, .down = -14, .cell = turningCell,
};

static void turningDraw(void) {
	struct KonamiPicture picture = { .left = 0, .top = 0, .width = WIDTH, .height = LINES, .from = TOP, .to = TOP + HEIGHT, .dots = dots, .marks = marks };
	for (unsigned t = 0; t < TILES; t++) {
		for (unsigned i = 0; i < 256 && isStale[t]; i++) {
			unpacked[t][i] = board.tiles[t * TILE_WORDS + i / 4] >> (12 - i % 4 * 4) & 15;
		}
		isStale[t] = 0;
	}
	k051316Draw(&board.turning, &wiring, &picture, K051316_ALL, 0);
}

static void bodiesDraw(struct ArcCanvas* c) {
	bool const t = board.how & TURNED;
	for (const uint16_t* s = board.bodies; s < board.bodies + BODIES * 4; s += 4) {
		int const x = (int16_t) s[1], y = (int16_t) -s[0];
		arcDraw(c, &hw.bodies, s[2] & 0x7FF, pens[40 + (s[2] >> 13)], !(s[2] & 0x1000) == t, !(s[2] & 0x0800) == t, (t ? 302 - x : x) + 3, (t ? 216 - y : y) + 1);
	}
}

static struct ArcCell letterCell(unsigned column, unsigned row) {
	unsigned const w = board.front[row * 64 + column], how = board.how;
	unsigned const bank = (how >> 1 & 2) | (how & 1);
	return (struct ArcCell) { (w & 0x1FFF) | bank << 13, pens[(w >> 13) + (how & PALETTE ? 7 : 3) * 16], false, false };
}

static void draw(void) {
	static uint32_t hues[COLORS];
	struct ArcCanvas c = { .dots = dots, .width = WIDTH, .height = LINES };
	bool const t = board.how & TURNED;
	for (unsigned i = 0; i < COLORS; i++) {
		unsigned const w = board.palette[i], red = w >> 10 & 31, green = w >> 5 & 31, blue = w & 31;
		hues[i] = (red << 3 | red >> 2) << 16 | (green << 3 | green >> 2) << 8 | (blue << 3 | blue >> 2);
	}
	arcCanvasStart(&c, 0);
	c.top = TOP, c.bottom = TOP + HEIGHT;
	if (board.how & SHOWN) {
		turningDraw();
		bodiesDraw(&c);
		// (512 dots go round, of which the last 192 are never seen: turned, MAME shows those)
		arcMap(&c, &hw.letters, 64, 32, t && arcMameLike ? 192 : 0, t ? 0xF8 : 0, t, t, letterCell);
	}
	arcCanvasShow(&c, 0, TOP, hues);
}

// --- The 68000's bus ---

static void pins(int64_t cycle) {
	arc68kIrq(&board.cpu, board.asks ? 6 : vsSerialAsks(&board.serial, cycle) ? 3 : 0);
}

static void taken(int level) {
	board.asks = level == 6 ? 0 : board.asks;             // (the 6850 asks until it is served)
	pins(arc68kNow());
}

// The two pedals of the original controls are three bits each of the ports; the others have buttons there
static uint16_t pedalRead(enum Port port) {
	uint16_t const bits = (uint16_t) *hw.port[port];
	return *hw.port[SWITCHES] & 0x4000 ? bits : (uint16_t) ((bits & ~0x70u) | (*hw.port[port == IN0 ? PEDAL0 : PEDAL1] >> 5 & 7) << 4);
}

static uint16_t readOther(uint32_t address, uint16_t mask) {
	(void) mask;
	if ((address & 0xFFF000) == 0x500000) {
		return address & 0x7FF & 1 ? 0 : board.turning.ram[address >> 1 & 0x7FF];
	}
	switch (address) {
	case 0xFFF000: return pedalRead(IN0);
	case 0xFFF002: return pedalRead(IN1);
	case 0xFFF004: return (uint16_t) *hw.port[SWITCHES];
	case 0xFFF008: return vsSoundWaits(nowTicks());
	case 0xFFF030: return vsSerialStatus(&board.serial, arc68kNow());
	default: return 0;
	}
}

static void writeOther(uint32_t address, uint16_t data, uint16_t mask) {
	if (address >= 0x400000 && address < 0x420000) {
		uint16_t* const to = &board.tiles[(address & 0x1FFFF) >> 1];
		put(to, data, mask);
		isStale[(address & 0x1FFFF) / (2 * TILE_WORDS)] = 1;
	} else if (!(mask & 0xFF)) {
		return;
	} else if ((address & 0xFFF000) == 0x500000) {
		board.turning.ram[address >> 1 & 0x7FF] = (uint8_t) data;
	} else if ((address & 0xFFFFE0) == 0x510000) {
		k051316Write(&board.turning, address >> 1 & 15, (uint8_t) data);
	} else if (address == 0xFFF000) {
		board.how = (uint8_t) data;
	} else if (address == 0xFFF008) {
		vsSoundSend(nowTicks(), (uint8_t) data);
	} else if (address == 0xFFF030) {
		vsSerialControl(&board.serial, (uint8_t) data, arc68kNow());
		pins(arc68kNow());
		arc68kStop();
	} else if (address == 0xFFF032) {
		vsSerialSend(&board.serial, arc68kNow());
		pins(arc68kNow());
		arc68kStop();
	}                                                     // (FFF020 and FFF022 are the picture's timing)
}

// --- Loading ---

static void clockSet(void) {
	board.clock.hertz = (uint64_t) MAIN_HERTZ * arcCpuPercent / 100, board.clock.base = HERTZ;
	board.clock.rest %= HERTZ;
}

static void stateLoaded(void) {
	clockSet();
	board.late &= 1, board.asks &= 1;
	arc68kLoaded(&board.cpu);
	vsSerialLoaded(&board.serial);
	memset(isStale, 1, sizeof(isStale));
}

static void unload(void) {
	arcTilesFree(&hw.letters), arcTilesFree(&hw.bodies);
	memset(&hw, 0, sizeof(hw));
}

static bool tilesLoad(void) {
	const struct ArcMemory *const letters = arcMemory("chars"), *const bodies = arcMemory("sprites");
	if (!letters || !letters->size || !bodies || bodies->size < 256) {
		return false;
	}
	struct ArcLayout l = { .width = 8, .height = 8, .planes = 4, .count = (uint32_t) letters->size / 32, .step = 256, .plane = { 0, 1, 2, 3 } };
	struct ArcLayout b = { .width = 16, .height = 32, .planes = 4, .count = (uint32_t) bodies->size / 256, .step = 1024, .plane = { 0, 1, 2, 3 } };
	uint32_t const half = (uint32_t) bodies->size * 4;    // in bits: two dots in turn come out of each ROM
	for (unsigned i = 0; i < 8; i++) {
		l.x[i] = (i ^ 1) * 4, l.y[i] = i * 32;
	}
	for (unsigned i = 0; i < 16; i++) {
		b.x[i] = ((i & 3) ^ 1) * 4 + (i >> 3) * 16 + (i & 4 ? half : 0);
	}
	for (unsigned i = 0; i < 32; i++) {
		b.y[i] = i * 32;
	}
	return arcTilesLoad(&hw.letters, letters, &l) && arcTilesLoad(&hw.bodies, bodies, &b);
}

static void busSet(void) {
	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.acknowledge = taken;
	arc68kMap(&bus, 0x000000, 0x03FFFF, hw.program, NULL);
	arc68kMap(&bus, 0x200000, 0x27FFFF, hw.more[0], NULL);
	arc68kMap(&bus, 0x2C0000, 0x2DFFFF, hw.more[1], NULL);
	arc68kMap(&bus, 0x400000, 0x41FFFF, board.tiles, NULL);
	arc68kMap(&bus, 0xFF8000, 0xFFBFFF, board.work, board.work);
	arc68kMap(&bus, 0xFFC000, 0xFFCFFF, board.bodies, board.bodies);
	arc68kMap(&bus, 0xFFD000, 0xFFDFFF, board.front, board.front);
	arc68kMap(&bus, 0xFFE000, 0xFFEFFF, board.palette, board.palette);
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "IN0", "IN1", "DSW", "AN0", "AN1" };
	static const struct VsSoundWires sound = {
		.chip = 0x08, .latch = 0x07, .heard = 0x07, .banks = 2, .older = true, .hertz = 5000000, .chipHertz = 8000000, .fm = 1.0, .psg = 0.75,
	};
	struct ArcMemory *const program = (struct ArcMemory*) arcMemory("maincpu"), *const one = (struct ArcMemory*) arcMemory("user1");
	struct ArcMemory* const two = (struct ArcMemory*) arcMemory("user2");
	const struct ArcMemory* const talker = arcMemory("audiocpu");
	memset(&hw, 0, sizeof(hw));
	if (!program || program->size < 0x40000 || !one || one->size < 0x80000 || !two || two->size < 0x20000 || !talker || talker->size < 0x20000 || !tilesLoad()) {
		unload();
		snprintf(problem, size, "ROMs are missing");
		return false;
	}
	arcWordsToHost(program->data, program->size), arcWordsToHost(one->data, one->size), arcWordsToHost(two->data, two->size);
	hw.program = (uint16_t*) (void*) program->data, hw.more[0] = (uint16_t*) (void*) one->data, hw.more[1] = (uint16_t*) (void*) two->data;
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	for (unsigned i = 0; i < COLORS; i++) {
		pens[i >> 4][i & 15] = (uint16_t) ((i & 15) == CLEAR ? ARC_CLEAR : i);
	}
	busSet();
	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.aspect = 4.0 / 3.0, arcOutput.frameRate = 60;
	arcWork = arcWatched[0] = (struct ArcWork) { (uint8_t*) board.work, sizeof(board.work), 0xFF8000 };
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.bodies, 0x1000, 0xFFC000 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) board.front, 0x1000, 0xFFD000 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) board.palette, 0x1000, 0xFFE000 };
	arcWatched[4] = (struct ArcWork) { (uint8_t*) board.tiles, 0x8000, 0x400000 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	vsSoundLoad(&sound, talker->data, talker->data + 0x10000, HERTZ);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	board.late = arcMameLike;                            // (MAME's screens start at a blank that nobody is told of)
	board.turning.endless = 1;
	clockSet();
	vsSerialPower(&board.serial);
	memset(isStale, 1, sizeof(isStale));
	arc68kPower(&board.cpu, &bus);
	vsSoundPower();
}

// From one blank's start to the next
static void frame(void) {
	clockSet();
	board.asks |= !board.late;
	board.late = 0;
	int64_t const until = arcCycles(&board.clock, TICKS_FRAME);
	do {                                                 // (up to where the 6850 can ask)
		int64_t const empty = board.serial.emptyAt;
		pins(board.cpu.clock);
		arc68kRun(&board.cpu, &bus, empty > board.cpu.clock && empty < until ? empty : until);
	} while (board.cpu.clock < until);
	draw();
	int64_t const passed = arcClockFrame(&board.clock, TICKS_FRAME);
	arc68kFrame(&board.cpu, passed);
	vsSerialFrame(&board.serial, passed);
	vsSoundFrame(TICKS_FRAME);
}

static void mode(void) {
}

const struct ArcBoard tail2nosBoard = { "Video System's board of tail2nos", load, unload, power, frame, mode };
