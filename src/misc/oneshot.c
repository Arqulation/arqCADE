/* Copyright (c) David Haywood, Paul Priest
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's misc/oneshot.cpp (BSD-3-Clause). */

// Promat's board of 1995: a 68000, three maps of large tiles, objects made of small ones out of the same ROMs, all in 256 colors, and a Z80 with a
// YM3812 and an MSM6295. One game has light guns.

#include "oneshot.h"
#include "../oki6295.h"
#include "../tiles.h"
#include "../ym3812.h"

#include <stdio.h>
#include <string.h>

enum {
	FRAMES = 56, BASE_HERTZ = 1512000000, TICKS_FRAME = BASE_HERTZ / FRAMES,  // whole for all its clocks but the MSM6295's
	CPU_HERTZ = 12000000, SOUND_HERTZ = 3375000, OKI_HERTZ = 1250000,
	WIDTH = 320, HEIGHT = 240, RAM = 0x8000, MAP = 0x1000, OBJECTS = 0x1000, COLORS = 0x400, SOUND_RAM = 0x800, BANK = 0x40000, GUN = 10,
};
enum Port { DSW1, DSW2, CREDITS, P1, P2, PORTS };
enum Map { MIDDLE, FRONT, BACK, MAPS };            // in the order of their RAMs
enum Kind { GUNS, FIRST, OTHER };

static struct {
	struct Arc68k cpu;
	struct ArcZ80 sound;
	struct ArcClock clock, soundClock, okiClock;
	struct Ym3812 opl;
	struct Oki6295 oki;
	uint16_t ram[RAM / 2], shades[COLORS], objects[OBJECTS / 2], maps[MAPS][MAP / 2], scroll[8];
	uint16_t gunX[2], gunY[2];                     // where the guns point, as they were at the last blank
	uint8_t soundRam[SOUND_RAM];
	uint8_t latch;                                 // one byte, which either processor writes and reads
	uint8_t shift;                                 // how much further to the right than the picture the guns see it
	uint8_t shakes[2];                             // the lowest bit across changes at each reading: a shot has to be somewhere else than the last
	uint8_t late;
	uint8_t spare[3];
} board;
static struct {
	enum Kind kind;
	const uint32_t *port[PORTS], *gun[2][2];
	struct ArcTiles large, small;
	uint16_t pens[4][256];
	struct Oki6295Rom voices;
} hw;
static struct Arc68kBus bus;
static struct ArcZ80Bus soundBus;
static struct ArcStream fm, said;

static uint64_t now(void) {
	return arcTicks(&board.clock, arc68kNow());
}

// --- The sound ---

static void fmTo(int64_t clock) {                  // (on the Z80's clock)
	ym3812To(&board.opl, clock, &fm);
}

static void fmPins(void) {
	board.sound.irq = ym3812Irq(&board.opl);
	board.sound.event = ym3812Next(&board.opl);
}

static void soundEvent(int64_t clock) {
	fmTo(clock);
	fmPins();
}

static void saidTo(uint64_t ticks) {
	oki6295To(&board.oki, &hw.voices, arcCycles(&board.okiClock, ticks), &said);
}

static uint64_t soundNow(void) {
	return arcTicks(&board.soundClock, arcZ80Now());
}

static void soundTo(uint64_t ticks) {
	arcZ80Run(&board.sound, &soundBus, arcCycles(&board.soundClock, ticks));
}

static uint8_t soundRead(uint16_t at) {
	uint8_t data;
	if (at >= 0x8000 && at < 0x8800) {
		return at == 0x8000 ? board.latch : board.soundRam[at - 0x8000];
	} else if (at == 0xE000 || at == 0xE001) {
		fmTo(arcZ80Now());
		data = ym3812Read(&board.opl, at & 1);
		fmPins();
		return data;
	} else if (at == 0xE010) {
		saidTo(soundNow());
		return oki6295Read(&board.oki);
	}
	return 0;
}

static void soundWrite(uint16_t at, uint8_t data) {
	if (at == 0x8000) {
		board.latch = data;
	} else if (at > 0x8000 && at < 0x8800) {
		board.soundRam[at - 0x8000] = data;
	} else if (at == 0xE000 || at == 0xE001) {
		fmTo(arcZ80Now());
		ym3812Write(&board.opl, at & 1, data);
		fmPins();
	} else if (at == 0xE010) {
		saidTo(soundNow());
		oki6295Write(&board.oki, &hw.voices, data);
	}
}

static uint8_t nothing(uint16_t port) {
	(void) port;
	return 0;
}

static void nowhere(uint16_t port, uint8_t data) {
	(void) port, (void) data;
}

// --- The 68000's bus ---

static uint16_t gunRead(uint32_t at) {
	unsigned const n = at >> 3 & 1;
	if (at & 0x10) {
		return board.gunY[n];
	}
	board.shakes[n] ^= 1;
	return board.gunX[n] ^ board.shakes[n];
}

static uint16_t readOther(uint32_t at, uint16_t mask) {
	static uint8_t const shifts[4] = { 35, 30, 40, 50 };
	at &= 0xFFFFFE;
	if (at - 0x0C0000 < 2 * COLORS) {
		return board.shades[(at - 0x0C0000) / 2];
	}
	switch (at) {
	case 0x190002:
		if (!(mask & 0xFF)) {
			return 0;
		}
		soundTo(now());
		return board.latch;
	case 0x190026: case 0x19002E: case 0x190036: case 0x19003E:
		return hw.kind == GUNS ? gunRead(at) : 0;
	case 0x19C020:
		board.shift = shifts[*hw.port[DSW1] >> 2 & 3];
		return (uint16_t) *hw.port[DSW1];
	case 0x19C024: return (uint16_t) *hw.port[DSW2];
	case 0x19C02C: return (uint16_t) *hw.port[CREDITS];
	case 0x19C030: return (uint16_t) *hw.port[P1];
	case 0x19C034: return (uint16_t) *hw.port[P2];
	default: return 0;
	}
}

static void writeOther(uint32_t at, uint16_t data, uint16_t mask) {
	at &= 0xFFFFFE, data &= mask;
	uint16_t* const to = at - 0x0C0000 < 2 * COLORS ? &board.shades[(at - 0x0C0000) / 2] : at - 0x188000 < 16 ? &board.scroll[(at - 0x188000) / 2] : NULL;
	if (to) {
		*to = (uint16_t) ((*to & ~mask) | data);
	} else if (at == 0x190010 && mask & 0xFF) {
		soundTo(now());
		board.latch = (uint8_t) data;
	} else if (at == 0x190018 && mask & 0xFF) {
		soundTo(now());
		saidTo(now());
		board.oki.bank = ((data & 3) ^ 3) * BANK;
	}
}

static void acknowledge(int level) {
	(void) level;
	arc68kIrq(&board.cpu, 0);
}

static void gunsLook(void) {                       // (the program adds 10 to the first one's line, and to the second one's column)
	unsigned const x[2] = { (*hw.gun[0][0] & 0xFF) * 320 / 256 + board.shift, (*hw.gun[1][0] & 0xFF) * 320 / 256 + board.shift };
	unsigned const y[2] = { (*hw.gun[0][1] & 0xFF) * 240 / 256, (*hw.gun[1][1] & 0xFF) * 240 / 256 };
	board.gunX[0] = (uint16_t) x[0], board.gunX[1] = (uint16_t) (x[1] < GUN ? 0 : x[1] - GUN);
	board.gunY[0] = (uint16_t) (y[0] < GUN ? 0 : y[0] - GUN), board.gunY[1] = (uint16_t) y[1];
}

// --- The picture ---

static enum Map shown;

static struct ArcCell cell(unsigned column, unsigned row) {
	static uint8_t const colors[MAPS] = { 2, 3, 0 };
	return (struct ArcCell) { board.maps[shown][(row * 32 + column) * 2 + 1], hw.pens[colors[shown]], false, false };
}

static void objectsDraw(struct ArcCanvas* canvas) {
	for (const uint16_t* o = board.objects; o < board.objects + OBJECTS / 2 && !(o[0] & 1); o += 4) {
		int const wide = (o[2] & 15) + 1, high = (o[3] & 15) + 1, x = (o[2] >> 7) - 8, y = (o[3] >> 7) - 6;
		for (int i = 0; i < wide * high && o[0] & 0x8000; i++) {
			arcDraw(canvas, &hw.small, o[1] + (unsigned) i, hw.pens[1], false, false, x + i % wide * 8, y + i / wide * 8);
			arcDraw(canvas, &hw.small, o[1] + (unsigned) i, hw.pens[1], false, false, x + i % wide * 8 - 0x200, y + i / wide * 8);
		}
	}
}

static void show(void) {
	enum { SPRITES = MAPS };
	static uint8_t const orders[3][4] = { { BACK, MIDDLE, SPRITES, FRONT }, { MIDDLE, FRONT, BACK, SPRITES }, { BACK, MIDDLE, FRONT, SPRITES } };
	static uint16_t dots[WIDTH * HEIGHT];
	uint32_t colors[COLORS + 1];
	struct ArcCanvas canvas = { .dots = dots, .width = WIDTH, .height = HEIGHT };
	arcCanvasStart(&canvas, COLORS);
	for (unsigned i = 0; i < 4; i++) {
		if (orders[hw.kind][i] == SPRITES) {
			objectsDraw(&canvas);
			continue;
		}
		shown = orders[hw.kind][i];
		unsigned const x = shown == MIDDLE && hw.kind == GUNS ? board.scroll[0] - 0x1F5u : 0, y = shown == MIDDLE ? board.scroll[1] : 0;
		arcMap(&canvas, &hw.large, 32, 32, x & 0x1FF, y & 0x1FF, false, false, cell);
	}
	for (unsigned i = 0; i < COLORS; i++) {
		unsigned const raw = board.shades[i], b = raw >> 10 & 31, g = raw >> 5 & 31, r = raw & 31;
		colors[i] = (r << 3 | r >> 2) << 16 | (g << 3 | g >> 2) << 8 | (b << 3 | b >> 2);
	}
	colors[COLORS] = 0;
	arcCanvasShow(&canvas, 0, 0, colors);
}

// --- Loading ---

static void clocksSet(void) {
	uint64_t const rests[3] = { board.clock.rest, board.soundClock.rest, board.okiClock.rest };
	arcClockSet(&board.clock, CPU_HERTZ, BASE_HERTZ);
	arcClockSet(&board.soundClock, SOUND_HERTZ, BASE_HERTZ);
	arcClockSet(&board.okiClock, OKI_HERTZ, (uint64_t) BASE_HERTZ * oki6295Clocks(false));
	board.clock.rest = rests[0] % board.clock.base, board.soundClock.rest = rests[1] % board.soundClock.base, board.okiClock.rest = rests[2] % board.okiClock.base;
}

static void stateLoaded(void) {
	clocksSet();
	arc68kLoaded(&board.cpu);
	arcZ80Loaded(&board.sound);
	ym3812Loaded(&board.opl);
	oki6295Loaded(&board.oki);
	board.oki.bank &= 3 * BANK;
	arcStreamLoaded(&fm);
	arcStreamLoaded(&said);
	board.shakes[0] &= 1, board.shakes[1] &= 1, board.late &= 1;
	fmPins();
}

static void unload(void) {
	arcTilesFree(&hw.large);
	arcTilesFree(&hw.small);
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "DSW1", "DSW2", "CREDITS", "P1", "P2" };
	static const char* const kinds[3] = { "oneshot", "maddonna", "komocomo" };
	const struct ArcMemory *const program = arcMemory("maincpu"), *const sound = arcMemory("audiocpu"), *const tiles = arcMemory("sprites"), *const voices = arcMemory("oki");
	uint32_t const part = tiles ? tiles->size : 0;      // an eighth, in bits
	struct ArcLayout large = { 16, 16, 8, part / 256, 256, { 0 }, { 0 }, { 0 } }, small = { 8, 8, 8, part / 64, 64, { 0 }, { 0 }, { 0 } };
	for (unsigned i = 0; i < 16; i++) {
		large.plane[i % 8] = small.plane[i % 8] = i % 8 * part;
		large.x[i] = i % 8 + i / 8 * 64, large.y[i] = i % 8 * 8 + i / 8 * 128;
		small.x[i % 8] = i % 8, small.y[i % 8] = i % 8 * 8;
	}
	memset(&hw, 0, sizeof(hw));
	bool good = false;
	for (unsigned i = 0; i < 3; i++) {
		if (!strcmp(arcGame.set->machine, kinds[i])) {
			good = true, hw.kind = (enum Kind) i;
		}
	}
	if (!good || !program || program->size < 0x40000 || !sound || sound->size < 0x8000 || !voices || voices->size < 4 * BANK || !part
			|| !arcTilesLoad(&hw.large, tiles, &large) || !arcTilesLoad(&hw.small, tiles, &small)) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	for (unsigned i = 0; i < 4 * 256; i++) {
		hw.pens[i / 256][i % 256] = i % 256 ? (uint16_t) i : ARC_CLEAR;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	if (hw.kind == GUNS) {
		hw.gun[0][0] = arcPort("LIGHT0_X"), hw.gun[0][1] = arcPort("LIGHT0_Y"), hw.gun[1][0] = arcPort("LIGHT1_X"), hw.gun[1][1] = arcPort("LIGHT1_Y");
	}
	hw.voices = (struct Oki6295Rom) { voices->data, (uint32_t) voices->size, 0 };
	arcWordsToHost(program->data, program->size);

	memset(&bus, 0, sizeof(bus));
	memset(&soundBus, 0, sizeof(soundBus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.acknowledge = acknowledge;
	arc68kMap(&bus, 0x000000, 0x03FFFF, program->data, NULL);
	arc68kMap(&bus, 0x080000, 0x087FFF, board.ram, board.ram);
	arc68kMap(&bus, 0x120000, 0x120FFF, board.objects, board.objects);
	arc68kMap(&bus, 0x180000, 0x180000 + MAPS * MAP - 1, board.maps, board.maps);
	soundBus.readOther = soundRead, soundBus.writeOther = soundWrite, soundBus.in = nothing, soundBus.out = nowhere, soundBus.event = soundEvent;
	arcZ80Map(&soundBus, 0x0000, 0x7FFF, sound->data, NULL);

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = FRAMES;
	arcOutput.soundRate = (double) SOUND_HERTZ / YM3812_SAMPLE;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { (uint8_t*) board.ram, RAM, 0x080000 };
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.maps, MAPS * MAP, 0x180000 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) board.objects, OBJECTS, 0x120000 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) board.shades, 2 * COLORS, 0x0C0000 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&fm);
	arcStreamPart(&said);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	arc68kPower(&board.cpu, &bus);
	arcZ80Power(&board.sound);
	ym3812Power(&board.opl);
	oki6295Power(&board.oki, false);
	arcStreamSet(&fm, arcOutput.soundRate, arcOutput.soundRate, 1.0);
	arcStreamSet(&said, (double) OKI_HERTZ / oki6295Clocks(false), arcOutput.soundRate, 16);
	fmPins();
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

// From one blank's start to the next
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	if (!board.late) {
		arc68kIrq(&board.cpu, 4);
	}
	board.late = 0;
	arc68kRun(&board.cpu, &bus, arcCycles(&board.clock, TICKS_FRAME));
	soundTo(TICKS_FRAME);
	show();
	if (hw.kind == GUNS) {
		gunsLook();
	}
	int64_t const passed = arcClockFrame(&board.soundClock, TICKS_FRAME);
	fmTo(passed);
	saidTo(TICKS_FRAME);
	unsigned const n = fm.count - 1;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&fm, sums, n);
	arcStreamMix(&said, sums, n);
	arcSoundFinish(sums, n);
	arc68kFrame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
	arcZ80Frame(&board.sound, passed);
	ym3812Frame(&board.opl, passed);
	oki6295Frame(&board.oki, arcClockFrame(&board.okiClock, TICKS_FRAME));
	fmPins();
}

static void mode(void) {
}

const struct ArcBoard oneshotBoard = { "Promat's board of 1995", load, unload, power, frame, mode };
