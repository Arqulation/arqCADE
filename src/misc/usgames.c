/* Copyright (c) David Haywood, Nicola Salmoria
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's misc/usgames.cpp (BSD-3-Clause). */

// US Games' board of 1987 to 1992: a 6809 with RAM behind a battery, a PSG, and an MC6845 that shows characters which the program draws itself

#include "usgames.h"
#include "../cpu6809.h"
#include "../crtc6845.h"
#include "../psg.h"

#include <stdio.h>
#include <string.h>

enum {
	HERTZ = 18000000,                              // ticks: its crystal's
	TICKS_CYCLE = 12, TICKS_CHARACTER = 16, TICKS_STEP = 48, STEPS_SAMPLE = 8, ASK_EVERY = HERTZ / 300, FIRST_FRAME = HERTZ / 60, BLANK = HERTZ / 400,
	WIDTH = 512, HEIGHT = 264, FRAME = 70 * 268 * TICKS_CHARACTER,  // as the programs set it up, all of them alike
	KEPT = 0x2000, SHAPES = 0x800, MAP = 0x1000, BANK = 0x4000,
};
enum Port { INPUTS, INPUTS2, UNKNOWN1, UNKNOWN2, PORTS };

static struct {
	struct Arc6809 cpu;
	struct Psg psg;
	struct Crtc6845 crtc;
	struct ArcClock clock, stepClock;
	uint8_t shapes[SHAPES], map[MAP];
	int32_t ask;                                   // when the next interrupt comes, in ticks from the frame's start
	int32_t length;                                // of a frame
	uint8_t bank, late;
	uint8_t spare[6];
} board;
static uint8_t kept[KEPT];
static struct {
	bool later;                                    // the board with its ports elsewhere
	const uint32_t* port[PORTS];
	const uint8_t* program;
	uint32_t colors[16];
} hw;
static struct PsgWiring const wiring = { .steps = STEPS_SAMPLE };
static struct Arc6809Bus bus;
static struct ArcStream notes;

static int64_t now(void) {
	return (int64_t) arcTicks(&board.clock, board.cpu.clock);
}

static void notesTo(int64_t ticks) {
	psgTo(&board.psg, &wiring, arcCycles(&board.stepClock, (uint64_t) ticks), &notes);
}

static void bankSet(void) {
	arc6809Map(&bus, 0x4000, 0x7FFF, hw.program + 0x10000 + board.bank * BANK, NULL);
}

static uint8_t readOther(uint16_t at) {
	unsigned const base = hw.later ? 0x2400 : 0x2000;
	switch (at - base) {
	case 0x00: return (uint8_t) (*hw.port[INPUTS2] & (now() < BLANK ? 0x7F : 0xFF));  // (its highest bit: outside the blank)
	case 0x10: return (uint8_t) *hw.port[INPUTS];
	case 0x41: return (uint8_t) *hw.port[UNKNOWN1];
	case 0x70: return (uint8_t) *hw.port[UNKNOWN2];
	default: return 0;
	}
}

static void crtcWrite(unsigned port, uint8_t data) {
	struct Crtc6845Picture picture;
	crtc6845To(&board.crtc, (int32_t) now(), TICKS_CHARACTER, BLANK);
	crtc6845Write(&board.crtc, port, data);
	if (port && crtc6845Picture(&board.crtc, &picture)) {
		board.length = (int32_t) (picture.columns * picture.lines * TICKS_CHARACTER);
		crtc6845To(&board.crtc, (int32_t) now(), TICKS_CHARACTER, BLANK);
	}
}

static void writeOther(uint16_t at, uint8_t data) {
	unsigned const psg = hw.later ? 0x2000 : 0x2400, place = at - (hw.later ? 0x2400u : 0x2000u);
	if (at == psg) {
		notesTo(now());
		psgAddress(&board.psg, data);
	} else if (at == psg + 1) {
		notesTo(now());
		psgWrite(&board.psg, &wiring, data);
	} else if (place == 0x40 || place == 0x41) {
		crtcWrite(place & 1, data);
	} else if (place == 0x60) {
		board.bank = data & 15;
		bankSet();
	}                                              // (20 and 30: lamps)
}

static void show(void) {
	if (arcPictureSkipped) {
		return;
	}
	struct Crtc6845Picture picture;
	memset(arcPicture, 0, WIDTH * HEIGHT * sizeof(*arcPicture));
	if (!crtc6845Picture(&board.crtc, &picture)) {
		return;
	}
	unsigned const height = picture.height < HEIGHT ? picture.height : HEIGHT, width = picture.width < WIDTH / 8 ? picture.width : WIDTH / 8;
	for (unsigned y = 0; y < height; y++) {
		unsigned const first = picture.start + y / picture.tall * picture.width, line = y % picture.tall & 7;
		uint32_t* to = arcPicture + y * WIDTH;
		for (unsigned x = 0; x < width; x++) {
			const uint8_t* const at = board.map + ((first + x) & 0x7FF) * 2;
			unsigned const bits = board.shapes[at[0] << 3 | line];
			for (unsigned i = 0; i < 8; i++) {
				*to++ = hw.colors[bits >> (7 - i) & 1 ? at[1] >> 4 : at[1] & 15];
			}
		}
	}
}

// --- Loading ---

static void stateLoaded(void) {
	arc6809Loaded(&board.cpu);
	uint64_t const rests[2] = { board.clock.rest, board.stepClock.rest };
	arcClockSet(&board.clock, 1, TICKS_CYCLE);
	arcClockSet(&board.stepClock, 1, TICKS_STEP);
	board.clock.rest = rests[0] % TICKS_CYCLE, board.stepClock.rest = rests[1] % TICKS_STEP;
	psgLoaded(&board.psg);
	arcStreamLoaded(&notes);
	board.length = board.length < TICKS_CHARACTER || board.length > 2 * FRAME ? FRAME : board.length;
	board.ask = board.ask < 0 || board.ask > ASK_EVERY ? 0 : board.ask;
	board.bank &= 15, board.late &= 1;
	crtc6845Loaded(&board.crtc);
	bankSet();
}

static void unload(void) {
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "INPUTS", "INPUTS2", "UNK1", "UNK2" };
	const struct ArcMemory* const program = arcMemory("maincpu");
	memset(&hw, 0, sizeof(hw));
	if (!program || program->size < 0x50000) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	hw.later = !strcmp(arcGame.set->machine, "usg185");
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	for (unsigned i = 0; i < 16; i++) {
		uint32_t const half = i & 8 ? 0xFE : 0x7F;
		hw.colors[i] = (i & 1 ? 0xFF0000 : 0) | (i & 2 ? half << 8 : 0) | (i & 4 ? half : 0);
	}
	hw.program = program->data;
	memset(kept, 0, sizeof(kept));
	arcKept = (struct ArcKept) { kept, sizeof(kept) };

	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther;
	arc6809Map(&bus, 0x0000, 0x1FFF, kept, kept);
	arc6809Map(&bus, 0x2800, 0x2FFF, board.shapes, board.shapes);
	arc6809Map(&bus, 0x3000, 0x3FFF, board.map, board.map);
	arc6809Map(&bus, 0x8000, 0xFFFF, hw.program + 0x8000, NULL);

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) HERTZ / FRAME;
	arcOutput.soundRate = (double) HERTZ / TICKS_STEP / STEPS_SAMPLE;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { kept, KEPT, 0x0000 };
	arcWatched[1] = (struct ArcWork) { board.map, MAP, 0x3000 };
	arcWatched[2] = (struct ArcWork) { board.shapes, SHAPES, 0x2800 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&notes);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	bankSet();
	arc6809Power(&board.cpu, &bus);
	psgPower(&board.psg);
	crtc6845Power(&board.crtc);
	arcClockSet(&board.clock, 1, TICKS_CYCLE);
	arcClockSet(&board.stepClock, 1, TICKS_STEP);
	arcStreamSet(&notes, arcOutput.soundRate, arcOutput.soundRate, 0.30 * 0.5);
	board.length = FIRST_FRAME;
	board.ask = ASK_EVERY;
}

static int32_t sooner(int32_t a, int32_t b) {
	return a < b ? a : b;
}

// From one blank's start to the next. A program that makes the picture shorter than what has gone by of it has ended it.
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	int32_t end = 0;
	while (end < board.crtc.blank + board.length) {
		struct Crtc6845Picture picture;
		int32_t const next = sooner(sooner(board.ask, board.crtc.blank + board.length), crtc6845Next(&board.crtc, TICKS_CHARACTER));
		if (crtc6845Picture(&board.crtc, &picture)) {
			arc6809Run(&board.cpu, &bus, arcCycleFrom(&board.clock, next));
			end = next;
		} else {                                   // (an instruction at a time, until the registers have been set up)
			arc6809Run(&board.cpu, &bus, board.cpu.clock + 1);
			end = now() < next ? (int32_t) now() : next;
		}
		crtc6845To(&board.crtc, end, TICKS_CHARACTER, BLANK);
		if (end >= board.ask) {
			arc6809Ask(&board.cpu, 1, 0);
			board.ask += ASK_EVERY;
		}
	}
	show();
	notesTo(end);
	unsigned const n = notes.count ? notes.count - 1 : 0;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&notes, sums, n);
	arcSoundFinish(sums, n);
	psgFrame(&board.psg, arcClockFrame(&board.stepClock, (uint64_t) end));
	board.cpu.clock -= arcClockFrame(&board.clock, (uint64_t) end);
	board.ask -= end;
	crtc6845Frame(&board.crtc, end);
}

static void mode(void) {
}

const struct ArcBoard usgamesBoard = { "US Games' board", load, unload, power, frame, mode };
