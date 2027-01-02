/* Copyright (c) Juergen Buchmueller
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * After MAME's meadows/lazercmd.cpp (GPL-2.0+). */

// Meadows Games' board of 1976: a 2650, letters of 8 by 8 dots on a picture of 32 by 23 places, to whose right and below each of them can have a line, one
// marker, and up to four outputs that the program itself beats the sound out of. The picture has one color; the glass before it colors it on two cabinets.

#include "lazercmd.h"
#include "../cpu2650.h"
#include "../dac.h"

#include <stdio.h>
#include <string.h>

enum {
	FRAMES = 60, TICKS_FRAME = 960000, BASE_HERTZ = TICKS_FRAME * FRAMES, CPU_HERTZ = 2000000, CPU_PARTS = 3,  // (8 MHz by 12)
	RATE = 48000, DAC_TICKS = BASE_HERTZ / RATE,
	COLUMNS = 32, ROWS = 23, CELL_WIDTH = 8, CELL_HEIGHT = 10, FONT_HEIGHT = 8, FONT = 0xA00, WIDTH = COLUMNS * CELL_WIDTH,
	RAM = 0x300, MAP_AT = 0x20, SENSE_COUNTS = 64 * 128,
	INVERTED = 0x20, LARGE = 0x40, VOICE = 8192,
	GREY = 0xB0B0B0, WHITE = 0xFFFFFF,
};
enum Glass { CLEAR_GLASS, ONE_COLOR, TWO_COLORS };
enum Port { IN0, IN1, IN2, IN3, DSW, PORTS };
static const struct Machine {
	const char* name;
	int lines, height;                   // all of them, and those that are seen
	uint8_t voices;                      // which of its outputs are there
	bool senses, marks;
	uint8_t glass;
} machines[] = {
	{ "lazercmd", 256, 230, 0xF0, true, true, TWO_COLORS }, { "medlanes", 240, 240, 0x30, true, true, ONE_COLOR }, { "bbonk", 240, 230, 0x30, false, false, CLEAR_GLASS },
};

static struct {
	struct Arc2650 cpu;
	struct ArcClock clock;
	struct ArcDac dac;
	uint32_t count;                      // of every second line from the top of the first whole picture on, as if this frame had begun at its top
	uint8_t ram[RAM];
	uint8_t markX, markY, control;
	uint8_t spare;
} board;
static struct {
	const struct Machine* machine;
	const uint32_t* port[PORTS];
	const uint8_t* font;
} hw;
static struct Arc2650Bus bus;
static struct ArcStream said;

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, board.cpu.clock);
}

static uint32_t countAt(uint64_t ticks) {
	unsigned const lines = (unsigned) hw.machine->lines, line = (unsigned) (ticks * lines / TICKS_FRAME) + (unsigned) hw.machine->height % lines;
	uint32_t const count = board.count + line / 2;
	return (int32_t) count > 0 ? count : 0;
}

static uint8_t readOther(uint16_t at) {
	uint32_t const count = countAt(nowTicks());
	switch (at) {
	case 0x1F00: return (uint8_t) *hw.port[IN0];
	case 0x1F01: return (uint8_t) *hw.port[IN1];
	case 0x1F02: return (uint8_t) *hw.port[IN3];
	case 0x1F03: return (uint8_t) *hw.port[IN2];
	case 0x1F04: return (uint8_t) ((count >> 4 & 1) << 3 | (count >> 5 & 1) << 2 | (count >> 6 & 1) << 1 | (count >> 7 & 1));
	case 0x1F05: return count & 15;
	case 0x1F06: return board.markX;
	case 0x1F07: return board.markY;
	default: return 0;
	}
}

static void writeOther(uint16_t at, uint8_t data) {
	if (at == 0x1F00) {
		unsigned on = 0;
		for (unsigned bit = 4; bit < 8; bit++) {
			on += (data & hw.machine->voices) >> bit & 1;
		}
		arcDacTo(&board.dac, DAC_TICKS, (int64_t) nowTicks(), &said);
		arcDacLevels(&board.dac, (int16_t) (on * (VOICE - 1)), (int16_t) (on * (VOICE - 1)));
	} else if (at == 0x1F01 && hw.machine->marks) {
		board.markY = data;
	} else if (at == 0x1F02 && hw.machine->marks) {
		board.markX = data;
	} else if (at == 0x1F03) {
		board.control = data;
	}
}

static uint8_t own(unsigned which) {
	return which == ARC_2650_DATA ? *hw.port[DSW] & 0x0F : 0;
}

static bool sense(void) {
	return hw.machine->senses && countAt(nowTicks()) / SENSE_COUNTS & 1;
}

// --- The picture ---

static uint32_t glass(int x, int y, uint32_t color) {
	static const uint8_t parts[3][3] = { { 51, 255, 26 }, { 255, 204, 26 }, { 46, 255, 46 } };  // the green and the yellow of the one, and the other's green
	if (arcMameLike || !hw.machine->glass) {
		return color;
	}
	bool const left = x < WIDTH / 2, edge = y < CELL_HEIGHT || y >= (ROWS - 1) * CELL_HEIGHT;
	const uint8_t* const part = parts[hw.machine->glass == TWO_COLORS ? left != edge : 2];
	return (color >> 16) * part[0] / 255 << 16 | (color >> 8 & 0xFF) * part[1] / 255 << 8 | (color & 0xFF) * part[2] / 255;
}

static void show(void) {
	bool const inverted = (*hw.port[DSW] ^ board.control) & INVERTED;
	uint32_t* to = arcPicture;
	int const size = *hw.port[DSW] & LARGE ? 4 : 2, markX = board.markX - 1, markY = (board.markY & 7) * 2 + (board.markY >> 3) * CELL_HEIGHT - CELL_HEIGHT;
	for (int y = 0; y < hw.machine->height; y++) {
		int const row = y / CELL_HEIGHT, line = y % CELL_HEIGHT;
		for (int x = 0; x < WIDTH; x++) {
			unsigned const code = row < ROWS ? board.ram[MAP_AT + row * COLUMNS + x / CELL_WIDTH] : 0;
			unsigned bits = row >= ROWS ? 0 : line < FONT_HEIGHT ? hw.font[(code & 0x3F) * FONT_HEIGHT + (unsigned) line] : 0xFF;
			bits = code & 0x40 && line == CELL_HEIGHT - 1 ? 0 : code & 0x80 ? bits & 0xFE : bits;
			bool const dark = (bits >> (7 - x % CELL_WIDTH) & 1) != (row < ROWS && inverted);
			bool const mark = y >= markY && y < markY + 2 && x >= markX && x < markX + size;
			*to++ = glass(x, y, mark ? WHITE : dark ? 0 : GREY);
		}
	}
}

// --- Loading ---

static void clocksSet(void) {
	arcClockRate(&board.clock, (uint64_t) CPU_HERTZ * arcCpuPercent / 100, (uint64_t) BASE_HERTZ * CPU_PARTS);
}

static void stateLoaded(void) {
	clocksSet();
	arc2650Loaded(&board.cpu);
	arcDacLoaded(&board.dac, DAC_TICKS);
	arcStreamLoaded(&said);
}

static void unload(void) {
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "IN0", "IN1", "IN2", "IN3", "DSW" };
	const struct ArcMemory *const program = arcMemory("maincpu"), *const font = arcMemory("chars");
	memset(&hw, 0, sizeof(hw));
	for (unsigned i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		hw.machine = !strcmp(machines[i].name, arcGame.set->machine) ? &machines[i] : hw.machine;
	}
	if (!hw.machine || !program || program->size < 0xC00 || !font || font->size < FONT + 0x200) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	hw.font = font->data + FONT;

	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.inOwn = own, bus.sense = sense;
	arc2650Map(&bus, 0x0000, 0x0BFF, program->data, NULL);
	if (program->size >= 0x1800) {
		arc2650Map(&bus, 0x1000, 0x17FF, program->data + 0x1000, NULL);
	}
	arc2650Map(&bus, 0x1C00, 0x1EFF, board.ram, board.ram);

	arcOutput.width = WIDTH, arcOutput.height = (unsigned) hw.machine->height;
	arcOutput.frameRate = FRAMES, arcOutput.soundRate = RATE, arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { board.ram, RAM, 0x1C00 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&said);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	arc2650Power(&board.cpu);
	arcDacPower(&board.dac);
	board.count = 1u - (uint32_t) hw.machine->lines / 2;
	arcStreamSet(&said, RATE, RATE, 0.99 * 32768 / VOICE);
}

// From one blank's start to the next
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	clocksSet();
	arc2650Run(&board.cpu, &bus, arcCycles(&board.clock, TICKS_FRAME));
	show();
	arcDacTo(&board.dac, DAC_TICKS, TICKS_FRAME, &said);
	unsigned const n = said.count - 1;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&said, sums, n);
	arcSoundFinish(sums, n);
	arcDacFrame(&board.dac, TICKS_FRAME);
	arc2650Frame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
	board.count += (uint32_t) hw.machine->lines / 2;
}

static void mode(void) {
}

const struct ArcBoard lazercmdBoard = { "Meadows Games' board of 1976", load, unload, power, frame, mode };
