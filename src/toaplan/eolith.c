/* Copyright (c) Tomasz Slanina
 * Copyright (c) Pierpaolo Prazzoli
 * Copyright (c) smf
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's eolith/eolith.cpp, eolith16.cpp, vegaeo.cpp and eolith_speedup.cpp, and devices/machine/at28c16.cpp (BSD-3-Clause). */

// Eolith's boards of 1998 to 2002: a Hyperstone that fills one of two pictures while the other is shown.
// "Gradation 2D" (eolith.cpp): an E1-32N, 16 bits a dot; an 8032 plays the music on a QS1000, to which it speaks by its serial port.
// klondkp (eolith16.cpp): an E1-16T, 8 bits a dot, an MSM6295.
// "Vega II" (vegaeo.cpp): a GMS30C2132, 8 bits a dot with a palette, a QS1000 that has its own program for all of it.

#include "eolith.h"
#include "../cpu8051.h"
#include "../e132.h"
#include "../eeprom.h"
#include "../simd.h"
#include "qsside.h"
#include "side.h"

#include <stdio.h>
#include <string.h>

enum {
	WIDTH = 320, FRAMES = 60, TICKS = 12000000, FRAME = TICKS / FRAMES, MICROSECOND = TICKS / 1000000, LINES = 262,
	RAM = 0x200000, WINDOW = 0x20000, PICTURE = 0x40000, WIDE = 336, SMALL = 0x10000, VEGA_PICTURE = 0x14000, PAGE = 0x10000, COLORS = 256,
	PLAYER = 12000000 / ARC_8051_DIVIDER, MUSIC = 0x8000, MUSICS = 16,
	WRITES = 250, STORED = 64, STORES = 200,  // microseconds
};
enum { LOOKS = 64 };
enum { MORE_AT = 0x40000000, SMALL_AT = 0x50000000, VEGA_AT = 0x80000000, PICTURE_AT = 0x90000000 };
enum Kind { GRADATION, KLONDIKE, VEGA };
static const struct Machine {
	const char* name;
	enum Kind kind;
	uint32_t hertz;
	uint16_t height;
	uint16_t from, to;                       // the lines, counted from the picture's end, on which the program sees that it is over
	bool pens;
} machines[] = {
	{ "eolith45", GRADATION, 45000000, 240, 0, 22, false },
	{ "ironfort", GRADATION, 44900000, 240, 0, 22, false },
	{ "eolith50", GRADATION, 50000000, 240, 0, 22, false },
	{ "hidctch3", GRADATION, 50000000, 240, 0, 22, true },
	{ "eolith16", KLONDIKE, 60000000, 200, 40, 62, false },
	{ "vega", VEGA, 55000000, 240, 0, 22, false },
};

static struct {
	const struct Machine* machine;
	const uint32_t *inputs, *players, *switches, *pen[2][2];
	const uint8_t* music;                    // the 8032's banks
	struct Arc8051Bus player;
} hw;
static struct {
	struct E132 cpu;
	struct ArcClock clock, playerClock;
	struct Arc8051 player;                   // the 8032
	uint16_t video[2][PICTURE / 2];
	uint16_t color[COLORS];
	uint32_t random;
	uint32_t looks;                          // of the port with the AT89C52's answers that still get other bits, in this part of a picture
	int32_t stores;                          // the AT28C16 is busy until then, in microseconds,
	uint8_t stored;                          // with this
	uint8_t buffer, blank, latch, bank;
	uint8_t clear;                           // a dot's highest bit says that it isn't to be written
	uint8_t spare[2];
} board;
static uint16_t ram[RAM / 2], more[RAM / 2];
static struct Eeprom66 settings;
static uint8_t cells[STORED];                // the AT28C16's that the board reaches
static struct E132Bus bus;

static uint32_t now(void) {
	return (uint32_t) arcTicks(&board.clock, e132Now());
}

// --- The 8032 ---

static void playerTo(uint32_t ticks) {
	arc8051Run(&board.player, &hw.player, arcCycles(&board.playerClock, ticks));
}

static uint8_t playerRead(uint16_t address) {
	if (address < MUSIC) {
		return hw.music[board.bank * MUSIC + address];
	}
	if (address == MUSIC) {
		board.player.int0 = 0;
		return board.latch;
	}
	return 0;
}

static void playerOut(unsigned port, uint8_t data) {
	board.bank = port == 1 ? data % MUSICS : board.bank;
}

static void sent(uint8_t data) {
	qsSideReceive(arcTicks(&board.playerClock, board.player.clock), data);
}

// --- What the Hyperstone sees beside its memories ---

static int32_t microseconds(void) {
	return (int32_t) (now() / MICROSECOND);
}

static void settingsSet(uint16_t data, unsigned shift) {
	int32_t const at = microseconds();
	eepromSet(&settings.chip, data >> shift & 1, data >> shift & 2, data >> shift & 4, at);
	if (settings.chip.busy > at + WRITES) {
		settings.chip.busy = at + WRITES;    // (the programs give up sooner than the slowest chips are done)
	}
}

static uint32_t pen(unsigned n) {            // the 32-bit word of the picture that it is at
	return *hw.pen[n][0] + *hw.pen[n][1] * WIDE;
}

static void buffersSet(void) {
	uint16_t* const own = board.video[board.buffer];
	switch (hw.machine->kind) {
	case GRADATION:
		e132Map(&bus, PICTURE_AT, PICTURE_AT + (PICTURE - 1), own, NULL);
		bus.over.from = PICTURE_AT, bus.over.size = PICTURE, bus.over.to = own, bus.over.clear = board.clear ? 0x8000 : 0;
		break;
	case KLONDIKE: e132Map(&bus, SMALL_AT, SMALL_AT + (SMALL - 1), own, own); break;
	default: e132Map(&bus, VEGA_AT, VEGA_AT + (2 * PAGE - 1), own, NULL); break;
	}
}

static uint32_t gradationRead(uint32_t address) {
	switch (address >> 20) {
	case 0xFC0:
		// (Bits 8 and 9 are the AT89C52's answers when the program hands it something. Nobody has read that one's program, and MAME gives other bits at
		// each look, as the programs wait for either of them to change. Here they do so for the first looks of each part of a picture, and then
		// keep still, so that waiting for the blank can be cut short)
		if (board.looks && address & 2) {
			board.looks--, board.random = board.random * 1664525 + 1013904223;
		} else if (!board.looks) {
			e132Steady();
		}
		return (*hw.inputs & ~0x348u) | (eepromOut(&settings.chip, microseconds()) ? 8 : 0) | (board.blank ? 0 : 0x40) | (board.random >> 16 & 0x300);
	case 0xFCA: e132Steady(); return *hw.switches;
	case 0xFCE: return hw.machine->pens ? pen(0) : 0;
	case 0xFCF: return hw.machine->pens ? pen(1) : 0;
	default: return 0;
	}
}

static uint32_t klondikeRead(uint32_t address) {
	switch (address >> 16) {
	case 0xFFE4: return (uint32_t) sideOkiRead(now(), 0) << 16;
	case 0xFFEA:
		e132Steady();
		return (0xFF6Fu | (eepromOut(&settings.chip, microseconds()) ? 0x10 : 0) | (board.blank ? 0 : 0x80)) << 16 | (*hw.players & 0xFFFF);
	case 0xFFEC: e132Steady(); return *hw.inputs;
	default: return 0;
	}
}

static uint32_t vegaRead(uint32_t address) {
	switch (address >> 20) {
	case 0xFC0: return microseconds() < board.stores ? board.stored ^ 0x80 : cells[address / 4 % STORED];
	case 0xFC2: return board.color[address / 4 % COLORS];
	case 0xFCC: e132Steady(); return (*hw.inputs & ~0x40u) | (board.blank ? 0 : 0x40);
	case 0xFCE: e132Steady(); return *hw.players;
	default: return 0;
	}
}

static uint16_t readOther(uint32_t address, uint16_t mask) {
	(void) mask;
	uint32_t const both = hw.machine->kind == GRADATION ? gradationRead(address) : hw.machine->kind == KLONDIKE ? klondikeRead(address) : vegaRead(address);
	return (uint16_t) (address & 2 ? both : both >> 16);
}

static void put(uint16_t* to, uint16_t data, uint16_t mask) {
	*to = (uint16_t) ((*to & ~mask) | (data & mask));
}

static void gradationWrite(uint32_t address, uint16_t data, uint16_t mask) {
	if (address >> 18 == PICTURE_AT >> 18) {
		if (mask == 0xFFFF && !(data & 0x8000 && board.clear)) {
			board.video[board.buffer][address % PICTURE / 2] = data;
		}
	} else if (address >> 2 == 0xFC400000 >> 2 && address & 2) {
		// (The programs set bit 6 before they draw something over a picture, and clear it before they fill one. MAME has it always set: what candy
		// wants to wipe out stays there then)
		board.clear = arcMameLike || data & 0x40;
		board.buffer = data >> 7 & 1;
		buffersSet();
		settingsSet(data, 1);
	} else if (address >> 2 == 0xFC800000 >> 2 && address & 2) {
		playerTo(now());
		board.latch = (uint8_t) data, board.player.int0 = 1;
	}
}

static void klondikeWrite(uint32_t address, uint16_t data, uint16_t mask) {
	if (address == 0xFFE80000) {
		board.buffer = (data >> 7 & 1) ^ 1;
		buffersSet();
		settingsSet(data, 4);
	} else if (address == 0xFFE40000 && mask & 0xFF) {
		sideOkiWrite(now(), 0, (uint8_t) data);
	}
}

static void vegaWrite(uint32_t address, uint16_t data, uint16_t mask) {
	if (address - VEGA_AT < VEGA_PICTURE) {  // (a dot of FF is clear)
		put(&board.video[board.buffer][address % VEGA_AT / 2], data, mask & ((data >> 8 != 0xFF ? 0xFF00 : 0) | ((data & 0xFF) != 0xFF ? 0x00FF : 0)));
	} else if (!(address & 2)) {
		return;
	} else if (address >> 8 == 0xFC0000 && mask & 0xFF) {
		uint8_t* const cell = &cells[address / 4 % STORED];
		int32_t const at = microseconds();
		if (at >= board.stores && *cell != (uint8_t) data) {
			*cell = board.stored = (uint8_t) data, board.stores = at + STORES;
		}
	} else if (address >> 10 == 0xFC200000 >> 10) {
		put(&board.color[address / 4 % COLORS], data, mask);
	} else if (address >> 2 == 0xFC600000 >> 2) {
		qsSideCommand(now(), (uint8_t) data);
	} else if (address >> 2 == 0xFCA00000 >> 2) {
		board.buffer = data & 1;
		buffersSet();
	}
}

// --- The picture ---

static uint32_t colorOf(uint16_t w) {
	unsigned const red = w >> 10 & 31, green = w >> 5 & 31, blue = w & 31;
	return (red << 3 | red >> 2) << 16 | (green << 3 | green >> 2) << 8 | (blue << 3 | blue >> 2);
}

static uint32_t threeOf(unsigned c) {        // three bits of red and of green by resistors, two of blue
	static const uint8_t levels[8] = { 0, 0x21, 0x47, 0x68, 0x97, 0xB8, 0xDE, 0xFF };
	return (uint32_t) levels[c & 7] << 16 | (uint32_t) levels[c >> 3 & 7] << 8 | (c >> 6) * 0x55;
}

static void draw(void) {
	if (arcPictureSkipped) {
		return;
	}
	unsigned const height = hw.machine->height;
	if (hw.machine->kind == GRADATION) {
		for (unsigned y = 0; y < height; y++) {
			const uint16_t* const line = board.video[board.buffer ^ 1] + y * WIDE;
			for (unsigned x = 0; x < WIDTH; x += 8) {
				dotsColors(arcPicture + y * WIDTH + x, dotsLoad(line + x));
			}
		}
		return;
	}
	bool const vega = hw.machine->kind == VEGA;
	const uint16_t* const from = board.video[vega ? board.buffer ^ 1 : 0];
	uint32_t colors[COLORS];
	for (unsigned i = 0; i < COLORS; i++) {
		colors[i] = vega ? colorOf(board.color[i]) : threeOf(i);
	}
	for (unsigned i = 0; i < height * WIDTH; i += 2) {
		arcPicture[i] = colors[from[i / 2] >> (vega ? 8 : 0) & 0xFF], arcPicture[i + 1] = colors[from[i / 2] >> (vega ? 0 : 8) & 0xFF];
	}
}

// --- Loading ---

static bool wordsTo(const char* tag, uint32_t at, uint32_t size) {
	struct ArcMemory* const from = arcMemory(tag);
	if (!from || from->size != size) {
		return false;
	}
	arcWordsToHost(from->data, from->size);
	e132Map(&bus, at, at + (size - 1), from->data, NULL);
	return true;
}

// These have an AT89C52 whose program nobody has read, and here another set's in its place. At the start theirs asks it something: that is passed over
static const struct {
	const char* init;
	uint32_t at;
} asking[] = { { "landbrka", 0x14F00 }, { "landbrkb", 0x14DA8 }, { "hidctch2", 0x0BCC8 }, { "hidnc2k", 0x17B2C } };

static bool memoriesLoad(void) {
	enum Kind const kind = hw.machine->kind;
	struct ArcMemory* const program = arcMemory("maincpu");
	for (size_t i = 0; program && kind == GRADATION && i < sizeof(asking) / sizeof(asking[0]); i++) {
		if (!strcmp(arcGame.set->init, asking[i].init)) {
			program->data[asking[i].at] = 3, program->data[asking[i].at + 1] = 0;  // a branch, now nothing
		}
	}
	if (!wordsTo("maincpu", 0xFFF80000, 0x80000)) {
		return false;
	}
	if (kind == KLONDIKE) {
		return wordsTo("maindata", 0xFF000000, 0x200000);
	}
	if (!wordsTo("maindata", 0xFD000000, 0x2000000) || !qsSideLoad(TICKS, kind == VEGA ? 0x10000 : 0, kind == VEGA)) {
		return false;
	}
	if (kind == VEGA) {
		return true;
	}
	const struct ArcMemory *const player = arcMemory("soundcpu"), *const music = arcMemory("sounddata");
	if (!player || player->size != 0x8000 || !music || music->size != MUSIC * MUSICS) {
		return false;
	}
	hw.music = music->data;
	hw.player = (struct Arc8051Bus) { .rom = player->data, .mask = player->size - 1, .read = playerRead, .out = playerOut, .more = true, .sent = sent };
	return true;
}

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) hw.machine->hertz * arcCpuPercent / 100, board.playerClock.hertz = PLAYER;
	board.clock.base = board.playerClock.base = TICKS;
}

static void stateLoaded(void) {
	clocksSet();
	board.clock.rest %= TICKS, board.playerClock.rest %= TICKS;
	board.buffer &= 1, board.blank &= 1, board.clear &= 1, board.bank %= MUSICS;
	buffersSet();
	e132Loaded(&board.cpu);
	arc8051Loaded(&board.player);
	eepromLoaded(&settings.chip);
	sideLoaded();
	if (hw.machine->kind != KLONDIKE) {
		qsSideLoaded();
	}
}

static void unload(void) {
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	memset(&hw, 0, sizeof(hw));
	memset(&bus, 0, sizeof(bus));
	for (size_t i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		hw.machine = strcmp(arcGame.set->machine, machines[i].name) ? hw.machine : &machines[i];
	}
	const struct Machine* const m = hw.machine;
	struct Side side = { .ticks = TICKS };
	if (m && m->kind == KLONDIKE) {
		side.oki[0] = (struct SideOki) { "oki", 1000000, true, 1.0 };
	} else {
		side.rate = QS_SIDE_RATE;
	}
	if (!m || !memoriesLoad() || !sideLoad(&side)) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	static const char* const pens[2][2] = { { "PEN_X_P1", "PEN_Y_P1" }, { "PEN_X_P2", "PEN_Y_P2" } };
	for (unsigned i = 0; i < 4; i++) {
		hw.pen[i / 2][i % 2] = arcPort(pens[i / 2][i % 2]);
	}
	hw.inputs = arcPort(m->kind == GRADATION ? "IN0" : m->kind == KLONDIKE ? "INPUTS" : "SYSTEM");
	hw.players = arcPort(m->kind == KLONDIKE ? "SYSTEM" : "P1_P2"), hw.switches = arcPort("DSW1");
	bus.kind = m->kind == KLONDIKE ? E132_16T : E132_32T;
	bus.readOther = readOther, bus.writeOther = m->kind == GRADATION ? gradationWrite : m->kind == KLONDIKE ? klondikeWrite : vegaWrite;
	e132Map(&bus, 0, RAM - 1, ram, ram);
	if (m->kind == GRADATION) {
		e132Map(&bus, MORE_AT, MORE_AT + (RAM - 1), more, more);
	}
	arcOutput.width = WIDTH, arcOutput.height = m->height, arcOutput.frameRate = FRAMES, arcOutput.aspect = 4.0 / 3.0;

	memset(settings.chip.data, 0xFF, sizeof(settings.chip.data));
	memset(settings.more, 0xFF, sizeof(settings.more));
	memset(cells, 0xFF, sizeof(cells));
	arcKept = m->kind == VEGA ? (struct ArcKept) { cells, sizeof(cells) } : (struct ArcKept) { settings.chip.data, EEPROM66_SIZE };
	// (Where most of the programs have their variables, for the comparison with MAME)
	bool const low = m->kind != GRADATION || !strncmp(arcGame.wiredAs->name, "fort2b", 6);
	uint32_t const window = m->kind == KLONDIKE ? 0x10000 : m->kind == VEGA ? 0x40000 : 0x20000;
	arcWork = low ? (struct ArcWork) { ARC_BIG(ram), sizeof(ram), 0 } : (struct ArcWork) { ARC_BIG(more), sizeof(more), MORE_AT };
	arcWatched[0] = (struct ArcWork) { arcWork.data + window, WINDOW, arcWork.address + window };
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.color, sizeof(board.color), 0xFC200000 };
	arcStatePart(ram, sizeof(ram), NULL);
	if (m->kind == GRADATION) {
		arcStatePart(more, sizeof(more), NULL);
	}
	arcStatePart(&settings, sizeof(settings), NULL);
	arcStatePart(cells, sizeof(cells), NULL);
	arcStatePart(&board, sizeof(board), stateLoaded);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	memset(ram, 0, sizeof(ram));
	memset(more, 0, sizeof(more));
	arcClockSet(&board.clock, (uint64_t) hw.machine->hertz * arcCpuPercent / 100, TICKS);
	arcClockSet(&board.playerClock, PLAYER, TICKS);
	board.random = 0x9D14ABD7, board.clear = arcMameLike;
	buffersSet();
	eepromPower(&settings.chip, EEPROM_66_BYTES);
	arc8051Reset(&board.player);
	sidePower();
	if (hw.machine->kind != KLONDIKE) {
		qsSidePower();
	}
	e132Power(&board.cpu, &bus);
}

static void runTo(uint32_t ticks) {
	e132Run(&board.cpu, &bus, arcCycles(&board.clock, ticks));
}

static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	const struct Machine* const m = hw.machine;
	clocksSet();
	if (m->from) {
		runTo(m->from * FRAME / LINES);
	}
	board.blank = 1, board.looks = LOOKS;
	runTo(m->to * FRAME / LINES);
	board.blank = 0, board.looks = LOOKS;
	runTo(FRAME);
	unsigned const n = sideFrame(FRAME, sums);
	if (m->kind == GRADATION) {
		playerTo(FRAME);
	}
	if (m->kind != KLONDIKE) {
		qsSideFrame(FRAME, sums, n);
	}
	if (m->kind == GRADATION) {
		board.player.clock -= arcClockFrame(&board.playerClock, FRAME);
	}
	draw();
	arcSoundFinish(sums, n);
	eepromFrame(&settings.chip, FRAME / MICROSECOND);
	board.stores = board.stores > FRAME / MICROSECOND ? board.stores - FRAME / MICROSECOND : 0;
	e132Frame(&board.cpu, arcClockFrame(&board.clock, FRAME));
}

static void mode(void) {
}

const struct ArcBoard eolithBoard = { "Eolith's boards", load, unload, power, frame, mode };
