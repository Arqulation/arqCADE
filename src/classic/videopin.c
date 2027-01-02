/* Copyright (c) Sebastien Monassa
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's atari/videopin.cpp (BSD-3-Clause). */

// The board of videopin and solarwar: a 6502, a table of letters, and one ball. Its plunger is a lever with a flag that passes two lights: how long it takes
// from one to the other says how hard it was let go.

#include "videopincircuits.h"
#include "../cpu6502.h"

#include <stdio.h>
#include <string.h>

// MAME's picture has 60 frames of 263 lines a second. Time is in parts of a cycle, of which a line has a whole number. A frame begins with the blank.
enum { WIDTH = 304, HEIGHT = 256, LINES = 263, HERTZ = 756000, CYCLE = LINES, LINE = HERTZ / 60, FRAME = LINE * LINES, BLANK = LINE * (LINES - HEIGHT) };
enum { TICKS = HERTZ * CYCLE, DOG = 180, SAMPLES = 800, ROWS = 32, COLUMNS = 48 };
enum { IN0, IN1, DSW, SHOOTER, PORTS };

static struct {
	struct Arc6502 cpu;
	struct ArcClock clock;
	int64_t frames;                          // since it was switched on: the plunger's time
	int64_t pushed, released;                // when the plunger was
	uint8_t ram[0x200], map[0x600];          // (the map is read a column at a time)
	uint8_t shooter, isNmiOff, ballX, ballY;
	uint8_t dog, late;
	uint8_t spare[2];
} board;

static struct {
	uint8_t rom[0x2000];
	const uint8_t *tiles, *ball;
	const uint32_t* in[PORTS];
	struct ArcStream* sound;
} hw;
static struct Arc6502Bus bus;

static int64_t now(void) {                   // of the access under way
	return arcTicks(&board.clock, board.cpu.clock - 1);
}
static void tell(int node, unsigned data) {
	arcDiscreteWrite((uint64_t) now(), node, data);
}
static uint8_t port(unsigned n) {
	return (uint8_t) *hw.in[n];
}

// --- The map of the memory ---

static uint8_t shotRead(void) {              // where the flag is: at the first light, at the second, or at none
	double const second = TICKS;
	double const since = (double) (board.frames * FRAME + now() - board.released) / second;
	double const place = since * ((double) (board.released - board.pushed) / second + 0.2);
	uint8_t data = port(IN1) & 0x7F;
	data |= now() < BLANK ? 0x80 : 0;
	data &= place >= 0.000 && place <= 0.001 ? (uint8_t) ~1 : 0xFF;
	return data & (place >= 0.006 && place <= 0.007 ? (uint8_t) ~2 : 0xFF);
}

static uint8_t read(uint16_t at) {
	return at == 0x0800 ? shotRead() : at == 0x1000 ? port(IN0) : at == 0x1800 ? port(DSW) : 0;
}

static void outWrite(unsigned which, uint8_t data, int64_t at) {
	uint64_t const when = (uint64_t) at;
	if (!which) {
		board.isNmiOff = !(data & 0x10);
		board.cpu.cpu.nmi = board.isNmiOff ? false : board.cpu.cpu.nmi;
		arcDiscreteWrite(when, VIDEOPIN_OCTAVE_DATA, (1u << (~data & 7)) & 0xFE);
		return;
	}
	arcDiscreteWrite(when, VIDEOPIN_BELL_EN, data & 0x40);
	arcDiscreteWrite(when, VIDEOPIN_BONG_EN, data & 0x20);
	arcDiscreteWrite(when, VIDEOPIN_ATTRACT_EN, data & 0x80);
	arcDiscreteWrite(when, VIDEOPIN_VOL_DATA, data & 0x07);
}

static void write(uint16_t at, uint8_t data) {
	switch (at) {
	case 0x0800: tell(VIDEOPIN_NOTE_DATA, (uint8_t) ~data); break;
	case 0x0801: board.cpu.cpu.irq = 0; break;   // (and lamps)
	case 0x0802: board.dog = DOG; break;
	case 0x0804: board.ballX = data & 15, board.ballY = data >> 4; break;
	case 0x0805: case 0x0806: outWrite(at - 0x0805u, data, now()); break;
	default: break;
	}
}

// --- The picture ---

static unsigned placeOf(unsigned column, unsigned row) {
	return ROWS * ((column + 16) % COLUMNS) + row;
}

static void show(void) {
	for (unsigned y = 0; y < HEIGHT; y++) {
		uint32_t* const line = arcPicture + y * WIDTH;
		for (unsigned column = 0; column < WIDTH / 8; column++) {  // (the first column that is seen is the map's last)
			uint8_t const code = board.map[placeOf((column + COLUMNS - 1) % COLUMNS, y / 8)];
			uint8_t const dots = hw.tiles[(code & 0x3F) * 8 + (code & 0x40 ? 7 - (y & 7) : y & 7)];
			for (unsigned x = 0; x < 8; x++) {
				line[column * 8 + x] = dots >> (7 - x) & 1 ? 0xFFFFFF : 0x000000;
			}
		}
	}
	for (unsigned place = 0; place < ROWS * COLUMNS; place++) {
		unsigned const left = place % COLUMNS * 8 + 4, top = place / COLUMNS * 8;
		if (!(board.map[placeOf(place % COLUMNS, place / COLUMNS)] & 0x80)) {
			continue;
		}
		for (unsigned y = 0; y < 16 && top + y < HEIGHT; y++) {  // the ball's picture repeats, and a window of its size shows a part of it
			unsigned const down = (y + board.ballY) & 15;
			for (unsigned x = 0; x < 16 && left + x < WIDTH; x++) {
				unsigned const across = (x + board.ballX) & 15;
				if (hw.ball[down + (across & 8) * 2] >> (~across & 7) & 1) {
					arcPicture[(top + y) * WIDTH + left + x] = 0xFFFFFF;
				}
			}
		}
		break;                                     // the first one only
	}
}

// --- The board ---

static void reset(void) {
	arc6502Reset(&board.cpu, &bus);
	arcDiscreteReset();
	board.cpu.cpu.irq = 0;
	board.dog = 0;                               // (it only starts when the program first resets it)
	outWrite(0, 0, 0), outWrite(1, 0, 0);
}

static void clockSet(void) {
	board.clock.hertz = (uint64_t) HERTZ * arcCpuPercent / 100;
	board.clock.base = TICKS;
}

static void stateLoaded(void) {
	clockSet();
	board.clock.rest %= board.clock.base;
	arc6502Loaded(&board.cpu);
	board.isNmiOff &= 1, board.ballX &= 15, board.ballY &= 15, board.late &= 1;
	board.frames = board.frames < 0 || board.frames > INT32_MAX ? 0 : board.frames;
	int64_t const most = (board.frames + 1) * FRAME;
	board.pushed = board.pushed < 0 || board.pushed > most ? 0 : board.pushed;
	board.released = board.released < 0 || board.released > most ? 0 : board.released;
	board.cpu.event = INT64_MAX;
}

static void unload(void) {
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	memset(&hw, 0, sizeof(hw));
	const struct ArcMemory* const rom = arcMemory("maincpu");
	const struct ArcMemory* const tiles = arcMemory("tiles");
	const struct ArcMemory* const ball = arcMemory("ball");
	if (!rom || rom->size < 0x4000 || !tiles || tiles->size < 0x200 || !ball || ball->size < 0x20) {
		snprintf(problem, size, "this set isn't one that the board knows");
		return false;
	}
	memcpy(hw.rom, rom->data + 0x2000, 0x2000);
	hw.tiles = tiles->data, hw.ball = ball->data;
	static const char* const tags[PORTS] = { "IN0", "IN1", "DSW", "IN2" };
	for (unsigned i = 0; i < PORTS; i++) {
		hw.in[i] = arcPort(tags[i]);
	}

	arcOutput.aspect = 4.0 / 3.0;
	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = 60.0, arcOutput.soundRate = SAMPLES * arcOutput.frameRate;
	memset(&bus, 0, sizeof(bus));
	bus.kind = ARC_6502;
	arc6502Map(&bus, 0x0000, 0x01FF, board.ram, board.ram);
	arc6502Map(&bus, 0x0200, 0x07FF, board.map, board.map);
	arc6502Map(&bus, 0x2000, 0x3FFF, hw.rom, NULL);
	arc6502Map(&bus, 0xE000, 0xFFFF, hw.rom, NULL);
	bus.readOther = read, bus.writeOther = write;
	arcWork = (struct ArcWork) { board.ram, sizeof(board.ram), 0 };
	arcWatched[0] = arcWork;
	arcWatched[1] = (struct ArcWork) { board.map, sizeof(board.map), 0x0200 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	if (!arcDiscreteLoad(videopinCircuit(), TICKS, NULL, problem, size)) {
		unload();
		return false;
	}
	hw.sound = arcDiscreteOutput(0, arcOutput.soundRate, 1.0);
	return true;
}

static void power(void) {
	memset(&board, 0, sizeof(board));
	clockSet();
	arc6502Power(&board.cpu, &bus);
	arcDiscretePower();
	reset();
	board.cpu.event = INT64_MAX;
	board.late = arcMameLike;
}

static void plungerSeen(int64_t at) {
	uint8_t const held = port(SHOOTER);
	if (held == board.shooter) {
		return;
	}
	board.shooter = held;
	*(held ? &board.pushed : &board.released) = board.frames * FRAME + at;
	if (!held && !board.isNmiOff) {
		board.cpu.cpu.nmi = true;
	}
}

static void frame(void) {
	if (!board.late && board.dog && !--board.dog) {
		reset();
	}
	int64_t const cycles = arcCycles(&board.clock, FRAME);
	for (unsigned line = board.late ? 32 : 0; line < HEIGHT; line += 32) {  // 256, and 32 to 224 of the next picture
		int64_t const at = line ? (int64_t) (LINES - HEIGHT + line) * LINE : 0;
		arc6502Run(&board.cpu, &bus, arcCycles(&board.clock, (uint64_t) at));
		plungerSeen(at);
		board.cpu.cpu.irq = 1;
		arc6502Seen(&board.cpu);
	}
	arc6502Run(&board.cpu, &bus, cycles);
	if (!arcPictureSkipped) {
		show();
	}

	static int32_t sums[2 * SAMPLES];
	memset(sums, 0, sizeof(sums));
	arcDiscreteFrame(FRAME);
	arcStreamMix(hw.sound, sums, SAMPLES);
	arcSoundFinish(sums, SAMPLES);

	arc6502Frame(&board.cpu, cycles);
	arcClockFrame(&board.clock, FRAME);
	board.frames++;
	board.late = 0;
}

static void mode(void) {
}

const struct ArcBoard videopinBoard = { "Atari's board with one ball", load, unload, power, frame, mode };
