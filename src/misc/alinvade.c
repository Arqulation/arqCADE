/* Copyright (c) David Haywood, Mariusz Wojcieszek
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's misc/alinvade.cpp (BSD-3-Clause). */

// A small board with a 6502 and a picture of 128 by 128 bits, which strips of glass color, and one counter for its tones. What is in its PROM nobody
// knows: the program calls it, and finds returns there.

#include "alinvade.h"
#include "../cpu6502.h"
#include "../discrete/discrete.h"

#include <stdio.h>
#include <string.h>

enum {
	FRAMES = 60, TICKS_FRAME = 1000000, BASE_HERTZ = TICKS_FRAME * FRAMES, CPU_HERTZ = 2000000, RATE = 48000, SAMPLES = RATE / FRAMES,
	SIDE = 128, VIDEO = 0x800, LOUD = 4, NOTES = 0x3F,
};
enum Port { COIN, SWITCHES, IN0, IN1, IN2, IN3, IN4, PORTS };

static struct {
	struct Arc6502 cpu;
	struct ArcClock clock;
	uint8_t ram[0x200], video[VIDEO], more[0x200];
	uint8_t allowed, line;               // the blank interrupts; and what was last written there
	uint8_t quiet;
	uint8_t late;
	uint8_t spare[4];
} board;
static struct {
	const uint32_t* port[PORTS];
	struct ArcStream* sound;
	uint8_t prom[0x100];
} hw;
static struct Arc6502Bus bus;

static const discrete_dac_r1_ladder ladder = { 3, { 0, RES_K(47), RES_K(12) }, 0, 0, 0, CAP_U(0.01) };
DISCRETE_SOUND_START(alinvadeCircuit)
	DISCRETE_INPUT_DATA(NODE_01)
	DISCRETE_NOTE(NODE_20, 1, 75000, NODE_01, 255, 5, DISC_CLK_IS_FREQ)
	DISCRETE_TRANSFORM2(NODE_21, NODE_20, 2, "01>0+")
	DISCRETE_DAC_R1(NODE_22, NODE_21, DEFAULT_TTL_V_LOGIC_1, &ladder)
	DISCRETE_CRFILTER(NODE_80, NODE_22, RES_K(10), CAP_U(0.1))
	DISCRETE_OUTPUT(NODE_80, 2500)
DISCRETE_SOUND_END

static uint8_t readOther(uint16_t at) {
	return at == 0x4000 ? (uint8_t) *hw.port[COIN] : at == 0x6000 ? (uint8_t) *hw.port[SWITCHES] : at >= 0x8000 && at < 0x8005 ? (uint8_t) *hw.port[IN0 + (at & 7)] : 0;
}

static void writeOther(uint16_t at, uint8_t data) {
	if (at == 0x2000) {
		arcDiscreteWrite(arcTicks(&board.clock, board.cpu.clock), NODE_01, (uint8_t) ((data ^ NOTES) << 2));
	} else if (at == 0xE400) {
		board.quiet = data != LOUD;
	} else if (at == 0xE800) {
		board.allowed ^= data & ~board.line & 1;
		board.line = data;
	}
}

static void taken(void) {
	board.cpu.cpu.irq = 0;
}

static uint32_t glass(int across) {      // (the picture stands on its left side, so these go from the top down)
	return arcMameLike ? 0xFFFFFF : across < 24 ? 0xFFFF99 : across < 83 ? 0x40FFA6 : 0xFF2020;
}

static void show(void) {
	uint32_t* to = arcPicture;
	for (int y = 0; y < SIDE; y++) {
		for (int x = 0; x < SIDE; x++) {
			*to++ = board.video[y * SIDE / 8 + x / 8] >> (x & 7) & 1 ? glass(SIDE - 1 - x) : 0;
		}
	}
}

// --- Loading ---

static void clocksSet(void) {
	arcClockRate(&board.clock, (uint64_t) CPU_HERTZ * arcCpuPercent / 100, BASE_HERTZ);
}

static void stateLoaded(void) {
	clocksSet();
	arc6502Loaded(&board.cpu);
	board.allowed &= 1, board.quiet &= 1, board.late &= 1;
}

static void unload(void) {
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "COIN", "DSW", "IN0", "IN1", "IN2", "IN3", "IN4" };
	const struct ArcMemory *const program = arcMemory("maincpu"), *const prom = arcMemory("proms");
	memset(&hw, 0, sizeof(hw));
	if (!program || program->size < 0x10000 || !prom || prom->size < 0x10) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	for (unsigned i = 0; i < sizeof(hw.prom); i++) {
		hw.prom[i] = prom->data[i & 15];
	}
	memset(&bus, 0, sizeof(bus));
	bus.kind = ARC_6502, bus.readOther = readOther, bus.writeOther = writeOther, bus.acknowledge = taken;
	arc6502Map(&bus, 0x0000, 0x01FF, board.ram, board.ram);
	arc6502Map(&bus, 0x0400, 0x0BFF, board.video, board.video);
	arc6502Map(&bus, 0x0C00, 0x0DFF, board.more, board.more);
	for (unsigned at = 0xC000; at < 0xD000; at += sizeof(hw.prom)) {
		arc6502Map(&bus, at, at + (unsigned) sizeof(hw.prom) - 1, hw.prom, NULL);
	}
	arc6502Map(&bus, 0xE000, 0xE3FF, program->data + 0xE000, NULL);
	arc6502Map(&bus, 0xEC00, 0xFFFF, program->data + 0xEC00, NULL);

	arcOutput.width = SIDE, arcOutput.height = SIDE;
	arcOutput.frameRate = FRAMES, arcOutput.soundRate = RATE, arcOutput.aspect = 4.0 / 3.0;
	if (!arcDiscreteLoad(alinvadeCircuit, BASE_HERTZ, NULL, problem, size)) {
		return false;
	}
	hw.sound = arcDiscreteOutput(0, RATE, 1.4);
	arcWork = arcWatched[0] = (struct ArcWork) { board.ram, sizeof(board.ram), 0x0000 };
	arcWatched[1] = (struct ArcWork) { board.video, VIDEO, 0x0400 };
	arcWatched[2] = (struct ArcWork) { board.more, sizeof(board.more), 0x0C00 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	board.allowed = 1;
	arc6502Power(&board.cpu, &bus);
	arcDiscretePower();
	board.late = arcMameLike;            // (MAME's screens start at a blank that nobody is told of)
}

// From one blank's start to the next
static void frame(void) {
	static int32_t sums[2 * SAMPLES];
	clocksSet();
	if (!board.late && board.allowed) {
		board.cpu.cpu.irq = 1;
		arc6502Seen(&board.cpu);
	}
	board.late = 0;
	arc6502Run(&board.cpu, &bus, arcCycles(&board.clock, TICKS_FRAME));
	show();
	memset(sums, 0, sizeof(sums));
	arcDiscreteFrame(TICKS_FRAME);
	arcStreamMix(hw.sound, sums, SAMPLES);
	if (board.quiet) {
		memset(sums, 0, sizeof(sums));
	}
	arcSoundFinish(sums, SAMPLES);
	arc6502Frame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
}

static void mode(void) {
}

const struct ArcBoard alinvadeBoard = { "A small board with a 6502 and a picture of bits", load, unload, power, frame, mode };
