/* Copyright (c) Phil Stroffolino, Paul Leaman, Dirk Best, Bryan McPhail, David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's capcom/tigeroad.cpp, tigeroad_v.cpp, tigeroad_m.cpp, tigeroad_spr.cpp, bionicc.cpp and supduck.cpp (BSD-3-Clause). */

// Capcom's first boards with a 68000, of 1987 and 1988, and another maker's copies of them of 1990 to 1992: characters, one or two scrolled maps,
// 160 objects in between, and a Z80 for the sound. Some have an 8751 that stops the 68000 while it works in its memory, or a 68705. The last one has
// more objects, before both maps, and recorded sounds alone.

#include "tigeroad.h"
#include "capsound.h"
#include "capvoice.h"
#include "../cpu6805.h"
#include "../cpu8051.h"
#include "../tiles.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
	BASE_HERTZ = 24000000, LINE = 4 * 384,
	WIDTH = 256, TOP = 16, HEIGHT = 224, END = TOP + HEIGHT,  // the blank starts with line END, and so does a frame
	HALFWAY = 128,
	SOUND_HERTZ = 3579545, GUARD_HERTZ = 6000000, SMALL_HERTZ = 4000000,
	RAM = 0x2000, OBJECTS = 0x1000, LIST = 0x400, SHOWN = 0x280, TEXT = 0x800, MAP = 0x2000, COLORS = 0x400,  // in words
	MASK = 0xFFFFF,                                          // it has 20 address lines
	VOICES = 0x20000,                                        // a bank of the recorded sounds, in bytes
};
enum Guard { NO_GUARD, GUARD_8751, GUARD_68705 };
enum Layer { FRONT, NEAR, FAR, OBJECT, LAYERS };             // characters, the first map, the one behind it, the objects
struct Machine {
	const char* name;
	uint32_t hertz;
	enum Guard guard;
	bool two;                                                // it has two maps in RAM; the others one in a ROM
	bool speaks, copied, last;                               // a voice with a Z80 of its own; another maker's; its last one
	uint16_t lines;
};
static const struct Machine machines[] = {
	{ "tigeroad", 10000000, NO_GUARD, false, false, false, false, 260 }, { "toramich", 10000000, NO_GUARD, false, true, false, false, 260 },
	{ "f1dream", 10000000, GUARD_8751, false, false, false, false, 260 }, { "pushman", 8000000, GUARD_68705, false, false, true, false, 260 },
	{ "bballs", 8000000, GUARD_68705, false, false, true, false, 260 }, { "bionicc", 12000000, GUARD_8751, true, false, false, false, 260 },
	{ "supduck", 8000000, NO_GUARD, false, false, true, true, 262 },
};

static struct {
	struct Arc68k cpu;
	struct ArcClock clock, guardClock;
	struct CapSound sound;
	struct CapVoice voice;
	struct Arc8051 guard;
	struct Arc6805 small;
	uint16_t ram[RAM], objects[OBJECTS], text[TEXT], map[2][MAP], colors[COLORS];
	uint16_t shown[OBJECTS];                                 // the list as last copied
	uint16_t scroll[4];                                      // across and down: of the first map, and of the one behind it (the last board's first)
	uint16_t toSmall, fromSmall, given;                      // the 68000's word for the 68705, its answer, and what it has on its ports A and B
	uint8_t pins[3], strobes;                                // what the 68705 finds on its ports A, B and D; and its port C
	uint8_t asked, answered;                                 // the 68705 has yet to take the word, the 68000 the answer
	uint8_t asks, halted;                                    // the interrupts that wait, a bit each; and the 68000 stands still for the 8751
	uint8_t toGuard, fromGuard, port1, port3;                // the sound Z80's byte for the 8751 and the other way; what the 8751 has on two ports
	uint8_t bank, turned, late;
	uint8_t spare[5];
} board;
static struct {
	const struct Machine* machine;
	const uint8_t* maps;
	uint8_t* voices;                                         // the recorded sounds: the part that is always there, and the banks
	unsigned shown;                                          // words of the list
	uint64_t frame, blank;                                   // ticks
	const uint32_t *inputs, *system, *switches;
	struct ArcPortLine blanks;
	struct ArcTiles tiles[LAYERS];
	uint16_t pens[LAYERS][16][16], behind[16][16], before[16][16], none[16];  // of the first map's tiles that the objects go through: what is on each side
	uint32_t shades[COLORS + 1];                             // the last one is black
	struct CapSoundWiring wiring;
} hw;
static struct Arc68kBus bus;
static struct Arc8051Bus guardBus;
static struct Arc6805Bus smallBus;
static bool guardRuns, soundRuns;                            // (each may ask for the other to catch up with it)
static uint16_t dots[HEIGHT * WIDTH];
static struct ArcCanvas canvas = { .dots = dots, .width = WIDTH, .height = HEIGHT };

// It has two maps in its RAM
static bool two(void) {
	return hw.machine->two;
}

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arc68kNow());
}

// --- The sound, and the 8751 or 68705 ---

static void soundTo(uint64_t ticks) {
	if (!soundRuns) {
		soundRuns = true;
		capSoundTo(ticks);
		soundRuns = false;
	}
}

static void guardTo(uint64_t ticks) {
	if (!guardRuns && hw.machine->guard != NO_GUARD) {
		int64_t const until = arcCycles(&board.guardClock, ticks);
		guardRuns = true;
		if (hw.machine->guard == GUARD_8751) {
			arc8051Run(&board.guard, &guardBus, until);
		} else {
			arc6805Run(&board.small, &smallBus, until);
		}
		guardRuns = false;
	}
}

static uint64_t guardNow(void) {
	return arcTicks(&board.guardClock, board.guard.clock);
}

static uint8_t soundRead(uint16_t at) {
	if (hw.machine->guard == GUARD_8751 && at == (two() ? 0xA000 : 0xE000)) {
		guardTo(capSoundNow());
		return two() ? board.fromGuard : board.sound.latch[0];
	}
	return 0;
}

static void soundWrite(uint16_t at, uint8_t data) {
	if (two() && at == 0xA000) {
		guardTo(capSoundNow());
		board.toGuard = data;
	} else if (hw.machine->last && at == 0x9000) {
		capSoundOkiBank((data & 3u) * VOICES);
	} else if (hw.machine->speaks && at == 0x17F) {
		capVoiceTo(capSoundNow());
		capVoiceWrite(data);
	}
}

// Where the 8751's address is in the 68000's memory: lines that it doesn't drive are high
static uint32_t guardPlace(uint16_t at) {
	return two() ? 0xE3E01u | (at & 0x700u) << 6 | (at & 0xFFu) << 1 : 0xFFFE1u | (at & 0xFu) << 1;
}

static bool guardReaches(uint16_t at) {
	return !(board.port3 & 0x20) && (two() || (at & 0xFFF0) == 0x07F0);
}

static uint8_t guardRead(uint16_t at) {
	return guardReaches(at) ? arc68kByteRead(&bus, guardPlace(at)) : two() || (at & 0xFFF0) == 0x07F0 ? 0xFF : 0;
}

static void guardWrite(uint16_t at, uint8_t data) {
	if (guardReaches(at)) {
		arc68kByteWrite(&bus, guardPlace(at), data);
	}
}

static uint8_t guardIn(unsigned port) {
	if (port == 1 && two()) {
		soundTo(guardNow());
		return board.toGuard;
	}
	return 0xFF;
}

static void guardOut(unsigned port, uint8_t data) {
	if (port == 1) {
		board.port1 = data;
	} else if (port == 3) {
		unsigned const falls = board.port3 & ~(unsigned) data;
		if (falls & 0x01) {
			board.guard.int0 = 0, board.halted = 0;
		}
		if (falls & 0x10) {
			board.guard.int1 = 0;
		}
		if (falls & 0x40) {
			soundTo(guardNow());
			if (two()) {
				board.fromGuard = board.port1;
			} else {
				capSoundWrite(0, board.port1);
			}
		}
		board.port3 = data;
	}
}

static uint8_t smallIn(unsigned port) {
	return port == 2 ? 0xFF : board.pins[port == 3 ? 2 : port];
}

static void smallOut(unsigned port, uint8_t data, uint8_t driven) {
	(void) driven;
	if (port == 0) {
		board.given = (uint16_t) ((board.given & 0xFF00) | data);
	} else if (port == 1) {
		board.given = (uint16_t) ((board.given & 0xFF) | data << 8);
	} else if (port == 2) {
		if (data & 1) {
			board.pins[0] = board.pins[1] = 0xFF;
		} else {
			board.asked = 0;
			arc6805Line(&board.small, false);
			board.pins[0] = (uint8_t) board.toSmall, board.pins[1] = (uint8_t) (board.toSmall >> 8);
		}
		if (board.strobes & ~data & 2) {
			board.fromSmall = board.given & (board.strobes & 1 ? 0xFFFF : board.toSmall);
			board.answered = 1;
		}
		board.strobes = data;
	}
}

// --- The 68000 ---

static void interrupts(void) {
	arc68kIrq(&board.cpu, board.asks & 0x10 ? 4 : board.asks & 4 ? 2 : 0);
}

static void acknowledge(int level) {
	board.asks &= (uint8_t) ~(1u << level);
	interrupts();
}

static void shadeSet(unsigned n) {
	unsigned const color = board.colors[n];
	if (two()) {                                             // (four bits of each, and four of how bright they are together)
		unsigned const bright = color & 15;
		uint32_t shade = 0;
		for (unsigned i = 0; i < 3; i++) {
			unsigned const level = (color >> (12 - 4 * i) & 15) * 0x11;
			shade = shade << 8 | (bright & 8 ? level : (unsigned) (level / 2 + bright * 18.15));
		}
		hw.shades[n] = shade;
	} else if (hw.machine->last) {                           // (five bits of each, whose highest are together)
		uint32_t shade = 0;
		for (unsigned i = 0; i < 3; i++) {
			unsigned const level = (color >> (8 - 4 * i) & 15) | (color >> (14 - i) & 1) << 4;
			shade = shade << 8 | level << 3 | level >> 2;
		}
		hw.shades[n] = shade;
	} else {
		hw.shades[n] = ((color >> 8 & 15) << 16 | (color >> 4 & 15) << 8 | (color & 15)) * 0x11;
	}
}

static uint16_t smallRead(uint32_t at) {
	guardTo(nowTicks());
	switch (at & 6) {
	case 0:
		board.answered = 0;
		return board.fromSmall;
	case 4: return board.asked ? 0xFFFE : 0xFFFF;
	case 6: return board.answered ? 0xFFFE : 0xFFFF;
	default: return 0xFFFF;
	}
}

static void smallWrite(uint32_t at, uint16_t data) {
	bool const swapped = !strcmp(hw.machine->name, "pushman");
	guardTo(nowTicks());
	if (!(at & 2)) {
		board.toSmall = swapped ? (uint16_t) (data << 8 | data >> 8) : data;
	} else if (swapped) {
		board.pins[2] = (uint8_t) data;
	}
	if (!(at & 2) != swapped) {
		board.asked = 1;
		arc6805Line(&board.small, true);
	}
}

static uint16_t systemRead(void) {
	uint32_t const mask = hw.blanks.mask, data = *hw.system;
	bool const blank = nowTicks() < hw.blank;
	return (uint16_t) ((data & ~mask) | (blank != hw.blanks.low ? mask : 0));
}

static uint16_t readOther(uint32_t address, uint16_t mask) {
	uint32_t const at = address & (MASK - 1);
	(void) mask;
	if (at >= 0xE4000 && at < (two() ? 0xE8000u : 0xE4006u)) {
		return (uint16_t) (at & 4 && !two() ? *hw.switches : !(at & 2) ? *hw.inputs : two() ? *hw.switches : systemRead());
	}
	if (hw.machine->guard == GUARD_68705 && at >= 0x60000 && at < 0x60008) {
		return smallRead(at);
	}
	return two() ? 0 : at >= 0xEC000 && at < 0xEC800 ? board.text[(at - 0xEC000) / 2] : at >= 0xF8000 && at < 0xF8800 ? board.colors[(at - 0xF8000) / 2] : 0;
}

static void mix(uint16_t* to, uint16_t data, uint16_t mask) {
	*to = (uint16_t) ((*to & ~mask) | (data & mask));
}

static void controlWrite(uint8_t data) {
	if (two()) {
		board.turned = data & 1;
		arcCoinLocks(3, (~data >> 5 & 1) | (~data >> 3 & 2));
	} else if (!hw.machine->last) {                          // (that one only counts its coins)
		board.turned = data >> 1 & 1, board.bank = data >> 2 & 1;
		if (hw.machine->guard != GUARD_68705) {              // (Comad's programs write 0 there forever: with a lock they'd never take a coin)
			arcCoinLocks(3, ~data >> 4 & 3);
		}
	}
}

static void guardCall(void) {
	guardTo(nowTicks());
	board.guard.int0 = 1, board.halted = 1;
	arc68kStop();
}

static void portWrite(uint32_t at, uint16_t data, uint16_t mask) {
	if (at & 2 && hw.machine->guard == GUARD_8751 && !two()) {
		guardCall();
	} else if (mask & 0xFF00 && !(at & 2)) {
		controlWrite((uint8_t) (data >> 8));
	} else if (mask & 0xFF00) {
		soundTo(nowTicks());
		if (two()) {
			capSoundNmi();
		} else {
			capSoundWrite(0, (uint8_t) (data >> 8));
		}
	}
}

static void writeOther(uint32_t address, uint16_t data, uint16_t mask) {
	uint32_t const at = address & (MASK - 1);
	if (at >= 0xE4000 && at < (two() ? 0xE8000u : 0xE4004u)) {
		portWrite(at, data, mask);
	} else if (at >= 0xF8000 && at < 0xF8800) {
		mix(&board.colors[(at - 0xF8000) / 2], data, mask);
		shadeSet((at - 0xF8000) / 2);
	} else if (!two() && at >= 0xEC000 && at < 0xEC800) {
		mix(&board.text[(at - 0xEC000) / 2], data, mask);
	} else if (two() && at >= 0xE8010 && at < 0xE8018) {
		mix(&board.scroll[(at - 0xE8010) / 2], data, mask);
	} else if (!two() && at >= 0xE8000 && at < (hw.machine->last ? 0xE8008u : 0xE8004u)) {
		board.scroll[(at - 0xE8000) / 2] = data & mask;
	} else if (at == (two() ? 0xE8018 : 0xE800E) && !hw.machine->last) {
		memcpy(board.shown, board.objects + LIST, SHOWN * sizeof(uint16_t));
	} else if (two() && at == 0xE801A) {
		guardCall();
	} else if (hw.machine->guard == GUARD_68705 && at >= 0x60000 && at < 0x60004) {
		smallWrite(at, data);
	}
}

static void cpuTo(uint64_t ticks) {
	int64_t const until = arcCycles(&board.clock, ticks);
	while (board.cpu.clock < until) {
		if (!board.halted) {
			arc68kRun(&board.cpu, &bus, until);
			continue;
		}
		while (board.halted && guardNow() < ticks) {
			guardTo(arcTicks(&board.guardClock, board.guard.clock + 1));
		}
		// (What is left of the instruction that stopped it, the reading of a word of the program, has still to wait.)
		int64_t const now = board.halted ? until : arcCycles(&board.clock, guardNow()) + 4;
		board.cpu.clock = now > board.cpu.clock ? now : board.cpu.clock;
	}
}

// --- The picture ---

static enum { ALL, BEFORE, BEHIND, LAST } pass;              // which of the first map's dots: all, or those on one side of the objects; or the tiles behind the other map

static struct ArcCell text(unsigned column, unsigned row) {
	unsigned const at = row * 32 + column;
	if (two()) {
		unsigned const look = board.text[at + 0x400];
		return (struct ArcCell) { (look & 0xC0) << 2 | (board.text[at] & 0xFF), hw.pens[FRONT][look & 15], look & 0x10, look & 0x20 };
	}
	unsigned const look = board.text[at] >> 8;
	return (struct ArcCell) { (board.text[at] & 0xFF) | (look & 0xC0) << 2 | (look & 0x20) << 5, hw.pens[FRONT][look & 15], false, look & 0x10 };
}

static struct ArcCell romTile(unsigned column, unsigned row) {
	unsigned const up = 127 - row, at = 2 * (column % 8 + up % 8 * 8 + column / 8 * 0x40 + up / 8 * 0x400);
	unsigned const look = hw.maps[at + 1], color = look & 15;
	const uint16_t* const pens = look & 0x10 ? (pass == BEFORE ? hw.before : hw.behind)[color] : pass == BEFORE ? hw.none : hw.pens[NEAR][color];
	return (struct ArcCell) { hw.maps[at] | (look & 0xC0) << 2 | (uint32_t) board.bank << 10, pens, look & 0x20, false };
}

static struct ArcCell nearTile(unsigned column, unsigned row) {
	const uint16_t* const at = board.map[0] + 2 * (row * 64 + column);
	unsigned const look = at[1], color = look >> 3 & 3;
	bool const last = (look & 0xC0) == 0xC0;
	const uint16_t* pens = last ? hw.pens[NEAR][color] : look & 0x20 ? (pass == BEFORE ? hw.before : hw.behind)[color] : pass == BEFORE ? hw.none : hw.pens[NEAR][color];
	pens = last == (pass == LAST) ? pens : hw.none;
	return (struct ArcCell) { (at[0] & 0xFF) | (look & 7) << 8, pens, look & 0x80 && !last, look & 0x40 && !last };
}

static struct ArcCell farTile(unsigned column, unsigned row) {
	const uint16_t* const at = board.map[1] + 2 * (row * 64 + column);
	return (struct ArcCell) { (at[0] & 0xFF) | (at[1] & 7u) << 8, hw.pens[FAR][at[1] >> 3 & 7], at[1] & 0x80, at[1] & 0x40 };
}

// The last board's two maps have a word for each tile of 32 x 32, and the tiles in the order of the ones in a ROM
static struct ArcCell lastTile(unsigned map, unsigned column, unsigned row) {
	unsigned const up = 63 - row, look = board.map[map][column % 8 + up % 8 * 8 + column / 8 * 0x40 + up / 8 * 0x400];
	return (struct ArcCell) { (look & 0xFF) | (look >> 6 & 0x300), hw.pens[map ? NEAR : FAR][look >> 8 & 15], look & 0x2000, look & 0x1000 };
}

static struct ArcCell lastFar(unsigned column, unsigned row) {
	return lastTile(0, column, row);
}

static struct ArcCell lastNear(unsigned column, unsigned row) {
	return lastTile(1, column, row);
}

static unsigned upwards(uint16_t scroll) {                   // (their first line is the lowest)
	return TOP + ((0xFF00u - scroll) & 0xFFFF);
}

static void nearShow(int which) {
	bool const turn = board.turned;
	pass = which;
	if (two()) {
		arcMap(&canvas, &hw.tiles[NEAR], 64, 64, board.scroll[0], TOP + board.scroll[1], turn, turn, nearTile);
	} else {
		arcMap(&canvas, &hw.tiles[NEAR], 128, 128, board.scroll[0], upwards(board.scroll[1]), turn, turn, romTile);
	}
}

static int position(uint16_t word) {                         // nine bits, the highest of which is the sign
	return (int) (word & 0xFF) - (int) (word & 0x100);
}

static void objectsShow(void) {
	bool const turn = board.turned;
	for (int i = (int) hw.shown - 4; i >= 0; i -= 4) {
		const uint16_t* const o = board.shown + i;
		int x = position(o[3]), y = position(o[2]);
		x = turn ? 240 - x : x;
		y = turn == two() ? 240 - y : y;                     // (all the boards but the one with two maps have them upside down)
		arcDraw(&canvas, &hw.tiles[OBJECT], o[0], hw.pens[OBJECT][o[1] >> 2 & 15], !(o[1] & 2) == turn, !(o[1] & 1) == turn, x, y - TOP);
	}
}

static void show(void) {
	bool const turn = board.turned;
	arcCanvasStart(&canvas, COLORS);
	if (hw.machine->last) {
		arcMap(&canvas, &hw.tiles[FAR], 128, 64, board.scroll[0], upwards(board.scroll[1]), false, false, lastFar);
		arcMap(&canvas, &hw.tiles[NEAR], 128, 64, board.scroll[2], upwards(board.scroll[3]), false, false, lastNear);
		objectsShow();
	} else {
		if (two()) {
			nearShow(LAST);
			arcMap(&canvas, &hw.tiles[FAR], 64, 64, board.scroll[2], TOP + board.scroll[3], turn, turn, farTile);
		}
		nearShow(BEHIND);
		objectsShow();
		nearShow(BEFORE);
	}
	arcMap(&canvas, &hw.tiles[FRONT], 32, 32, 0, TOP, turn, turn, text);
	arcCanvasShow(&canvas, 0, 0, hw.shades);
}

// --- The board ---

static void pensSet(void) {
	bool const last = hw.machine->last;
	for (unsigned color = 0; color < 16; color++) {
		hw.none[color] = ARC_CLEAR;
		for (unsigned dot = 0; dot < 16; dot++) {
			uint16_t const near = (uint16_t) ((last ? 0 : 0x100) + (two() ? color % 4 : color) * 16 + dot);
			bool const before = two() ? dot >= 1 && dot <= 5 : dot >= 9, clear = (two() || last) && dot == 15;
			hw.pens[FRONT][color][dot] = dot % 4 == 3 ? ARC_CLEAR : (uint16_t) (0x300 + color * 4 + dot % 4);
			hw.pens[OBJECT][color][dot] = dot == 15 ? ARC_CLEAR : (uint16_t) (0x200 + color * 16 + dot);
			hw.pens[FAR][color][dot] = last ? (uint16_t) (0x100 + color * 16 + dot) : dot == 15 ? ARC_CLEAR : (uint16_t) (color % 8 * 16 + dot);
			hw.pens[NEAR][color][dot] = clear ? ARC_CLEAR : near;
			hw.before[color][dot] = before ? near : ARC_CLEAR;
			hw.behind[color][dot] = before || clear ? ARC_CLEAR : near;
		}
	}
}

static bool tilesLoad(void) {
	static const char* const names[3][3] = { { "text", "tiles", "tiles" }, { "gfx1", "gfx3", "gfx2" }, { "chars", "fgtiles", "bgtiles" } };
	const char* const* const name = names[two() ? 1 : hw.machine->last ? 2 : 0];
	const struct ArcMemory *const letters = arcMemory(name[0]), *const near = arcMemory(name[1]), *const far = arcMemory(name[2]), *const objects = arcMemory("spritegen");
	if (!letters || !near || !objects || !far) {
		return false;
	}
	unsigned const size = two() ? 16 : 32;
	uint32_t const half = (uint32_t) near->size * 4, other = (uint32_t) far->size * 4;  // (in bits)
	struct ArcLayout small = { 8, 8, 2, (uint32_t) letters->size / 16, 128, { 4, 0 }, { 0 }, { 0 } };
	struct ArcLayout large = { (uint8_t) size, (uint8_t) size, 4, half / (size * size * 2), size * size * 2, { half + 4, half, 4, 0 }, { 0 }, { 0 } };
	struct ArcLayout object = { 16, 16, 4, (uint32_t) objects->size / 128, 1024, { 0, 8, 16, 24 }, { 0 }, { 0 } };
	for (unsigned i = 0; i < size; i++) {
		large.x[i] = i / 8 * size * 16 + i % 8 / 4 * 8 + i % 4, large.y[i] = i * 16;
		if (i < 16) {
			small.x[i % 8] = i % 8 / 4 * 8 + i % 4, small.y[i % 8] = i % 8 * 16;
			object.x[i] = i / 8 * 512 + i % 8, object.y[i] = i * 32;
		}
	}
	if (!strcmp(arcGame.set->init, "tigeroadb")) {           // (its objects' ROMs have the bits of each half the other way round)
		for (size_t i = 0; i < objects->size; i++) {
			unsigned const b = objects->data[i];
			objects->data[i] = (uint8_t) ((b & 0x11) << 3 | (b & 0x22) << 1 | (b & 0x44) >> 1 | (b & 0x88) >> 3);
		}
	}
	bool const good = arcTilesLoad(&hw.tiles[FRONT], letters, &small) && arcTilesLoad(&hw.tiles[NEAR], near, &large) && arcTilesLoad(&hw.tiles[OBJECT], objects, &object);
	small.planes = 4, small.count = other / 128;
	small.plane[0] = other + 4, small.plane[1] = other, small.plane[2] = 4, small.plane[3] = 0;
	return good && (hw.machine->last ? arcTilesLoad(&hw.tiles[FAR], far, &large) : !two() || arcTilesLoad(&hw.tiles[FAR], far, &small));
}

static void clocksSet(void) {
	arcClockSet(&board.clock, hw.machine->hertz, BASE_HERTZ);
	arcClockSet(&board.guardClock, hw.machine->guard == GUARD_68705 ? SMALL_HERTZ / 4 : GUARD_HERTZ / ARC_8051_DIVIDER, BASE_HERTZ);
}

static void stateLoaded(void) {
	uint64_t const rests[2] = { board.clock.rest, board.guardClock.rest };
	clocksSet();
	board.clock.rest = rests[0] % BASE_HERTZ, board.guardClock.rest = rests[1] % BASE_HERTZ;
	arc68kLoaded(&board.cpu);
	arc8051Loaded(&board.guard);
	if (hw.machine->guard == GUARD_68705) {
		arc6805Loaded(&board.small);
	}
	capSoundLoaded();
	if (hw.machine->speaks) {
		capVoiceLoaded();
	}
	board.asks &= 0x14, board.bank &= 1, board.turned &= 1, board.late &= 1;
	board.halted = board.halted && hw.machine->guard == GUARD_8751;
	interrupts();
	for (unsigned i = 0; i < COLORS; i++) {
		shadeSet(i);
	}
}

static void unload(void) {
	for (unsigned i = 0; i < LAYERS; i++) {
		arcTilesFree(&hw.tiles[i]);
	}
	free(hw.voices);
	memset(&hw, 0, sizeof(hw));
}

static void soundWire(const uint8_t* program) {
	const struct Machine* const m = hw.machine;
	hw.wiring = (struct CapSoundWiring) {
		.chips = CAPSOUND_OPN, .hertz = SOUND_HERTZ, .chipHertz = SOUND_HERTZ, .programEnd = 0x7FFF, .ram = 0xC000, .latches = m->guard != GUARD_8751,
		.latch = { 0xE000 }, .chip = { 0x8000, 0xA000 }, .asks = true, .fm = 0.25, .psg = 0.25, .read = soundRead, .write = soundWrite,
	};
	if (m->two) {                                            // (nothing but the 68000 interrupts its Z80)
		hw.wiring.chips = CAPSOUND_OPM, hw.wiring.chip[1] = 0, hw.wiring.asks = false, hw.wiring.fm = 0.60;
	} else if (m->last) {                                    // (its byte interrupts the Z80 until it is read)
		hw.wiring.chips = CAPSOUND_OKI, hw.wiring.hertz = 2000000, hw.wiring.chipHertz = 1000000, hw.wiring.asks = false, hw.wiring.waits = true;
		hw.wiring.ram = 0x8000, hw.wiring.latch[0] = 0xA000, hw.wiring.chip[0] = 0x9800, hw.wiring.chip[1] = 0, hw.wiring.oki = 1.0;
		hw.wiring.voices = (struct Oki6295Rom) { hw.voices, 8 * VOICES, VOICES };
	} else if (m->copied) {
		hw.wiring.hertz = 5000000, hw.wiring.chipHertz = 2000000, hw.wiring.ports = true, hw.wiring.fm = hw.wiring.psg = 0.40;
		hw.wiring.chip[0] = 0x100, hw.wiring.chip[1] = 0x180;
	}
	capSoundWire(&board.sound, &hw.wiring, program, BASE_HERTZ);
}

static bool load(char* problem, size_t size) {
	const struct ArcMemory *const program = arcMemory("maincpu"), *const sound = arcMemory("audiocpu"), *const guard = arcMemory("mcu");
	const struct ArcMemory *const voice = arcMemory("sample"), *const maps = arcMemory("bgmap");
	memset(&hw, 0, sizeof(hw));
	for (unsigned i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		hw.machine = !strcmp(machines[i].name, arcGame.set->machine) ? &machines[i] : hw.machine;
	}
	const struct Machine* const m = hw.machine;
	bool const good = m && program && program->size >= 0x40000 && sound && sound->size >= 0x8000 && (m->guard == NO_GUARD || (guard && guard->size >= 0x1000))
		&& (!m->speaks || (voice && voice->size >= 0x10000)) && (m->two || m->last || (maps && maps->size >= 0x8000));
	const struct ArcMemory *const always = m && m->last ? arcMemory("oki") : NULL, *const banks = m && m->last ? arcMemory("okibank") : NULL;
	bool const sounds = m && (!m->last || (always && always->size >= VOICES && banks && banks->size >= 4 * VOICES));
	if (!good || !sounds || !tilesLoad()) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	if (m->last) {
		hw.voices = calloc(8, VOICES);
		if (!hw.voices) {
			unload();
			snprintf(problem, size, "out of memory");
			return false;
		}
		memcpy(hw.voices, always->data, VOICES);
		memcpy(hw.voices + VOICES, banks->data, 4 * VOICES);
	}
	hw.maps = maps ? maps->data : NULL;
	hw.shown = m->last ? OBJECTS : SHOWN;
	hw.frame = (uint64_t) m->lines * LINE, hw.blank = (uint64_t) (m->lines - HEIGHT) * LINE;
	hw.inputs = arcPort(m->two ? "INPUTS" : "P1_P2"), hw.system = arcPort("SYSTEM"), hw.switches = arcPort("DSW");
	if (!arcPortLines("SYSTEM", &hw.blanks, 1)) {
		hw.blanks = (struct ArcPortLine) { 0 };
	}
	pensSet();
	arcWordsToHost(program->data, program->size);

	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.acknowledge = acknowledge;
	uint32_t const list = m->last ? 0x2000 : 0x1000;
	for (uint32_t high = 0; high < 0x1000000; high += MASK + 1) {
		arc68kMap(&bus, high, high + 0x3FFFF, program->data, NULL);
		for (uint32_t at = high + 0xE0000; at < high + 0xE4000; at += list) {
			arc68kMap(&bus, at, at + list - 1, board.objects, board.objects);
		}
		arc68kMap(&bus, high + 0xFC000, high + 0xFFFFF, board.ram, board.ram);
		for (uint32_t at = high + 0xEC000; at < high + 0xF0000 && (m->two || m->last); at += sizeof(board.text)) {
			arc68kMap(&bus, at, at + sizeof(board.text) - 1, board.text, board.text);
		}
		if (m->two || m->last) {
			arc68kMap(&bus, high + 0xF0000, high + 0xF7FFF, board.map, board.map);
		}
	}
	guardBus = (struct Arc8051Bus) { .rom = m->guard == GUARD_8751 ? guard->data : NULL, .mask = 0xFFF, .read = guardRead, .write = guardWrite, .in = guardIn, .out = guardOut };
	smallBus = (struct Arc6805Bus) { .program = m->guard == GUARD_68705 ? guard->data : NULL, .wide = true, .in = smallIn, .out = smallOut };
	soundWire(sound->data);
	if (m->speaks) {
		capVoiceWire(&board.voice, voice->data, SOUND_HERTZ, BASE_HERTZ, 1.0);
	}

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) BASE_HERTZ / (double) hw.frame;
	arcOutput.soundRate = capSoundRate();
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { ARC_BIG(board.ram), sizeof(board.ram), 0xFC000 };
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.objects, 0x1000, 0xE0000 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) board.text, sizeof(board.text), 0xEC000 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) board.map, sizeof(board.map), 0xF0000 };
	arcWatched[4] = (struct ArcWork) { (uint8_t*) board.colors, sizeof(board.colors), 0xF8000 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	return true;
}

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	board.port1 = board.port3 = 0xFF;
	board.pins[0] = board.pins[1] = board.pins[2] = 0xFF;
	arc8051Reset(&board.guard);
	if (hw.machine->guard == GUARD_68705) {
		arc6805Power(&board.small, &smallBus);
	}
	capSoundPower();
	if (hw.machine->speaks) {
		capVoicePower();
	}
	arc68kPower(&board.cpu, &bus);
	for (unsigned i = 0; i < COLORS; i++) {
		shadeSet(i);
	}
	board.late = arcMameLike;  // (MAME's counter of lines starts behind the first blank's start)
}

// From one blank's start to the next
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	board.asks |= board.late ? 0 : 4;
	board.late = 0;
	interrupts();
	if (hw.machine->last) {                                  // (it shows the list as it was a frame ago, all of it)
		memcpy(board.shown, board.objects, sizeof(board.shown));
	} else {
		cpuTo((uint64_t) (HALFWAY + hw.machine->lines - END) * LINE);
		board.asks |= 0x10;
		interrupts();
	}
	cpuTo(hw.frame);
	guardTo(hw.frame);
	soundTo(hw.frame);
	show();

	unsigned const n = capSoundFrame(hw.frame, sums);
	if (hw.machine->speaks) {
		capVoiceFrame(hw.frame, sums, n);
	}
	arcSoundFinish(sums, n);
	int64_t const guard = hw.machine->guard == NO_GUARD ? 0 : arcClockFrame(&board.guardClock, hw.frame);
	board.guard.clock -= hw.machine->guard == GUARD_8751 ? guard : 0;
	board.small.clock -= hw.machine->guard == GUARD_68705 ? guard : 0;
	arc68kFrame(&board.cpu, arcClockFrame(&board.clock, hw.frame));
}

static void mode(void) {
}

const struct ArcBoard tigeroadBoard = { "Capcom's first boards with a 68000", load, unload, power, frame, mode };
