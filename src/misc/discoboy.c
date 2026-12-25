/* Copyright (c) David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's misc/discoboy.cpp (BSD-3-Clause). */

// Soft Art's board of 1993: a Z80, a map of tiles with two sets of them, 128 objects, and a second Z80 with a YM3812 and an MSM5205 that is fed a
// byte for two nibbles

#include "discoboy.h"
#include "../dac.h"
#include "../msm5205.h"
#include "../tiles.h"
#include "../ym3812.h"

#include <stdio.h>
#include <string.h>

enum {
	FRAMES = 60, TICKS_FRAME = 500000, BASE_HERTZ = TICKS_FRAME * FRAMES,  // 30 MHz: whole for all of them
	TICKS_CYCLE = 5, TICKS_SOUND = 6, TICKS_FM = 12, SAMPLE = YM3812_SAMPLE * TICKS_FM / TICKS_SOUND, FM_HERTZ = 2500000,
	VCK = 1200, CAPTURE = 75,                      // the sound Z80's cycles: 96 and 6 of the MSM5205's clocks
	WIDTH = 384, HEIGHT = 240, LEFT = 64, TOP = 8, RAM = 0x2000, COLORS = 0x800, SOUND_RAM = 0x800, BANK = 0x4000, HALF = 0x400,
};
enum Port { DSWA, SYSTEM, P1, P2, DSWB, PORTS };

static struct {
	struct ArcZ80 cpu, sound;
	struct ArcClock clock, soundClock, fmClock;
	struct Ym3812 opl;
	struct ArcDac dac;
	struct Msm5205 msm;
	uint8_t ram[RAM], map[0x1000], objects[0x1000], looks[0x800], shades[2 * COLORS], soundRam[SOUND_RAM];
	uint8_t bank, tiles;                           // the program's, and which tiles and objects are shown
	uint8_t second, shade;                         // the objects are on the bus where the map is; and the second half of the colors
	uint8_t command, soundBank;
	uint8_t nibbles, upper;                        // the MSM5205's next two, and which of them comes
	uint8_t quiet;                                 // it is in reset
	uint8_t late;
	uint8_t spare[2];
} board;
static struct {
	const uint32_t* port[PORTS];
	const uint8_t *program, *sound;
	struct ArcTiles objects, tiles, more;
} hw;
static struct ArcZ80Bus bus, soundBus;
static struct ArcStream fm, said;

// --- The sound ---

static void fmTo(uint64_t ticks) {
	ym3812To(&board.opl, arcCycles(&board.fmClock, ticks), &fm);
}

static void soundTo(uint64_t ticks) {
	arcZ80Run(&board.sound, &soundBus, arcCycles(&board.soundClock, ticks));
}

static void soundBankSet(void) {
	arcZ80Map(&soundBus, 0x8000, 0xBFFF, hw.sound + board.soundBank * BANK, NULL);
}

static uint8_t soundRead(uint16_t at) {
	if (at != 0xF800) {
		return 0;
	}
	board.sound.irq = 0;
	return board.command;
}

static void soundWrite(uint16_t at, uint8_t data) {
	if (at == 0xE000) {
		board.soundBank = data & 7, board.quiet = data >> 3 & 1;
		soundBankSet();
	} else if (at == 0xE400) {
		board.nibbles = data;
	} else if ((at & 0xFFFE) == 0xEC00) {
		fmTo(arcTicks(&board.soundClock, arcZ80Now()));
		ym3812Write(&board.opl, at & 1, data);
	}
}

static void soundEvent(int64_t now) {              // the MSM5205 takes a nibble; with every second one it wants two more
	int level = 0;
	arcDacTo(&board.dac, SAMPLE, now, &said);
	board.upper ^= 1;
	board.sound.nmi |= board.upper;
	if (board.quiet) {
		msm5205Reset(&board.msm);
	} else {
		level = msm5205Next(&board.msm, board.upper ? board.nibbles >> 4 : board.nibbles & 15);
	}
	arcDacLevels(&board.dac, (int16_t) (level * 8), (int16_t) (level * 8));
	board.sound.event += VCK;
}

// --- The main Z80's bus ---

static void banksSet(void) {
	uint8_t *const shades = board.shades + board.shade * COLORS, *const part = board.second ? board.objects : board.map;
	arcZ80Map(&bus, 0x8000, 0xBFFF, hw.program + 0x10000 + board.bank * BANK, NULL);
	arcZ80Map(&bus, 0xC000, 0xC7FF, shades, shades);
	arcZ80Map(&bus, 0xD000, 0xDFFF, part, part);
}

static uint8_t in(uint16_t port) {
	switch (port & 0xFF) {
	case 0: return (uint8_t) *hw.port[DSWA];
	case 1: return (uint8_t) *hw.port[SYSTEM];
	case 2: return (uint8_t) *hw.port[P1];
	case 3: return (uint8_t) *hw.port[P2];
	case 4: return (uint8_t) *hw.port[DSWB];
	default: return 0;
	}
}

static void out(uint16_t port, uint8_t data) {
	switch (port & 0xFF) {
	case 0:
		board.second = data & 1;
		break;
	case 1:
		board.bank = data & 7, board.tiles = data >> 4;
		break;
	case 3:
		soundTo(arcTicks(&board.clock, arcZ80Now()));
		board.command = data, board.sound.irq = 1;
		return;
	case 7:
		board.shade = data >> 5 & 1;
		break;
	default:
		return;
	}
	banksSet();
}

static uint8_t nothing(uint16_t at) {
	(void) at;
	return 0;
}

static void nowhere(uint16_t at, uint8_t data) {
	(void) at, (void) data;
}

static void acknowledge(void) {
	board.cpu.irq = 0;
}

// --- The picture ---

static struct ArcCell cell(unsigned column, unsigned row, bool* more) {
	static uint16_t pens[16];
	unsigned const at = row * 64 + column, tile = board.map[2 * at] | (unsigned) board.map[2 * at + 1] << 8;
	for (unsigned i = 0; i < 16; i++) {
		pens[i] = (uint16_t) (board.looks[at] % 128 * 16 + i);
	}
	*more = tile > 0x2000;
	return (struct ArcCell) { *more ? (tile & 0x1FFF) + (board.tiles >> 2) * 0x2000 : tile, pens, false, false };
}

static void show(void) {
	static uint16_t dots[WIDTH * HEIGHT];
	uint32_t colors[COLORS];
	struct ArcCanvas canvas = { .dots = dots, .width = WIDTH, .height = HEIGHT };
	arcCanvasStart(&canvas, 0x3FF);
	for (unsigned row = 0; row < 32; row++) {
		for (unsigned column = 0; column < 64; column++) {
			bool more;
			struct ArcCell const c = cell(column, row, &more);
			arcDraw(&canvas, more ? &hw.more : &hw.tiles, c.tile, c.pens, false, false, (int) column * 8 - LEFT, (int) row * 8 - TOP);
		}
	}
	for (int at = 0x1000 - 0x40; at >= 0; at -= 0x20) {
		const uint8_t* const o = board.objects + at;
		uint16_t pens[16];
		unsigned code = o[0] | (o[1] & 0xE0u) << 3;
		code = code >= HALF ? code + (board.tiles & 3) * HALF : code;
		for (unsigned i = 0; i < 16; i++) {
			pens[i] = i == 15 ? ARC_CLEAR : (uint16_t) ((o[1] & 15) * 16 + i);
		}
		arcDraw(&canvas, &hw.objects, code, pens, false, false, (o[3] | (o[1] & 0x10) << 4) - LEFT, ((o[2] + 8) & 0xFF) - 8 - TOP);
	}
	for (unsigned i = 0; i < COLORS; i++) {
		unsigned const raw = board.shades[2 * i] | (unsigned) board.shades[2 * i + 1] << 8;
		colors[i] = (raw >> 8 & 15) << 20 | (raw >> 4 & 15) << 12 | (raw & 15) << 4;
	}
	arcCanvasShow(&canvas, 0, 0, colors);
}

// --- Loading ---

static void clocksSet(void) {
	uint64_t const rests[3] = { board.clock.rest, board.soundClock.rest, board.fmClock.rest };
	arcClockSet(&board.clock, 1, TICKS_CYCLE);
	arcClockSet(&board.soundClock, 1, TICKS_SOUND);
	arcClockSet(&board.fmClock, 1, TICKS_FM);
	board.clock.rest = rests[0] % TICKS_CYCLE, board.soundClock.rest = rests[1] % TICKS_SOUND, board.fmClock.rest = rests[2] % TICKS_FM;
}

static void stateLoaded(void) {
	clocksSet();
	arcZ80Loaded(&board.cpu);
	arcZ80Loaded(&board.sound);
	board.sound.event = board.sound.event < -ARC_Z80_LATE || board.sound.event > VCK ? VCK : board.sound.event;
	ym3812Loaded(&board.opl);
	msm5205Loaded(&board.msm);
	arcDacLoaded(&board.dac, SAMPLE);
	arcStreamLoaded(&fm);
	arcStreamLoaded(&said);
	board.bank &= 7, board.soundBank &= 7, board.tiles &= 15, board.second &= 1, board.shade &= 1, board.upper &= 1, board.quiet &= 1, board.late &= 1;
	banksSet();
	soundBankSet();
}

static void unload(void) {
	arcTilesFree(&hw.objects);
	arcTilesFree(&hw.tiles);
	arcTilesFree(&hw.more);
	memset(&hw, 0, sizeof(hw));
}

static bool tilesLoad(struct ArcTiles* to, const char* tag) {
	const struct ArcMemory* const from = arcMemory(tag);
	uint32_t const part = from ? from->size * 2 : 0;    // a quarter, in bits
	struct ArcLayout const layout = { 8, 8, 4, part / 64, 64, { part, 0, 3 * part, 2 * part }, { 0, 1, 2, 3, 4, 5, 6, 7 }, { 0, 8, 16, 24, 32, 40, 48, 56 } };
	return part && arcTilesLoad(to, from, &layout);
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "DSWA", "SYSTEM", "P1", "P2", "DSWB" };
	const struct ArcMemory *const program = arcMemory("maincpu"), *const sound = arcMemory("audiocpu"), *const objects = arcMemory("sprites");
	uint32_t const half = objects ? objects->size * 4 : 0;
	struct ArcLayout layout = { 16, 16, 4, half / 512, 512, { half + 4, half, 4, 0 }, { 0, 1, 2, 3, 8, 9, 10, 11, 256, 257, 258, 259, 264, 265, 266, 267 }, { 0 } };
	for (unsigned i = 0; i < 16; i++) {
		layout.y[i] = i * 16;
	}
	memset(&hw, 0, sizeof(hw));
	if (!program || program->size < 0x30000 || !sound || sound->size < 8 * BANK || !half || !arcTilesLoad(&hw.objects, objects, &layout)
			|| !tilesLoad(&hw.tiles, "bgtiles") || !tilesLoad(&hw.more, "bgtiles_bank")) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	hw.program = program->data, hw.sound = sound->data;

	memset(&bus, 0, sizeof(bus));
	memset(&soundBus, 0, sizeof(soundBus));
	bus.readOther = nothing, bus.writeOther = nowhere, bus.in = in, bus.out = out, bus.acknowledge = acknowledge;
	arcZ80Map(&bus, 0x0000, 0x7FFF, program->data, NULL);
	arcZ80Map(&bus, 0xC800, 0xCFFF, board.looks, board.looks);
	arcZ80Map(&bus, 0xE000, 0xFFFF, board.ram, board.ram);
	soundBus.readOther = soundRead, soundBus.writeOther = soundWrite, soundBus.in = nothing, soundBus.out = nowhere, soundBus.event = soundEvent;
	arcZ80Map(&soundBus, 0x0000, 0x7FFF, sound->data, NULL);
	arcZ80Map(&soundBus, 0xF000, 0xF7FF, board.soundRam, board.soundRam);

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = FRAMES;
	arcOutput.soundRate = (double) FM_HERTZ / YM3812_SAMPLE;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { board.ram, RAM, 0xE000 };
	arcWatched[1] = (struct ArcWork) { board.map, sizeof(board.map), 0xD000 };
	arcWatched[2] = (struct ArcWork) { board.objects, sizeof(board.objects), 0xD000 };
	arcWatched[3] = (struct ArcWork) { board.looks, sizeof(board.looks), 0xC800 };
	arcWatched[4] = (struct ArcWork) { board.shades, sizeof(board.shades), 0xC000 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&fm);
	arcStreamPart(&said);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	arcZ80Power(&board.cpu);
	arcZ80Power(&board.sound);
	ym3812Power(&board.opl);
	msm5205Reset(&board.msm);
	arcDacPower(&board.dac);
	arcStreamSet(&fm, arcOutput.soundRate, arcOutput.soundRate, 0.60);
	arcStreamSet(&said, arcOutput.soundRate, arcOutput.soundRate, 0.80);
	board.sound.event = VCK + CAPTURE;
	banksSet();
	soundBankSet();
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

// From one blank's start to the next
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	board.cpu.irq |= !board.late, board.late = 0;
	arcZ80Run(&board.cpu, &bus, arcCycles(&board.clock, TICKS_FRAME));
	soundTo(TICKS_FRAME);
	show();
	fmTo(TICKS_FRAME);
	int64_t const passed = arcClockFrame(&board.soundClock, TICKS_FRAME);
	arcDacTo(&board.dac, SAMPLE, passed, &said);
	unsigned const n = fm.count - 1;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&fm, sums, n);
	arcStreamMix(&said, sums, n);
	arcSoundFinish(sums, n);
	arcDacFrame(&board.dac, passed);
	arcZ80Frame(&board.sound, passed);
	arcZ80Frame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
	ym3812Frame(&board.opl, arcClockFrame(&board.fmClock, TICKS_FRAME));
}

static void mode(void) {
}

const struct ArcBoard discoboyBoard = { "Soft Art's board of 1993", load, unload, power, frame, mode };
