/* Copyright (c) Carlos A. Lozano
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's seibu/cabal.cpp (BSD-3-Clause). */

// TAD's board of cabal (1988) with a 68000: a map of 16 by 16 tiles of 16 dots that stands still, 128 sprites, a map of text over them, trackballs or
// joysticks, and Seibu's sound side with a YM2151 and two MSM5205s. cabalbl, a copy, has a sound side of its own (cabalcopy.c).

#include "cabal.h"
#include "cabalcopy.h"
#include "../tiles.h"
#include "../upd4701.h"
#include "seibusound.h"

#include <stdio.h>
#include <string.h>

enum {
	MAIN_HERTZ = 10000000, SOUND_HERTZ = 3579545, TALK_HERTZ = 12000000 / 32,
	TICKS_FRAME = 1000000, BASE_HERTZ = 59600000, COPY_HERTZ = 60000000,  // 59.6 Hz; how fast the copy's picture is, nobody has measured
	WIDTH = 256, HEIGHT = 224, TOP = 16, PROGRAM = 0x40000, WORK = 0x10000, BODIES_AT = 0x3800, BODIES = 0x800, PAGE = 0x1000, COLORS = 1024,
	COLORS_BODIES = 256, COLORS_MAP = 512, CLEAR = 15, TURNED = 0x20, WAIT = 500,
};
enum Port { DSW, IN0, IN1, IN2, IN3, INPUTS, PORTS };

static struct {
	struct Arc68k cpu;
	struct ArcClock clock;
	struct Upd4701 balls[2];
	uint16_t work[WORK / 2];
	uint16_t text[PAGE / 2], map[PAGE / 2], palette[PAGE / 2];  // (nothing else is in these pages)
	uint8_t turned, late, spare[6];
} board;
static struct {
	const uint32_t* port[PORTS];
	uint16_t* program;
	uint32_t base;
	bool balls, copy;                        // trackballs, or joysticks; cabalbl
	struct ArcTiles letters, tiles, bodies;
	uint16_t pens[COLORS], letterPens[256];
} hw;
static struct Arc68kBus bus;

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arc68kNow());
}

// --- The picture ---

static struct ArcCell tileCell(unsigned column, unsigned row) {
	unsigned const cell = board.map[row * 16 + column];
	return (struct ArcCell) { cell & 0xFFF, hw.pens + COLORS_MAP + (cell >> 12) * 16, false, false };
}

static struct ArcCell letterCell(unsigned column, unsigned row) {
	unsigned const cell = board.text[row * 32 + column];
	return (struct ArcCell) { cell & 0x3FF, hw.letterPens + (cell >> 10) * 4, false, false };
}

static void draw(void) {
	if (arcPictureSkipped) {
		return;
	}
	static uint16_t dots[WIDTH * HEIGHT];
	static uint32_t colors[COLORS];
	struct ArcCanvas canvas = { .dots = dots, .width = WIDTH, .height = HEIGHT };
	for (unsigned i = 0; i < COLORS; i++) {
		unsigned const c = board.palette[i];
		colors[i] = (c & 15) * 0x11u << 16 | (c >> 4 & 15) * 0x11u << 8 | (c >> 8 & 15) * 0x11u;
	}
	arcCanvasStart(&canvas, COLORS_MAP + CLEAR);
	arcMap(&canvas, &hw.tiles, 16, 16, 0, TOP, false, false, tileCell);
	for (int i = BODIES / 2 - 4; i >= 0; i -= 4) {  // the first one lies on top
		const uint16_t* const s = &board.work[BODIES_AT / 2 + i];
		int const x = s[2] & 0x1FF;
		if (s[0] & 0x100) {
			arcDraw(&canvas, &hw.bodies, s[1] & 0xFFF, hw.pens + COLORS_BODIES + (s[2] >> 11 & 15) * 16, s[2] & 0x400, false, x > 256 ? x - 512 : x, (s[0] & 0xFF) - TOP);
		}
	}
	arcMap(&canvas, &hw.letters, 32, 32, 0, TOP, false, false, letterCell);
	for (unsigned i = 0; i < WIDTH * HEIGHT; i++) {  // (it turns the whole of it)
		arcPicture[i] = colors[dots[board.turned ? WIDTH * HEIGHT - 1 - i : i]];
	}
}

// --- The 68000's bus ---

static uint16_t readOther(uint32_t at, uint16_t mask) {
	(void) mask;
	if (hw.copy && at == 0xE8004) {
		return cabalCopyRead(nowTicks());
	} else if (!hw.copy && at >= 0xE8000 && at < 0xE800E) {
		return seibuSoundRead(nowTicks(), (at - 0xE8000) >> 1);
	}
	if (hw.balls && at >= 0xA0008 && at < 0xA0010) {
		unsigned const half = (at - 0xA0008) >> 1;
		return (uint16_t) (upd4701Read(&board.balls[1], half, 0) << 8 | upd4701Read(&board.balls[0], half, 0));
	}
	switch (at) {
	case 0xA0000: return (uint16_t) *hw.port[DSW];
	case 0xA0008: return (uint16_t) *hw.port[IN2];
	case 0xA0010: return (uint16_t) *hw.port[INPUTS];
	default: return 0;
	}
}

static void writeOther(uint32_t at, uint16_t data, uint16_t mask) {
	if (hw.copy && at >= 0xE8000 && at < 0xE800A) {
		cabalCopyWrite(nowTicks(), (at - 0xE8000) >> 1, (uint8_t) data);
	} else if (!hw.copy && at >= 0xE8000 && at < 0xE800E) {
		if (mask & 0xFF) {
			seibuSoundWrite(nowTicks(), (at - 0xE8000) >> 1, (uint8_t) data);
		}
		if (at == 0xE8008 && arcMameLike) {
			arc68kWait(WAIT);                // (MAME holds the 68000 up for 50 microseconds there, as it lets the two run apart)
		}
	} else if (at == 0xC0000 && hw.balls) {
		for (unsigned i = 0; i < 2; i++) {
			if (mask & (i ? 0xFF00 : 0xFF)) {
				upd4701Reset(&board.balls[i], 0), upd4701Reset(&board.balls[i], 1);
			}
		}
	} else if (at == 0xC0080 && mask & 0xFF) {
		board.turned = data & TURNED ? 1 : 0;
	}
}

static void taken(int level) {
	(void) level;
	arc68kIrq(&board.cpu, 0);
}

// --- The board's side ---

static void clockSet(void) {
	board.clock.hertz = (uint64_t) MAIN_HERTZ * arcCpuPercent / 100, board.clock.base = hw.base;
}

static void stateLoaded(void) {
	clockSet();
	board.clock.rest %= hw.base;
	board.turned &= 1, board.late &= 1;
	arc68kLoaded(&board.cpu);
}

static void unload(void) {
	arcTilesFree(&hw.letters), arcTilesFree(&hw.tiles), arcTilesFree(&hw.bodies);
	memset(&hw, 0, sizeof(hw));
}

static bool tilesLoad(struct ArcTiles* to, const char* tag, bool body) {
	const struct ArcMemory* const m = arcMemory(tag);
	struct ArcLayout l = { .width = 16, .height = 16, .planes = 4, .step = 1024, .plane = { 8, 12, 0, 4 } };
	for (unsigned i = 0; i < 16; i++) {
		l.x[i] = 3 - (i & 3) + (i & 4) * 4 + (i & 8) * (body ? 4 : 64);
		l.y[i] = body ? (15 - i) * 64 : i * 32;
	}
	l.count = m ? m->size / 128 : 0;
	return l.count && arcTilesLoad(to, m, &l);
}

static bool lettersLoad(void) {
	const struct ArcMemory* const m = arcMemory("chars");
	struct ArcLayout l = { .width = 8, .height = 8, .planes = 2, .step = 128, .plane = { 0, 4 } };
	for (unsigned i = 0; i < 8; i++) {
		l.x[i] = 3 - (i & 3) + (i & 4) * 2, l.y[i] = i * 16;
	}
	l.count = m ? m->size / 16 : 0;
	return l.count && arcTilesLoad(&hw.letters, m, &l);
}

static bool load(char* problem, size_t size) {
	static const char* const portNames[PORTS] = { "DSW", "IN0", "IN1", "IN2", "IN3", "INPUTS" };
	static struct SeibuWires wires = { .hertz = SOUND_HERTZ, .bank = 0, .lock = SEIBU_START, .talkHertz = TALK_HERTZ, .fm = 0.80, .spoken = 0.40 };
	const char* const name = arcGame.set->machine;
	memset(&hw, 0, sizeof(hw));
	hw.balls = !strcmp(name, "cabalt");
	hw.copy = !strcmp(name, "cabalbl");
	hw.base = hw.copy ? COPY_HERTZ : BASE_HERTZ;
	wires.lock = !strcmp(name, "cabalbl2") ? SEIBU_SPLIT : SEIBU_START;
	if (!hw.balls && !hw.copy && wires.lock != SEIBU_SPLIT && strcmp(name, "cabal")) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", name);
		return false;
	}
	struct ArcMemory* const program = (struct ArcMemory*) arcMemory("maincpu");
	if (!program || program->size < PROGRAM || !lettersLoad() || !tilesLoad(&hw.tiles, "tiles", false) || !tilesLoad(&hw.bodies, "sprites", true)
		|| !(hw.copy ? cabalCopyLoad(hw.base) : seibuSoundLoad(&wires, hw.base))) {
		unload();
		snprintf(problem, size, "ROMs are missing");
		return false;
	}
	arcWordsToHost(program->data, program->size);
	hw.program = (uint16_t*) (void*) program->data;
	for (unsigned i = 0; i < COLORS; i++) {
		hw.pens[i] = i % 16 == CLEAR && i < COLORS_MAP ? ARC_CLEAR : (uint16_t) i;  // (nothing lies behind the map)
	}
	for (unsigned i = 0; i < 256; i++) {
		hw.letterPens[i] = i % 4 == 3 ? ARC_CLEAR : (uint16_t) i;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(hw.copy && i == IN2 ? "JOY" : portNames[i]);
	}
	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.acknowledge = taken;
	arc68kMap(&bus, 0, PROGRAM - 1, hw.program, NULL);
	arc68kMap(&bus, 0x40000, 0x4FFFF, board.work, board.work);
	arc68kMap(&bus, 0x60000, 0x60FFF, board.text, board.text);
	arc68kMap(&bus, 0x80000, 0x80FFF, board.map, board.map);
	arc68kMap(&bus, 0xE0000, 0xE0FFF, board.palette, board.palette);

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.aspect = 4.0 / 3.0, arcOutput.frameRate = (double) hw.base / TICKS_FRAME;
	arcWork = (struct ArcWork) { ARC_BIG(board.work), sizeof(board.work), 0x40000 };
	arcWatched[0] = arcWork;
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.text, 0x800, 0x60000 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) board.map, 0x400, 0x80000 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) board.palette, 0x800, 0xE0000 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	return true;
}

static void power(void) {
	memset(&board, 0, sizeof(board));
	board.late = arcMameLike;                // (MAME's screens start at a blank that nobody is told of)
	clockSet();
	if (hw.copy) {
		cabalCopyPower();
	} else {
		seibuSoundPower();
	}
	arc68kPower(&board.cpu, &bus);
}

// From one blank's start to the next
static void frame(void) {
	clockSet();
	for (unsigned i = 0; hw.balls && i < 2; i++) {
		upd4701Move(&board.balls[i], 0, *hw.port[i ? IN2 : IN0]), upd4701Move(&board.balls[i], 1, *hw.port[i ? IN3 : IN1]);
	}
	if (!board.late) {
		arc68kIrq(&board.cpu, 1);            // (until it is taken)
	}
	board.late = 0;
	arc68kRun(&board.cpu, &bus, arcCycles(&board.clock, TICKS_FRAME));
	draw();
	arc68kFrame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
	if (hw.copy) {
		cabalCopyFrame(TICKS_FRAME);
	} else {
		seibuSoundFrame(TICKS_FRAME);
	}
}

static void mode(void) {
}

const struct ArcBoard cabalBoard = { "TAD's board of cabal", load, unload, power, frame, mode };
