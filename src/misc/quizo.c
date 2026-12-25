/* Copyright (c) Tomasz Slanina
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's misc/quizo.cpp (BSD-3-Clause). */

// Seoul Coin's quiz board of 1985: a Z80 that draws every dot of the picture itself, four bits to one, and an AY-3-8910

#include "quizo.h"
#include "../psg.h"

#include <stdio.h>
#include <string.h>

enum {
	FRAMES = 60, TICKS_FRAME = 1000000, BASE_HERTZ = TICKS_FRAME * FRAMES, CPU_HERTZ = 4000000, PSG_HERTZ = 1342329,
	WIDTH = 320, HEIGHT = 200, ACROSS = WIDTH / 4, RAM = 0x800, HALF = 0x4000, BANK = 0x4000, STEPS = 2,
};
enum Port { IN0, IN1, IN2, PORTS };

static struct {
	struct ArcZ80 cpu;
	struct ArcClock clock, stepClock;
	struct Psg psg;
	uint8_t ram[RAM], dots[2 * HALF];              // the lower two bits of every four dots, then the upper two
	uint8_t bank, half, late;
	uint8_t spare[5];
} board;
static struct {
	const uint32_t* port[PORTS];
	const uint8_t* banks;
	uint32_t pens[16];
} hw;
static struct ArcZ80Bus bus;
static struct ArcStream notes;
static struct PsgWiring const wiring = { .steps = STEPS };

static void banksSet(void) {
	arcZ80Map(&bus, 0x8000, 0xBFFF, hw.banks + board.bank * BANK, NULL);
	for (unsigned page = 0xC0; page < 0x100; page++) {
		bus.write[page] = board.dots + board.half * HALF + ((page - 0xC0) << 8);
	}
}

static uint8_t in(uint16_t port) {
	switch (port & 0xFF) {
	case 0x00: return (uint8_t) *hw.port[IN0];
	case 0x10: return (uint8_t) *hw.port[IN1];
	case 0x40: return (uint8_t) *hw.port[IN2];
	default: return 0;
	}
}

static uint8_t readOther(uint16_t at) {
	(void) at;
	return 0;
}

static void notesTo(uint64_t ticks) {
	psgTo(&board.psg, &wiring, arcCycles(&board.stepClock, ticks), &notes);
}

static void out(uint16_t port, uint8_t data) {
	switch (port & 0xFF) {
	case 0x50:
		psgAddress(&board.psg, data);
		break;
	case 0x51:
		notesTo(arcTicks(&board.clock, arcZ80Now()));
		psgWrite(&board.psg, &wiring, data);
		break;
	case 0x60:
		board.bank = data & 15;
		banksSet();
		break;
	case 0x70:
		board.half = data >> 3 & 1;
		banksSet();
		break;
	default:
		break;
	}
}

static void acknowledge(void) {
	board.cpu.irq = 0;
}

static void show(void) {
	if (arcPictureSkipped) {
		return;
	}
	for (unsigned i = 0; i < ACROSS * HEIGHT; i++) {
		unsigned const low = board.dots[i], high = board.dots[HALF + i];
		uint32_t* const to = arcPicture + i / ACROSS * arcOutput.width + i % ACROSS * 4;
		for (unsigned x = 0; x < 4; x++) {
			to[x] = hw.pens[(high >> (7 - x) & 1) << 3 | (high >> (3 - x) & 1) << 2 | (low >> (7 - x) & 1) << 1 | (low >> (3 - x) & 1)];
		}
	}
}

// --- Loading ---

static void clocksSet(void) {
	uint64_t const rest = board.clock.rest, stepRest = board.stepClock.rest;
	arcClockSet(&board.clock, CPU_HERTZ, BASE_HERTZ);
	arcClockSet(&board.stepClock, PSG_HERTZ, (uint64_t) BASE_HERTZ * PSG_CLOCKS);
	board.clock.rest = rest % board.clock.base, board.stepClock.rest = stepRest % board.stepClock.base;
}

static void stateLoaded(void) {
	clocksSet();
	arcZ80Loaded(&board.cpu);
	psgLoaded(&board.psg);
	arcStreamLoaded(&notes);
	board.bank &= 15, board.half &= 1, board.late &= 1;
	banksSet();
}

static void unload(void) {
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "IN0", "IN1", "IN2" };
	const struct ArcMemory *const program = arcMemory("maincpu"), *const banks = arcMemory("user1"), *const prom = arcMemory("proms");
	unload();
	if (!program || program->size < 0x4000 || !banks || banks->size < 16 * BANK || !prom || prom->size < 16) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	hw.banks = banks->data;
	for (unsigned i = 0; i < 16; i++) {
		unsigned const data = prom->data[i];
		unsigned const b = (data & 1) * 0x47 + (data >> 1 & 1) * 0x97, g = (data >> 2 & 1) * 0x21 + (data >> 3 & 1) * 0x47 + (data >> 4 & 1) * 0x97;
		hw.pens[i] = ((data >> 5 & 1) * 0x21 + (data >> 6 & 1) * 0x47 + (data >> 7) * 0x97) << 16 | g << 8 | b;
	}

	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.in = in, bus.out = out, bus.acknowledge = acknowledge;
	arcZ80Map(&bus, 0x0000, 0x3FFF, program->data, NULL);
	arcZ80Map(&bus, 0x4000, 0x47FF, board.ram, board.ram);

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = FRAMES;
	arcOutput.soundRate = (double) PSG_HERTZ / PSG_CLOCKS / STEPS;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { board.ram, RAM, 0x4000 };
	arcWatched[1] = (struct ArcWork) { board.dots, 2 * HALF, 0 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&notes);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	arcZ80Power(&board.cpu);
	psgPower(&board.psg);
	arcStreamSet(&notes, arcOutput.soundRate, arcOutput.soundRate, 0.5);
	banksSet();
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

// From one blank's start to the next
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	board.cpu.irq |= !board.late, board.late = 0;
	arcZ80Run(&board.cpu, &bus, arcCycles(&board.clock, TICKS_FRAME));
	show();
	notesTo(TICKS_FRAME);
	unsigned const n = notes.count ? notes.count - 1 : 0;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&notes, sums, n);
	arcSoundFinish(sums, n);
	arcZ80Frame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
	psgFrame(&board.psg, arcClockFrame(&board.stepClock, TICKS_FRAME));
}

static void mode(void) {
}

const struct ArcBoard quizoBoard = { "Seoul Coin's quiz board", load, unload, power, frame, mode };
