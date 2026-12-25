/* Copyright (c) MAMEdev
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's gaelco/xorworld_ms.cpp (BSD-3-Clause). */

// Gaelco's modular system, a cabinet's worth of plug-in cards, as one game of 1990 has it: a 68000, three maps, 256 objects, and a Z80 with a YM3812
// and an MSM5205 that is fed a byte at a time.

#include "xorwldms.h"
#include "../dac.h"
#include "../msm5205.h"
#include "../tiles.h"
#include "../ym3812.h"

#include <stdio.h>
#include <string.h>

enum {
	TICKS_FRAME = 1200000, FRAMES = 60, CPU_HERTZ = 10000000, SOUND_HERTZ = 4000000,
	STROKE = SOUND_HERTZ / 2500, VCK = SOUND_HERTZ / 8000,  // the Z80's cycles between its regular NMIs, and between the voice's nibbles
	CAPTURE = 63,                                          // six of the MSM5205's own clocks
	WIDTH = 256, HEIGHT = 240, COLORS = 1024,
	PROGRAM = 0x20000, RAM = 0x8000, MAP = 0x1000, OBJECTS = 0x400, SCROLLS = 8, SOUND_RAM = 0x800,  // words, but for the program and the last
	LEFT = 128,                                            // where the screen begins on each map
	NOT_SHOWN = 0xF8,
};
enum { IN0, IN1, DSW1, DSW2, PORTS };
enum { MIDDLE_X, MIDDLE_Y, OBJECTS_X, OBJECTS_Y, FRONT_X, FRONT_Y, BACK_X, BACK_Y };

static struct {
	struct Arc68k cpu;
	struct ArcZ80 sound;
	struct ArcClock clock, soundClock;
	struct Ym3812 opl;
	struct ArcDac dac;
	struct Msm5205 msm;
	uint16_t ram[RAM], front[MAP], middle[MAP], back[MAP], objects[OBJECTS], shades[COLORS], scrolls[SCROLLS];
	uint8_t soundRam[SOUND_RAM];
	int64_t stroke, vck;                                   // when the next NMI and the next nibble are due
	uint8_t command, voice, quiet;                         // the byte for the Z80; the voice's; it is in reset
	uint8_t late;
} board;
static struct {
	const uint32_t* port[PORTS];
	struct ArcTiles front, middle, back, objects;
} hw;
static struct Arc68kBus bus;
static struct ArcZ80Bus soundBus;
static struct ArcStream fm, said;

// --- The sound ---

static void fmTo(int64_t cycle) {
	ym3812To(&board.opl, cycle, &fm);
}

static void soundTo(uint64_t ticks) {
	arcZ80Run(&board.sound, &soundBus, arcCycles(&board.soundClock, ticks));
}

static void eventNext(void) {
	board.sound.event = board.stroke < board.vck ? board.stroke : board.vck;
}

static void soundEvent(int64_t now) {
	if (board.vck <= now) {
		arcDacTo(&board.dac, YM3812_SAMPLE, now, &said);
		int level = 0;
		if (board.quiet) {
			msm5205Reset(&board.msm);
		} else {
			level = msm5205Next(&board.msm, board.voice >> 4) * 8;
		}
		board.voice = (uint8_t) (board.voice << 4);
		arcDacLevels(&board.dac, (int16_t) level, (int16_t) level);
		board.vck += VCK;
	}
	if (board.stroke <= now) {
		board.sound.nmi = 1;
		board.stroke += STROKE;
	}
	eventNext();
}

static uint8_t soundRead(uint16_t at) {
	if (at == 0xF800) {
		board.sound.irq = 0;
		return board.command;
	} else if ((at & 0xFFFE) == 0xE800) {
		fmTo(arcZ80Now());
		return ym3812Read(&board.opl, at & 1);
	}
	return 0;
}

static void soundWrite(uint16_t at, uint8_t data) {
	if (at == 0xE000) {
		board.quiet = data >> 7;
	} else if (at == 0xE400) {
		board.voice = data;
	} else if ((at & 0xFFFE) == 0xE800) {
		fmTo(arcZ80Now());
		ym3812Write(&board.opl, at & 1, data);
	}
}

static uint8_t nothing(uint16_t at) {
	(void) at;
	return 0;
}

static void nowhere(uint16_t at, uint8_t data) {
	(void) at, (void) data;
}

// --- The 68000's bus ---

// The memories shorter than a page of the bus: a word of theirs, or NULL
static uint16_t* shortWord(uint32_t at) {
	at &= 0xFFFFFE;
	return (at & 0xFFFFF0) == 0x0C0000 ? &board.scrolls[at >> 1 & 7] : (at & 0xFFF800) == 0x100000 ? &board.objects[at >> 1 & (OBJECTS - 1)]
		: (at & 0xFFF800) == 0x200000 ? &board.shades[at >> 1 & (COLORS - 1)] : NULL;
}

static uint16_t readOther(uint32_t at, uint16_t mask) {
	const uint16_t* const from = shortWord(at);
	(void) mask;
	switch (at & 0xFFFFFE) {
	case 0x400000: return (uint16_t) *hw.port[IN0];
	case 0x400002: return (uint16_t) *hw.port[IN1];
	case 0x400006: return (uint16_t) *hw.port[DSW1];
	case 0x400008: return (uint16_t) *hw.port[DSW2];
	default: return from ? *from : 0;
	}
}

static void writeOther(uint32_t at, uint16_t data, uint16_t mask) {
	uint16_t* const to = shortWord(at);
	if (to) {
		*to = (uint16_t) ((*to & ~mask) | (data & mask));
	} else if ((at & 0xFFFFFE) == 0x40000E && mask & 0xFF00) {
		soundTo(arcTicks(&board.clock, arc68kNow()));
		board.command = (uint8_t) (data >> 8), board.sound.irq = 1;
	}
}

static void acknowledge(int level) {
	(void) level;
	arc68kIrq(&board.cpu, 0);
}

// --- The picture ---

static struct ArcCell cellOf(const uint16_t* map, unsigned column, unsigned row, int clear) {
	static uint16_t pens[16];
	const uint16_t* const from = map + (row * 64 + column) * 2;
	for (int i = 0; i < 16; i++) {
		pens[i] = i == clear ? ARC_CLEAR : (uint16_t) ((from[1] & 31) << 4 | i);
	}
	return (struct ArcCell) { from[0], pens, false, false };
}

static struct ArcCell frontCell(unsigned column, unsigned row) {
	return cellOf(board.front, column, row, 0);
}

static struct ArcCell middleCell(unsigned column, unsigned row) {
	return cellOf(board.middle, column, row, 0);
}

static struct ArcCell backCell(unsigned column, unsigned row) {
	return cellOf(board.back, column, row, -1);
}

static void objectsDraw(struct ArcCanvas* canvas) {
	int const right = (int) ((board.scrolls[OBJECTS_X] & 0xFFF) ^ 0x800) - 0x800 + LEFT + 16;
	for (int i = OBJECTS / 2 - 2; i >= 0; i -= 2) {
		const uint16_t* const o = board.objects + i;
		unsigned const more = o[OBJECTS / 2];
		uint16_t pens[16];
		if ((o[0] & 0xFF) == NOT_SHOWN) {
			continue;
		}
		for (unsigned pen = 0; pen < 16; pen++) {
			pens[pen] = pen == 15 ? ARC_CLEAR : (uint16_t) (0x200 | (more >> 8 & 15) << 4 | pen);
		}
		int const x = (o[1] >> 8) | (more & 0x8000 ? 0x100 : 0), y = (0xFF - (o[0] & 0xFF)) | (more & 0x4000 ? 0x100 : 0);
		arcDraw(canvas, &hw.objects, o[0] >> 8 | (o[1] & 0x3Fu) << 8, pens, o[1] & 0x40, o[1] & 0x80, x - right, y - 16);
	}
}

static void show(void) {
	static uint16_t dots[WIDTH * HEIGHT];
	uint32_t colors[COLORS];
	struct ArcCanvas canvas = { .dots = dots, .width = WIDTH, .height = HEIGHT };
	const uint16_t* const s = board.scrolls;
	arcCanvasStart(&canvas, 0);
	arcMap(&canvas, &hw.back, 64, 32, LEFT - s[BACK_X], -s[BACK_Y], false, false, backCell);
	arcMap(&canvas, &hw.middle, 64, 32, LEFT - s[MIDDLE_X], -s[MIDDLE_Y], false, false, middleCell);
	arcMap(&canvas, &hw.front, 64, 32, LEFT - s[FRONT_X], -s[FRONT_Y], false, false, frontCell);
	objectsDraw(&canvas);
	for (unsigned i = 0; i < COLORS; i++) {
		unsigned const raw = board.shades[i];
		colors[i] = (raw >> 4 & 15) * 0x110000 | (raw & 15) * 0x1100 | (raw >> 8 & 15) * 0x11;
	}
	arcCanvasShow(&canvas, 0, 0, colors);
}

// --- Loading ---

static void clocksSet(void) {
	arcClockRate(&board.clock, CPU_HERTZ, (uint64_t) TICKS_FRAME * FRAMES);
	arcClockRate(&board.soundClock, SOUND_HERTZ, (uint64_t) TICKS_FRAME * FRAMES);
}

static void stateLoaded(void) {
	clocksSet();
	arc68kLoaded(&board.cpu);
	arcZ80Loaded(&board.sound);
	ym3812Loaded(&board.opl);
	msm5205Loaded(&board.msm);
	arcDacLoaded(&board.dac, YM3812_SAMPLE);
	arcStreamLoaded(&fm);
	arcStreamLoaded(&said);
	board.stroke = board.stroke < -ARC_Z80_LATE || board.stroke > STROKE ? STROKE : board.stroke;
	board.vck = board.vck < -ARC_Z80_LATE || board.vck > VCK + CAPTURE ? VCK : board.vck;
	board.quiet &= 1, board.late &= 1;
	eventNext();
}

static void unload(void) {
	arcTilesFree(&hw.front);
	arcTilesFree(&hw.middle);
	arcTilesFree(&hw.back);
	arcTilesFree(&hw.objects);
	memset(&hw, 0, sizeof(hw));
}

// The background's ROMs have two of their address lines in other places than the objects'.
static void backOrder(const struct ArcMemory* from) {
	static uint8_t in[0x40000];
	if (from->size == sizeof(in)) {
		memcpy(in, from->data, sizeof(in));
		for (uint32_t i = 0; i < sizeof(in); i++) {
			from->data[(i & 0xF801F) | (i & 0x1FE0) << 2 | (i & 0x6000) >> 8] = in[i];
		}
	}
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "IN0", "IN1", "DSW1", "DSW2" };
	struct ArcLayout small = { 8, 8, 4, 0, 256, { 0, 8, 16, 24 }, { 0 }, { 0 } }, large = { 16, 16, 4, 0, 1024, { 0, 8, 16, 24 }, { 0 }, { 0 } };
	const struct ArcMemory *const program = arcMemory("maincpu"), *const sound = arcMemory("soundcpu"), *const back = arcMemory("gfx_16x16bg");
	for (unsigned i = 0; i < 16; i++) {
		small.x[i & 7] = i & 7, small.y[i & 7] = (i & 7) * 32;
		large.x[i] = (i & 7) + (i & 8) * 64, large.y[i] = i * 32;
	}
	memset(&hw, 0, sizeof(hw));
	if (back) {
		backOrder(back);
	}
	if (!program || program->size < PROGRAM || !sound || sound->size < 0x8000 || !back || !arcTilesLoad(&hw.back, back, &large)
			|| !arcTilesLoad(&hw.front, arcMemory("gfx_8x8fg"), &small) || !arcTilesLoad(&hw.middle, arcMemory("gfx_8x8mg"), &small)
			|| !arcTilesLoad(&hw.objects, arcMemory("sprites"), &large)) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	arcWordsToHost(program->data, program->size);

	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.acknowledge = acknowledge;
	arc68kMap(&bus, 0, PROGRAM - 1, program->data, NULL);
	arc68kMap(&bus, 0x080000, 0x081FFF, board.front, board.front);
	arc68kMap(&bus, 0x090000, 0x091FFF, board.middle, board.middle);
	arc68kMap(&bus, 0x0A0000, 0x0A1FFF, board.back, board.back);
	arc68kMap(&bus, 0xFF0000, 0xFFFFFF, board.ram, board.ram);
	memset(&soundBus, 0, sizeof(soundBus));
	soundBus.readOther = soundRead, soundBus.writeOther = soundWrite, soundBus.in = nothing, soundBus.out = nowhere, soundBus.event = soundEvent;
	arcZ80Map(&soundBus, 0x0000, 0x7FFF, sound->data, NULL);
	arcZ80Map(&soundBus, 0xF000, 0xF7FF, board.soundRam, board.soundRam);

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = FRAMES;
	arcOutput.soundRate = (double) SOUND_HERTZ / YM3812_SAMPLE;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { (uint8_t*) board.ram, 2 * RAM, 0xFF0000 };
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.front, 2 * MAP, 0x080000 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) board.middle, 2 * MAP, 0x090000 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) board.back, 2 * MAP, 0x0A0000 };
	arcWatched[4] = (struct ArcWork) { (uint8_t*) board.objects, 2 * OBJECTS, 0x100000 };
	arcWatched[5] = (struct ArcWork) { (uint8_t*) board.shades, 2 * COLORS, 0x200000 };
	arcWatched[6] = (struct ArcWork) { (uint8_t*) board.scrolls, 2 * SCROLLS, 0x0C0000 };
	arcWatched[7] = (struct ArcWork) { board.soundRam, SOUND_RAM, 0xF000 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&fm);
	arcStreamPart(&said);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	arcZ80Power(&board.sound);
	ym3812Power(&board.opl);
	msm5205Reset(&board.msm);
	arcDacPower(&board.dac);
	arcStreamSet(&fm, arcOutput.soundRate, arcOutput.soundRate, 0.80);
	arcStreamSet(&said, arcOutput.soundRate, arcOutput.soundRate, 0.80);
	board.stroke = STROKE, board.vck = VCK + CAPTURE;
	eventNext();
	arc68kPower(&board.cpu, &bus);
	board.late = arcMameLike;                              // (MAME's screens start at a blank that nobody is told of)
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
	int64_t const passed = arcClockFrame(&board.soundClock, TICKS_FRAME);
	fmTo(passed);
	arcDacTo(&board.dac, YM3812_SAMPLE, passed, &said);
	unsigned const n = fm.count - 1;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&fm, sums, n);
	arcStreamMix(&said, sums, n);
	arcSoundFinish(sums, n);
	arcDacFrame(&board.dac, passed);
	ym3812Frame(&board.opl, passed);
	arcZ80Frame(&board.sound, passed);
	board.stroke -= passed, board.vck -= passed;
	eventNext();
	arc68kFrame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
}

static void mode(void) {
}

const struct ArcBoard xorwldmsBoard = { "Gaelco's modular system", load, unload, power, frame, mode };
