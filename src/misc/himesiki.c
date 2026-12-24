/* Copyright (c) Uki, David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's nasco/himesiki.cpp (BSD-3-Clause). */

// Nasco's board of 1987 to 1989: a Z80, a map that scrolls both ways, 64 objects and, on a board of its own that only one game has, 24 larger ones behind
// them. A second Z80 has a YM2203.

#include "himesiki.h"
#include "../ppi.h"
#include "../tiles.h"
#include "../ym2203.h"

#include <stdio.h>
#include <string.h>

enum {
	BASE_HERTZ = 24000000, FRAMES = 60, TICKS_FRAME = BASE_HERTZ / FRAMES, CPU_HERTZ = 8000000, SOUND_HERTZ = 4000000, FM_HERTZ = 2000000,
	WIDTH = 256, HEIGHT = 192, RAM = 0x2000, OBJECTS = 0x800, SHADES = 0x800, MAP = 0x1000, SOUND_RAM = 0x800, COLORS = 0x400, BANK = 0x4000, LARGE = 0x100,
};
enum Port { P1, P2, OTHERS, DSW1, DSW2, PORTS };
enum { TURNED = 0x10 };                                // of the second port chip's port C, whose bits 2 and 3 are the program's bank

static struct {
	struct ArcZ80 cpu, sound;
	struct ArcClock clock, soundClock, fmClock;
	struct Ym2203 opn;
	struct ArcPpi ppi[2];
	uint8_t ram[RAM], objects[OBJECTS], shades[SHADES], map[MAP], soundRam[SOUND_RAM];
	uint8_t scroll[3];                             // down, across (the upper byte first)
	uint8_t command, late;
	uint8_t spare[3];
} board;
static struct {
	const uint32_t* port[PORTS];
	const uint8_t* banks;
	struct ArcTiles tiles, objects, large;
} hw;
static struct ArcZ80Bus bus, soundBus;
static struct ArcStream fm, psg;

// --- The sound ---

static void chipTo(uint64_t ticks) {
	ym2203To(&board.opn, arcCycles(&board.fmClock, ticks), &fm, &psg);
}

static void chipPins(void) {
	int64_t const next = ym2203Next(&board.opn);
	board.sound.irq = ym2203Irq(&board.opn);
	board.sound.event = next == INT64_MAX ? next : arcCycleFrom(&board.soundClock, (int64_t) arcTicks(&board.fmClock, next));
}

static uint64_t soundNow(void) {
	return arcTicks(&board.soundClock, arcZ80Now());
}

static void soundEvent(int64_t clock) {
	chipTo(arcTicks(&board.soundClock, clock));
	chipPins();
}

static void soundTo(uint64_t ticks) {
	arcZ80Run(&board.sound, &soundBus, arcCycles(&board.soundClock, ticks));
}

static uint8_t nowhereRead(uint16_t at) {
	(void) at;
	return 0;
}

static void nowhere(uint16_t at, uint8_t data) {
	(void) at, (void) data;
}

static uint8_t soundIn(uint16_t port) {
	port &= 0xFF;
	if (port < 2) {
		uint64_t const now = soundNow();
		chipTo(now);
		uint8_t const data = ym2203Read(&board.opn, port, arcCycles(&board.fmClock, now));
		chipPins();
		return data;
	}
	return port == 4 ? board.command : 0;
}

static void soundOut(uint16_t port, uint8_t data) {
	port &= 0xFF;
	if (port < 2) {
		uint64_t const now = soundNow();
		chipTo(now);
		ym2203Write(&board.opn, port, data, arcCycles(&board.fmClock, now));
		chipPins();
	}
}

// --- The main bus ---

static uint8_t lines(void) {
	return arcPpiPins(&board.ppi[1], 2, 0xFF);
}

static void bankSet(void) {
	arcZ80Map(&bus, 0xC000, 0xFFFF, hw.banks + (lines() >> 2 & 3) * BANK, NULL);
}

static uint8_t in(uint16_t port) {
	port &= 0xFF;
	if (port >= 8) {
		return 0;
	}
	unsigned const n = port >> 2, which = port & 3;
	return arcPpiRead(&board.ppi[n], which, n && which >= 2 ? 0xFF : which < 3 ? (uint8_t) *hw.port[n * DSW1 + which] : 0xFF);
}

static void out(uint16_t port, uint8_t data) {
	port &= 0xFF;
	if (port < 8) {
		arcPpiWrite(&board.ppi[port >> 2], port & 3, data);
		bankSet();
	} else if (port < 0x0B) {
		board.scroll[port - 8] = data;
	} else if (port == 0x0B) {
		soundTo(arcTicks(&board.clock, arcZ80Now()));
		board.command = data;
		board.sound.nmi = 1;
	}
}

static void acknowledge(void) {
	board.cpu.irq = 0;
}

// --- The picture ---

static const uint16_t* pensOf(unsigned color) {
	static uint16_t pens[16];
	for (unsigned i = 0; i < 16; i++) {
		pens[i] = i == 15 ? ARC_CLEAR : (uint16_t) (0x200 + color * 16 + i);
	}
	return pens;
}

static struct ArcCell cell(unsigned column, unsigned row) {
	static uint16_t pens[16];
	const uint8_t* const at = board.map + (row * 64 + column) * 2;
	for (unsigned i = 0; i < 16; i++) {
		pens[i] = (uint16_t) ((at[1] >> 4) * 16 + i);
	}
	return (struct ArcCell) { at[0] | (at[1] & 15u) << 8, pens, false, false };
}

static void show(void) {
	static uint16_t dots[WIDTH * HEIGHT];
	uint32_t colors[COLORS];
	struct ArcCanvas canvas = { .dots = dots, .width = WIDTH, .height = HEIGHT };
	bool const turned = lines() & TURNED;
	arcCanvasStart(&canvas, 0);
	arcMap(&canvas, &hw.tiles, 64, 32, board.scroll[1] << 8 | board.scroll[2], board.scroll[0] + (turned ? 64u : 0), turned, turned, cell);
	for (unsigned i = 0; hw.large.dots && i < 0x60; i += 4) {
		const uint8_t* const o = board.objects + LARGE + i;
		int x = o[3] | (o[1] & 8) << 5, y;
		x -= x > 0x1E0 ? 0x200 : 0;
		if (turned) {
			x = 224 - x, y = (o[2] - 31) & 0xFF;
		} else {
			y = 257 - o[2], y -= y > 0xC0 ? 0x100 : 0;
		}
		arcDraw(&canvas, &hw.large, o[0] | (o[1] & 3u) << 8, pensOf(o[1] >> 4), !(o[1] & 4) == turned, turned, x, y);
	}
	for (unsigned i = 0; i < 0x100; i += 4) {
		const uint8_t* const o = board.objects + i;
		int x = o[3] | (o[1] & 8) << 5, y = turned ? o[2] - 15 : 257 - o[2];
		if (!(o[0] | o[1] | o[2] | o[3])) {
			continue;                              // one that isn't used would be a character in the corner
		}
		x -= x > 0x1E0 ? 0x200 : 0;
		x = turned ? 240 - x : x, y &= 0xFF, y -= y > 0xF0 ? 0x100 : 0;
		arcDraw(&canvas, &hw.objects, o[0] | (o[1] & 7u) << 8, pensOf(o[1] >> 4), turned, turned, x, y);
	}
	for (unsigned i = 0; i < COLORS; i++) {
		unsigned const raw = board.shades[2 * i] | (unsigned) board.shades[2 * i + 1] << 8, r = raw >> 10 & 31, g = raw >> 5 & 31, b = raw & 31;
		colors[i] = (r << 3 | r >> 2) << 16 | (g << 3 | g >> 2) << 8 | (b << 3 | b >> 2);
	}
	arcCanvasShow(&canvas, 0, 0, colors);
}

// --- Loading ---

static void clocksSet(uint64_t rest, uint64_t soundRest, uint64_t fmRest) {
	arcClockSet(&board.clock, CPU_HERTZ, BASE_HERTZ);
	arcClockSet(&board.soundClock, SOUND_HERTZ, BASE_HERTZ);
	arcClockSet(&board.fmClock, FM_HERTZ, BASE_HERTZ);
	board.clock.rest = rest % BASE_HERTZ, board.soundClock.rest = soundRest % BASE_HERTZ, board.fmClock.rest = fmRest % BASE_HERTZ;
}

static void stateLoaded(void) {
	clocksSet(board.clock.rest, board.soundClock.rest, board.fmClock.rest);
	arcZ80Loaded(&board.cpu);
	arcZ80Loaded(&board.sound);
	ym2203Loaded(&board.opn);
	arcStreamLoaded(&fm);
	arcStreamLoaded(&psg);
	board.late &= 1;
	bankSet();
}

static void unload(void) {
	arcTilesFree(&hw.tiles);
	arcTilesFree(&hw.objects);
	arcTilesFree(&hw.large);
	memset(&hw, 0, sizeof(hw));
}

static struct ArcLayout packed(unsigned edge, const struct ArcMemory* m) {
	struct ArcLayout l = { (uint8_t) edge, (uint8_t) edge, 4, 0, edge * edge * 4, { 0, 1, 2, 3 }, { 0 }, { 0 } };
	l.count = m ? m->size * 8 / l.step : 0;
	for (unsigned i = 0; i < edge; i++) {
		l.x[i] = (i ^ 1) * 4, l.y[i] = i * edge * 4;
	}
	return l;
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "1P", "2P", "OTHERS", "DSW1", "DSW2" };
	const struct ArcMemory *const program = arcMemory("maincpu"), *const banks = arcMemory("banks"), *const sound = arcMemory("sub");
	const struct ArcMemory *const tiles = arcMemory("bgtiles"), *const objects = arcMemory("sprites"), *const large = arcMemory("spr_p103a");
	struct ArcLayout const small = packed(8, tiles), middle = packed(16, objects), big = packed(32, large);
	memset(&hw, 0, sizeof(hw));
	if (!program || program->size < 0x8000 || !banks || banks->size < 4 * BANK || !sound || sound->size < 0x8000 || !arcTilesLoad(&hw.tiles, tiles, &small)
			|| !arcTilesLoad(&hw.objects, objects, &middle) || (big.count && !arcTilesLoad(&hw.large, large, &big))) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	hw.banks = banks->data;

	memset(&bus, 0, sizeof(bus));
	bus.readOther = nowhereRead, bus.writeOther = nowhere, bus.in = in, bus.out = out, bus.acknowledge = acknowledge;
	arcZ80Map(&bus, 0x0000, 0x7FFF, program->data, NULL);
	arcZ80Map(&bus, 0x8000, 0x9FFF, board.ram, board.ram);
	arcZ80Map(&bus, 0xA000, 0xA7FF, board.objects, board.objects);
	arcZ80Map(&bus, 0xA800, 0xAFFF, board.shades, board.shades);
	arcZ80Map(&bus, 0xB000, 0xBFFF, board.map, board.map);
	memset(&soundBus, 0, sizeof(soundBus));
	soundBus.readOther = nowhereRead, soundBus.writeOther = nowhere, soundBus.in = soundIn, soundBus.out = soundOut, soundBus.event = soundEvent;
	arcZ80Map(&soundBus, 0x0000, 0x7FFF, sound->data, NULL);
	arcZ80Map(&soundBus, 0xF800, 0xFFFF, board.soundRam, board.soundRam);

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = FRAMES;
	arcOutput.soundRate = (double) FM_HERTZ / YM2203_PSG;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { board.ram, RAM, 0x8000 };
	arcWatched[1] = (struct ArcWork) { board.objects, OBJECTS, 0xA000 };
	arcWatched[2] = (struct ArcWork) { board.shades, SHADES, 0xA800 };
	arcWatched[3] = (struct ArcWork) { board.map, MAP, 0xB000 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&fm);
	arcStreamPart(&psg);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet(0, 0, 0);
	arcZ80Power(&board.cpu);
	arcZ80Power(&board.sound);
	ym2203Power(&board.opn);
	arcStreamSet(&fm, (double) FM_HERTZ / YM2203_FM, arcOutput.soundRate, 0.50);
	arcStreamSet(&psg, arcOutput.soundRate, arcOutput.soundRate, 0.10);
	arcPpiReset(&board.ppi[0]);
	arcPpiReset(&board.ppi[1]);
	bankSet();
	chipPins();
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

// From one blank's start to the next
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	board.cpu.irq |= !board.late;
	board.late = 0;
	arcZ80Run(&board.cpu, &bus, arcCycles(&board.clock, TICKS_FRAME));
	show();
	soundTo(TICKS_FRAME);
	chipTo(TICKS_FRAME);
	unsigned const n = psg.count - 1;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&fm, sums, n);
	arcStreamMix(&psg, sums, n);
	arcSoundFinish(sums, n);
	arcZ80Frame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
	arcZ80Frame(&board.sound, arcClockFrame(&board.soundClock, TICKS_FRAME));
	ym2203Frame(&board.opn, arcClockFrame(&board.fmClock, TICKS_FRAME));
	chipPins();
}

static void mode(void) {
}

const struct ArcBoard himesikiBoard = { "Nasco's board of 1987", load, unload, power, frame, mode };
