/* Copyright (c) Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's atari/akkaarrh.cpp (BSD-3-Clause). */

// Atari's prototype of 1982: a 6502, one map, which can show its first quarter four times as in mirrors, 64 sprites, 256 colors in RAM and two
// POKEYs. An ER2055 keeps its scores.

#include "akkaarrh.h"
#include "../cpu6502.h"
#include "../er2055.h"
#include "../pokey.h"
#include "../tiles.h"

#include <stdio.h>
#include <string.h>

// Time is in 1/945,000,000 of a second. A frame begins with the blank, which lasts the lines that aren't seen.
enum { SECOND = 945000000, FRAME = SECOND / 60, HERTZ = 1512000, VOICE_HERTZ = 1250000, VOICE_CYCLE = SECOND / VOICE_HERTZ };
enum { WIDTH = 256, HEIGHT = 240, LINES = 262, BLANK = (int64_t) FRAME * (LINES - HEIGHT) / LINES, SAMPLES = 800, VOICES = 2 };
enum { ASKINGS = 4, SPRITES = 64, WATCHDOG = 180 };  // interrupts in a frame, evenly; blanks after a kick (3 seconds)
#define NEVER INT64_MAX

static struct {
	struct Arc6502 cpu;
	struct ArcClock clock;
	struct Er2055 kept;
	struct Pokey pokey[VOICES];
	struct PokeySound pokeySound[VOICES];
	int64_t voiceEarly;                      // the part of a POKEY's cycle that the frame before left
	uint8_t ram[0x800], map[0x800], sprites[0x100], palette[0x100];
	uint8_t askings;                         // interrupts that this frame has had
	uint8_t isMirrored, dog, late;
	uint8_t spare[4];
} board;

static struct {
	const uint8_t* rom;
	const uint32_t* in[4];
	struct ArcPortLine blankBit;
	struct ArcTiles tiles, sprites;
	struct PokeyWiring pokey[VOICES];
} hw;
static struct Arc6502Bus bus;
static struct ArcStream voices[VOICES];

// --- Memory ---

static int64_t now(void) {                   // of the access under way
	return arcTicks(&board.clock, board.cpu.clock - 1);
}

static void soundTo(int64_t at) {
	for (unsigned n = 0; n < VOICES; n++) {
		pokeyTo(&board.pokey[n], &board.pokeySound[n], &hw.pokey[n], (at + board.voiceEarly) / VOICE_CYCLE, &voices[n]);
	}
}

static uint8_t readOther(uint16_t at) {
	if (at >= 0x7010 && at < 0x7030) {
		unsigned const n = at >= 0x7020;
		soundTo(now());
		return pokeyBoardRead(&board.pokey[n], &hw.pokey[n], at & 15);
	} else if (at == 0x7087) {
		return er2055Read(&board.kept);
	} else if (at == 0x7083) {
		return (uint8_t) ((*hw.in[3] & ~hw.blankBit.mask) | (now() < BLANK ? hw.blankBit.mask : 0));
	}
	return at >= 0x7080 && at < 0x7083 ? (uint8_t) *hw.in[at & 3] : 0;
}

static void writeOther(uint16_t at, uint8_t data) {
	if (at >= 0x7010 && at < 0x7030) {
		unsigned const n = at >= 0x7020;
		soundTo(now());
		pokeyBoardWrite(&board.pokey[n], &hw.pokey[n], at & 15, data);
	} else if (at >= 0x7040 && at < 0x7080) {
		er2055Address(&board.kept, at & 0x3F);
		er2055Data(&board.kept, data);
	} else {
		switch (at) {
		case 0x4000: board.cpu.cpu.irq = 0; break;
		case 0x5000: board.dog = WATCHDOG; break;
		case 0x6000: board.isMirrored = data & 1; break;
		case 0x70C7:
			er2055Control(&board.kept, data & 8, true, !(data & 4), data & 2);
			er2055Clock(&board.kept, data & 1);
			break;
		default: break;
		}
	}
}

// --- Picture ---

static uint16_t pens[2][16][16];             // of the map and of the sprites, whose first color is clear

static struct ArcCell cell(unsigned column, unsigned row) {
	unsigned const at = row << 5 | column;
	uint8_t const how = board.map[0x400 | at];
	return (struct ArcCell) { board.map[at], pens[0][how & 15], how & 0x40, how & 0x80 };
}

static void show(void) {
	static uint16_t dots[WIDTH * HEIGHT];
	static struct ArcCanvas canvas = { dots, WIDTH, HEIGHT, 0, 0, 0, 0 };
	arcCanvasStart(&canvas, 0);
	if (board.isMirrored) {
		for (unsigned n = 0; n < 4; n++) {
			canvas.left = n & 1 ? WIDTH / 2 : 0, canvas.right = n & 1 ? WIDTH : WIDTH / 2;
			canvas.top = n & 2 ? HEIGHT / 2 : 0, canvas.bottom = n & 2 ? HEIGHT : HEIGHT / 2;
			arcMap(&canvas, &hw.tiles, 32, 30, 0, 0, n & 1, n & 2, cell);
		}
		canvas.left = 0, canvas.right = WIDTH, canvas.top = 0, canvas.bottom = HEIGHT;
	} else {
		arcMap(&canvas, &hw.tiles, 32, 30, 0, 0, false, false, cell);
	}
	for (unsigned n = 0; n < SPRITES; n++) {
		const uint8_t* const s = board.sprites + n * 4;
		arcDraw(&canvas, &hw.sprites, s[1], pens[1][s[0] & 15], false, false, s[3], 240 - s[2]);
	}
	uint32_t colors[256];
	for (unsigned i = 0; i < 256; i++) {
		unsigned const c = board.palette[i], r = c >> 5, g = c >> 3 & 3, b = c & 7;
		colors[i] = (r << 5 | r << 2 | r >> 1) << 16 | (g * 0x55) << 8 | (b << 5 | b << 2 | b >> 1);
	}
	arcCanvasShow(&canvas, 0, 0, colors);
}

// --- The board ---

static void eventSet(void) {
	board.cpu.event = board.askings < ASKINGS - 1 ? arcCycles(&board.clock, (uint64_t) FRAME / ASKINGS * (board.askings + 1u)) : NEVER;
}

static void event(int64_t cycles) {
	(void) cycles;
	board.cpu.cpu.irq = 1;
	arc6502Seen(&board.cpu);
	board.askings++;
	eventSet();
}

static void reset(void) {
	arc6502Reset(&board.cpu, &bus);
	board.cpu.cpu.irq = 0;
	board.dog = 0;                           // (it only runs once it is kicked)
}

static void stateLoaded(void) {
	board.clock.hertz = (uint64_t) HERTZ * arcCpuPercent / 100, board.clock.base = SECOND;
	board.clock.rest %= board.clock.base;
	arc6502Loaded(&board.cpu);
	board.cpu.event = NEVER;
	for (unsigned n = 0; n < VOICES; n++) {
		pokeyBoardLoaded(&board.pokey[n], &board.pokeySound[n]);
	}
	er2055Loaded(&board.kept);
	board.voiceEarly = board.voiceEarly < 0 || board.voiceEarly >= VOICE_CYCLE ? 0 : board.voiceEarly;
	board.askings = 0, board.isMirrored &= 1, board.late &= 1;
}

static void unload(void) {
	arcTilesFree(&hw.tiles), arcTilesFree(&hw.sprites);
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	memset(&hw, 0, sizeof(hw));
	const struct ArcMemory *const rom = arcMemory("maincpu"), *const tiles = arcMemory("gfx1"), *const sprites = arcMemory("gfx2");
	struct ArcLayout l = { .width = 8, .height = 8, .planes = 4, .count = 256, .step = 64 };
	for (unsigned i = 0; i < 16; i++) {
		l.x[i] = i, l.y[i] = i * 8;
	}
	for (unsigned i = 0; i < 4; i++) {
		l.plane[i] = (3 - i) * 0x800 * 8;
	}
	bool const isGood = rom && rom->size >= 0x10000 && tiles && tiles->size >= 0x2000 && sprites && sprites->size >= 0x4000 && arcTilesLoad(&hw.tiles, tiles, &l);
	l.width = l.height = 16, l.count = 128, l.step = 256;
	for (unsigned i = 0; i < 16; i++) {
		l.y[i] = i * 16;
	}
	for (unsigned i = 0; i < 4; i++) {
		l.plane[i] = (3 - i) * 0x1000 * 8;
	}
	if (!isGood || !arcTilesLoad(&hw.sprites, sprites, &l)) {
		unload();
		snprintf(problem, size, "this set isn't one that the board knows");
		return false;
	}
	hw.rom = rom->data;
	static const char* const tags[4] = { "7080", "7081", "7082", "7083" };
	for (unsigned i = 0; i < 4; i++) {
		hw.in[i] = arcPort(tags[i]);
	}
	arcPortLines("7083", &hw.blankBit, 1);
	for (unsigned n = 0; n < VOICES; n++) {
		pokeyWire(&hw.pokey[n], POKEY_LINEAR, 0, 0, 0, VOICE_HERTZ);
		hw.pokey[n].coupled = true;
		arcStreamPart(&voices[n]);
	}
	for (unsigned c = 0; c < 16; c++) {
		for (unsigned i = 0; i < 16; i++) {
			pens[0][c][i] = (uint16_t) (c * 16 + i);
			pens[1][c][i] = i ? (uint16_t) (c * 16 + i) : ARC_CLEAR;
		}
	}

	memset(&bus, 0, sizeof(bus));
	bus.kind = ARC_6502;
	bus.readOther = readOther, bus.writeOther = writeOther, bus.event = event;
	arc6502Map(&bus, 0x0000, 0x07FF, board.ram, board.ram);
	arc6502Map(&bus, 0x1000, 0x10FF, board.sprites, board.sprites);
	arc6502Map(&bus, 0x2000, 0x27FF, board.map, board.map);
	arc6502Map(&bus, 0x3000, 0x30FF, board.palette, board.palette);
	arc6502Map(&bus, 0x8000, 0xFFFF, hw.rom + 0x8000, NULL);

	arcOutput.aspect = 4.0 / 3.0;
	arcOutput.width = WIDTH, arcOutput.height = HEIGHT, arcOutput.frameRate = 60.0, arcOutput.soundRate = 60.0 * SAMPLES;
	arcWork = (struct ArcWork) { board.ram, sizeof(board.ram), 0 };
	arcWatched[0] = arcWork;
	arcWatched[1] = (struct ArcWork) { board.map, sizeof(board.map), 0x2000 };
	arcWatched[2] = (struct ArcWork) { board.sprites, sizeof(board.sprites), 0x1000 };
	arcWatched[3] = (struct ArcWork) { board.palette, sizeof(board.palette), 0x3000 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	er2055Blank(&board.kept);
	arcKept.data = board.kept.bytes, arcKept.size = ER2055_SIZE;
	return true;
}

static void power(void) {
	struct Er2055 const kept = board.kept;
	memset(&board, 0, sizeof(board));
	board.kept = kept;
	er2055Power(&board.kept);
	arcClockSet(&board.clock, (uint64_t) HERTZ * arcCpuPercent / 100, SECOND);
	for (unsigned n = 0; n < VOICES; n++) {
		pokeyPower(&board.pokey[n], &board.pokeySound[n]);
		arcStreamSet(&voices[n], (double) VOICE_HERTZ / POKEY_SAMPLE, arcOutput.soundRate, 0.5 * 32768.0 / POKEY_FULL);
	}
	arc6502Power(&board.cpu, &bus);
	reset();
	board.late = arcMameLike;
}

static void frame(void) {
	if (!board.late) {
		if (board.dog && !--board.dog) {
			reset();
		} else {
			board.cpu.cpu.irq = 1;
			arc6502Seen(&board.cpu);
		}
	}
	int64_t const cycles = arcCycles(&board.clock, FRAME);
	eventSet();
	arc6502Run(&board.cpu, &bus, cycles);
	show();

	static int32_t sums[2 * SAMPLES];
	memset(sums, 0, sizeof(sums));
	soundTo(FRAME);
	int64_t const heard = (FRAME + board.voiceEarly) / VOICE_CYCLE;
	board.voiceEarly = (FRAME + board.voiceEarly) % VOICE_CYCLE;
	for (unsigned n = 0; n < VOICES; n++) {
		arcStreamMix(&voices[n], sums, SAMPLES);
		pokeyBoardFrame(&board.pokeySound[n], heard);
	}
	arcSoundFinish(sums, SAMPLES);

	arc6502Frame(&board.cpu, cycles);
	arcClockFrame(&board.clock, FRAME);
	board.cpu.event = NEVER;
	board.askings = 0, board.late = 0;
}

static void mode(void) {
}

const struct ArcBoard akkaarrhBoard = { "Atari's prototype board of 1982", load, unload, power, frame, mode };
