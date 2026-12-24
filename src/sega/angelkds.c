/* Copyright (c) David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's sega/angelkds.cpp (BSD-3-Clause). */

// Nasco's boards for Sega of 1986 and 1988 (X090-PC-A and -B): two Z80s, two YM2203s, and a picture in two halves, each with a map of its own and with
// its own share of the objects, behind one map of characters

#include "angelkds.h"
#include "../ppi.h"
#include "../tiles.h"
#include "../ym2203.h"
#include "segacrp2.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
	BASE_HERTZ = 12000000, CPU_HERTZ = 6000000, SOUND_HERTZ = 4000000, TICKS_FRAME = BASE_HERTZ / 60,  // (the frame's rate is MAME's guess)
	SPAN = 256, HALF = SPAN / 2, TOP = 8, HEIGHT = 240, SOUND_RATE = SOUND_HERTZ / YM2203_PSG,
	RAM = 0x2000, MAP = 0x400, OBJECT_RAM = 0x100, COLORS = 0x100, SOUND_RAM = 0x800, CODE = 0x8000, WINDOW = 0x4000, BANKS = 16, BEHIND = 0x3F,
};
enum { FIRST_OFF = 0x80, SECOND_OFF = 0x40, TEXT_OFF = 0x20 };  // of the last register
enum Port { I40, I41, I80, I81, I82, PORTS };

static struct {
	struct ArcZ80 cpu, sound;
	struct ArcClock clock, soundClock;
	struct Ym2203 opn[2];
	struct ArcPpi ppi[2];
	uint8_t ram[RAM], map[2][MAP], text[MAP], objects[OBJECT_RAM], low[COLORS], high[COLORS], spareRam[0x100], soundRam[SOUND_RAM];
	uint8_t toSound[4], fromSound[4];
	uint8_t bank[2], across[2], textBank, layers;  // the registers at F000
	uint8_t late;
	uint8_t spare[1];
} board;
static struct {
	const uint32_t* port[PORTS];
	const uint8_t* banks;
	uint8_t* opcodes;
	struct ArcTiles characters, back[2], objects;
} hw;
static struct ArcZ80Bus bus, soundBus;
static struct ArcStream fm[2], psg[2];

static uint8_t input(enum Port port) {
	return (uint8_t) *hw.port[port];
}

// --- The sound ---

static void chipsTo(int64_t clock) {
	ym2203To(&board.opn[0], clock, &fm[0], &psg[0]);
	ym2203To(&board.opn[1], clock, &fm[1], &psg[1]);
}

static void chipPins(void) {  // (the second's isn't wired)
	board.sound.irq = ym2203Irq(&board.opn[0]);
	board.sound.event = ym2203Next(&board.opn[0]);
}

static void soundEvent(int64_t now) {
	chipsTo(now);
	chipPins();
}

static void soundTo(uint64_t ticks) {
	arcZ80Run(&board.sound, &soundBus, arcCycles(&board.soundClock, ticks));
}

static uint8_t soundIn(uint16_t port) {
	port &= 0xFF;
	if ((port & 0xBE) == 0) {
		int64_t const now = arcZ80Now();
		chipsTo(now);
		uint8_t const data = ym2203Read(&board.opn[port >> 6 & 1], port & 1, now);
		chipPins();
		return data;
	}
	return (port & 0xFC) == 0x80 ? board.toSound[port & 3] : 0;
}

static void soundOut(uint16_t port, uint8_t data) {
	port &= 0xFF;
	if ((port & 0xBE) == 0) {
		int64_t const now = arcZ80Now();
		chipsTo(now);
		ym2203Write(&board.opn[port >> 6 & 1], port & 1, data, now);
		chipPins();
	} else if ((port & 0xFC) == 0x80) {
		board.fromSound[port & 3] = data;
	}
}

// --- The buses ---

static uint8_t nothing(uint16_t at) {
	(void) at;
	return 0;
}

static void nowhere(uint16_t at, uint8_t data) {
	(void) at, (void) data;
}

static void writeOther(uint16_t at, uint8_t data) {
	switch (at) {
	case 0xF000: board.bank[0] = data; break;
	case 0xF001: board.across[0] = data; break;
	case 0xF002: board.bank[1] = data; break;
	case 0xF003: board.across[1] = data; break;
	case 0xF004: board.textBank = data; break;
	case 0xF005: board.layers = data; break;
	default: break;
	}
}

static void bankSet(void) {
	arcZ80Map(&bus, 0x8000, 0xBFFF, hw.banks + (arcPpiPins(&board.ppi[0], 2, 0xFF) & (BANKS - 1)) * WINDOW, NULL);
}

static uint8_t in(uint16_t port) {
	static const enum Port ports[2][2] = { { I40, I41 }, { I80, I81 } };
	port &= 0xFF;
	unsigned const n = port >> 7, which = port & 3;
	if ((port & 0xFC) == 0x40 || (port & 0xFC) == 0x80) {
		return arcPpiRead(&board.ppi[n], which, which < 2 ? input(ports[n][which]) : n ? input(I82) : 0xFF);
	} else if ((port & 0xFC) == 0xC0) {
		soundTo(arcTicks(&board.clock, arcZ80Now()));
		return board.fromSound[which];
	}
	return 0;
}

static void out(uint16_t port, uint8_t data) {
	port &= 0xFF;
	if ((port & 0xFC) == 0x40 || (port & 0xFC) == 0x80) {
		arcPpiWrite(&board.ppi[port >> 7], port & 3, data);
		bankSet();
	} else if ((port & 0xFC) == 0xC0) {
		soundTo(arcTicks(&board.clock, arcZ80Now()));
		board.toSound[port & 3] = data;
	}
}

static void acknowledge(void) {
	board.cpu.irq = 0;
}

// --- The picture ---

static struct ArcCell back(unsigned half, unsigned column, unsigned row) {
	static const uint16_t pens[2][16] = {
		{ 0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0A, 0x0B, 0x0C, 0x0D, 0x0E, ARC_CLEAR },
		{ 0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17, 0x18, 0x19, 0x1A, 0x1B, 0x1C, 0x1D, 0x1E, ARC_CLEAR },
	};
	return (struct ArcCell) { .tile = (board.map[half][row * 32 + column] | (uint32_t) board.bank[half] << 8) % hw.back[half].count, .pens = pens[half] };
}

static struct ArcCell firstBack(unsigned column, unsigned row) {
	return back(0, column, row);
}

static struct ArcCell secondBack(unsigned column, unsigned row) {
	return back(1, column, row);
}

static struct ArcCell character(unsigned column, unsigned row) {
	static const uint16_t pens[16] = { ARC_CLEAR, 0x31, 0x32, 0x33, 0x34, 0x35, 0x36, 0x37, 0x38, 0x39, 0x3A, 0x3B, 0x3C, 0x3D, 0x3E, 0x3F };
	return (struct ArcCell) { .tile = (board.text[row * 32 + column] | (uint32_t) board.textBank << 8) % hw.characters.count, .pens = pens };
}

static void objects(struct ArcCanvas* canvas, uint8_t shown) {
	for (int n = OBJECT_RAM - 4; n >= 0; n -= 4) {
		const uint8_t* const o = board.objects + n;
		if (o[1] & shown) {
			uint16_t pens[16];
			for (unsigned i = 0; i < 15; i++) {
				pens[i] = (uint16_t) (0x20 + (o[1] & 3) * 0x40 + i);
			}
			pens[15] = ARC_CLEAR;
			int const x = o[3], y = 0xFF - o[2] - TOP;
			for (int down = y; down > -16; down -= SPAN) {  // (both ways it comes in again at the other side)
				for (int across = x; across > -16; across -= SPAN) {
					arcDraw(canvas, &hw.objects, o[0] | (o[1] & 8u) << 5, pens, o[1] & 0x10, o[1] & 0x20, across, down);
				}
			}
		}
	}
}

static void show(void) {
	static uint16_t dots[SPAN * HEIGHT];
	static struct ArcCell (*const backs[2])(unsigned column, unsigned row) = { firstBack, secondBack };
	struct ArcCanvas canvas = { .dots = dots, .width = SPAN, .height = HEIGHT };
	uint32_t colors[COLORS];
	for (unsigned i = 0; i < COLORS; i++) {
		colors[i] = (board.low[i] & 15u) * 0x110000 | (board.low[i] >> 4) * 0x1100u | (board.high[i] & 15u) * 0x11;
	}
	arcCanvasStart(&canvas, BEHIND);
	for (unsigned half = 0; half < 2; half++) {
		canvas.left = half ? HALF : 0, canvas.right = half ? SPAN : HALF;
		if (!(board.layers & (half ? SECOND_OFF : FIRST_OFF))) {
			arcMap(&canvas, &hw.back[half], 32, 32, board.across[half], TOP, false, false, backs[half]);
		}
		objects(&canvas, half ? 0x40 : 0x80);
		if (!(board.layers & TEXT_OFF)) {
			arcMap(&canvas, &hw.characters, 32, 32, 0, TOP, false, false, character);
		}
	}
	arcCanvasShow(&canvas, 0, 0, colors);
}

// --- Loading ---

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) CPU_HERTZ * arcCpuPercent / 100, board.soundClock.hertz = SOUND_HERTZ;
	board.clock.base = board.soundClock.base = BASE_HERTZ;
}

static void stateLoaded(void) {
	arcZ80Loaded(&board.cpu);
	arcZ80Loaded(&board.sound);
	board.clock.rest %= BASE_HERTZ, board.soundClock.rest %= BASE_HERTZ;
	clocksSet();
	for (unsigned i = 0; i < 2; i++) {
		ym2203Loaded(&board.opn[i]);
		arcStreamLoaded(&fm[i]);
		arcStreamLoaded(&psg[i]);
	}
	board.late &= 1;
	bankSet();
	chipPins();
}

static void unload(void) {
	arcTilesFree(&hw.characters);
	arcTilesFree(&hw.back[0]);
	arcTilesFree(&hw.back[1]);
	arcTilesFree(&hw.objects);
	free(hw.opcodes);
	memset(&hw, 0, sizeof(hw));
}

static bool tilesLoad(struct ArcTiles* to, const char* tag) {
	const struct ArcMemory* const from = arcMemory(tag);
	struct ArcLayout const layout = { 8, 8, 4, from ? from->size / 32 : 0, 256, { 0, 1, 2, 3 }, { 0, 4, 8, 12, 16, 20, 24, 28 }, { 0, 32, 64, 96, 128, 160, 192, 224 } };
	return arcTilesLoad(to, from, &layout);
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "I40", "I41", "I80", "I81", "I82" };
	const struct ArcMemory *const program = arcMemory("maincpu"), *const banks = arcMemory("banked_roms"), *const sound = arcMemory("audiocpu"), *const objects = arcMemory("sprites");
	memset(&hw, 0, sizeof(hw));
	uint32_t const half = objects ? objects->size * 4 : 0;
	struct ArcLayout large = { 16, 16, 4, half / 512, 512, { 0, 4, half, half + 4 }, { 0, 1, 2, 3, 8, 9, 10, 11, 16, 17, 18, 19, 24, 25, 26, 27 }, { 0 } };
	for (unsigned y = 0; y < 16; y++) {
		large.y[y] = y * 32;
	}
	bool fine = program && program->size >= CODE && banks && banks->size >= BANKS * WINDOW && sound && sound->size >= CODE && tilesLoad(&hw.characters, "chars")
		&& tilesLoad(&hw.back[0], "bgtiles_top") && tilesLoad(&hw.back[1], "bgtiles_bottom") && arcTilesLoad(&hw.objects, objects, &large) && hw.objects.count >= 0x200;
	if (fine && !strcmp(arcGame.set->machine, "spcpostn")) {
		hw.opcodes = malloc(CODE);
		fine = hw.opcodes && segacrp2Decrypt(5, program->data, hw.opcodes);
	}
	if (!fine) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	hw.banks = banks->data;

	memset(&bus, 0, sizeof(bus));
	bus.readOther = nothing, bus.writeOther = writeOther, bus.in = in, bus.out = out, bus.acknowledge = acknowledge;
	arcZ80Map(&bus, 0x0000, 0x7FFF, program->data, NULL);
	for (unsigned page = 0; hw.opcodes && page < CODE >> 8; page++) {
		bus.fetch[page] = hw.opcodes + (page << 8);
	}
	arcZ80Map(&bus, 0xC000, 0xDFFF, board.ram, board.ram);
	arcZ80Map(&bus, 0xE000, 0xE7FF, board.map, board.map);
	arcZ80Map(&bus, 0xE800, 0xEBFF, board.text, board.text);
	arcZ80Map(&bus, 0xEC00, 0xECFF, board.objects, board.objects);
	arcZ80Map(&bus, 0xED00, 0xEDFF, board.low, board.low);
	arcZ80Map(&bus, 0xEE00, 0xEEFF, board.high, board.high);
	arcZ80Map(&bus, 0xEF00, 0xEFFF, board.spareRam, board.spareRam);
	memset(&soundBus, 0, sizeof(soundBus));
	soundBus.readOther = nothing, soundBus.writeOther = nowhere, soundBus.in = soundIn, soundBus.out = soundOut, soundBus.event = soundEvent;
	arcZ80Map(&soundBus, 0x0000, 0x7FFF, sound->data, NULL);
	arcZ80Map(&soundBus, 0x8000, 0x87FF, board.soundRam, board.soundRam);

	arcOutput.width = SPAN, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) BASE_HERTZ / TICKS_FRAME;
	arcOutput.soundRate = SOUND_RATE;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { board.ram, sizeof(board.ram), 0xC000 };
	arcWatched[1] = (struct ArcWork) { board.map[0], MAP, 0xE000 };
	arcWatched[2] = (struct ArcWork) { board.map[1], MAP, 0xE400 };
	arcWatched[3] = (struct ArcWork) { board.text, MAP, 0xE800 };
	arcWatched[4] = (struct ArcWork) { board.objects, OBJECT_RAM, 0xEC00 };
	arcWatched[5] = (struct ArcWork) { board.low, COLORS, 0xED00 };
	arcWatched[6] = (struct ArcWork) { board.high, COLORS, 0xEE00 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	for (unsigned i = 0; i < 2; i++) {
		arcStreamPart(&fm[i]);
		arcStreamPart(&psg[i]);
	}
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	arcZ80Power(&board.cpu);
	arcZ80Power(&board.sound);
	for (unsigned i = 0; i < 2; i++) {
		ym2203Power(&board.opn[i]);
		arcStreamSet(&fm[i], (double) SOUND_HERTZ / YM2203_FM, SOUND_RATE, 0.45);
		arcStreamSet(&psg[i], SOUND_RATE, SOUND_RATE, 0.65);
		arcPpiReset(&board.ppi[i]);
	}
	bankSet();
	chipPins();
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

// From one blank's start to the next
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	clocksSet();
	board.cpu.irq |= !board.late;
	board.late = 0;
	arcZ80Run(&board.cpu, &bus, arcCycles(&board.clock, TICKS_FRAME));
	show();
	soundTo(TICKS_FRAME);
	chipsTo(arcCycles(&board.soundClock, TICKS_FRAME));
	unsigned const n = psg[0].count - 1;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	for (unsigned i = 0; i < 2; i++) {
		arcStreamMix(&fm[i], sums, n);
		arcStreamMix(&psg[i], sums, n);
	}
	arcSoundFinish(sums, n);
	arcZ80Frame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
	int64_t const sound = arcClockFrame(&board.soundClock, TICKS_FRAME);
	arcZ80Frame(&board.sound, sound);
	ym2203Frame(&board.opn[0], sound);
	ym2203Frame(&board.opn[1], sound);
}

static void mode(void) {
}

const struct ArcBoard angelkdsBoard = { "Nasco's boards for Sega", load, unload, power, frame, mode };
