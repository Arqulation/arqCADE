/* Copyright (c) David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's misc/xyonix.cpp (BSD-3-Clause). */

// Philko's board of 1989: a Z80, an MC6845, one map of narrow tiles, two SN76496s, and a 68705 that reads the controls and counts the coins. That
// one's program was read out badly, so what it does is done here, as the Z80's program shows: it says 88 when it waits, repeats a command, and
// then gives its answer.

#include "xyonix.h"
#include "../crtc6845.h"
#include "../sn.h"
#include "../tiles.h"

#include <stdio.h>
#include <string.h>

enum {
	HERTZ = 48000000, TICKS_CYCLE = 12, TICKS_CHARACTER = 24, TICKS_STEP = TICKS_CYCLE * SN_CLOCKS, STEPS_SAMPLE = 5, ASK_EVERY = HERTZ / 240,
	WIDTH = 320, HEIGHT = 224, COLUMNS = 127, ROWS = 32, FRAME = COLUMNS * ROWS * 8 * TICKS_CHARACTER,  // as the program sets the picture up
	BLANK = COLUMNS * 4 * 8 * TICKS_CHARACTER, FIRST_FRAME = 508 * 256 * 6, RAM = 0x2000, MAP = 0x1000, COLORS = 256, MOST_CREDITS = 9,
};
enum Port { ONE, TWO, SWITCHES, PORTS };
enum Speaks { WAITS, REPEATS, ANSWERS };           // what the 68705's next byte is

static struct {
	struct ArcZ80 cpu;
	struct Crtc6845 crtc;
	struct Sn sn[2];
	struct ArcClock clock, stepClock;
	uint8_t ram[RAM], map[2 * MAP];
	int32_t ask;                                   // when the next interrupt comes, in ticks from the frame's start
	int32_t length;                                // of a frame
	uint8_t blanks, told;                          // the blank is an NMI, which has come and wasn't acknowledged
	uint8_t speaks, command, slots, coins, credits;
	uint8_t late;
} board;
static struct {
	const uint32_t* port[PORTS];
	uint32_t colors[COLORS];
	struct ArcTiles tiles;
} hw;
static struct ArcZ80Bus bus;
static struct ArcStream notes[2];

static int64_t now(void) {
	return (int64_t) arcTicks(&board.clock, arcZ80Now());
}

static void notesTo(unsigned chip, int64_t ticks) {
	snTo(&board.sn[chip], STEPS_SAMPLE, arcCycles(&board.stepClock, (uint64_t) ticks), &notes[chip]);
}

// --- The 68705 ---

static uint8_t slots(void) {                       // the two coin switches, the second one's first
	return (uint8_t) ((*hw.port[ONE] >> 7 & 1) | (*hw.port[TWO] >> 6 & 2));
}

static void coin(unsigned slot) {
	static uint8_t const prices[4][2] = { { 2, 3 }, { 2, 1 }, { 1, 2 }, { 1, 1 } };  // coins, and credits for them
	const uint8_t* const price = prices[*hw.port[SWITCHES] >> (slot ? 4 : 6) & 3];
	if (++board.coins >= price[0]) {
		board.credits = (uint8_t) (board.credits + price[1]), board.coins = (uint8_t) (board.coins - price[0]);
	}
}

static uint8_t answer(void) {
	uint8_t const pressed = slots();
	switch (board.command) {
	case 0x81: return *hw.port[ONE] & 0x7F;
	case 0x82: return *hw.port[TWO] & 0x7F;
	case 0x91:
		if (pressed != board.slots && pressed != 3 && board.credits < MOST_CREDITS) {
			for (unsigned i = 0; i < 2; i++) {
				if (pressed >> i & 1) {
					coin(i);
				}
			}
			board.credits = board.credits < MOST_CREDITS ? board.credits : MOST_CREDITS;
		}
		board.slots = pressed;
		return board.credits;
	case 0x92: return pressed;
	case 0xE0:
		board.coins = board.credits = 0;
		return 0xFF;
	case 0xE1:
		board.credits--;
		return 0xFF;
	case 0xFE: return *hw.port[SWITCHES] & 15;
	case 0xFF: return *hw.port[SWITCHES] >> 4 & 15;
	default: return 0xFF;
	}
}

static uint8_t speak(void) {
	uint8_t const what = board.speaks;
	board.speaks = what == REPEATS ? ANSWERS : WAITS;
	return what == WAITS ? 0x88 : what == REPEATS ? board.command : answer();
}

// --- The Z80's bus ---

static void crtcWrite(unsigned port, uint8_t data) {
	struct Crtc6845Picture picture;
	crtc6845To(&board.crtc, (int32_t) now(), TICKS_CHARACTER, BLANK);
	crtc6845Write(&board.crtc, port, data);
	if (port && crtc6845Picture(&board.crtc, &picture)) {
		board.length = (int32_t) (picture.columns * picture.lines * TICKS_CHARACTER);
		crtc6845To(&board.crtc, (int32_t) now(), TICKS_CHARACTER, BLANK);
		arcZ80Stop();
	}
}

static uint8_t in(uint16_t port) {
	switch (port & 0xFF) {
	case 0x61: return crtc6845Read(&board.crtc);
	case 0xE0: return speak();
	default: return 0;
	}
}

static void out(uint16_t port, uint8_t data) {
	switch (port & 0xFF) {
	case 0x20: case 0x21:
		notesTo(port & 1, now());
		snWrite(&board.sn[port & 1], data);
		break;
	case 0x40:
		board.blanks = data & 1;
		board.told &= board.blanks;
		break;
	case 0x50:
		board.cpu.irq = 0;
		break;
	case 0x60: case 0x61:
		crtcWrite(port & 1, data);
		break;
	case 0xE0:
		board.command = data, board.speaks = REPEATS;
		break;
	default:
		break;
	}
}

static uint8_t readOther(uint16_t at) {
	(void) at;
	return 0;
}

// --- The picture ---

static struct ArcCell cell(unsigned column, unsigned row) {
	static uint16_t pens[16];
	const uint8_t* const at = board.map + ((row * 80 + column + 1) & (MAP - 1));
	for (unsigned i = 0; i < 16; i++) {
		pens[i] = (uint16_t) ((at[MAP] & 0xF0) | i);
	}
	return (struct ArcCell) { at[0] | (at[MAP] & 15u) << 8, pens, false, false };
}

static void show(void) {
	static uint16_t dots[WIDTH * HEIGHT];
	struct ArcCanvas canvas = { .dots = dots, .width = WIDTH, .height = HEIGHT };
	struct Crtc6845Picture picture;
	arcCanvasStart(&canvas, 0);
	if (crtc6845Picture(&board.crtc, &picture)) {
		arcMap(&canvas, &hw.tiles, 80, 32, 0, 0, false, false, cell);
	}
	arcCanvasShow(&canvas, 0, 0, hw.colors);
}

// --- Loading ---

static void stateLoaded(void) {
	uint64_t const rests[2] = { board.clock.rest, board.stepClock.rest };
	arcClockSet(&board.clock, 1, TICKS_CYCLE);
	arcClockSet(&board.stepClock, 1, TICKS_STEP);
	board.clock.rest = rests[0] % TICKS_CYCLE, board.stepClock.rest = rests[1] % TICKS_STEP;
	arcZ80Loaded(&board.cpu);
	crtc6845Loaded(&board.crtc);
	for (unsigned i = 0; i < 2; i++) {
		snLoaded(&board.sn[i]);
		arcStreamLoaded(&notes[i]);
	}
	board.length = board.length < TICKS_CHARACTER || board.length > 2 * FRAME ? FRAME : board.length;
	board.ask = board.ask < 0 || board.ask > ASK_EVERY ? 0 : board.ask;
	board.blanks &= 1, board.told &= 1, board.late &= 1;
	board.speaks = board.speaks > ANSWERS ? WAITS : board.speaks;
}

static void unload(void) {
	arcTilesFree(&hw.tiles);
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "P1", "P2", "DSW" };
	const struct ArcMemory *const program = arcMemory("maincpu"), *const prom = arcMemory("proms"), *const tiles = arcMemory("tiles");
	uint32_t const half = tiles ? tiles->size * 4 : 0;
	struct ArcLayout const layout = { 4, 8, 4, half / 64, 64, { 0, 4, half, half + 4 }, { 3, 2, 1, 0 }, { 0, 8, 16, 24, 32, 40, 48, 56 } };
	memset(&hw, 0, sizeof(hw));
	if (!program || program->size < 0xC000 || !prom || prom->size < COLORS || !half || !arcTilesLoad(&hw.tiles, tiles, &layout)) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	for (unsigned i = 0; i < COLORS; i++) {
		unsigned const data = prom->data[i];
		unsigned const r = (data & 1) * 0x21 + (data >> 1 & 1) * 0x47 + (data >> 2 & 1) * 0x97;
		unsigned const g = (data >> 5 & 1) * 0x21 + (data >> 6 & 1) * 0x47 + (data >> 7) * 0x97;
		hw.colors[i] = r << 16 | g << 8 | ((data >> 3 & 1) * 0x52 + (data >> 4 & 1) * 0xAD);
	}

	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.in = in, bus.out = out;
	arcZ80Map(&bus, 0x0000, 0xBFFF, program->data, NULL);
	arcZ80Map(&bus, 0xC000, 0xDFFF, board.ram, board.ram);
	arcZ80Map(&bus, 0xE000, 0xFFFF, board.map, board.map);

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) HERTZ / FRAME;
	arcOutput.soundRate = (double) HERTZ / TICKS_STEP / STEPS_SAMPLE;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { board.ram, RAM, 0xC000 };
	arcWatched[1] = (struct ArcWork) { board.map, 2 * MAP, 0xE000 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&notes[0]);
	arcStreamPart(&notes[1]);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	arcClockSet(&board.clock, 1, TICKS_CYCLE);
	arcClockSet(&board.stepClock, 1, TICKS_STEP);
	arcZ80Power(&board.cpu);
	crtc6845Power(&board.crtc);
	for (unsigned i = 0; i < 2; i++) {
		snPower(&board.sn[i]);
		arcStreamSet(&notes[i], arcOutput.soundRate, arcOutput.soundRate, 0.50);
	}
	board.length = FIRST_FRAME;
	board.ask = ASK_EVERY;
}

static int32_t sooner(int32_t a, int32_t b) {
	return a < b ? a : b;
}

// From one blank's start to the next
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	struct Crtc6845Picture picture;
	int32_t end = 0;
	if (board.blanks && !board.told && crtc6845Picture(&board.crtc, &picture)) {
		board.told = 1, board.cpu.nmi = 1;
	}
	while (end < board.crtc.blank + board.length) {
		int32_t const next = sooner(sooner(board.ask, board.crtc.blank + board.length), crtc6845Next(&board.crtc, TICKS_CHARACTER));
		arcZ80Run(&board.cpu, &bus, arcCycleFrom(&board.clock, (uint64_t) next));
		int32_t const ran = (int32_t) arcTicks(&board.clock, board.cpu.clock);
		end = ran < next ? ran : next;             // (it stops early where the program sets the picture up)
		crtc6845To(&board.crtc, end, TICKS_CHARACTER, BLANK);
		if (end >= board.ask) {
			board.cpu.irq = 1;
			board.ask += ASK_EVERY;
		}
	}
	show();
	memset(sums, 0, sizeof(sums));
	unsigned n = ARC_SOUND_MAX;
	for (unsigned i = 0; i < 2; i++) {
		notesTo(i, end);
		unsigned const has = notes[i].count ? notes[i].count - 1 : 0;
		n = has < n ? has : n;
	}
	arcStreamMix(&notes[0], sums, n);
	arcStreamMix(&notes[1], sums, n);
	arcSoundFinish(sums, n);
	int64_t const steps = arcClockFrame(&board.stepClock, (uint64_t) end);
	snFrame(&board.sn[0], steps);
	snFrame(&board.sn[1], steps);
	arcZ80Frame(&board.cpu, arcClockFrame(&board.clock, (uint64_t) end));
	board.ask -= end;
	crtc6845Frame(&board.crtc, end);
}

static void mode(void) {
}

const struct ArcBoard xyonixBoard = { "Philko's board of 1989", load, unload, power, frame, mode };
