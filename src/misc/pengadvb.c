/* Copyright (c) Mariusz Wojcieszek, hap
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's msx/pengadvb.cpp (BSD-3-Clause). */

// A home computer's cartridge on an arcade board of 1988: a Z80, a TMS9128, an AY-3-8910, and an 8255 that says which of four memories each
// quarter of the Z80's addresses has

#include "pengadvb.h"
#include "../ppi.h"
#include "../psg.h"

#include "tms9918.h"

#include <stdio.h>
#include <string.h>

enum {
	HERTZ = 10738635, TICKS_CYCLE = 3, TICKS_DOT = 2, LINES = 262, TICKS_LINE = 684, TICKS_FRAME = LINES * TICKS_LINE,  // ticks: its crystal's
	TICKS_STEP = 48, STEPS_SAMPLE = 4, BORDER = 12, SHOWN = 192, WIDTH = 256 + 2 * BORDER, HEIGHT = SHOWN + 2 * BORDER, FIRST = SHOWN + BORDER,
	RAM = 0x4000, BANK = 0x2000, BANKS = 4, BIOS = 0x8000, GAME = 0x20000,
};
enum Port { IN0, IN1, IN2, DSW1, PORTS };

static struct Board {
	struct ArcZ80 cpu;
	struct ArcClock stepClock;
	struct Psg psg;
	struct Tms9918 video;
	int64_t shown;                                 // how far the TMS9128 is, in ticks
	struct ArcPpi ppi;
	uint8_t slots, row;                            // which memory each quarter has, two bits each; the row of keys that is read
	uint8_t bank[BANKS];
	uint8_t spare[2];
	uint8_t ram[RAM];
} board;
static struct {
	const uint32_t* port[PORTS];
	const uint8_t *bios, *game;
} hw;
static uint8_t dots[HEIGHT + 1][TMS9918_DOTS];      // the last row is for the lines that aren't seen
static struct ArcZ80Bus bus;
static struct ArcStream notes;

// --- The picture ---

static void videoTo(int64_t ticks);

static int32_t rowOf(unsigned line) {
	unsigned const row = line < FIRST ? line + BORDER : line >= LINES - BORDER ? line - (LINES - BORDER) : HEIGHT;
	return (int32_t) (row * TMS9918_DOTS);
}

#define TMS9918_NAME(x) video##x
#define TMS9918_BUS struct Board
#define TMS9918_STATE(m) (m)->video
#define TMS9918_DOT uint8_t
#define TMS9918_PICTURE(m) (&dots[0][0])
#define TMS9918_ROW(m, y) rowOf(y)
#define TMS9918_IRQ(m, level) ((m)->cpu.irq = (level))
#define TMS9918_FRAME(m) ((void) (m))
#define TMS9918_SYNC(m) videoTo(arcZ80Now() * TICKS_CYCLE)
#include "tms9918.inc"

static void videoTo(int64_t ticks) {
	while (board.shown < ticks || (board.shown == ticks && board.video.stage == 3)) {
		board.shown += videoStep(&board);
	}
}

static void show(void) {
	if (arcPictureSkipped) {
		return;
	}
	static uint32_t const colors[16] = {            // MAME's
		0x000000, 0x000000, 0x21C842, 0x5EDC78, 0x5455ED, 0x7D76FC, 0xD4524D, 0x42EBF5, 0xFC5554, 0xFF7978, 0xD4C154, 0xE6CE80, 0x21B03B, 0xC95BBA, 0xCCCCCC, 0xFFFFFF,
	};
	for (unsigned y = 0; y < HEIGHT; y++) {
		for (unsigned x = 0; x < WIDTH; x++) {
			arcPicture[y * WIDTH + x] = colors[dots[y][TMS9918_LEFT - BORDER + x] & 15];
		}
	}
}

// --- The sound ---

static uint8_t stick(unsigned port) {
	return port ? 0xFF : (uint8_t) *hw.port[IN0];
}

static struct PsgWiring const wiring = { .steps = STEPS_SAMPLE, .in = stick };

static void notesTo(int64_t ticks) {
	psgTo(&board.psg, &wiring, arcCycles(&board.stepClock, (uint64_t) ticks), &notes);
}

// --- The Z80's bus ---

static void memorySet(void) {
	for (unsigned at = 0; at < 0x10000; at += BANK) {
		unsigned const slot = board.slots >> (at >> 14 << 1) & 3;
		const uint8_t* from = NULL;
		uint8_t* to = NULL;
		if (slot == 0 && at < BIOS) {
			from = hw.bios + at;
		} else if (slot == 1 && at >= 0x4000 && at < 0xC000) {
			from = hw.game + board.bank[at / BANK - 2] * BANK;
		} else if (slot == 3 && at >= 0xC000) {
			from = to = board.ram + (at - 0xC000);
		}
		arcZ80Map(&bus, (uint16_t) at, (uint16_t) (at + BANK - 1), from, to);
	}
}

static uint8_t readOther(uint16_t at) {
	(void) at;
	return 0;
}

static void writeOther(uint16_t at, uint8_t data) {
	if ((board.slots >> (at >> 14 << 1) & 3) == 1 && at >= 0x4000 && at < 0xC000) {
		board.bank[at / BANK - 2] = data & 15;
		memorySet();
	}
}

static uint8_t keys(void) {
	return board.row == 0 ? (uint8_t) *hw.port[IN1] : board.row == 1 ? (uint8_t) *hw.port[IN2] : board.row == 4 ? (uint8_t) *hw.port[DSW1] : 0xFF;
}

static uint8_t in(uint16_t port) {
	port &= 0xFF;
	switch (port) {
	case 0x98: return videoDataRead(&board);
	case 0x99: return videoStatus(&board);
	case 0xA2: return psgRead(&board.psg, &wiring);
	case 0xA8: case 0xA9: case 0xAA: case 0xAB:
		return arcPpiRead(&board.ppi, port & 3, (port & 3) == 0 ? board.slots : (port & 3) == 1 ? keys() : 0xFF);
	default: return 0xFF;
	}
}

static void out(uint16_t port, uint8_t data) {
	port &= 0xFF;
	switch (port) {
	case 0x98: videoDataWrite(&board, data); break;
	case 0x99: videoControl(&board, data); break;
	case 0xA0: psgAddress(&board.psg, data); break;
	case 0xA1:
		notesTo(arcZ80Now() * TICKS_CYCLE);
		psgWrite(&board.psg, &wiring, data);
		break;
	case 0xA8: case 0xA9: case 0xAA: case 0xAB:
		arcPpiWrite(&board.ppi, port & 3, data);
		board.slots = arcPpiPins(&board.ppi, 0, 0xFF), board.row = arcPpiPins(&board.ppi, 2, 0xFF) & 15;
		memorySet();
		break;
	}
}

// --- Loading ---

static void stateLoaded(void) {
	uint64_t const rest = board.stepClock.rest;
	arcClockSet(&board.stepClock, 1, TICKS_STEP);
	board.stepClock.rest = rest % TICKS_STEP;
	arcZ80Loaded(&board.cpu);
	psgLoaded(&board.psg);
	arcStreamLoaded(&notes);
	videoLoaded(&board);
	board.shown = board.shown < 0 || board.shown > TICKS_LINE ? 0 : board.shown;
	for (unsigned i = 0; i < BANKS; i++) {
		board.bank[i] &= 15;
	}
	memorySet();
}

static void unload(void) {
	memset(&hw, 0, sizeof(hw));
}

// The one kind has two of the data's lines and two of the address's the other way round.
static void sort(uint8_t* data, size_t size) {
	for (size_t i = 0; i < size; i++) {
		data[i] = (uint8_t) ((data[i] & 0xE7) | (data[i] << 1 & 0x10) | (data[i] >> 1 & 0x08));
	}
	for (size_t i = 0; i < size; i++) {
		if ((i & 0x1020) == 0x1000) {
			uint8_t const was = data[i];
			data[i] = data[i ^ 0x1020], data[i ^ 0x1020] = was;
		}
	}
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "IN0", "IN1", "IN2", "DSW1" };
	const struct ArcMemory *const bios = arcMemory("maincpu"), *const game = arcMemory("game");
	memset(&hw, 0, sizeof(hw));
	if (!bios || bios->size < BIOS || !game || game->size < GAME) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	if (!strcmp(arcGame.set->init, "pengadvb")) {
		sort(bios->data, BIOS);
		sort(game->data, GAME);
	}
	hw.bios = bios->data, hw.game = game->data;
	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.in = in, bus.out = out;

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) HERTZ / TICKS_FRAME;
	arcOutput.soundRate = (double) HERTZ / TICKS_STEP / STEPS_SAMPLE;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { board.ram, RAM, 0xC000 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&notes);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	arcClockSet(&board.stepClock, 1, TICKS_STEP);
	arcZ80Power(&board.cpu);
	psgPower(&board.psg);
	arcPpiReset(&board.ppi);
	arcStreamSet(&notes, arcOutput.soundRate, arcOutput.soundRate, 0.5 * 0.5);
	board.video.lines = TMS9918_LINES_NTSC;
	videoPower(&board);
	board.video.io.vcounter = FIRST;               // where a frame starts here: after the last line that is seen
	for (unsigned i = 0; i < BANKS; i++) {
		board.bank[i] = (uint8_t) i;
	}
	memorySet();
}

// From one blank's start to the next: the TMS9128 asks for its interrupt a little before that.
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	for (int64_t at = 0; at < TICKS_FRAME;) {
		int64_t const asks = board.shown + videoQuiet(&board), next = asks > at && asks < TICKS_FRAME ? asks : TICKS_FRAME;
		arcZ80Run(&board.cpu, &bus, next / TICKS_CYCLE);
		videoTo(next);
		at = next;
	}
	show();
	notesTo(TICKS_FRAME);
	unsigned const n = notes.count ? notes.count - 1 : 0;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&notes, sums, n);
	arcSoundFinish(sums, n);
	arcZ80Frame(&board.cpu, TICKS_FRAME / TICKS_CYCLE);
	psgFrame(&board.psg, arcClockFrame(&board.stepClock, TICKS_FRAME));
	board.shown -= TICKS_FRAME;
}

static void mode(void) {
}

const struct ArcBoard pengadvbBoard = { "The cartridge board of 1988", load, unload, power, frame, mode };
