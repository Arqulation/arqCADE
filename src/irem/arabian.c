/* Copyright (c) Dan Boris
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's sunelectronics/arabian.cpp (BSD-3-Clause). */

// Sun Electronics' board of 1983: a Z80, two pictures of sixteen colors in RAM that a copier fills out of ROMs, an AY-3-8910, whose ports choose
// the colors, and an MB8841 that has the levers and gives them to the Z80 through a RAM which they share.

#include "arabian.h"
#include "../mb88xx.h"
#include "../psg.h"

#include <stdio.h>
#include <string.h>

enum {
	HERTZ = 12000000, CPU_HERTZ = HERTZ / 4, SOUND_HERTZ = HERTZ / 8, MCU_HERTZ = HERTZ / 6,
	TICKS_FRAME = HERTZ / 60, LINES = 256, BLANK = 245,  // (how many lines there are isn't known: as in MAME)
	STEPS = 4,                                        // of the AY-3-8910, to a sample
	SIDE = 256, HEIGHT = 234, TOP = 11,
	SHARED = 0x800, SOURCE = 0x4000, NOTHING = 8,     // what the copier doesn't write
	QUESTIONS = 6,
};
enum Port { PLAYERS, SWITCHES, QUESTION, PORTS = QUESTION + QUESTIONS };
enum Copier { PLANES, FROM, TO_Y = 3, TO_X, HIGH, WIDE, REGISTERS = 8 };

static struct {
	struct ArcZ80 cpu;
	struct ArcClock clock, stepClock, mcuClock;
	struct Psg psg;
	struct Mb88 mcu;
	uint8_t dots[SIDE * SIDE];                        // the front picture's color in the upper four bits
	uint8_t shared[SHARED];
	uint8_t registers[REGISTERS];
	uint8_t colors;                                   // the AY-3-8910's port A
	uint8_t o, p, r[4];                               // the MB8841's ports
	uint8_t turned;
	uint8_t late;
	uint8_t spare[7];
} board;
static struct {
	const uint32_t* port[PORTS];
	uint32_t colors[32][256];
	uint8_t source[SOURCE][4];
} hw;
static struct ArcZ80Bus bus;
static struct ArcStream noise;
static int drawn;                                     // the lines that are, since the last blank

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arcZ80Now());
}

// --- Drawing ---

static void drawTo(int end) {
	if (arcPictureSkipped) {
		return;
	}
	const uint32_t* const colors = hw.colors[board.colors >> 3];
	for (end = end < HEIGHT ? end : HEIGHT; drawn < end; drawn++) {
		int const y = TOP + drawn;
		const uint8_t* const from = board.dots + (board.turned ? SIDE - 1 - y : y) * SIDE;
		uint32_t* const to = arcPicture + drawn * SIDE;
		for (int x = 0; x < SIDE; x++) {
			to[x] = colors[from[board.turned ? SIDE - 1 - x : x]];
		}
	}
}

static void changes(void) {
	if (!arcMameLike) {
		drawTo((int) (nowTicks() * LINES / TICKS_FRAME) - (LINES - BLANK) - TOP);
	}
}

// Four dots at once, whose lower bits are in the data's lower half: into one or more of the two pictures' halves
static void dotsWrite(uint16_t address, uint8_t data) {
	static const struct { uint8_t shift, plane; } halves[] = { { 0, 8 }, { 2, 4 }, { 4, 2 }, { 6, 1 } };
	uint8_t* const to = board.dots + (address & 0xFF) * SIDE + ((address >> 8 & 0x3F) << 2);
	for (unsigned h = 0; h < 4; h++) {
		for (unsigned i = 0; i < 4 && (board.registers[PLANES] & halves[h].plane); i++) {
			unsigned const color = (data >> i & 1u) | (data >> i >> 4 & 1u) << 1;
			to[i] = (uint8_t) ((to[i] & ~(3u << halves[h].shift)) | color << halves[h].shift);
		}
	}
}

static void copy(void) {
	const uint8_t* const r = board.registers;
	unsigned from = r[FROM] | (unsigned) r[FROM + 1] << 8;
	for (unsigned column = 0; column <= r[WIDE]; column++) {
		for (unsigned row = 0; row <= r[HIGH]; row++, from++) {
			const uint8_t* const four = hw.source[from & (SOURCE - 1)];
			uint8_t* const to = board.dots + ((r[TO_Y] + row) & 0xFF) * SIDE + ((r[TO_X] + column) & 0x3F) * 4;
			for (unsigned i = 0; i < 4; i++) {
				if (four[i] != NOTHING) {
					to[i] = (uint8_t) ((r[PLANES] & 1 ? four[i] << 4 : to[i] & 0xF0) | (r[PLANES] & 4 ? four[i] : to[i] & 0x0F));
				}
			}
		}
	}
}

// --- The MB8841 ---

static uint8_t mcuReads(void) {
	unsigned const asked = (board.r[2] << 4 | board.r[1]) & 0x3Fu;
	if (!(board.r[0] & 1)) {
		return board.shared[(board.p & 7) << 8 | board.o] & 15;
	}
	for (unsigned i = 0; i < QUESTIONS; i++) {
		if (!(asked >> i & 1)) {
			return *hw.port[QUESTION + i] & 15;
		}
	}
	return 15;
}

static uint8_t mcuIn(unsigned port) {
	return board.r[port & 3] | (port ? 0 : 4);
}

static void mcuOut(unsigned port, uint8_t data) {
	if (port == 0) {
		if (!(data & 2)) {
			board.shared[(board.p & 7) << 8 | board.o] = 0xF0 | board.r[3];
		}
		board.turned = data >> 3 & 1;
	}
	board.r[port & 3] = data;
}

static void mcuO(uint8_t data, bool upper) {
	(void) upper;
	board.o = data;
}

static void mcuP(uint8_t data) {
	board.p = data;
}

static struct Mb88Bus mcuBus = { .mask = 0x7FF, .k = mcuReads, .in = mcuIn, .out = mcuOut, .o = mcuO, .p = mcuP };

static void mcuTo(uint64_t ticks) {
	mb88Run(&board.mcu, &mcuBus, arcCycles(&board.mcuClock, ticks));
}

// --- The Z80's bus ---

static uint8_t readOther(uint16_t address) {
	return (address & 0xFC00) == 0xC000 ? (uint8_t) *hw.port[address & 0x200 ? SWITCHES : PLAYERS] : 0;
}

static void writeOther(uint16_t address, uint8_t data) {
	if ((address & 0xC000) == 0x8000) {
		changes();
		dotsWrite(address, data);
	} else if (address >> 12 == 0xE) {
		board.registers[address & 7] = data;
		if ((address & 7) == WIDE) {
			changes();
			copy();
		}
	}
}

static void portsOut(unsigned port, uint8_t data) {
	if (port == 0) {
		changes();
		board.colors = data;
		return;
	}
	mcuTo(nowTicks());
	mb88Irq(&board.mcu, !(data & 0x20));
	if (!(data & 0x10)) {
		board.mcu.held = 1;
	} else if (board.mcu.held) {
		mb88Reset(&board.mcu);
		board.mcu.held = 0;
	}
}

static const struct PsgWiring wiring = { .steps = STEPS, .out = portsOut };

static uint8_t nothingIn(uint16_t port) {
	(void) port;
	return 0;
}

static void portOut(uint16_t port, uint8_t data) {
	if ((port & 0xFE00) == 0xC800) {
		psgAddress(&board.psg, data);
	} else if ((port & 0xFE00) == 0xCA00) {
		psgTo(&board.psg, &wiring, arcCycles(&board.stepClock, nowTicks()), &noise);
		psgWrite(&board.psg, &wiring, data);
	}
}

static void taken(void) {
	board.cpu.irq = 0;
}

// --- Loading ---

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) CPU_HERTZ * arcCpuPercent / 100, board.clock.base = HERTZ;
	board.stepClock.hertz = SOUND_HERTZ, board.stepClock.base = (uint64_t) HERTZ * PSG_CLOCKS;
	board.mcuClock.hertz = MCU_HERTZ, board.mcuClock.base = (uint64_t) HERTZ * MB88_CLOCKS;
}

static void stateLoaded(void) {
	clocksSet();
	board.clock.rest %= board.clock.base, board.stepClock.rest %= board.stepClock.base, board.mcuClock.rest %= board.mcuClock.base;
	arcZ80Loaded(&board.cpu), mb88Loaded(&board.mcu);
	psgLoaded(&board.psg), arcStreamLoaded(&noise);
	board.mcu.held &= 1, board.turned &= 1, board.late &= 1, board.p &= 15;
	for (unsigned i = 0; i < 4; i++) {
		board.r[i] &= 15;
	}
}

static void unload(void) {
	memset(&hw, 0, sizeof(hw));
}

// The five highest of thirteen lines come from the AY-3-8910: each picture's on, and which of the front one's colors are darker while its lowest
// bit is there. The front picture hides the rear one
static void colorsMake(void) {
	for (unsigned i = 0; i < 32 * 256; i++) {
		bool const frontOn = i >> 12 & 1, rearOn = i >> 11 & 1;
		bool const darkBlue = i >> 10 & 1, darkGreen = i >> 9 & 1, darkRed = i >> 8 & 1;
		bool const az = i >> 7 & 1, ar = i >> 6 & 1, ag = i >> 5 & 1, ab = i >> 4 & 1, bz = i >> 3 & 1, br = i >> 2 & 1, bg = i >> 1 & 1, bb = i & 1;
		bool const front = frontOn && (az || ar || ag || ab);
		bool const red = front ? ar : rearOn && bz, redLow = front ? ar && !(darkRed && az) : rearOn && br;
		bool const green = front ? ag : rearOn && bb, greenLow = front ? ag && !(darkGreen && az) : rearOn && bg;
		bool const blueLow = ab && !(darkBlue && az);
		unsigned const r = red * 115u + redLow * 77u + (red || redLow) * 63u, g = green * 117u + greenLow * 75u + (green || greenLow) * 63u;
		hw.colors[i >> 8][i & 0xFF] = r << 16 | g << 8 | (ab * 192u + blueLow * 63u);
	}
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "IN0", "DSW1", "COM0", "COM1", "COM2", "COM3", "COM4", "COM5" };
	const struct ArcMemory *const program = arcMemory("maincpu"), *const pictures = arcMemory("gfx1"), *const mcu = arcMemory("mcu");
	memset(&hw, 0, sizeof(hw));
	if (!program || program->size < 0x8000 || !pictures || pictures->size < 2 * SOURCE || !mcu || mcu->size < 0x800) {
		snprintf(problem, size, "ROMs are missing");
		return false;
	}
	for (unsigned i = 0; i < SOURCE; i++) {
		unsigned const low = pictures->data[i], high = pictures->data[SOURCE + i];
		for (unsigned dot = 0; dot < 4; dot++) {
			hw.source[i][dot] = (uint8_t) ((low >> dot & 1) | (low >> dot >> 4 & 1) << 1 | (high >> dot & 1) << 2 | (high >> dot >> 4 & 1) << 3);
		}
	}
	colorsMake();
	mcuBus.program = mcu->data;
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.in = nothingIn, bus.out = portOut, bus.acknowledge = taken;
	arcZ80Map(&bus, 0x0000, 0x7FFF, program->data, NULL);
	arcZ80Map(&bus, 0xD000, 0xD7FF, board.shared, board.shared);
	arcZ80Map(&bus, 0xD800, 0xDFFF, board.shared, board.shared);

	arcOutput.width = SIDE, arcOutput.height = HEIGHT;
	arcOutput.frameRate = 60, arcOutput.aspect = 4.0 / 3.0, arcOutput.soundRate = (double) SOUND_HERTZ / PSG_CLOCKS / STEPS;
	arcWork = arcWatched[0] = (struct ArcWork) { board.shared, SHARED, 0xD000 };
	arcWatched[1] = (struct ArcWork) { board.dots, sizeof(board.dots), 0x8000 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&noise);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	arcZ80Power(&board.cpu), mb88Power(&board.mcu);
	board.cpu.event = INT64_MAX, board.cpu.vector = 0xFF;
	psgPower(&board.psg);
	arcStreamSet(&noise, arcOutput.soundRate, arcOutput.soundRate, 0.50 * 0.5);
	board.late = arcMameLike;        // (MAME's screens start at a blank that nobody is told of)
}

// From one blank's start to the next. The Z80 and the MB8841 talk through the RAM that they share, so they go on in turns
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	enum { TURNS = 100 };
	clocksSet();
	drawn = 0;
	board.cpu.irq |= !board.late;
	board.late = 0;
	for (unsigned i = 1; i <= TURNS; i++) {
		uint64_t const until = (uint64_t) TICKS_FRAME * i / TURNS;
		arcZ80Run(&board.cpu, &bus, arcCycles(&board.clock, until));
		mcuTo(until);
	}
	drawTo(HEIGHT);

	psgTo(&board.psg, &wiring, arcCycles(&board.stepClock, TICKS_FRAME), &noise);
	unsigned const n = noise.count - 1;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&noise, sums, n);
	arcSoundFinish(sums, n);
	psgFrame(&board.psg, arcClockFrame(&board.stepClock, TICKS_FRAME));
	arcZ80Frame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
	board.mcu.clock -= arcClockFrame(&board.mcuClock, TICKS_FRAME);
}

static void mode(void) {
}

const struct ArcBoard arabianBoard = { "Sun Electronics' arabian", load, unload, power, frame, mode };
