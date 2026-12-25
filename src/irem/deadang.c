/* Copyright (c) Bryan McPhail, David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's seibu/deadang.cpp (BSD-3-Clause). */

// Seibu's board SEI-8712 (1988): two V30s that share 4 KiB of RAM, two maps in ROMs of 128 by 256 tiles of 16 dots, one between them that the second
// processor writes, 256 sprites that lie before, between or behind them, a map of text over all, and Seibu's sound side with two YM2203s and two
// MSM5205s. ghunter has a trackball or a gun at a card of its own.

#include "deadang.h"
#include "../cpunec.h"
#include "../tiles.h"
#include "seibusound.h"

#include <stdio.h>
#include <string.h>

enum {
	MAIN_HERTZ = 8000000, SOUND_HERTZ = 14318181 / 4, TALK_HERTZ = 12000000 / 32, SOUND_BANK = 0x4007,
	LINES = 256, LINE = 1000, TICKS_FRAME = LINES * LINE, BASE_HERTZ = 60 * TICKS_FRAME,
	WIDTH = 256, HEIGHT = 224, TOP = 16, BLANK = LINES - HEIGHT - TOP,  // lines from the blank's start to line 0, where both processors are asked again
	OWN = 0x3800, BODIES = 0x800, SHARED = 0x1000, COLORS = 2048, SCROLLS = 0x80, MAP = 0x10000, CLEAR = 15,
	COLORS_REAR = 0, COLORS_FRONT = 256, COLORS_TEXT = 512, COLORS_BODIES = 768, COLORS_MIDDLE = 1024,
	SWITCHES = 0x34, REAR_OFF = 1, MIDDLE_OFF = 2, FRONT_OFF = 4, TEXT_OFF = 8, BODIES_OFF = 16, TURNED = 0x40,
	VECTOR_BLANK = 0xC4 / 4, VECTOR_TOP = 0xC8 / 4,
};
enum Port { P1_P2, DSW, TRACKX, TRACKY, PORTS };

static struct {
	struct ArcNec cpu, sub;
	struct ArcClock clock, subClock;
	uint16_t own[OWN / 2], subOwn[OWN / 2];
	uint16_t bodies[BODIES / 2], cells[BODIES / 2];  // the sprites; and the middle map, which is the second processor's
	uint16_t shared[SHARED / 2];
	uint16_t text[0x400], palette[COLORS], scrolls[SCROLLS];
	uint8_t bank, late, spare[6];            // of the middle map's tiles
} board;
static struct {
	const uint32_t* port[PORTS];
	const uint8_t *program, *subProgram, *rearMap, *frontMap;
	struct ArcTiles letters, bodies, middle, front, rear;
	uint16_t pens[COLORS], rearPens[256];
} hw;
static struct ArcNecBus bus, subBus;

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arcNecNow());
}

static void put(uint16_t* to, uint16_t data, uint16_t mask) {
	*to = (uint16_t) ((*to & ~mask) | (data & mask));
}

// --- The picture ---

static unsigned romCell(const uint8_t* map, unsigned column, unsigned row) {
	unsigned const at = 2 * ((column & 0x0F) | (row & 0x0F) << 4 | (column & 0x70) << 4 | (row & 0xF0) << 7);
	return (unsigned) map[at] << 8 | map[at + 1];
}

static struct ArcCell rearCell(unsigned column, unsigned row) {
	unsigned const cell = romCell(hw.rearMap, column, row);
	return (struct ArcCell) { cell & 0x7FF, hw.rearPens + (cell >> 12) * 16, false, false };
}

static struct ArcCell frontCell(unsigned column, unsigned row) {
	unsigned const cell = romCell(hw.frontMap, column, row);
	return (struct ArcCell) { cell & 0x7FF, hw.pens + COLORS_FRONT + (cell >> 12) * 16, false, false };
}

static struct ArcCell middleCell(unsigned column, unsigned row) {
	unsigned const cell = board.cells[column * 32 + row];
	return (struct ArcCell) { (cell & 0xFFF) + board.bank * 0x1000u, hw.pens + COLORS_MIDDLE + (cell >> 12) * 16, false, false };
}

static struct ArcCell letterCell(unsigned column, unsigned row) {
	unsigned const cell = board.text[row * 32 + column];
	return (struct ArcCell) { (cell & 0xFF) | (cell >> 6 & 0x300), hw.pens + COLORS_TEXT + (cell >> 8 & 15) * 16, false, false };
}

enum { DOTS = WIDTH * HEIGHT, IN_FRONT = 1, IN_MIDDLE = 2, TAKEN = 4 };
static uint16_t dots[DOTS], more[DOTS];
static uint8_t above[DOTS];                  // which maps a dot has, and whether a sprite has been there

static unsigned scroll(unsigned at, unsigned high) {
	const uint16_t* const s = &board.scrolls[at];
	return (s[0] & high) << 4 | (s[1] & 0x7F) << 1 | (s[1] >> 7 & 1);
}

static void mapDraw(struct ArcCanvas* c, const struct ArcTiles* tiles, unsigned at, unsigned high, unsigned mark, struct ArcCell (*cell)(unsigned, unsigned)) {
	arcCanvasStart(c, ARC_CLEAR);
	arcMap(c, tiles, mark == IN_MIDDLE ? 32 : 128, mark == IN_MIDDLE ? 32 : 256, scroll(at + 8, high), scroll(at, high) + TOP, false, false, cell);
	for (unsigned i = 0; i < DOTS; i++) {
		if (more[i] != ARC_CLEAR) {
			dots[i] = more[i], above[i] |= (uint8_t) mark;
		}
	}
}

static void bodyDraw(const uint16_t* s) {
	unsigned const behind = (s[2] & 0xC000) == 0 ? IN_MIDDLE | IN_FRONT : (s[2] & 0xC000) == 0x4000 ? IN_FRONT : 0;
	const uint16_t* const pens = hw.pens + COLORS_BODIES + (s[1] >> 12) * 16;
	const uint8_t* const from = hw.bodies.dots + (s[1] & 0xFFF) % hw.bodies.count * 256;
	bool const flipX = s[0] & 0x2000, flipY = !(s[0] & 0x4000);
	int const x = (s[2] & 0xFF) - (s[2] & 0x100 ? arcMameLike ? 255 : 256 : 0), y = (s[0] & 0xFF) - TOP;  // (MAME's own way is one dot off)
	for (int row = 0; row < 16; row++) {
		for (int column = 0; column < 16 && y + row >= 0 && y + row < HEIGHT; column++) {
			unsigned const dot = from[(flipY ? 15 - row : row) * 16 + (flipX ? 15 - column : column)];
			int const across = x + column, at = (y + row) * WIDTH + across;
			if (dot != CLEAR && across >= 0 && across < WIDTH) {
				if (!(above[at] & (behind | TAKEN))) {
					dots[at] = pens[dot];
				}
				above[at] |= TAKEN;          // (the first sprite lies on top, even where a map hides it)
			}
		}
	}
}

static void draw(void) {
	if (arcPictureSkipped) {
		return;
	}
	static uint32_t colors[COLORS + 1];
	struct ArcCanvas canvas = { .dots = more, .width = WIDTH, .height = HEIGHT };
	unsigned const off = board.scrolls[SWITCHES];
	for (unsigned i = 0; i < COLORS; i++) {
		unsigned const c = board.palette[i];
		colors[i] = (c & 15) * 0x11u << 16 | (c >> 4 & 15) * 0x11u << 8 | (c >> 8 & 15) * 0x11u;
	}
	for (unsigned i = 0; i < DOTS; i++) {
		dots[i] = COLORS;                    // (black)
	}
	memset(above, 0, sizeof(above));
	if (!(off & REAR_OFF)) {
		mapDraw(&canvas, &hw.rear, 0x01, 0xF0, 0, rearCell);
	}
	if (!(off & MIDDLE_OFF)) {
		mapDraw(&canvas, &hw.middle, 0x11, 0x10, IN_MIDDLE, middleCell);
	}
	if (!(off & FRONT_OFF)) {
		mapDraw(&canvas, &hw.front, 0x21, 0xF0, IN_FRONT, frontCell);
	}
	for (unsigned i = 0; !(off & BODIES_OFF) && i < BODIES / 2; i += 4) {
		if ((board.bodies[i + 3] & 0xFF00) == 0x0F00) {
			bodyDraw(&board.bodies[i]);
		}
	}
	if (!(off & TEXT_OFF)) {
		canvas.dots = dots;
		canvas.left = canvas.top = 0, canvas.right = WIDTH, canvas.bottom = HEIGHT;
		arcMap(&canvas, &hw.letters, 32, 32, 0, TOP, false, false, letterCell);
	}
	for (unsigned i = 0; i < DOTS; i++) {        // (it turns the whole of it)
		arcPicture[i] = colors[dots[off & TURNED ? DOTS - 1 - i : i]];
	}
}

// --- The processors' buses ---

static uint16_t readOther(uint32_t at, uint16_t mask) {
	(void) mask;
	if (at >= 0x6000 && at < 0x6010) {
		return seibuSoundRead(nowTicks(), (at - 0x6000) >> 1);
	}
	if (at >= 0xE000 && at < 0xE100) {
		return board.scrolls[(at - 0xE000) / 2];
	}
	uint32_t const across = *hw.port[TRACKX], down = *hw.port[TRACKY];
	switch (at) {
	case 0x0A000: return (uint16_t) *hw.port[P1_P2];
	case 0x0A002: return (uint16_t) *hw.port[DSW];
	case 0x80000: return (uint16_t) ((across & 0xFF) | (down & 0xFF) << 8);
	case 0xB0000: return (uint16_t) ((across & 0xF00) >> 4 | (down & 0xF00));
	default: return 0;
	}
}

static void writeOther(uint32_t at, uint16_t data, uint16_t mask) {
	if (at >= 0x6000 && at < 0x6010) {
		if (mask & 0xFF) {
			seibuSoundWrite(nowTicks(), (at - 0x6000) >> 1, (uint8_t) data);
		}
	} else if (at >= 0x8000 && at < 0x8800) {
		put(&board.text[(at - 0x8000) / 2], data, mask);
	} else if (at >= 0xC000 && at < 0xD000) {
		put(&board.palette[(at - 0xC000) / 2], data, mask);
	} else if (at >= 0xE000 && at < 0xE100) {
		put(&board.scrolls[(at - 0xE000) / 2], data, mask);
	}
}

static uint16_t subReadOther(uint32_t at, uint16_t mask) {
	(void) at, (void) mask;
	return 0;
}

static void subWriteOther(uint32_t at, uint16_t data, uint16_t mask) {
	if (at == 0x8000 && mask & 0xFF) {
		board.bank = data & 1;
	}
}

static uint8_t taken(void) {
	board.cpu.irq = 0;
	return board.cpu.vector;
}

static uint8_t subTaken(void) {
	board.sub.irq = 0;
	return board.sub.vector;
}

// --- The board's side ---

static void clocksSet(void) {
	board.clock.hertz = board.subClock.hertz = (uint64_t) MAIN_HERTZ * arcCpuPercent / 100;
	board.clock.base = board.subClock.base = BASE_HERTZ;
}

static void stateLoaded(void) {
	clocksSet();
	board.clock.rest %= BASE_HERTZ, board.subClock.rest %= BASE_HERTZ;
	board.bank &= 1, board.late &= 1;
	arcNecLoaded(&board.cpu, &bus), arcNecLoaded(&board.sub, &subBus);
}

static void unload(void) {
	arcTilesFree(&hw.letters), arcTilesFree(&hw.bodies), arcTilesFree(&hw.middle), arcTilesFree(&hw.front), arcTilesFree(&hw.rear);
	memset(&hw, 0, sizeof(hw));
}

static bool tilesLoad(struct ArcTiles* to, const char* tag) {
	const struct ArcMemory* const m = arcMemory(tag);
	struct ArcLayout l = { .width = 16, .height = 16, .planes = 4, .step = 1024, .plane = { 8, 12, 0, 4 } };
	for (unsigned i = 0; i < 16; i++) {
		l.x[i] = 3 - (i & 3) + (i & 4) * 4 + (i & 8) * 64, l.y[i] = i * 32;
	}
	l.count = m ? m->size / 128 : 0;
	return l.count && arcTilesLoad(to, m, &l);
}

static bool lettersLoad(void) {
	const struct ArcMemory* const m = arcMemory("chars");
	uint32_t const half = m ? m->size / 2 * 8 : 0;
	struct ArcLayout l = { .width = 8, .height = 8, .planes = 4, .count = half / 128, .step = 128, .plane = { half, half + 4, 0, 4 } };
	for (unsigned i = 0; i < 8; i++) {
		l.x[i] = 3 - (i & 3) + (i & 4) * 2, l.y[i] = i * 16;
	}
	return l.count && arcTilesLoad(&hw.letters, m, &l);
}

static const uint8_t* bytes(const char* tag, uint32_t atLeast) {
	const struct ArcMemory* const m = arcMemory(tag);
	return m && m->size >= atLeast ? m->data : NULL;
}

static bool load(char* problem, size_t size) {
	static const char* const portNames[PORTS] = { "P1_P2", "DSW", "TRACKX", "TRACKY" };
	static const struct SeibuWires wires = {
		.chip = SEIBU_YM2203_TWO, .hertz = SOUND_HERTZ, .bank = SOUND_BANK, .lock = SEIBU_START, .talkHertz = TALK_HERTZ, .fm = 0.15, .spoken = 0.40,
	};
	const char* const name = arcGame.set->machine;
	memset(&hw, 0, sizeof(hw));
	if (strcmp(name, "deadang") && strcmp(name, "ghunter")) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", name);
		return false;
	}
	hw.program = bytes("maincpu", 0x100000), hw.subProgram = bytes("sub", 0x100000);
	hw.rearMap = bytes("bgmap1", MAP), hw.frontMap = bytes("bgmap2", MAP);
	if (!hw.program || !hw.subProgram || !hw.rearMap || !hw.frontMap || !lettersLoad() || !tilesLoad(&hw.bodies, "sprites") || !tilesLoad(&hw.middle, "tiles1")
		|| !tilesLoad(&hw.front, "tiles2") || !tilesLoad(&hw.rear, "tiles3") || !seibuSoundLoad(&wires, BASE_HERTZ)) {
		unload();
		snprintf(problem, size, "ROMs are missing");
		return false;
	}
	for (unsigned i = 0; i < COLORS; i++) {
		hw.pens[i] = i % 16 == CLEAR ? ARC_CLEAR : (uint16_t) i;
	}
	for (unsigned i = 0; i < 256; i++) {
		hw.rearPens[i] = (uint16_t) (COLORS_REAR + i);
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(portNames[i]);
	}
	memset(&bus, 0, sizeof(bus)), memset(&subBus, 0, sizeof(subBus));
	bus.kind = subBus.kind = ARC_V30;
	bus.readOther = readOther, bus.writeOther = writeOther, bus.vector = taken;
	subBus.readOther = subReadOther, subBus.writeOther = subWriteOther, subBus.vector = subTaken;
	arcNecMap(&bus, 0x00000, OWN - 1, board.own, board.own);
	arcNecMap(&bus, OWN, 0x03FFF, board.bodies, board.bodies);
	arcNecMap(&bus, 0x04000, 0x04FFF, board.shared, board.shared);
	arcNecMap(&bus, 0xC0000, 0xFFFFF, hw.program + 0xC0000, NULL);
	arcNecMap(&subBus, 0x00000, OWN - 1, board.subOwn, board.subOwn);
	arcNecMap(&subBus, OWN, 0x03FFF, board.cells, board.cells);
	arcNecMap(&subBus, 0x04000, 0x04FFF, board.shared, board.shared);
	arcNecMap(&subBus, 0xE0000, 0xFFFFF, hw.subProgram + 0xE0000, NULL);

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.aspect = 4.0 / 3.0, arcOutput.frameRate = (double) BASE_HERTZ / TICKS_FRAME;
	arcWork = (struct ArcWork) { (uint8_t*) board.own, sizeof(board.own), 0 };
	arcWatched[0] = arcWork;
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.bodies, sizeof(board.bodies), OWN };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) board.shared, sizeof(board.shared), 0x4000 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) board.cells, sizeof(board.cells), OWN };
	arcWatched[4] = (struct ArcWork) { (uint8_t*) board.text, sizeof(board.text), 0x8000 };
	arcWatched[5] = (struct ArcWork) { (uint8_t*) board.palette, sizeof(board.palette), 0xC000 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	return true;
}

static void power(void) {
	memset(&board, 0, sizeof(board));
	board.late = arcMameLike;                // (MAME's screens start at a blank that nobody is told of)
	clocksSet();
	seibuSoundPower();
	arcNecPower(&board.cpu, &bus), arcNecPower(&board.sub, &subBus);
}

static void ask(uint8_t vector) {
	board.cpu.irq = board.sub.irq = 1, board.cpu.vector = board.sub.vector = vector;
}

// From one blank's start to the next
static void frame(void) {
	clocksSet();
	for (unsigned line = 0; line < LINES; line++) {
		if (line == 0 && !board.late) {
			ask(VECTOR_BLANK);
		} else if (line == BLANK) {
			ask(VECTOR_TOP);
		}
		arcNecRun(&board.cpu, &bus, arcCycles(&board.clock, (line + 1) * LINE));
		arcNecRun(&board.sub, &subBus, arcCycles(&board.subClock, (line + 1) * LINE));
	}
	board.late = 0;
	draw();
	arcNecFrame(&board.cpu, &bus, arcClockFrame(&board.clock, TICKS_FRAME));
	arcNecFrame(&board.sub, &subBus, arcClockFrame(&board.subClock, TICKS_FRAME));
	seibuSoundFrame(TICKS_FRAME);
}

static void mode(void) {
}

const struct ArcBoard deadangBoard = { "Seibu's board SEI-8712", load, unload, power, frame, mode };
