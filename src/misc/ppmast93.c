/* Copyright (c) David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's edevices/ppmast93.cpp (BSD-3-Clause). */

// Electronic Devices' table tennis board of 1993: a Z80 and two fixed maps of characters, which also draw what moves. A second Z80, called 8,000 times a
// second, plays a YM2413 and a DAC, whose recordings it reads as ports.

#include "ppmast93.h"
#include "../dac.h"
#include "../tiles.h"
#include "../ym2413.h"

#include <stdio.h>
#include <string.h>

enum {
	FRAMES = 55, TICKS_FRAME = 1000000, BASE = FRAMES * TICKS_FRAME, CPU_HERTZ = 5000000, CHIP_HERTZ = 2500000, CALL = BASE / 8000,
	DAC_STEPS = 2 * YM2413_SAMPLE,                 // of a cycle of the Z80s' each, to a sample
	SIDE = 256, RAM = 0x800, MAP = 0x800, COLORS = 0x100, SECOND_ROM = 0xFC00,
};
enum Port { P1, P2, SYSTEM, DSW1, DSW2, PORTS };
enum Layer { FRONT, BACK, LAYERS };

static struct {
	struct ArcZ80 cpu, sound;
	struct ArcClock clock, soundClock, chipClock, stepClock;
	struct Ym2413 opll;
	struct ArcDac dac;
	uint8_t ram[RAM], map[LAYERS][MAP], soundRam[0x300];
	uint32_t next;                                 // when the second Z80 is called next, in ticks from the frame's start
	uint8_t bank, latch, late;
	uint8_t spare[1];
} board;
static struct {
	const uint32_t* port[PORTS];
	const uint8_t *program, *sound;
	struct ArcTiles tiles;
	uint32_t colors[COLORS];
} hw;
static struct ArcZ80Bus bus, soundBus;
static struct ArcStream music, voice;

// --- The sound ---

static uint8_t soundRead(uint16_t at) {
	return at == 0xFC00 ? board.latch : 0;
}

static void nowhere(uint16_t at, uint8_t data) {
	(void) at, (void) data;
}

static uint8_t soundIn(uint16_t port) {
	return hw.sound[0x10000 + port];
}

static void soundOut(uint16_t port, uint8_t data) {
	uint64_t const ticks = arcTicks(&board.soundClock, arcZ80Now());
	switch (port & 0xFF) {
	case 0: case 1:
		ym2413To(&board.opll, arcCycles(&board.chipClock, ticks), &music);
		ym2413Write(&board.opll, port & 1, data);
		break;
	case 2:
		arcDacTo(&board.dac, DAC_STEPS, arcCycles(&board.stepClock, ticks), &voice);
		arcDacWrite(&board.dac, data);
		break;
	default: break;
	}
}

static void soundAcknowledge(void) {
	board.sound.irq = 0;
}

static void soundTo(uint64_t ticks) {
	for (; board.next < ticks; board.next += CALL) {
		arcZ80Run(&board.sound, &soundBus, arcCycles(&board.soundClock, board.next));
		board.sound.irq = 1;
	}
	arcZ80Run(&board.sound, &soundBus, arcCycles(&board.soundClock, ticks));
}

// --- The main bus ---

static void bankSet(void) {
	arcZ80Map(&bus, 0x8000, 0xBFFF, hw.program + board.bank * 0x4000, NULL);
}

static uint8_t readOther(uint16_t at) {
	(void) at;
	return 0;
}

static uint8_t in(uint16_t port) {
	port &= 0xFF;
	return port < 2 * PORTS && !(port & 1) ? (uint8_t) *hw.port[port / 2] : 0;
}

static void out(uint16_t port, uint8_t data) {
	if ((port & 0xFF) == 0) {
		soundTo(arcTicks(&board.clock, arcZ80Now()));
		board.latch = data;
	} else if ((port & 0xFF) == 4) {              // (and two coin counters)
		board.bank = data & 7;
		bankSet();
	}
}

static void acknowledge(void) {
	board.cpu.irq = 0;
}

// --- The picture ---

static struct ArcCell cell(enum Layer layer, unsigned column, unsigned row) {
	static uint16_t pens[16];
	const uint8_t* const at = board.map[layer] + (row * 32 + column) * 2;
	unsigned const code = at[0] | (unsigned) at[1] << 8;
	for (unsigned i = 0; i < 16; i++) {
		pens[i] = (uint16_t) ((code >> 12) * 16 + i);
	}
	pens[0] = layer == FRONT ? ARC_CLEAR : pens[0];
	return (struct ArcCell) { (code & 0xFFF) + (layer == FRONT ? 0x1000 : 0), pens, false, false };
}

static struct ArcCell front(unsigned column, unsigned row) {
	return cell(FRONT, column, row);
}

static struct ArcCell back(unsigned column, unsigned row) {
	return cell(BACK, column, row);
}

static void show(void) {
	static uint16_t dots[SIDE * SIDE];
	struct ArcCanvas canvas = { .dots = dots, .width = SIDE, .height = SIDE };
	arcCanvasStart(&canvas, 0);
	arcMap(&canvas, &hw.tiles, 32, 32, 0, 0, false, false, back);
	arcMap(&canvas, &hw.tiles, 32, 32, 0, 0, false, false, front);
	arcCanvasShow(&canvas, 0, 0, hw.colors);
}

// --- Loading ---

static void clocksSet(void) {
	board.clock.hertz = board.soundClock.hertz = board.stepClock.hertz = CPU_HERTZ, board.chipClock.hertz = CHIP_HERTZ;
	board.clock.base = board.soundClock.base = board.stepClock.base = board.chipClock.base = BASE;
}

static void stateLoaded(void) {
	arcZ80Loaded(&board.cpu);
	arcZ80Loaded(&board.sound);
	clocksSet();
	board.clock.rest %= BASE, board.soundClock.rest %= BASE, board.stepClock.rest %= BASE, board.chipClock.rest %= BASE;
	ym2413Loaded(&board.opll);
	arcDacLoaded(&board.dac, DAC_STEPS);
	arcStreamLoaded(&music);
	arcStreamLoaded(&voice);
	board.next %= CALL, board.bank &= 7, board.late &= 1;
	bankSet();
}

static void unload(void) {
	arcTilesFree(&hw.tiles);
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "P1", "P2", "SYSTEM", "DSW1", "DSW2" };
	static struct ArcLayout const layout = { 8, 8, 4, 0x2000, 256, { 0, 2, 4, 6 }, { 1, 0, 9, 8, 17, 16, 25, 24 }, { 0, 32, 64, 96, 128, 160, 192, 224 } };
	const struct ArcMemory *const program = arcMemory("maincpu"), *const sound = arcMemory("sub"), *const tiles = arcMemory("tiles"), *const proms = arcMemory("proms");
	memset(&hw, 0, sizeof(hw));
	if (!program || program->size < 0x20000 || !sound || sound->size < 0x20000 || !proms || proms->size < 3 * COLORS || !tiles || tiles->size < 0x40000
			|| !arcTilesLoad(&hw.tiles, tiles, &layout)) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	for (unsigned i = 0; i < 3 * COLORS; i++) {
		static const uint8_t weights[4] = { 0x0E, 0x1F, 0x43, 0x8F };
		uint32_t* const color = &hw.colors[i % COLORS];
		unsigned level = 0;
		for (unsigned bit = 0; bit < 4; bit++) {
			level += proms->data[i] >> bit & 1 ? weights[bit] : 0;
		}
		*color = *color << 8 | level;
	}
	hw.program = program->data, hw.sound = sound->data;

	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = nowhere, bus.in = in, bus.out = out, bus.acknowledge = acknowledge;
	arcZ80Map(&bus, 0x0000, 0x7FFF, hw.program, NULL);
	arcZ80Map(&bus, 0xD000, 0xD7FF, board.map[BACK], board.map[BACK]);
	arcZ80Map(&bus, 0xF000, 0xF7FF, board.map[FRONT], board.map[FRONT]);
	arcZ80Map(&bus, 0xF800, 0xFFFF, board.ram, board.ram);
	memset(&soundBus, 0, sizeof(soundBus));
	soundBus.readOther = soundRead, soundBus.writeOther = nowhere, soundBus.in = soundIn, soundBus.out = soundOut, soundBus.acknowledge = soundAcknowledge;
	arcZ80Map(&soundBus, 0x0000, SECOND_ROM - 1, hw.sound, NULL);
	arcZ80Map(&soundBus, 0xFD00, 0xFFFF, board.soundRam, board.soundRam);

	arcOutput.width = arcOutput.height = SIDE;
	arcOutput.frameRate = FRAMES;
	arcOutput.soundRate = (double) CHIP_HERTZ / YM2413_SAMPLE;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { board.ram, sizeof(board.ram), 0xF800 };
	arcWatched[1] = (struct ArcWork) { board.map[FRONT], MAP, 0xF000 };
	arcWatched[2] = (struct ArcWork) { board.map[BACK], MAP, 0xD000 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&music);
	arcStreamPart(&voice);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	arcZ80Power(&board.cpu);
	arcZ80Power(&board.sound);
	ym2413Power(&board.opll);
	arcDacPower(&board.dac);
	arcStreamSet(&music, arcOutput.soundRate, arcOutput.soundRate, YM2413_LEVEL);
	arcStreamSet(&voice, arcOutput.soundRate, arcOutput.soundRate, 0.3);
	bankSet();
	board.next = CALL;
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

// From one blank's start to the next
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	board.cpu.irq |= !board.late;
	board.late = 0;
	arcZ80Run(&board.cpu, &bus, arcCycles(&board.clock, TICKS_FRAME));
	soundTo(TICKS_FRAME);
	board.next -= TICKS_FRAME;
	show();
	ym2413To(&board.opll, arcCycles(&board.chipClock, TICKS_FRAME), &music);
	arcDacTo(&board.dac, DAC_STEPS, arcCycles(&board.stepClock, TICKS_FRAME), &voice);
	unsigned const n = (music.count < voice.count ? music.count : voice.count) - 1;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&music, sums, n);
	arcStreamMix(&voice, sums, n);
	arcSoundFinish(sums, n);
	ym2413Frame(&board.opll, arcClockFrame(&board.chipClock, TICKS_FRAME));
	arcDacFrame(&board.dac, arcClockFrame(&board.stepClock, TICKS_FRAME));
	arcZ80Frame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
	arcZ80Frame(&board.sound, arcClockFrame(&board.soundClock, TICKS_FRAME));
}

static void mode(void) {
}

const struct ArcBoard ppmast93Board = { "Electronic Devices' table tennis board", load, unload, power, frame, mode };
