/* Copyright (c) Tomasz Slanina
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's misc/vampire.cpp (BSD-3-Clause). */

// Entertainment Enterprises' board of 1983: a 6809, a copier that fills shapes of single bits from ROM into the one of two pictures that isn't shown,
// and a 6502 with a PSG, which counts its time by an 8253.

#include "vampire.h"
#include "../cpu6502.h"
#include "../cpu6809.h"
#include "../pit8253.h"
#include "../psg.h"

#include <stdio.h>
#include <string.h>

enum {
	TICKS_FRAME = 100000, TICKS_CYCLE = 3, TICKS_STEP = 48, STEPS_SAMPLE = 3,  // a tick is a sixth of a microsecond; a cycle: of both processors and the 8253
	WIDTH = 256, HEIGHT = 224, TOP = 16, PICTURE = 256 * 256, RAM = 0x2000, SHAPES = 0x1000, SOUND_RAM = 0x400, DOTS = 0x4000, COLORS = 256,
};
enum Port { PLAYER1, PLAYER2, DSW1, DSW2, PORTS };
enum Control { SECOND_SHOWN = 0x10, SHAPES_LOCKED = 0x40 };  // (80: the picture turned over, which nobody has seen yet)

static struct {
	struct Arc6809 cpu;
	struct Arc6502 sound;
	struct Pit8253 pit;
	struct Psg psg;
	struct ArcClock clock, stepClock;
	int64_t counted;                                   // how far the 8253 has run, in cycles
	uint8_t ram[RAM], shapes[SHAPES], soundRam[SOUND_RAM];
	uint8_t picture[2][PICTURE];
	uint16_t last;                                     // the byte of the shapes that was written last
	uint8_t control, down, right;                      // the copier's: where all shapes go
	uint8_t command, waits;                            // for the 6502
	uint8_t late;
} board;
static struct {
	const uint32_t* port[PORTS];
	const uint8_t* dots;
	uint8_t program[0x8000], soundProgram[0x1000];
	uint32_t colors[COLORS];
} hw;
static struct Arc6809Bus bus;
static struct Arc6502Bus soundBus;
static struct ArcStream notes;

// --- The sound: its cycles are the 6809's ---

static struct PsgWiring const wiring = { .steps = STEPS_SAMPLE };

static void countTo(int64_t now) {
	for (unsigned i = 0; i < PIT8253_COUNTERS; i++) {
		pit8253Run(&board.pit, i, now - board.counted);
	}
	board.counted = now;
}

static uint8_t soundRead(uint16_t at) {
	if (at == 0x6000) {
		return board.command;
	} else if ((at & ~3u) == 0xA008) {
		countTo(board.sound.clock);
		return pit8253Read(&board.pit, at & 3);
	} else if (at == 0xA00C) {
		countTo(board.sound.clock);
		return (uint8_t) (board.pit.counter[0].out << 6);
	}
	return 0;
}

static void soundWrite(uint16_t at, uint8_t data) {
	if (at == 0x8000) {
		board.waits = 0;
	} else if (at == 0xA000 || at == 0xA001) {
		psgTo(&board.psg, &wiring, arcCycles(&board.stepClock, arcTicks(&board.clock, board.sound.clock)), &notes);
		if (at & 1) {
			psgAddress(&board.psg, data);
		} else {
			psgWrite(&board.psg, &wiring, data);
		}
	} else if ((at & ~3u) == 0xA008) {
		countTo(board.sound.clock);
		pit8253Write(&board.pit, at & 3, data);
	}
}

static void soundTo(int64_t cycles) {
	arc6502Run(&board.sound, &soundBus, cycles);
}

// --- The copier: from the slot written last to the one that is marked as the end ---

static void copy(void) {
	uint8_t* const to = board.picture[board.control & SECOND_SHOWN ? 1 : 0];
	for (unsigned i = board.last >> 3; i < SHAPES / 8; i++) {
		const uint8_t* const slot = &board.shapes[i * 8];
		unsigned const from = (unsigned) (slot[0] << 8 | slot[1]) << 3;
		int const height = 256 - slot[2], width = (32 - slot[3]) * 8, left = slot[7] + board.right;
		bool const solid = slot[0] & 0x80, up = !(slot[4] & 0x20);
		for (int y = 0; y < height; y++) {
			int const line = slot[6] + (up ? -y : y) + board.down;
			for (int x = 0; x < width && left + x < 256 && line >= 0 && line < 256; x++) {
				unsigned const bit = from + (unsigned) (y * 256 + x);
				if (solid || hw.dots[(bit >> 3) & (DOTS - 1)] << (bit & 7) & 0x80) {
					to[line * 256 + left + x] = slot[5];
				}
			}
		}
		if (slot[4] & 0x80) {
			break;
		}
	}
}

// --- The main bus ---

static uint8_t readOther(uint16_t at) {
	switch (at) {
	case 0x07F0: return (uint8_t) *hw.port[PLAYER1];
	case 0x07F1: return (uint8_t) *hw.port[PLAYER2];
	case 0x07F2: return (uint8_t) *hw.port[DSW1];
	case 0x07F3: return (uint8_t) *hw.port[DSW2];
	case 0x07F5:
		soundTo(board.cpu.clock);
		return board.waits ? 0 : 0x80;
	default: return 0;                                 // (0814 and 0815: a terminal, which only its non-maskable interrupt talks to)
	}
}

static void writeOther(uint16_t at, uint8_t data) {
	if (at == 0x07F4) {
		soundTo(board.cpu.clock);
		board.sound.cpu.nmi |= !board.waits;
		board.command = data, board.waits = 1;
	} else if (at == 0x07F8) {
		board.control = data;
	} else if (at == 0x07FA) {
		board.down = data;
	} else if (at == 0x07FB) {
		board.right = data;
		copy();
		arc6809Ask(&board.cpu, 1, 0);
	} else if (at >= 0x1000 && at < 0x1000 + SHAPES) {
		board.last = at & (SHAPES - 1);
		if (!(board.control & SHAPES_LOCKED)) {
			board.shapes[board.last] = data;
		}
	}
}

// --- Loading ---

static void stateLoaded(void) {
	uint64_t const rests[2] = { board.clock.rest, board.stepClock.rest };
	arc6809Loaded(&board.cpu);
	arc6502Loaded(&board.sound);
	pit8253Loaded(&board.pit);
	psgLoaded(&board.psg);
	arcStreamLoaded(&notes);
	arcClockSet(&board.clock, 1, TICKS_CYCLE);
	arcClockSet(&board.stepClock, 1, TICKS_STEP);
	board.clock.rest = rests[0] % TICKS_CYCLE, board.stepClock.rest = rests[1] % TICKS_STEP;
	board.counted = board.counted < -64 || board.counted > 64 ? 0 : board.counted;
	board.last &= SHAPES - 1, board.waits &= 1, board.late &= 1;
}

static void unload(void) {
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "IN1", "IN2", "DSW1", "DSW2" };
	const struct ArcMemory *const program = arcMemory("maincpu"), *const sound = arcMemory("audiocpu"), *const dots = arcMemory("gfx"), *const proms = arcMemory("proms");
	memset(&hw, 0, sizeof(hw));
	if (!program || program->size < 0x10000 || !sound || sound->size < 0x10000 || !dots || dots->size < DOTS || !proms || proms->size < COLORS) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	for (unsigned i = 0; i < COLORS; i++) {
		unsigned const bits = proms->data[i];
		hw.colors[i] = (bits >> 2 & 7) * 36 << 16 | (bits & 3) * 85 << 8 | (bits >> 5) * 36;
	}
	// (its vectors for IRQ and FIRQ are elsewhere: nobody knows yet what puts them on the bus)
	memcpy(hw.program, program->data + 0x8000, sizeof(hw.program));
	memcpy(hw.program + 0x7FF6, hw.program + 0x7FE0, 4);
	memcpy(hw.soundProgram, sound->data + 0xF000, sizeof(hw.soundProgram));
	hw.dots = dots->data;

	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther;
	arc6809Map(&bus, 0x1000, 0x1FFF, board.shapes, NULL);
	arc6809Map(&bus, 0x2000, 0x3FFF, board.ram, board.ram);
	arc6809Map(&bus, 0x8000, 0xFFFF, hw.program, NULL);
	memset(&soundBus, 0, sizeof(soundBus));
	soundBus.readOther = soundRead, soundBus.writeOther = soundWrite;
	arc6502Map(&soundBus, 0x0000, 0x03FF, board.soundRam, board.soundRam);
	arc6502Map(&soundBus, 0xF000, 0xFFFF, hw.soundProgram, NULL);

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = 60;
	arcOutput.soundRate = 60.0 * TICKS_FRAME / TICKS_STEP / STEPS_SAMPLE;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { board.ram, RAM, 0x2000 };
	arcWatched[1] = (struct ArcWork) { board.shapes, SHAPES, 0x1000 };
	arcWatched[2] = (struct ArcWork) { board.soundRam, SOUND_RAM, 0x0000 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&notes);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	arc6809Power(&board.cpu, &bus);
	arc6502Power(&board.sound, &soundBus);
	pit8253Power(&board.pit);
	psgPower(&board.psg);
	arcClockSet(&board.clock, 1, TICKS_CYCLE);
	arcClockSet(&board.stepClock, 1, TICKS_STEP);
	arcStreamSet(&notes, arcOutput.soundRate, arcOutput.soundRate, 0.5 * 0.5);
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

// From one blank's start to the next
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	if (!board.late) {
		arc6809Ask(&board.cpu, 0, 1);
	}
	board.late = 0;
	int64_t const cycles = arcCycles(&board.clock, TICKS_FRAME);
	arc6809Run(&board.cpu, &bus, cycles);
	soundTo(cycles);
	countTo(cycles);
	const uint8_t* const from = board.picture[board.control & SECOND_SHOWN ? 0 : 1] + TOP * 256;
	for (unsigned i = 0; i < WIDTH * HEIGHT; i++) {
		arcPicture[i] = hw.colors[from[i]];
	}
	psgTo(&board.psg, &wiring, arcCycles(&board.stepClock, TICKS_FRAME), &notes);
	unsigned const n = notes.count ? notes.count - 1 : 0;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&notes, sums, n);
	arcSoundFinish(sums, n);
	psgFrame(&board.psg, arcClockFrame(&board.stepClock, TICKS_FRAME));
	board.cpu.clock -= cycles, board.counted -= cycles;
	arc6502Frame(&board.sound, cycles);
	arcClockFrame(&board.clock, TICKS_FRAME);
}

static void mode(void) {
}

const struct ArcBoard vampireBoard = { "Entertainment Enterprises' board", load, unload, power, frame, mode };
