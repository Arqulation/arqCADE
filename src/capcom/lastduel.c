/* Copyright (c) Bryan McPhail
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's capcom/lastduel.cpp (BSD-3-Clause). */

// Capcom's two boards of 1988 between its first ones with a 68000 and the CPS: characters, two scrolled maps of 16 x 16 tiles, some of whose dots
// are before the objects, 256 objects, and a Z80 with two YM2203s for the sound. The second board has recorded sounds too, and another order of
// its layers.

#include "lastduel.h"
#include "capsound.h"
#include "../tiles.h"

#include <stdio.h>
#include <string.h>

enum {
	BASE_HERTZ = 24000000, LINE = 3 * 512, LINES = 272, TICKS_FRAME = LINES * LINE, HERTZ = 10000000, SOUND_HERTZ = 3579545,
	WIDTH = 384, LEFT = 64, TOP = 8, HEIGHT = 240, END = TOP + HEIGHT,  // the blank starts with line END, and so does a frame
	RAM = 0x8000, LIST = 0x400, SHOWN = 0x400, TEXT = 0x1000, MAP = 0x4000, COLORS = 0x400,  // in words
	SOUND_BANK = 0x4000,
};
enum Layer { FRONT, NEAR, FAR, OBJECT, LAYERS };             // characters, the first map, the one behind it, the objects

static struct {
	struct Arc68k cpu;
	struct ArcClock clock;
	struct CapSound sound;
	uint16_t ram[RAM], objects[2 * LIST], text[TEXT], map[2][MAP], colors[COLORS];
	uint16_t shown[SHOWN];                                   // the list as last copied
	uint16_t control[8];                                     // the maps' places, each down and across, and the layers' order
	uint8_t asks, turned, soundBank, late;                   // asks: the interrupts that wait, a bit each
	uint8_t spare[4];
} board;
static struct {
	bool second;                                             // the later board
	const uint8_t* soundProgram;
	const uint32_t* port[4];
	struct ArcTiles tiles[LAYERS];
	uint16_t pens[LAYERS][16][16], behind[2][16][16], before[2][16][16];  // of the first map's two kinds of tiles: what is on each side of the objects
	uint16_t over[16][16];                                   // of the other map's, where it comes after the first
	uint32_t shades[COLORS];
	struct CapSoundWiring wiring;
} hw;
static struct Arc68kBus bus;
static uint16_t dots[HEIGHT * WIDTH];
static struct ArcCanvas canvas = { .dots = dots, .width = WIDTH, .height = HEIGHT };

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arc68kNow());
}

// --- The sound ---

static void soundBankSet(void) {
	if (hw.second) {
		capSoundMap(0x8000, 0xCFFF, hw.soundProgram + 0x8000 + board.soundBank * SOUND_BANK);
	}
}

static void soundWrite(uint16_t at, uint8_t data) {
	if (hw.second && at == 0xF00A) {
		board.soundBank = data & 1;
		soundBankSet();
	}
}

// --- The 68000 ---

static void interrupts(void) {
	unsigned level = 6;
	while (level && !(board.asks >> level & 1)) {
		level--;
	}
	arc68kIrq(&board.cpu, (int) level);
}

static void acknowledge(int level) {
	board.asks &= (uint8_t) ~(1u << level);
	interrupts();
}

static void ask(unsigned level) {
	board.asks |= (uint8_t) (1u << level);
	interrupts();
}

static void shadeSet(unsigned n) {
	unsigned const color = board.colors[n], bright = 0x10 + (color & 15);
	uint32_t shade = 0;
	for (unsigned i = 0; i < 3; i++) {
		shade = shade << 8 | (color >> (12 - 4 * i) & 15) * bright * 0x11 / 0x1F;
	}
	hw.shades[n] = shade;
}

static uint16_t readOther(uint32_t address, uint16_t mask) {
	uint32_t const at = address & 0xFFFFFF, colors = hw.second ? 0xFCC000 : 0xFD8000;
	(void) mask;
	if (at >= 0xFC4000 && at < 0xFC4008) {
		return (uint16_t) *hw.port[(at & 7) / 2];
	}
	return at >= colors && at < colors + sizeof(board.colors) ? board.colors[(at - colors) / 2] : 0;
}

static void mix(uint16_t* to, uint16_t data, uint16_t mask) {
	*to = (uint16_t) ((*to & ~mask) | (data & mask));
}

static void writeOther(uint32_t address, uint16_t data, uint16_t mask) {
	uint32_t const at = address & 0xFFFFFF, colors = hw.second ? 0xFCC000 : 0xFD8000, control = hw.second ? 0xFD0000 : 0xFC8000;
	if (at >= 0xFC4000 && at < 0xFC4004) {
		if (mask & 0xFF && at & 2) {
			capSoundTo(nowTicks());
			capSoundWrite(0, (uint8_t) data);
		} else if (mask & 0xFF) {
			board.turned = data & 1;
			arcCoinLocks(3, ~data >> 4 & 3);
		}
	} else if (at >= colors && at < colors + sizeof(board.colors)) {
		mix(&board.colors[(at - colors) / 2], data, mask);
		shadeSet((at - colors) / 2);
	} else if (at >= control && at < control + sizeof(board.control)) {
		mix(&board.control[(at - control) / 2], data, mask);
		if (at - control == 8) {
			memcpy(board.shown, board.objects + LIST, sizeof(board.shown));
		}
	}
}

static void cpuTo(uint64_t ticks) {
	arc68kRun(&board.cpu, &bus, arcCycles(&board.clock, ticks));
}

// --- The picture ---

static enum { BEHIND, BEFORE, WHOLE } pass;                  // which of the first map's dots: those on one side of the objects, or all; of the other's, BEFORE is over the first

static struct ArcCell text(unsigned column, unsigned row) {
	unsigned const word = board.text[row * 64 + column];
	return (struct ArcCell) { word & 0x7FF, hw.pens[FRONT][word >> 12], false, word & 0x800 };
}

static struct ArcCell tile(unsigned map, unsigned column, unsigned row) {
	const uint16_t* const words = board.map[map];
	unsigned const at = hw.second ? column * 32 + row : 2 * (row * 64 + column);
	unsigned const number = words[at] & 0x1FFF, look = words[hw.second ? at + 0x800 : at + 1], color = look & 15;
	unsigned const kind = look >> (hw.second ? 4 : 7) & 1;
	const uint16_t* const pens = map ? (pass == BEFORE ? hw.over : hw.pens[FAR])[color] : pass == WHOLE ? hw.pens[NEAR][color] : (pass == BEFORE ? hw.before : hw.behind)[kind][color];
	return (struct ArcCell) { number, pens, look & 0x20, look & 0x40 };
}

static struct ArcCell near(unsigned column, unsigned row) {
	return tile(0, column, row);
}

static struct ArcCell far(unsigned column, unsigned row) {
	return tile(1, column, row);
}

static void mapShow(unsigned map, int which) {
	bool const turn = board.turned;
	const uint16_t* const place = board.control + 2 * map;
	pass = which;
	arcMap(&canvas, &hw.tiles[map ? FAR : NEAR], 64, hw.second ? 32 : 64, LEFT + place[1], TOP + place[0], turn, turn, map ? far : near);
}

// which: 0, those behind the maps' other half; 1, those before it; or 2, all
static void objectsShow(unsigned which) {
	bool const turn = board.turned;
	for (int i = SHOWN - 4; i >= 0; i -= 4) {
		const uint16_t* const o = board.shown + i;
		unsigned const look = o[1];
		if (which < 2 && which == (look >> 4 & 1)) {
			continue;
		}
		int const x = o[3] & 0x1FF, high = o[2] & 0x1FF, y = high > 0x100 ? high - 0x200 : high;
		bool const flipX = look & 0x20, flipY = look & (hw.second ? 0x80 : 0x40);
		arcDraw(&canvas, &hw.tiles[OBJECT], o[0], hw.pens[OBJECT][look & 15], flipX != turn, flipY != turn, (turn ? 496 - x : x) - LEFT, (turn ? 240 - y : y) - TOP);
	}
}

static void show(void) {
	arcCanvasStart(&canvas, 0);
	if (hw.second && board.control[7] & 0x80) {
		mapShow(0, WHOLE);
		objectsShow(0);
		mapShow(0, BEFORE);
		mapShow(1, BEFORE);
		objectsShow(1);
	} else {
		mapShow(1, WHOLE);
		mapShow(0, BEHIND);
		objectsShow(hw.second ? 0 : 2);
		mapShow(0, BEFORE);
		if (hw.second) {
			objectsShow(1);
		}
	}
	arcMap(&canvas, &hw.tiles[FRONT], 64, 32, LEFT, TOP, board.turned, board.turned, text);
	arcCanvasShow(&canvas, 0, 0, hw.shades);
}

// --- The board ---

static void pensSet(void) {
	// Which dots of a tile of each kind are left out behind the objects, and before them
	static const uint16_t clear[2][2][2] = { { { 0x0001, 0xFFFF }, { 0x0F81, 0xF07F } }, { { 0x8000, 0xFFFF }, { 0xFF00, 0x80FF } } };
	for (unsigned color = 0; color < 16; color++) {
		for (unsigned dot = 0; dot < 16; dot++) {
			uint16_t const near = (uint16_t) (0x100 + color * 16 + dot);
			hw.pens[FRONT][color][dot] = dot % 4 == 3 ? ARC_CLEAR : (uint16_t) (0x300 + color * 4 + dot % 4);
			hw.pens[OBJECT][color][dot] = dot == 15 ? ARC_CLEAR : (uint16_t) (0x200 + color * 16 + dot);
			hw.pens[FAR][color][dot] = (uint16_t) (color * 16 + dot);
			hw.over[color][dot] = dot == 15 ? ARC_CLEAR : hw.pens[FAR][color][dot];
			hw.pens[NEAR][color][dot] = near;
			for (unsigned kind = 0; kind < 2; kind++) {
				hw.behind[kind][color][dot] = clear[hw.second][kind][0] >> dot & 1 ? ARC_CLEAR : near;
				hw.before[kind][color][dot] = clear[hw.second][kind][1] >> dot & 1 ? ARC_CLEAR : near;
			}
		}
	}
}

static bool tilesLoad(void) {
	const struct ArcMemory *const letters = arcMemory("gfx2"), *const far_ = arcMemory("gfx3"), *const near_ = arcMemory("gfx4"), *const objects = arcMemory("sprites");
	if (!letters || !far_ || !near_ || !objects) {
		return false;
	}
	struct ArcLayout small = { 8, 8, 2, (uint32_t) letters->size / 16, 128, { 4, 0 }, { 0 }, { 0 } };
	struct ArcLayout large = { 16, 16, 4, (uint32_t) near_->size / 128, 1024, { 12, 8, 4, 0 }, { 0 }, { 0 } };
	struct ArcLayout object = { 16, 16, 4, (uint32_t) objects->size / 128, 1024, { 16, 0, 24, 8 }, { 0 }, { 0 } };
	for (unsigned i = 0; i < 16; i++) {
		small.x[i % 8] = i % 8 / 4 * 8 + i % 4, small.y[i % 8] = i % 8 * 16;
		large.x[i] = i / 8 * 512 + i % 8 / 4 * 16 + i % 4, object.x[i] = i / 8 * 512 + i % 8;
		large.y[i] = object.y[i] = i * 32;
	}
	bool const good = arcTilesLoad(&hw.tiles[FRONT], letters, &small) && arcTilesLoad(&hw.tiles[NEAR], near_, &large) && arcTilesLoad(&hw.tiles[OBJECT], objects, &object);
	large.count = (uint32_t) far_->size / 128;
	return good && arcTilesLoad(&hw.tiles[FAR], far_, &large);
}

static void stateLoaded(void) {
	uint64_t const rest = board.clock.rest;
	arcClockSet(&board.clock, HERTZ, BASE_HERTZ);
	board.clock.rest = rest % BASE_HERTZ;
	arc68kLoaded(&board.cpu);
	capSoundLoaded();
	board.asks &= 0x74, board.turned &= 1, board.soundBank &= 1, board.late &= 1;
	soundBankSet();
	interrupts();
	for (unsigned i = 0; i < COLORS; i++) {
		shadeSet(i);
	}
}

static void unload(void) {
	for (unsigned i = 0; i < LAYERS; i++) {
		arcTilesFree(&hw.tiles[i]);
	}
	memset(&hw, 0, sizeof(hw));
}

static void soundWire(void) {
	hw.wiring = (struct CapSoundWiring) {
		.chips = CAPSOUND_OPN, .hertz = SOUND_HERTZ, .chipHertz = SOUND_HERTZ, .programEnd = hw.second ? 0x7FFF : 0xDFFF, .ram = hw.second ? 0xD000 : 0xE000,
		.latches = 1, .latch = { hw.second ? 0xF006 : 0xF800 }, .chip = { hw.second ? 0xF000 : 0xE800, hw.second ? 0xF002 : 0xF000 }, .asks = true, .fm = 0.40, .psg = 0.40,
		.write = soundWrite,
	};
	if (hw.second) {
		const struct ArcMemory* const voices = arcMemory("oki");
		hw.wiring.also = 0xF004, hw.wiring.okiHertz = 1000000, hw.wiring.oki = 0.98;
		hw.wiring.voices = (struct Oki6295Rom) { voices->data, (uint32_t) voices->size, (uint32_t) voices->size };
	}
	capSoundWire(&board.sound, &hw.wiring, hw.soundProgram, BASE_HERTZ);
}

static bool load(char* problem, size_t size) {
	static const char* const ports[2][4] = { { "P1_P2", "SYSTEM", "DSW1", "DSW2" }, { "DSW1", "DSW2", "P1_P2", "SYSTEM" } };
	const struct ArcMemory *const program = arcMemory("maincpu"), *const sound = arcMemory("audiocpu"), *const voices = arcMemory("oki");
	memset(&hw, 0, sizeof(hw));
	hw.second = !strcmp(arcGame.set->machine, "madgear");
	uint32_t const end = hw.second ? 0x80000 : 0x60000;
	bool const good = program && program->size >= end && sound && sound->size >= (hw.second ? 0x8000u + 2 * SOUND_BANK : 0xE000u)
		&& (!hw.second || (voices && voices->size >= 0x40000 && !(voices->size & (voices->size - 1))));
	if (!good || !tilesLoad()) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	hw.soundProgram = sound->data;
	for (unsigned i = 0; i < 4; i++) {
		hw.port[i] = arcPort(ports[hw.second][i]);
	}
	pensSet();
	arcWordsToHost(program->data, program->size);

	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.acknowledge = acknowledge;
	arc68kMap(&bus, 0, end - 1, program->data, NULL);
	for (uint32_t at = 0xFC0000; at < 0xFC4000; at += sizeof(board.objects)) {
		arc68kMap(&bus, at, at + sizeof(board.objects) - 1, board.objects, board.objects);
	}
	uint32_t const letters = hw.second ? 0xFC8000 : 0xFCC000;
	arc68kMap(&bus, letters, letters + sizeof(board.text) - 1, board.text, board.text);
	if (hw.second) {
		arc68kMap(&bus, 0xFD4000, 0xFD7FFF, board.map[0], board.map[0]);
		arc68kMap(&bus, 0xFD8000, 0xFDFFFF, board.map[1], board.map[1]);
		arc68kMap(&bus, 0xFF0000, 0xFFFFFF, board.ram, board.ram);
	} else {
		arc68kMap(&bus, 0xFD0000, 0xFD3FFF, board.map[0], board.map[0]);
		arc68kMap(&bus, 0xFD4000, 0xFD7FFF, board.map[1], board.map[1]);
		for (uint32_t at = 0xFE0000; at < 0x1000000; at += 0x8000) {
			arc68kMap(&bus, at, at + 0x7FFF, board.ram, board.ram);
		}
	}
	soundWire();

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) BASE_HERTZ / TICKS_FRAME;
	arcOutput.soundRate = capSoundRate();
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { (uint8_t*) board.ram, sizeof(board.ram), hw.second ? 0xFF0000 : 0xFE0000 };
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.objects, sizeof(board.objects), 0xFC0000 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) board.text, sizeof(board.text), letters };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) board.map[0], 0x4000, hw.second ? 0xFD4000 : 0xFD0000 };
	arcWatched[4] = (struct ArcWork) { (uint8_t*) board.map[1], 0x4000, hw.second ? 0xFD8000 : 0xFD4000 };
	arcWatched[5] = (struct ArcWork) { (uint8_t*) board.colors, sizeof(board.colors), hw.second ? 0xFCC000 : 0xFD8000 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	return true;
}

static void power(void) {
	memset(&board, 0, sizeof(board));
	arcClockSet(&board.clock, HERTZ, BASE_HERTZ);
	capSoundPower();
	soundBankSet();
	arc68kPower(&board.cpu, &bus);
	for (unsigned i = 0; i < COLORS; i++) {
		shadeSet(i);
	}
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

// From one blank's start to the next. The blank asks for one interrupt as it starts and for another as it ends.
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	if (!board.late) {
		ask(hw.second ? 5 : 2);
	}
	board.late = 0;
	cpuTo((LINES - HEIGHT) * LINE);
	ask(hw.second ? 6 : 4);
	cpuTo(TICKS_FRAME);
	capSoundTo(TICKS_FRAME);
	show();

	arcSoundFinish(sums, capSoundFrame(TICKS_FRAME, sums));
	arc68kFrame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
}

static void mode(void) {
}

const struct ArcBoard lastduelBoard = { "Capcom's boards before the CPS", load, unload, power, frame, mode };
