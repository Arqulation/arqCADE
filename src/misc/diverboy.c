/* Copyright (c) David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's edevices/diverboy.cpp (BSD-3-Clause). */

// Electronic Devices' board of 1991 and 1992 that draws everything with objects: a 68000 and a list of 2,048 of them, and a Z80 with an MSM6295

#include "diverboy.h"
#include "../oki6295.h"
#include "../tiles.h"

#include <stdio.h>
#include <string.h>

enum {
	FRAMES = 60, BASE = 12000000, TICKS_FRAME = BASE / FRAMES, CPU_HERTZ = 12000000, SOUND_HERTZ = 4000000, OKI_HERTZ = 1320000, MIX_HERTZ = 48000,
	LEFT = 4, TOP = 16, WIDTH = 318, HEIGHT = 240, RAM = 0x10000, OBJECTS = 0x400, OBJECT = 8, COLORS = 0x400, SOUND_RAM = 0x800,
};
enum Port { P1_P2, DSW, COINS, PORTS };

static struct {
	struct Arc68k cpu;
	struct ArcZ80 sound;
	struct ArcClock clock, soundClock, okiClock;
	struct Oki6295 oki;
	uint16_t ram[RAM / 2], objects[OBJECTS * OBJECT], colors[COLORS], more[0x1000 / 2];
	uint8_t soundRam[SOUND_RAM];
	uint8_t latch;
	uint8_t odd;                                   // some objects are only seen in every second picture
	uint8_t late;
	uint8_t spare[5];
} board;
static struct {
	bool copy;                                     // the other game's map of addresses
	const uint32_t* port[PORTS];
	struct ArcTiles tiles[2];
	struct Oki6295Rom voice;
	uint32_t shades[COLORS];
} hw;
static struct Arc68kBus bus;
static struct ArcZ80Bus soundBus;
static struct ArcStream said;

// --- The sound ---

static void saidTo(uint64_t ticks) {
	oki6295To(&board.oki, &hw.voice, arcCycles(&board.okiClock, ticks), &said);
}

static uint64_t soundNow(void) {
	return arcTicks(&board.soundClock, arcZ80Now());
}

static uint8_t soundRead(uint16_t at) {
	if (at == 0xA000) {
		board.sound.irq = 0;
		return board.latch;
	} else if (at == 0x9800) {
		saidTo(soundNow());
		return oki6295Read(&board.oki);
	}
	return 0;
}

static void soundWrite(uint16_t at, uint8_t data) {
	if (at == 0x9000) {
		saidTo(soundNow());
		board.oki.bank = (data & 3u) * 0x40000;
	} else if (at == 0x9800) {
		saidTo(soundNow());
		oki6295Write(&board.oki, &hw.voice, data);
	}
}

static uint8_t nothing(uint16_t port) {
	(void) port;
	return 0;
}

static void nowhere(uint16_t port, uint8_t data) {
	(void) port, (void) data;
}

static void soundTo(uint64_t ticks) {
	arcZ80Run(&board.sound, &soundBus, arcCycles(&board.soundClock, ticks));
}

// --- The 68000's bus ---

static uint16_t readOther(uint32_t at, uint16_t mask) {
	(void) mask;
	switch (at & 0xFFFFFE) {
	case 0x180000: return (uint16_t) *hw.port[P1_P2];
	case 0x180002: return (uint16_t) *hw.port[DSW];
	case 0x180008: return (uint16_t) *hw.port[COINS];
	default: return 0;
	}
}

static void writeOther(uint32_t at, uint16_t data, uint16_t mask) {
	at &= 0xFFFFFE, data &= mask;
	if (at == 0x100000 && mask & 0xFF) {
		soundTo(arcTicks(&board.clock, arc68kNow()));
		board.latch = (uint8_t) data, board.sound.irq = 1;
	} else if (at >= 0x140000 && at < 0x140800) {
		uint16_t* const to = &board.colors[(at & 0x7FE) / 2];
		*to = (uint16_t) ((*to & ~mask) | data);
	}
}

static void acknowledge(int level) {
	(void) level;
	arc68kIrq(&board.cpu, 0);
}

// --- The picture ---

static void show(void) {
	static uint16_t dots[WIDTH * HEIGHT];
	struct ArcCanvas canvas = { .dots = dots, .width = WIDTH, .height = HEIGHT };
	arcCanvasStart(&canvas, 0);
	for (unsigned n = 0; n < OBJECTS; n++) {
		const uint16_t* const o = board.objects + n * OBJECT;
		const struct ArcTiles* const tiles = &hw.tiles[o[1] >> 1 & 1];
		if (o[1] & 0x1000 && !board.odd) {
			continue;
		}
		uint16_t pens[16];
		for (unsigned i = 0; i < 16; i++) {
			pens[i] = (uint16_t) ((((o[1] >> 4 & 15) | (o[1] & 12) << 2) * 16 + i) & (COLORS - 1));
		}
		pens[0] = o[1] & 8 ? pens[0] : ARC_CLEAR;
		arcDraw(&canvas, tiles, o[3] % tiles->count, pens, false, false, (int16_t) o[0] - LEFT, (int16_t) (0x100 - o[4]) - TOP);
	}
	for (unsigned i = 0; i < COLORS; i++) {
		unsigned const c = board.colors[i];
		hw.shades[i] = (c & 15u) * 0x110000 | (c >> 4 & 15u) * 0x1100 | (c >> 8 & 15u) * 0x11;
	}
	arcCanvasShow(&canvas, 0, 0, hw.shades);
	for (unsigned y = 0; y < HEIGHT && !arcMameLike; y++) {  // (the cabinet's screen is seen in a mirror)
		uint32_t* const line = arcPicture + y * WIDTH;
		for (unsigned x = 0; x < WIDTH / 2; x++) {
			uint32_t const dot = line[x];
			line[x] = line[WIDTH - 1 - x], line[WIDTH - 1 - x] = dot;
		}
	}
}

// --- Loading ---

static void clocksSet(void) {
	uint64_t const rests[3] = { board.clock.rest, board.soundClock.rest, board.okiClock.rest };
	arcClockSet(&board.clock, (uint64_t) CPU_HERTZ * arcCpuPercent / 100, BASE);
	arcClockSet(&board.soundClock, SOUND_HERTZ, BASE);
	arcClockSet(&board.okiClock, OKI_HERTZ, (uint64_t) BASE * oki6295Clocks(true));
	board.clock.rest = rests[0] % BASE, board.soundClock.rest = rests[1] % BASE, board.okiClock.rest = rests[2] % board.okiClock.base;
}

static void stateLoaded(void) {
	clocksSet();
	arc68kLoaded(&board.cpu);
	arcZ80Loaded(&board.sound);
	oki6295Loaded(&board.oki);
	arcStreamLoaded(&said);
	board.oki.bank &= 0xC0000, board.odd &= 1, board.late &= 1;
}

static void unload(void) {
	arcTilesFree(&hw.tiles[0]);
	arcTilesFree(&hw.tiles[1]);
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	const struct ArcMemory *const program = arcMemory("maincpu"), *const sound = arcMemory("audiocpu"), *const voice = arcMemory("oki");
	const struct ArcMemory *const first = arcMemory("gfx1"), *const second = arcMemory("gfx2");
	struct ArcLayout layout = { 16, 16, 4, 0, 1024, { 0, 1, 2, 3 }, { 0 }, { 0 } };
	memset(&hw, 0, sizeof(hw));
	hw.copy = !strcmp(arcGame.set->machine, "tumblebed");
	for (unsigned i = 0; i < 16; i++) {
		layout.x[i] = (i ^ 1) * 4, layout.y[i] = i * 64;
	}
	bool good = program && program->size >= (hw.copy ? 0x80000 : 0x40000) && sound && sound->size >= 0x8000 && voice && voice->size >= 0x100000 && first && second;
	for (unsigned i = 0; good && i < 2; i++) {
		layout.count = (i ? second : first)->size / 128;
		good = arcTilesLoad(&hw.tiles[i], i ? second : first, &layout);
	}
	if (!good) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	hw.port[P1_P2] = arcPort("P1_P2"), hw.port[DSW] = arcPort("DSW"), hw.port[COINS] = arcPort("COINS");
	hw.voice = (struct Oki6295Rom) { voice->data, 0x100000, 0 };

	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.acknowledge = acknowledge;
	arcWordsToHost(program->data, program->size);
	arc68kMap(&bus, 0x000000, hw.copy ? 0x07FFFF : 0x03FFFF, program->data, NULL);
	arc68kMap(&bus, 0x080000, 0x083FFF, board.objects, board.objects);
	if (hw.copy) {
		arc68kMap(&bus, 0x120000, 0x123FFF, board.ram, board.ram);
		arc68kMap(&bus, 0x1A0000, 0x1A0FFF, board.more, board.more);
	} else {
		arc68kMap(&bus, 0x040000, 0x04FFFF, board.ram, board.ram);
	}
	memset(&soundBus, 0, sizeof(soundBus));
	soundBus.readOther = soundRead, soundBus.writeOther = soundWrite, soundBus.in = nothing, soundBus.out = nowhere;
	arcZ80Map(&soundBus, 0x0000, 0x7FFF, sound->data, NULL);
	arcZ80Map(&soundBus, 0x8000, 0x87FF, board.soundRam, board.soundRam);

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = FRAMES;
	arcOutput.soundRate = MIX_HERTZ;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { (uint8_t*) board.ram, sizeof(board.ram), hw.copy ? 0x120000 : 0x040000 };
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.objects, sizeof(board.objects), 0x080000 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) board.colors, sizeof(board.colors), 0x140000 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&said);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	arc68kPower(&board.cpu, &bus);
	arcZ80Power(&board.sound);
	oki6295Power(&board.oki, true);
	arcStreamSet(&said, (double) OKI_HERTZ / oki6295Clocks(true), MIX_HERTZ, 0.50 * 16);
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

// From one blank's start to the next
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	clocksSet();
	if (!board.late) {
		arc68kIrq(&board.cpu, 6);
	}
	board.late = 0;
	arc68kRun(&board.cpu, &bus, arcCycles(&board.clock, TICKS_FRAME));
	board.odd ^= 1;
	show();
	soundTo(TICKS_FRAME);
	saidTo(TICKS_FRAME);
	memset(sums, 0, sizeof(sums));
	arcStreamMix(&said, sums, MIX_HERTZ / FRAMES);
	arcSoundFinish(sums, MIX_HERTZ / FRAMES);
	arc68kFrame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
	arcZ80Frame(&board.sound, arcClockFrame(&board.soundClock, TICKS_FRAME));
	oki6295Frame(&board.oki, arcClockFrame(&board.okiClock, TICKS_FRAME));
}

static void mode(void) {
}

const struct ArcBoard diverboyBoard = { "Electronic Devices' board of objects", load, unload, power, frame, mode };
