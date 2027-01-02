/* Copyright (c) Phil Stroffolino
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's atari/tunhunt.cpp (BSD-3-Clause). */

// The board of tunhunt: a 6502, two POKEYs, and circuits that draw 13 boxes inside each other, which make a tunnel, one moving object out of lengths with a
// color, two shells and eight columns of letters. Its monitor stands on its side.

#include "../cpu6502.h"
#include "../pokey.h"

#include <stdio.h>
#include <string.h>

// Time is in cycles of the processor: MAME's picture has 60 frames a second, 2.5 ms of each dark. A frame begins with the blank.
enum { WIDTH = 256, HEIGHT = 240, HERTZ = 2016000, FRAME = HERTZ / 60, BLANK = HERTZ / 400, QUARTER = FRAME / 4, VOICE_HERTZ = 1209600, SAMPLES = 800 };
enum { BOXES = 13, LETTERS_X = 192 };
enum { IN0, STICK_Y, STICK_X, DSW, PORTS };
#define NEVER INT64_MAX

struct Shell { uint8_t picture, across, top; };
static struct {
	struct Arc6502 cpu;
	struct ArcClock clock, voiceClock;
	struct Pokey pokey[2];
	struct PokeySound pokeySound[2];
	uint8_t ram[0x400], letters[0x100], object[0x400], colors[16];
	struct { uint8_t left, color, last, first; } boxes[BOXES];
	struct Shell shells[2];
	uint8_t stretch, objectX, objectY;       // the moving object's
	uint8_t control, late, quarter;
	uint8_t spare[2];
} board;

static struct {
	uint8_t rom[0x3000];
	const uint8_t *chars, *shells;
	const uint32_t* in[PORTS];
	struct PokeyWiring pokey[2];
} hw;
static struct Arc6502Bus bus;
static struct ArcStream voices[2];

static int64_t now(void) {                   // of the access under way
	return arcTicks(&board.clock, board.cpu.clock - 1);
}

// --- Sound, and what the POKEYs read ---

static void voicesTo(int64_t ticks) {
	for (unsigned n = 0; n < 2; n++) {
		pokeyTo(&board.pokey[n], &board.pokeySound[n], &hw.pokey[n], arcCycles(&board.voiceClock, (uint64_t) ticks), &voices[n]);
	}
}
static uint8_t switches(void) {
	return (uint8_t) *hw.in[DSW];
}
static uint8_t pot(unsigned n) {
	return n < 2 ? (uint8_t) *hw.in[STICK_Y + n] : n == 7 ? 0xFF : *hw.in[DSW] >> (6 + n) & 1 ? 0x80 : 0;  // (the last isn't connected)
}

// --- The map of the memory ---

static uint8_t read(uint16_t at) {
	at &= 0x7FFF;
	if (at >= 0x2000 && at < 0x2008) {
		unsigned const all = (*hw.in[IN0] & 0x7F) | (now() < BLANK ? 0 : 0x80);
		return all >> (at & 7) & 1 ? 0x00 : 0x80;
	} else if ((at >= 0x3000 && at < 0x3010) || (at >= 0x4000 && at < 0x4010)) {
		unsigned const n = at >> 14;
		voicesTo(now());
		return pokeyBoardRead(&board.pokey[n], &hw.pokey[n], at & 15);
	}
	return 0;
}

static void write(uint16_t at, uint8_t data) {
	at &= 0x7FFF;
	unsigned const box = (at & 0x7Fu) - 3;
	switch (at >> 7) {
	case 0x1080 >> 7:
		if (box < BOXES) {
			board.boxes[box].left = data;
		}
		break;
	case 0x1200 >> 7: board.stretch = at == 0x1202 ? data : board.stretch; break;
	case 0x1280 >> 7:
		if (box < BOXES) {
			board.boxes[box].color = data & 15;
		} else if (at < 0x1282) {                  // (the first place sets both, as MAME has it)
			board.shells[1].picture = data;
			board.shells[0].picture = at & 1 ? board.shells[0].picture : data;
		}
		break;
	case 0x1400 >> 7:
		if (box < BOXES) {
			board.boxes[box].last = data;
		} else if (at < 0x1402) {
			board.shells[at & 1].top = data;
		} else if (at == 0x1402) {
			board.objectY = data;
		}
		break;
	case 0x1480 >> 7:
		if (box < BOXES) {
			board.boxes[box].first = data;
		}
		break;
	case 0x1600 >> 7:
		if (at < 0x1610) {
			board.colors[at & 15] = data;
		}
		break;
	case 0x1800 >> 7: case 0x1A00 >> 7:
		if (!(at & 0x7F)) {
			board.shells[at >> 9 & 1].across = data;
		}
		break;
	case 0x1C00 >> 7: board.objectX = at == 0x1C00 ? data : board.objectX; break;
	case 0x2800 >> 7: board.control = at == 0x2800 ? data : board.control; break;
	default:
		if (at >= 0x1E00 && at < 0x1F00) {
			board.letters[at & 0xFF] = data;
		} else if (at >= 0x2C00 && at < 0x3000) {
			board.object[at & 0x3FF] = data;
		} else if ((at >= 0x3000 && at < 0x3010) || (at >= 0x4000 && at < 0x4010)) {
			unsigned const n = at >> 14;
			voicesTo(now());
			pokeyBoardWrite(&board.pokey[n], &hw.pokey[n], at & 15, data);
		}
		break;
	}
}

// --- The picture ---

static uint8_t dots[HEIGHT][WIDTH];          // (numbers of colors)

static void drawBoxes(void) {                // of two at one place the one that starts further right is in front
	unsigned before = 1u << BOXES;
	for (unsigned row = 0; row < HEIGHT; row++) {
		unsigned const y = 255 - row;
		unsigned here = 0;
		for (unsigned n = 0; n < BOXES; n++) {
			here |= y >= board.boxes[n].first && y <= board.boxes[n].last ? 1u << n : 0;
		}
		if (here == before) {
			memcpy(dots[row], dots[row - 1], WIDTH);
			continue;
		}
		before = here;
		uint8_t starts[WIDTH], colors[WIDTH];      // what begins at each place: the last box that does
		memset(starts, 0, sizeof(starts));
		for (unsigned n = 0; n < BOXES; n++) {
			if (here >> n & 1) {
				starts[board.boxes[n].left] = 1, colors[board.boxes[n].left] = board.boxes[n].color;
			}
		}
		uint8_t color = 0;
		for (unsigned x = 0; x < WIDTH; x++) {
			color = starts[x] ? colors[x] : color;
			dots[row][x] = color;
		}
	}
}

static void drawObject(void) {
	static const double stretches[3] = { 0, 0.33, 0.50 };
	int const scale = board.stretch == 1 || board.stretch == 2 ? (int) (65536 * stretches[board.stretch]) : 65536 * board.stretch / 4;
	int const left = 255 - board.objectX, top = 255 - board.objectY;
	int drawn = -1;
	uint8_t line[WIDTH];
	for (int row = top > 0 ? top : 0; row < HEIGHT; row++) {
		int const from = (int) ((int64_t) (row - top) * scale >> 16);
		if (from >= 64) {
			break;
		}
		if (from != drawn) {
			drawn = from;
			memset(line, 0, sizeof(line));
			const uint8_t* const lengths = board.object + from * 16;
			for (unsigned i = 0, x = 0; i < 16 && lengths[i] != 0xFF; i++) {
				unsigned const count = (lengths[i] & 31) + 1u, shown = count < WIDTH - x ? count : WIDTH - x;
				memset(line + x, ~lengths[i] >> 6 & 3, shown);
				x += shown;
			}
		}
		for (int x = left; x < WIDTH; x++) {
			dots[row][x] = line[x - left] ? line[x - left] : dots[row][x];
		}
	}
}

static void drawShell(const struct Shell* s, int left, int top) {
	const uint8_t* const picture = hw.shells + 0x200 + (s->picture & 7) * 0x40;
	for (int y = 0; y < 16; y++) {
		for (int x = 0; x < 16; x++) {
			if (top + y >= 0 && top + y < HEIGHT && left + x >= 0 && left + x < WIDTH && picture[y * 4 + x / 4] >> (3 - (x & 3)) & 1) {
				dots[top + y][left + x] = 4;
			}
		}
	}
}

static void show(void) {
	static const uint8_t hues[16][3] = { { 255, 255, 255 }, { 255, 0, 255 }, { 0, 0, 255 }, { 0, 255, 255 }, { 0, 255, 0 }, { 255, 255, 0 }, { 255, 0, 0 }, { 0, 0, 0 },
		{ 255, 127, 0 }, { 127, 255, 0 }, { 0, 255, 127 }, { 0, 127, 255 }, { 255, 0, 127 }, { 127, 0, 255 }, { 255, 170, 170 }, { 170, 170, 255 } };
	uint32_t colors[16];
	for (unsigned i = 0; i < 16; i++) {
		const uint8_t* const hue = hues[board.colors[i] & 15];
		unsigned const shade = 15 ^ board.colors[i] >> 4;
		colors[i] = hue[0] * shade / 15 << 16 | hue[1] * shade / 15 << 8 | hue[2] * shade / 15;
	}
	drawBoxes();
	drawObject();
	for (unsigned n = 0; n < 2; n++) {
		const struct Shell* const s = &board.shells[n];
		if (board.control >> (3 + n) & 1) {        // over all of the picture
			for (int at = 0; at < 256; at++) {
				drawShell(s, (at & 15) * 16, (at >> 4) * 16);
			}
		} else {
			drawShell(s, 255 - s->across - 16, s->top - 32);
		}
	}
	static const uint8_t behind[4] = { 0, 5, 6, 15 };
	for (unsigned y = 0; y < HEIGHT; y++) {
		for (unsigned column = 0; column < 8; column++) {
			uint8_t const code = board.letters[column * 32 + y / 8];
			const uint8_t* const from = hw.chars + (code & 0x3F) * 16 + (y & 7) * 2;
			unsigned const bits = (from[0] & 15u) << 4 | (from[1] & 15u);
			uint8_t* const to = dots[y] + LETTERS_X + column * 8;
			for (unsigned x = 0; x < 8; x++) {
				to[x] = bits >> (7 - x) & 1 ? 4 : code >> 6 ? behind[code >> 6] : to[x];
			}
		}
	}
	// The cabinet has the picture's lines and columns the other way around: a quarter turn and a mirror, which is done here (MAME's picture is the one before).
	for (unsigned y = 0; y < HEIGHT; y++) {
		uint32_t* const line = arcPicture + (arcMameLike ? y : HEIGHT - 1 - y) * WIDTH;
		for (unsigned x = 0; x < WIDTH; x++) {
			line[x] = colors[dots[y][x]];
		}
	}
}

// --- The board ---

static void event(int64_t cycles) {          // four interrupts a frame, the first when the blank begins
	(void) cycles;
	board.cpu.cpu.irq = 1;
	arc6502Seen(&board.cpu);
	board.quarter++;
	board.cpu.event = board.quarter < 4 ? arcCycles(&board.clock, (uint64_t) (board.quarter * QUARTER)) : NEVER;
}
static void taken(void) {
	board.cpu.cpu.irq = 0;
}

static void stateLoaded(void) {
	arcClockRate(&board.clock, (uint64_t) HERTZ * arcCpuPercent / 100, HERTZ);
	arcClockRate(&board.voiceClock, VOICE_HERTZ, HERTZ);
	arc6502Loaded(&board.cpu);
	for (unsigned n = 0; n < 2; n++) {
		pokeyBoardLoaded(&board.pokey[n], &board.pokeySound[n]);
	}
	for (unsigned n = 0; n < BOXES; n++) {
		board.boxes[n].color &= 15;
	}
	board.late &= 1, board.quarter = 0;
	board.cpu.event = NEVER;
}

static void unload(void) {
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	memset(&hw, 0, sizeof(hw));
	const struct ArcMemory* const rom = arcMemory("maincpu");
	const struct ArcMemory* const chars = arcMemory("chars");
	const struct ArcMemory* const shells = arcMemory("sprites");
	if (!rom || rom->size < 0x8000 || !chars || chars->size < 0x400 || !shells || shells->size < 0x400) {
		snprintf(problem, size, "this set isn't one that the board knows");
		return false;
	}
	memcpy(hw.rom, rom->data + 0x5000, sizeof(hw.rom));
	hw.chars = chars->data, hw.shells = shells->data;
	static const char* const tags[PORTS] = { "IN0", "IN1", "IN2", "DSW" };
	for (unsigned i = 0; i < PORTS; i++) {
		hw.in[i] = arcPort(tags[i]);
	}
	for (unsigned n = 0; n < 2; n++) {
		pokeyWire(&hw.pokey[n], POKEY_PULLED, 1e3, 0.047e-6, 5.0, VOICE_HERTZ);
		hw.pokey[n].coupled = true;
		arcStreamPart(&voices[n]);
	}
	hw.pokey[0].all = switches, hw.pokey[1].pot = pot;

	arcOutput.aspect = 4.0 / 3.0;
	arcOutput.width = WIDTH, arcOutput.height = HEIGHT, arcOutput.frameRate = 60.0, arcOutput.soundRate = 60.0 * SAMPLES;
	memset(&bus, 0, sizeof(bus));
	bus.kind = ARC_6502;
	for (unsigned at = 0; at < 0x10000; at += 0x8000) {
		arc6502Map(&bus, at, at + 0x03FF, board.ram, board.ram);
		arc6502Map(&bus, at + 0x5000, at + 0x7FFF, hw.rom, NULL);
	}
	bus.readOther = read, bus.writeOther = write, bus.event = event, bus.acknowledge = taken;
	arcWork = (struct ArcWork) { board.ram, sizeof(board.ram), 0 };
	arcWatched[0] = arcWork;
	arcWatched[1] = (struct ArcWork) { board.letters, sizeof(board.letters), 0x1E00 };
	arcWatched[2] = (struct ArcWork) { board.object, sizeof(board.object), 0x2C00 };
	arcWatched[3] = (struct ArcWork) { board.colors, sizeof(board.colors), 0x1600 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	return true;
}

static void power(void) {
	memset(&board, 0, sizeof(board));
	arcClockSet(&board.clock, (uint64_t) HERTZ * arcCpuPercent / 100, HERTZ);
	arcClockSet(&board.voiceClock, VOICE_HERTZ, HERTZ);
	for (unsigned n = 0; n < 2; n++) {
		pokeyPower(&board.pokey[n], &board.pokeySound[n]);
		arcStreamSet(&voices[n], (double) VOICE_HERTZ / POKEY_SAMPLE, arcOutput.soundRate, 0.5 * 32768.0 / POKEY_FULL);
	}
	arc6502Power(&board.cpu, &bus);
	arc6502Reset(&board.cpu, &bus);
	board.cpu.cpu.irq = 0;
	board.late = arcMameLike;
}

static void frame(void) {
	int64_t const cycles = arcCycles(&board.clock, FRAME);
	board.quarter = board.late;                  // (MAME has none at the very start)
	board.cpu.event = arcCycles(&board.clock, (uint64_t) (board.quarter * QUARTER));
	arc6502Run(&board.cpu, &bus, cycles);
	board.quarter = 0;
	if (!arcPictureSkipped) {
		show();
	}

	static int32_t sums[2 * SAMPLES];
	memset(sums, 0, sizeof(sums));
	voicesTo(FRAME);
	int64_t const voiced = arcClockFrame(&board.voiceClock, FRAME);
	for (unsigned n = 0; n < 2; n++) {
		arcStreamMix(&voices[n], sums, SAMPLES);
		pokeyBoardFrame(&board.pokeySound[n], voiced);
	}
	arcSoundFinish(sums, SAMPLES);

	arc6502Frame(&board.cpu, cycles);
	arcClockFrame(&board.clock, FRAME);
	board.late = 0;
	board.cpu.event = NEVER;
}

static void mode(void) {
}

const struct ArcBoard tunhuntBoard = { "Atari's board with a tunnel of boxes", load, unload, power, frame, mode };
