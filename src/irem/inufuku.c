/* Copyright (c) Takahiro Nogi
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's vsystem/inufuku.cpp (BSD-3-Clause). */

// Video System's board of 1996: a 68000 at 16 MHz, two maps of 512 by 512 dots with 255 colors to a tile, the rear one with a place for each line if the
// program wants that, the VS9108 for sprites (vsspr.h), whose list the chip takes over at the blank, and a 93C46. The sound's side is in vssound.c.

#include "inufuku.h"
#include "vssound.h"
#include "vsspr.h"
#include "../eeprom.h"

#include <stdio.h>
#include <string.h>

enum {
	HERTZ = 48000000, TICKS_FRAME = HERTZ / 60, MAIN_HERTZ = 16000000,  // (60 frames a second is MAME's guess)
	WIDTH = 320, HEIGHT = 224,
	MAP = 0x1000, BODIES = 0x1000, LOOKS = 0x10000, WORK = 0x8000, COLORS = 0x1000, MIRROR = 0x6000, CLEAR = 255, PACKED = 128,  // words, and a tile's bytes
};
enum Port { P1, P2, SYSTEM, P4, EXTRA, P3, PORTS };

static struct {
	struct Arc68k cpu;
	struct ArcClock clock;
	struct Eeprom eeprom;
	uint16_t work[WORK], maps[2][MAP], mirror[MIRROR], palette[COLORS], places[0x100], bodies[BODIES], looks[LOOKS];
	uint16_t laterBodies[BODIES];                    // as they were at the last blank
	uint16_t scroll[4];                              // the rear map's to the right and down, then the front one's
	uint8_t colors[2];                               // the bank of each map's
	uint8_t lines, late;
	uint8_t spare[4];
} board;
static struct {
	const uint32_t* port[PORTS];
	uint16_t* program;
	const struct ArcMemory *maps[2], *bodies;
	bool lowFirst;                                   // which half of a byte of the sprites is the left dot
} hw;
static struct Arc68kBus bus;
static uint16_t dots[HEIGHT * WIDTH], numbers[COLORS];
static uint8_t there[HEIGHT * WIDTH];
static struct ArcCanvas canvas = { dots, WIDTH, HEIGHT, 0, 0, WIDTH, HEIGHT };

static inline void put(uint16_t* to, uint16_t data, uint16_t mask) {
	*to = (uint16_t) ((*to & ~mask) | (data & mask));
}

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arc68kNow());
}

static int32_t microseconds(void) {
	return (int32_t) (nowTicks() / (HERTZ / 1000000));
}

// --- The picture ---

static void mapLine(unsigned l, unsigned line) {
	unsigned const row = (line + board.scroll[2 * l + 1] + l) & 511;
	unsigned const x = board.scroll[2 * l] + (l ? -3u : 1u + (board.lines ? board.places[line] : 0u));
	const struct ArcMemory* const rom = hw.maps[l];
	uint16_t* const to = dots + line * WIDTH;
	for (unsigned i = 0; i < WIDTH; i++) {
		unsigned const at = (i + x) & 511;
		size_t const from = (size_t) board.maps[l][(row >> 3) * 64 + (at >> 3)] * 64 + (row & 7) * 8 + (at & 7);
		uint8_t const dot = from < rom->size ? rom->data[from] : CLEAR;
		if (dot != CLEAR) {
			to[i] = (uint16_t) (board.colors[l] * 256 + dot);
			there[line * WIDTH + i] = l ? VS_FRONT : 0;
		}
	}
}

static uint32_t looked(uint32_t number) {
	const uint16_t* const two = board.looks + (number * 2 & (LOOKS - 1));
	return (two[0] & 7u) << 16 | two[1];
}

static void unpack(uint32_t tile, uint8_t to[256]) {
	const uint8_t* const from = hw.bodies->data + (size_t) (tile % (hw.bodies->size / PACKED)) * PACKED;
	for (unsigned i = 0; i < 256; i++) {
		to[i] = ((i & 1) ^ hw.lowFirst ? from[i >> 1] : from[i >> 1] >> 4) & 15;
	}
}

static void draw(void) {
	if (arcPictureSkipped) {
		return;
	}
	static uint32_t hues[COLORS];
	for (unsigned i = 0; i < COLORS; i++) {
		unsigned const c = board.palette[i], green = c >> 10 & 31, blue = c >> 5 & 31, red = c & 31;
		hues[i] = (red << 3 | red >> 2) << 16 | (green << 3 | green >> 2) << 8 | (blue << 3 | blue >> 2);
	}
	arcCanvasStart(&canvas, ARC_CLEAR);
	memset(there, 0, sizeof(there));
	for (unsigned line = 0; line < HEIGHT; line++) {
		mapLine(0, line), mapLine(1, line);
	}
	struct VsSprites2 const all = { .words = board.laterBodies, .count = BODIES / 8, .pens = numbers, .colors = 63, .tile = looked, .x = 0, .y = 1,
		.frontMask = 0x30, .frontBits = 0, .unpack = unpack };
	vsSprites2Draw(&canvas, there, &all);
	for (unsigned i = 0; i < HEIGHT * WIDTH; i++) {
		arcPicture[i] = dots[i] == ARC_CLEAR ? 0 : hues[dots[i] & (COLORS - 1)];
	}
}

// --- The bus ---

static void taken(int level) {
	(void) level;
	arc68kIrq(&board.cpu, 0);
}

static uint16_t readOther(uint32_t address, uint16_t mask) {
	(void) mask;
	switch (address) {
	case 0x180000: return (uint16_t) *hw.port[P1];
	case 0x180002: return (uint16_t) *hw.port[P2];
	case 0x180004: return (uint16_t) *hw.port[SYSTEM];
	case 0x180006: return (uint16_t) *hw.port[P4];
	case 0x180008:
		return (uint16_t) ((*hw.port[EXTRA] & 0xFF3F) | (eepromOut(&board.eeprom, microseconds()) ? 0x40 : 0) | (vsSoundWaits(nowTicks()) ? 0 : 0x80));
	case 0x18000A: return (uint16_t) *hw.port[P3];
	default: return 0;
	}
}

static void writeOther(uint32_t address, uint16_t data, uint16_t mask) {
	if (address >= 0x380000 && address < 0x380200) {
		put(&board.places[(address & 0x1FF) >> 1], data, mask);
		return;
	}
	switch (address) {
	case 0x200000: eepromSet(&board.eeprom, data & 0x2000, data & 0x1000, data & 0x0800, microseconds()); break;
	case 0x280000:
		if (mask & 0x00FF) {
			vsSoundSend(nowTicks(), (uint8_t) data);
		}
		break;
	case 0x780004: case 0x780006: board.colors[address >> 1 & 1] = (uint8_t) (data >> 12); break;
	case 0x7A0000: case 0x7A0002: case 0x7A0004: case 0x7A0006: board.scroll[address >> 1 & 3] = data; break;
	case 0x7A0008: board.lines = !(data & 0x0200); break;
	default: break;
	}
}

// --- Loading ---

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) MAIN_HERTZ * arcCpuPercent / 100, board.clock.base = HERTZ;
	board.clock.rest %= HERTZ;
}

static void stateLoaded(void) {
	clocksSet();
	board.late &= 1, board.lines &= 1, board.colors[0] &= 15, board.colors[1] &= 15;
	arc68kLoaded(&board.cpu);
	eepromLoaded(&board.eeprom);
}

static void unload(void) {
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	static const char* const portNames[PORTS] = { "P1", "P2", "SYSTEM", "P4", "EXTRA", "P3" };
	static const struct VsSoundWires sound = {
		.chip = 0x08, .bank = 0x00, .latch = 0x04, .heard = 0x04, .banks = 4, .one = true, .hertz = 8000000, .chipHertz = 8000000, .fm = 0.25, .psg = 0.50,
	};
	memset(&hw, 0, sizeof(hw));
	struct ArcMemory* const program = (struct ArcMemory*) arcMemory("maincpu");
	const struct ArcMemory* const talker = arcMemory("audiocpu");
	hw.maps[0] = arcMemory("bgtile"), hw.maps[1] = arcMemory("txtile"), hw.bodies = arcMemory("sprtile");
	if (!program || program->size < 0x500000 || !talker || talker->size < 0x20000 || !hw.maps[0] || !hw.maps[1] || !hw.bodies || hw.bodies->size < PACKED) {
		unload();
		snprintf(problem, size, "ROMs are missing");
		return false;
	}
	hw.lowFirst = !strcmp(arcGame.set->machine, "_3on3dunk");
	hw.program = (uint16_t*) (void*) program->data;
	arcWordsToHost(program->data, program->size);
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(portNames[i]);
	}
	for (unsigned i = 0; i < COLORS; i++) {
		numbers[i] = (uint16_t) i;
	}
	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.acknowledge = taken;
	arc68kMap(&bus, 0x000000, 0x0FFFFF, hw.program, NULL);
	arc68kMap(&bus, 0x300000, 0x301FFF, board.palette, board.palette);
	arc68kMap(&bus, 0x400000, 0x401FFF, board.maps[0], board.maps[0]);
	arc68kMap(&bus, 0x402000, 0x403FFF, board.maps[1], board.maps[1]);
	arc68kMap(&bus, 0x404000, 0x40FFFF, board.mirror, board.mirror);
	arc68kMap(&bus, 0x580000, 0x581FFF, board.bodies, board.bodies);
	arc68kMap(&bus, 0x600000, 0x61FFFF, board.looks, board.looks);
	arc68kMap(&bus, 0x800000, 0xBFFFFF, hw.program + 0x80000, NULL);
	arc68kMap(&bus, 0xFD0000, 0xFDFFFF, board.work, board.work);
	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.aspect = 4.0 / 3.0, arcOutput.frameRate = (double) HERTZ / TICKS_FRAME;
	arcWork = (struct ArcWork) { ARC_BIG(board.work), sizeof(board.work), 0xFD0000 };
	arcWatched[0] = arcWork;
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.maps, sizeof(board.maps), 0x400000 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) board.bodies, sizeof(board.bodies), 0x580000 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) board.looks, sizeof(board.looks), 0x600000 };
	arcWatched[4] = (struct ArcWork) { (uint8_t*) board.palette, sizeof(board.palette), 0x300000 };
	memset(board.eeprom.data, 0xFF, sizeof(board.eeprom.data));
	arcKept = (struct ArcKept) { board.eeprom.data, sizeof(board.eeprom.data) };
	arcStatePart(&board, sizeof(board), stateLoaded);
	vsSoundLoad(&sound, talker->data, talker->data, HERTZ);
	return true;
}

static void power(void) {
	uint8_t kept[sizeof(board.eeprom.data)];
	memcpy(kept, board.eeprom.data, sizeof(kept));
	memset(&board, 0, sizeof(board));
	memcpy(board.eeprom.data, kept, sizeof(kept));
	eepromPower(&board.eeprom, true);
	board.late = arcMameLike;                        // (MAME's screens start at a blank that nobody is told of)
	clocksSet();
	vsSoundPower();
	arc68kPower(&board.cpu, &bus);
}

// From one blank's start to the next
static void frame(void) {
	clocksSet();
	if (!board.late) {
		memcpy(board.laterBodies, board.bodies, sizeof(board.bodies));
		arc68kIrq(&board.cpu, 1);                    // (until it is taken)
	}
	board.late = 0;
	arc68kRun(&board.cpu, &bus, arcCycles(&board.clock, TICKS_FRAME));
	draw();
	arc68kFrame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
	eepromFrame(&board.eeprom, 1000000 / 60);
	vsSoundFrame(TICKS_FRAME);
}

static void mode(void) {
}

const struct ArcBoard inufukuBoard = { "Video System's board of 1996", load, unload, power, frame, mode };
