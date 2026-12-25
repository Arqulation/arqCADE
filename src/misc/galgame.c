/* Copyright (c) Mariusz Wojcieszek
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's misc/galgame.cpp (BSD-3-Clause). */

// Computer Recreations' machine of 1971: a PDP-11/20 with DEC's arithmetic unit, and a monitor that it draws dots on one by one. MAME has a T-11 in the
// PDP-11's place, and so has this. Its program is a listing, as the assembler printed it on 19 November 1971.

#include "galgame.h"
#include "../cput11.h"

#include <stdio.h>
#include <string.h>

enum {
	CPU_HERTZ = 3000000, FRAMES = 60, SOUND_HERTZ = 48000, SIZE = 512, RAM = 0x2000, DOTS = 2048,
	END_OF_LIST = 0x0101, CLOCK_ON = 0x40, VECTOR = 0100, MODE = 5 << 13,
};

static struct {
	struct ArcT11 cpu;
	struct ArcClock clock;
	uint8_t ram[RAM];
	uint16_t dots[2][DOTS][2];                     // those that are seen, and those that come next
	uint16_t count[2];
	uint16_t at[2];                                // x and y
	int16_t ac, mq;                                // the arithmetic unit's: the upper and the lower half
	uint16_t clockOn;                              // the mains' clock, whose ticks are interrupts
	uint8_t ticked;                                // the list has not been handed over since the last
	uint8_t late;
} board;
static struct {
	const uint32_t *coins, *switches;
	uint8_t program[RAM];
} hw;
static struct ArcT11Bus bus;

// --- The arithmetic unit: KE11 ---

enum { DIVIDE, AC, MQ, MULTIPLY, SHIFT = 6, SHIFT_SIGNED };

static void arithmetic(unsigned n, uint16_t data) {
	int32_t both = (int32_t) ((uint32_t) (uint16_t) board.ac << 16 | (uint16_t) board.mq);
	int16_t const by = (int16_t) data;
	switch (n) {
	case DIVIDE:
		if (by == -1) {                            // (a difference, which can't overflow as the division would)
			board.mq = (int16_t) (uint16_t) (0u - (uint32_t) both), board.ac = 0;
		} else {
			board.mq = by ? (int16_t) (both / by) : 0, board.ac = by ? (int16_t) (both % by) : 0;
		}
		return;
	case AC: board.ac = by; return;
	case MQ: board.mq = by, board.ac = by < 0 ? -1 : 0; return;
	case MULTIPLY: both = board.mq * by; break;
	case SHIFT: case SHIFT_SIGNED:                 // to the left, or by a number below 0 to the right
		data &= 63;
		both = data < 32 ? (int32_t) ((uint32_t) both << data)
			: n == SHIFT ? (int32_t) ((uint64_t) (uint32_t) both >> (64 - data)) : (int32_t) ((int64_t) both >> (64 - data));
		break;
	default: return;
	}
	board.ac = (int16_t) (both >> 16), board.mq = (int16_t) both;
}

// --- Its bus ---

static uint16_t readOther(uint16_t at, uint16_t mask) {
	(void) mask;
	switch (at) {
	case 0177302: return (uint16_t) board.ac;
	case 0177304: return (uint16_t) board.mq;
	case 0177522: return board.at[1];
	case 0177524: return (uint16_t) *hw.coins;
	case 0177532: return board.at[0];
	case 0177534: return (uint16_t) *hw.switches;
	default: return 0;
	}
}

static void writeOther(uint16_t at, uint16_t data, uint16_t mask) {
	(void) mask;
	if (at >= 0177300 && at < 0177320) {
		arithmetic(at >> 1 & 7, data);
	} else if (at == 0177532) {
		board.at[0] = data;
	} else if (at == 0177546) {
		board.clockOn = data;
	} else if (at == 0177522) {                    // the second half of a place: a dot; or the end of them, if a tick has come since
		board.at[1] = data;
		if (data != END_OF_LIST) {
			unsigned const n = board.count[1];
			if (n < DOTS) {
				board.dots[1][n][0] = board.at[0], board.dots[1][n][1] = data;
				board.count[1]++;
			}
		} else if (board.ticked) {
			memcpy(board.dots[0], board.dots[1], sizeof(board.dots[0]));
			board.count[0] = board.count[1], board.count[1] = 0;
			board.ticked = 0;
		}
	}
}

static uint8_t acknowledge(unsigned lines) {
	(void) lines;
	board.cpu.lines = 0;
	return VECTOR;
}

// --- The picture ---

static void show(void) {
	if (arcPictureSkipped) {
		return;
	}
	memset(arcPicture, 0, (size_t) arcOutput.width * SIZE * sizeof(arcPicture[0]));
	for (unsigned i = 0; i < board.count[0]; i++) {
		arcPicture[(board.dots[0][i][0] >> 7) * arcOutput.width + (board.dots[0][i][1] >> 7)] = 0xFFFFFF;  // (the monitor lies on its side)
	}
}

// --- Loading ---

// Octal digits; -1 if there is something else
static long octal(const char* at, unsigned digits) {
	long number = 0;
	for (; digits; digits--, at++) {
		if (*at < '0' || *at > '7') {
			return -1;
		}
		number = number * 8 + *at - '0';
	}
	return number;
}

// The listing's lines: a number, an address, and up to three words or a byte in octal, each in its column, before what the programmer wrote
static bool programRead(const struct ArcMemory* listing) {
	static uint8_t const columns[3] = { 15, 22, 29 };
	unsigned words = 0;
	for (size_t from = 0, end; from < listing->size && listing->data[from]; from = end + 2) {
		char line[41] = { 0 };                     // (as much of it as has numbers)
		for (end = from; end < listing->size && listing->data[end] != '\r'; end++) {
			if (end - from < sizeof(line) - 1) {
				line[end - from] = (char) listing->data[end];
			}
		}
		long at = octal(line + 7, 6);
		if (at < 0 || at >= RAM - 6) {
			continue;
		}
		long const byte = octal(line + 18, 3);
		if (octal(line + columns[0], 6) < 0 && byte >= 0 && line[15] == ' ') {
			hw.program[at] = (uint8_t) byte;
		}
		for (unsigned i = 0; i < 3; i++) {
			long const word = octal(line + columns[i], 6);
			if (word < 0) {
				break;
			}
			hw.program[at] = (uint8_t) word, hw.program[at + 1] = (uint8_t) (word >> 8);
			at += 2, words++;
		}
	}
	return words > 1000;
}

static void clocksSet(void) {
	uint64_t const rest = board.clock.rest;
	arcClockSet(&board.clock, CPU_HERTZ, CPU_HERTZ);
	board.clock.rest = rest % board.clock.base;
}

static void stateLoaded(void) {
	clocksSet();
	arcT11Loaded(&board.cpu);
	board.count[0] = board.count[0] < DOTS ? board.count[0] : DOTS, board.count[1] = board.count[1] < DOTS ? board.count[1] : DOTS;
	board.ticked &= 1, board.late &= 1;
}

static void unload(void) {
}

static bool load(char* problem, size_t size) {
	// What a loader would have done: MOV #0, R0; MTPS R0; JMP 000500
	static uint16_t const start[5] = { 0012700, 0000000, 0106400, 0000167, 0000500 - 10 };
	const struct ArcMemory* const listing = arcMemory("code");
	memset(&hw, 0, sizeof(hw));
	if (!listing || !programRead(listing)) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	for (unsigned i = 0; i < 5; i++) {
		hw.program[2 * i] = (uint8_t) start[i], hw.program[2 * i + 1] = (uint8_t) (start[i] >> 8);
	}
	hw.coins = arcPort("COINAC"), hw.switches = arcPort("SR");
	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.acknowledge = acknowledge;
	arcT11Map(&bus, 0, RAM - 1, board.ram, board.ram);

	arcOutput.width = SIZE, arcOutput.height = SIZE;
	arcOutput.frameRate = FRAMES;
	arcOutput.soundRate = SOUND_HERTZ;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { board.ram, RAM, 0 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	memcpy(board.ram, hw.program, RAM);            // (which its loader would have put there)
	arcT11Power(&board.cpu, MODE);
	board.cpu.vectored = 1;
	board.late = 1;                                // (the first tick is one of them after the start)
}

static void frame(void) {
	static int32_t sums[2 * SOUND_HERTZ / FRAMES];
	if (!board.late && board.clockOn & CLOCK_ON) {
		board.cpu.lines = 1, board.ticked = 1;
	}
	board.late = 0;
	int64_t const cycles = arcCycles(&board.clock, CPU_HERTZ / FRAMES);
	arcT11Run(&board.cpu, &bus, cycles);
	show();
	arcSoundFinish(sums, SOUND_HERTZ / FRAMES);
	arcT11Frame(&board.cpu, arcClockFrame(&board.clock, CPU_HERTZ / FRAMES));
}

static void mode(void) {
}

const struct ArcBoard galgameBoard = { "Computer Recreations' machine of 1971", load, unload, power, frame, mode };
