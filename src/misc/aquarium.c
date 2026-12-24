/* Copyright (c) David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's excellent/aquarium.cpp and excellent/excellent_spr.cpp (BSD-3-Clause). */

// Excellent System's board of 1996: a 68000, three maps, chains of objects, and a Z80 with a YM2151 and an MSM6295

#include "aquarium.h"
#include "../capcom/capsound.h"
#include "../tiles.h"

#include <stdio.h>
#include <string.h>

enum {
	BASE_HERTZ = 48000000, FRAMES = 60, TICKS_FRAME = BASE_HERTZ / FRAMES, CPU_HERTZ = 16000000,
	WIDTH = 320, HEIGHT = 256, LEFT = 16, TOP = 16, RAM = 0x10000, MAP = 0x1000, TEXT_RAM = 0x2000, OBJECTS = 0x1000, OBJECT = 8, COLORS = 0x800,
	SOUND_BANK = 0x8000,
};
enum Port { DSW, INPUTS, SYSTEM, PORTS };
enum Layer { NEAR, FAR, TEXT, LAYERS };
enum Scroll { ACROSS, DOWN };

static struct {
	struct CapSound sound;
	struct Arc68k cpu;
	struct ArcClock clock;
	uint16_t ram[RAM / 2], map[2][MAP / 2], text[TEXT_RAM / 2], shades[COLORS];
	uint8_t objects[OBJECTS], shown[OBJECTS];      // the objects are those of the last blank's start
	uint16_t scroll[LAYERS][2];
	uint8_t soundBank;
	uint8_t late;
	uint8_t spare[2];
} board;
static struct {
	const uint32_t* port[PORTS];
	uint32_t pending;                              // the third port's bit that says whether the sound's Z80 has yet to take the last byte
	const uint8_t* soundProgram;
	struct CapSoundWiring wiring;
	struct ArcTiles tiles[LAYERS], objects;
} hw;
static struct Arc68kBus bus;

static uint64_t now(void) {
	return arcTicks(&board.clock, arc68kNow());
}

static void soundBankSet(void) {
	capSoundMap(0x8000, 0xFFFF, hw.soundProgram + board.soundBank * SOUND_BANK);
}

static void soundWrite(uint16_t at, uint8_t data) {
	if (at == 0x108) {
		board.soundBank = (uint8_t) ((data >> 1 & 1) << 2 | (data >> 4 & 1) << 1 | (data & 1));
		soundBankSet();
	}
}

// --- The 68000's bus ---

static uint16_t readOther(uint32_t at, uint16_t mask) {
	(void) mask;
	at &= 0xFFFFFE;
	switch (at) {
	case 0xD80080: return (uint16_t) *hw.port[DSW];
	case 0xD80084: return (uint16_t) *hw.port[INPUTS];
	case 0xD80086:
		capSoundTo(now());
		return (uint16_t) ((*hw.port[SYSTEM] & ~hw.pending) | (board.sound.full ? hw.pending : 0));
	default: return at >= 0xC80000 && at < 0xC80000 + 2 * OBJECTS ? board.objects[(at - 0xC80000) / 2] : 0;
	}
}

static void writeOther(uint32_t at, uint16_t data, uint16_t mask) {
	at &= 0xFFFFFE, data &= mask;
	if (at >= 0xC80000 && at < 0xC80000 + 2 * OBJECTS) {
		board.objects[(at - 0xC80000) / 2] = mask & 0xFF ? (uint8_t) data : board.objects[(at - 0xC80000) / 2];
	} else if (at >= 0xD80014 && at < 0xD80020) {
		uint16_t* const to = &board.scroll[(at - 0xD80014) / 4][(at - 0xD80014) / 2 & 1];
		*to = (uint16_t) ((*to & ~mask) | data);
	} else if (at == 0xD8008A && mask & 0xFF) {    // (D80088: the watchdog)
		capSoundTo(now());
		capSoundWrite(0, (uint8_t) data);
	}
}

static void acknowledge(int level) {
	(void) level;
	arc68kIrq(&board.cpu, 0);
}

// --- The picture ---

static int kind;  // of a map's places: the ones that are drawn

static struct ArcCell large(enum Layer layer, unsigned column, unsigned row) {
	static uint16_t pens[32], none[32];
	const uint16_t* const at = board.map[layer] + (row * 32 + column) * 2;
	bool const drawn = (at[1] >> 5 & 1) == kind;
	for (unsigned i = 0; i < 32; i++) {
		pens[i] = i ? (uint16_t) (0x400 + (at[1] & 31) * 32 + i) : ARC_CLEAR;
		none[i] = ARC_CLEAR;
	}
	return (struct ArcCell) { at[0] & 0xFFF, drawn ? pens : none, at[1] & 0x100, at[1] & 0x200 };
}

static struct ArcCell nearCell(unsigned column, unsigned row) {
	return large(NEAR, column, row);
}

static struct ArcCell farCell(unsigned column, unsigned row) {
	return large(FAR, column, row);
}

static struct ArcCell textCell(unsigned column, unsigned row) {
	static uint16_t pens[16];
	unsigned const data = board.text[row * 64 + column];
	bool const drawn = (int) (data >> 15) == kind;
	for (unsigned i = 0; i < 16; i++) {
		pens[i] = i && drawn ? (uint16_t) (0x200 + (data >> 12) * 16 + i) : ARC_CLEAR;
	}
	return (struct ArcCell) { data & 0xFFF, pens, false, false };
}

static void map(struct ArcCanvas* c, enum Layer layer, int which) {
	unsigned const x = board.scroll[layer][ACROSS] + (unsigned) LEFT, y = board.scroll[layer][DOWN] + (unsigned) TOP;
	kind = which;
	if (layer == TEXT) {
		arcMap(c, &hw.tiles[TEXT], 64, 64, x, y, false, false, textCell);
	} else {
		arcMap(c, &hw.tiles[layer], 32, 32, x, y, false, false, layer == NEAR ? nearCell : farCell);
	}
}

// Up to eight tiles in a row, across or down. The later in the list are over the earlier.
static void objects(struct ArcCanvas* c) {
	for (const uint8_t* o = board.shown; o < board.shown + OBJECTS; o += OBJECT) {
		if (o[4] & 0x80) {
			continue;
		}
		unsigned const more = o[4] & 7;
		bool const down = o[4] & 8, flipY = o[4] & 0x10, flipX = o[4] & 0x20;
		int x = (int16_t) (o[0] | o[1] << 8), y = (int16_t) (o[2] | o[3] << 8);
		uint32_t const tile = (o[5] | (uint32_t) o[6] << 8) & 0x3FFF;
		uint16_t pens[16] = { ARC_CLEAR };
		for (unsigned i = 1; i < 16; i++) {
			pens[i] = (uint16_t) (0x300 + (o[7] & 15) * 16 + i);
		}
		y += down && flipY ? (int) more * 16 : 0, x += !down && flipX ? (int) more * 16 : 0;
		for (unsigned i = 0; i <= more; i++) {
			arcDraw(c, &hw.objects, tile + i, pens, flipX, flipY, x - LEFT, y - TOP);
			arcDraw(c, &hw.objects, tile + i, pens, flipX, flipY, x - LEFT, y + 256 - TOP);
			y += !down ? 0 : flipY ? -16 : 16, x += down ? 0 : flipX ? -16 : 16;
		}
	}
}

// Half of the maps' places are behind the objects and half before them. The objects of eight colors are behind all but the farthest.
static void show(void) {
	static uint16_t dots[3][WIDTH * HEIGHT];
	static uint32_t colors[COLORS];
	struct ArcCanvas back = { .dots = dots[0], .width = WIDTH, .height = HEIGHT }, middle = back, things = back;
	middle.dots = dots[1], things.dots = dots[2];
	arcCanvasStart(&back, 0);
	arcCanvasStart(&middle, ARC_CLEAR);
	arcCanvasStart(&things, ARC_CLEAR);
	map(&back, FAR, 0);
	map(&middle, NEAR, 0);
	map(&middle, TEXT, 1);
	map(&middle, FAR, 1);
	objects(&things);
	for (unsigned i = 0; i < WIDTH * HEIGHT; i++) {
		uint16_t const thing = dots[2][i], between = dots[1][i];
		dots[0][i] = thing != ARC_CLEAR && !(thing & 0x80 && between != ARC_CLEAR) ? thing : between != ARC_CLEAR ? between : dots[0][i];
	}
	map(&back, NEAR, 1);
	map(&back, TEXT, 0);
	for (unsigned i = 0; i < COLORS; i++) {
		unsigned const raw = board.shades[i];
		unsigned const r = (raw >> 11 & 30) | (raw >> 3 & 1), g = (raw >> 7 & 30) | (raw >> 2 & 1), b = (raw >> 3 & 30) | (raw >> 1 & 1);
		colors[i] = (r << 3 | r >> 2) << 16 | (g << 3 | g >> 2) << 8 | (b << 3 | b >> 2);
	}
	arcCanvasShow(&back, 0, 0, colors);
}

// --- Loading ---

static void clocksSet(void) {
	uint64_t const rest = board.clock.rest;
	arcClockSet(&board.clock, (uint64_t) CPU_HERTZ * arcCpuPercent / 100, BASE_HERTZ);
	board.clock.rest = rest % BASE_HERTZ;
}

static void stateLoaded(void) {
	clocksSet();
	arc68kLoaded(&board.cpu);
	capSoundLoaded();
	board.soundBank &= 7, board.late &= 1;
	soundBankSet();
}

static void unload(void) {
	for (unsigned i = 0; i < LAYERS; i++) {
		arcTilesFree(&hw.tiles[i]);
	}
	arcTilesFree(&hw.objects);
	memset(&hw, 0, sizeof(hw));
}

// The large maps' tiles have the highest bit of their dots in a ROM of its own.
static bool largeLoad(struct ArcTiles* t, const struct ArcMemory* low, const struct ArcMemory* high) {
	struct ArcLayout layout = { 16, 16, 4, 0x1000, 1024, { 0, 1, 2, 3 }, { 0 }, { 0 } };
	for (unsigned i = 0; i < 16; i++) {
		layout.x[i] = i * 4, layout.y[i] = i * 64;
	}
	if (!low || low->size < 0x80000 || !high || high->size < 0x20000 || !arcTilesLoad(t, low, &layout)) {
		return false;
	}
	for (uint32_t i = 0; i < 0x1000 * 256; i++) {
		t->dots[i] = (uint8_t) (t->dots[i] | (high->data[i / 8] >> (7 - i % 8) & 1) << 4);
	}
	return true;
}

static bool tilesLoad(void) {
	static struct ArcLayout const small = { 8, 8, 4, 0x1000, 256, { 0, 1, 2, 3 }, { 0, 4, 8, 12, 16, 20, 24, 28 }, { 0, 32, 64, 96, 128, 160, 192, 224 } };
	struct ArcLayout object = { 16, 16, 4, 0x4000, 1024, { 48, 16, 32, 0 }, { 0 }, { 0 } };
	const struct ArcMemory *const text = arcMemory("txt"), *const things = arcMemory("spritegen");
	for (unsigned i = 0; i < 16; i++) {
		object.x[i] = i, object.y[i] = i * 64;
	}
	return text && text->size >= 0x20000 && things && things->size >= 0x200000 && arcTilesLoad(&hw.tiles[TEXT], text, &small)
		&& arcTilesLoad(&hw.objects, things, &object) && largeLoad(&hw.tiles[NEAR], arcMemory("mid"), arcMemory("mid_hi"))
		&& largeLoad(&hw.tiles[FAR], arcMemory("bak"), arcMemory("bak_hi"));
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "DSW", "INPUTS", "SYSTEM" };
	const struct ArcMemory *const program = arcMemory("maincpu"), *const sound = arcMemory("audiocpu"), *const voices = arcMemory("oki");
	memset(&hw, 0, sizeof(hw));
	if (!program || program->size < 0x80000 || !sound || sound->size < 0x40000 || !voices || voices->size < 0x40000 || !tilesLoad()) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	struct ArcPortLine lines[2];
	hw.pending = arcPortLines("SYSTEM", lines, 2) ? lines[0].mask : 0;
	hw.soundProgram = sound->data;
	hw.wiring = (struct CapSoundWiring) {
		.chips = CAPSOUND_OPM, .hertz = 5333333, .chipHertz = 3579545, .programEnd = 0x3FFF, .ram = 0x7800, .latches = 1, .latch = { 0x104 }, .chip = { 0x100 },
		.ports = true, .nmi = true, .asks = true, .stereo = true, .fm = 0.45, .oki = 0.47, .also = 0x102, .okiHertz = 1056000, .taken = 0x106, .okiMirrored = true,
		.voices = { voices->data, 0x40000, 0x40000 }, .write = soundWrite,
	};
	capSoundWire(&board.sound, &hw.wiring, sound->data, BASE_HERTZ);
	arcWordsToHost(program->data, program->size);

	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.acknowledge = acknowledge;
	arc68kMap(&bus, 0x000000, 0x07FFFF, program->data, NULL);
	arc68kMap(&bus, 0xC00000, 0xC00FFF, board.map[NEAR], board.map[NEAR]);
	arc68kMap(&bus, 0xC01000, 0xC01FFF, board.map[FAR], board.map[FAR]);
	arc68kMap(&bus, 0xC02000, 0xC03FFF, board.text, board.text);
	arc68kMap(&bus, 0xD00000, 0xD00FFF, board.shades, board.shades);
	arc68kMap(&bus, 0xFF0000, 0xFFFFFF, board.ram, board.ram);

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = FRAMES;
	arcOutput.soundRate = capSoundRate();
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { (uint8_t*) board.ram, RAM, 0xFF0000 };
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.map[NEAR], MAP, 0xC00000 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) board.map[FAR], MAP, 0xC01000 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) board.text, TEXT_RAM, 0xC02000 };
	arcWatched[4] = (struct ArcWork) { (uint8_t*) board.shades, 2 * COLORS, 0xD00000 };
	arcWatched[5] = (struct ArcWork) { board.objects, OBJECTS, 0xC80000 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	capSoundPower();
	soundBankSet();
	arc68kPower(&board.cpu, &bus);
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

// From one blank's start to the next
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	clocksSet();
	if (!board.late) {
		memcpy(board.shown, board.objects, sizeof(board.shown));
		arc68kIrq(&board.cpu, 1);
	}
	board.late = 0;
	arc68kRun(&board.cpu, &bus, arcCycles(&board.clock, TICKS_FRAME));
	show();
	arcSoundFinish(sums, capSoundFrame(TICKS_FRAME, sums));
	arc68kFrame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
}

static void mode(void) {
}

const struct ArcBoard aquariumBoard = { "Excellent System's board of 1996", load, unload, power, frame, mode };
