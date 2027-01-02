/* Copyright (c) Bryan McPhail
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's dataeast/liberate.cpp, liberate.h and liberate_v.cpp (BSD-3-Clause). */

// Data East's boards of 1983 and 1984 whose game runs on a CPU16: a background out of ROM, in four quarters that registers choose, sprites, and
// letters over both. A 6502 plays two AY-3-8912. Two boards of 1983 that came before them are here too: one with a background of the same kind
// and letters out of RAM, and one with its background's map and its colors in RAM, four sets of letters and sprites, and the last set's in RAM in part.

#include "liberate.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../cpu6502.h"
#include "../psg.h"
#include "../tiles.h"
#include "../slices.h"

enum {
	BASE = 12000000, MAIN_HERTZ = BASE / 6, SOUND_HERTZ = BASE / 8, TICKS_LINE = 768, LINES = 272, WIDTH = 256, TOP = 8, HEIGHT = 240,
	MAME_REFRESH = 60, MAME_FRAME = BASE / MAME_REFRESH, MAME_BLANK = BASE / 1000000 * 529, MAME_NMI = BASE / 960, NMI_TICKS = 16 * TICKS_LINE,
	CYCLES_SAMPLE = 32, SOUND_RATE = SOUND_HERTZ / CYCLES_SAMPLE,
	LETTERS = 0x400, SPRITE_BYTES = 0x800, MORE = 0x600, HUES = 32, BLACK = HUES, MAP_SIDE = 512, REGISTERS = 16, USER_AT = 0x4000,
	BALL_HERTZ = 1250000, SPORT_SOUND_HERTZ = 750000, SPORT_BLANK = BASE / 1000000 * 1529,
	DRAWN = 0x1800, THIRD = 0x2000, RAM_SET = 3, SET_AT = 0x800,  // RAM for letters: a third of it for each bit of a dot; where it lies in a set
};
enum Port { IN0, IN1, IN2, IN3, DSW1, DSW2, TILT, PORTS };
enum Register { SCROLL_X, SCROLL_Y, QUARTERS, HOW = 6, SETTLE = 8, TELL };
enum { TURNED = 1, NO_BACK = 4 };                        // of HOW, and its bits 4 and 5 are the background's colors

static struct {
	struct Arc6502 main, sound;
	struct ArcClock clock, soundClock, stepClock;
	struct Psg psg[2];
	int64_t nmiAt;                       // in ticks
	uint8_t ram[0x1000], letters[LETTERS], letterColors[LETTERS], sprites[SPRITE_BYTES], more[MORE + 0x200], soundRam[0x200];
	uint8_t registers[REGISTERS], latch, ports, coined;  // the last two: the ports are where RAM is, or ROM; a coin has been told of
	uint8_t was;                         // the port with the coins a frame ago
	uint8_t hidden, fromRom;             // the ball game's: no background; its letters' ROM is where their RAM is
	uint8_t spare[2];
	uint8_t drawn[DRAWN], other[0xC00], shades[HUES];
} board;
static struct {
	enum { WITH_ROMS, BALL, SPORT } kind;
	const uint32_t* port[PORTS];
	bool lanes;                          // boomrang's kind: some sprites go behind the background's dots
	bool plain;                          // a copy with an ordinary 6502, whose ports are elsewhere
	bool blankAt;                        // yellowcbj looks for the blank at an address of its own
	uint8_t portsBit;                    // of what is written to the CPU16's port
	struct ArcTiles letters, sprites, back[2], sets[2][RAM_SET + 1];  // the last: SPORT's letters and sprites
	const uint8_t *program, *map, *drawings;                          // the last: what the RAM for letters starts as, or can be read instead of it
	unsigned mainHertz, soundHertz, settle, tell;
	uint8_t* opcodes;
	uint32_t hues[HUES + 1], frame, blank, nmi;
} hw;
static struct Arc6502Bus bus, soundBus;
static struct PsgWiring wiring;
static struct ArcStream notes[2];

// --- The sound ---

static void soundTo(uint64_t ticks) {
	arc6502Run(&board.sound, &soundBus, arcCycles(&board.soundClock, ticks));
}

static uint8_t soundRead(uint16_t a) {
	return a == (hw.kind == BALL ? 0xA000 : 0xB000) ? board.latch : 0;
}

static void soundWrite(uint16_t a, uint8_t data) {
	uint16_t const first = hw.kind == BALL ? 0x2000 : 0x3000;
	if (a == first || a == first + 0x4000) {
		unsigned const n = a >> 14;
		psgTo(&board.psg[n], &wiring, arcCycles(&board.stepClock, arcTicks(&board.soundClock, board.sound.clock)), &notes[n]);
		psgWrite(&board.psg[n], &wiring, data);
	} else if (a == 0x4000 || a == 0x8000) {
		psgAddress(&board.psg[a >> 15], data);
	}
}

static void nmiNext(void) {
	board.sound.event = arcCycles(&board.soundClock, (uint64_t) board.nmiAt);
}

static void soundEvent(int64_t now) {
	(void) now;
	board.sound.cpu.nmi = true;
	board.nmiAt += hw.nmi;
	nmiNext();
}

static void soundTaken(void) {
	board.sound.cpu.irq = 0;
}

// --- The main processor ---

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, board.main.clock);
}

static uint8_t port(enum Port n, bool own) {
	int64_t const cycle = board.main.clock - !own;  // (it has the read's cycle in it already, but not that of an own port)
	bool const blank = !isOver(&board.clock, cycle, hw.blank, MAME_REFRESH) || isThere(&board.clock, cycle, hw.frame, MAME_REFRESH);
	uint8_t const data = (uint8_t) *hw.port[n];
	return n == IN0 && !hw.plain && !hw.blankAt ? (blank ? 0xFF : 0) : n == IN0 ? (uint8_t) ((data & ~4) | (blank ? 4 : 0))
		: n == IN2 ? (uint8_t) ((data & 0x7F) | (blank ? 0x80 : 0)) : data;
}

static uint8_t portRead(unsigned at) {
	static const uint8_t which[5] = { IN1, IN2, IN3, DSW1, DSW2 };
	return at < sizeof(which) ? port((enum Port) which[at], false) : 0xFF;
}

static uint8_t mainRead(uint16_t a) {
	if (hw.kind == BALL && a < 0xA000 && (a >= 0x8010 || !board.ports)) {
		unsigned const at = a & 0x1FFF;
		return a < 0x8000 || at >= DRAWN ? 0 : board.fromRom ? hw.drawings[at % SET_AT + at / SET_AT * THIRD] : board.drawn[at];
	} else if (hw.plain) {
		return a < 0x100 ? a == 0xFE ? port(IN0, false) : board.ram[a] : a >= 0xF000 && a < 0xF005 ? portRead(a & 15) : hw.program[a];
	} else if (a >= 0x8000 && a < 0x8010 && board.ports) {
		return portRead(a & 15);
	}
	return a >= 0x8000 ? hw.blankAt && a == 0xA000 ? port(IN0, false) : hw.program[a] : 0;
}

// Eight dots of a letter, and of the sprite that lies at the same place, out of a byte of each third
static void dotsSet(struct ArcTiles* letters, struct ArcTiles* sprites, unsigned at, unsigned from) {
	uint8_t const low = board.drawn[from], middle = board.drawn[SET_AT + from], high = board.drawn[2 * SET_AT + from];
	uint8_t* const to = letters->dots + at * 8;
	for (unsigned x = 0; x < 8; x++) {
		to[x] = (uint8_t) ((high << x >> 7 & 1) << 2 | (middle << x >> 7 & 1) << 1 | (low << x >> 7 & 1));
	}
	if (sprites) {
		memcpy(sprites->dots + at / 32 * 256 + at % 16 * 16 + (at & 16 ? 0 : 8), to, 8);
	}
}

static void drawnShow(unsigned from) {
	if (hw.kind == BALL) {
		dotsSet(&hw.letters, NULL, from, from);
	} else {
		dotsSet(&hw.sets[0][RAM_SET], &hw.sets[1][RAM_SET], SET_AT + from, from);
	}
}

static void drawnWrite(unsigned at, uint8_t data) {
	if (board.drawn[at] != data) {
		board.drawn[at] = data;
		drawnShow(at % SET_AT);
	}
}

static void mainWrite(uint16_t a, uint8_t data) {
	if (hw.kind == BALL && a >= 0x8000 && a < 0xA000 && (a >= 0x8010 || !board.ports)) {
		if (a < 0x8000 + DRAWN) {
			drawnWrite(a - 0x8000, data);
		} else if (a == 0x9800) {
			board.fromRom = data & 1;
		}
		return;
	} else if (hw.kind == SPORT && a < 0x8000) {
		unsigned const at = a & 0x1FFF;
		if (a >= SET_AT && a < SET_AT + DRAWN) {
			drawnWrite(a - SET_AT, data);
		} else if (at >= 0x200 && at < 0x300) {
			board.ram[at] = data;
			if (at < 0x200 + HUES) {
				board.shades[at - 0x200] = (uint8_t) ~data;
			}
		}
		return;
	}
	if (a < 0x8000 || (a & 0x7FF0) != (hw.plain ? 0x7000 : 0)) {
		return;
	}
	board.registers[a & 15] = data;
	if (hw.kind == BALL && (a & 15) == HOW + 1) {
		board.hidden = !(data & 0x10);
	}
	if ((a & 15) == hw.settle) {
		board.main.cpu.irq = 0;
	} else if ((a & 15) == hw.tell) {
		soundTo(nowTicks());
		board.latch = data, board.sound.cpu.irq = 1;
	}
}

static void windowMap(void) {
	if (hw.kind == SPORT) {
		return;
	} else if (hw.kind == BALL) {
		arc6502Map(&bus, 0x4000, 0x43FF, board.ports ? hw.map : board.letterColors, board.letterColors);
		arc6502Map(&bus, 0x4400, 0x47FF, board.ports ? hw.map + 0x400 : board.letters, board.letters);
		arc6502Map(&bus, 0x4800, 0x4BFF, board.ports ? hw.map + 0x800 : board.letterColors, board.letterColors);
		arc6502Map(&bus, 0x4C00, 0x4FFF, board.ports ? hw.map + 0xC00 : board.sprites, board.sprites);
		arc6502Map(&bus, 0x5000, 0x61FF, board.ports ? hw.map + 0x1000 : NULL, NULL);
		arc6502Map(&bus, 0x6200, 0x67FF, board.ports ? hw.map + 0x2200 : board.more, board.more);
		arc6502Map(&bus, 0x6800, 0x7FFF, board.ports ? hw.map + 0x2800 : NULL, NULL);
		return;
	}
	arc6502Map(&bus, 0x4000, 0x43FF, board.ports ? hw.map : board.letterColors, board.letterColors);
	arc6502Map(&bus, 0x4400, 0x47FF, board.ports ? hw.map + 0x400 : board.letters, board.letters);
	arc6502Map(&bus, 0x4800, 0x4FFF, board.ports ? hw.map + 0x800 : board.sprites, board.sprites);
	arc6502Map(&bus, 0x5000, 0x61FF, board.ports ? hw.map + 0x1000 : NULL, NULL);
	arc6502Map(&bus, 0x6200, 0x67FF, board.ports ? hw.map + 0x2200 : board.more, board.more);
	arc6502Map(&bus, 0x6800, 0x7FFF, board.ports ? hw.map + 0x2800 : NULL, NULL);
}

static uint8_t mainIn(unsigned which) {
	return port(which ? TILT : IN0, true);
}

static void mainOut(unsigned which, uint8_t data) {
	(void) which;
	board.ports = data >> hw.portsBit & 1;
	windowMap();
}

// --- The picture: it is made as if it weren't upside down, and turned at the end ---

static uint16_t dots[WIDTH * WIDTH], pens[4][8], seen[4][8];
static struct ArcCanvas canvas = { .dots = dots, .width = WIDTH, .height = WIDTH };

// The map in RAM: a dot's color number is in a tile's lower half, where only the program sees it
static void sportBack(void) {
	const uint8_t* const r = board.registers;
	int const left = (r[0] & 2) << 7 | r[1], top = -((r[0] & 8) << 5);
	for (int row = 0; row < 32; row++) {
		int const y = (top + row * 16) & (MAP_SIDE - 1), shownY = y > MAP_SIDE - 16 ? y - MAP_SIDE : y;
		for (int column = 0; column < 32 && shownY < WIDTH; column++) {
			int const x = (left + column * 16) & (MAP_SIDE - 1), shownX = x > MAP_SIDE - 16 ? x - MAP_SIDE : x;
			unsigned const at = (row & 15u) | (15u - (column & 15u)) << 4 | (row & 16u) << 5 | (column & 16u) << 4;
			if (shownX < WIDTH) {
				arcDraw(&canvas, &hw.back[0], (uint32_t) (board.ram[0x400 + at] >> 4 | (at & 8) << 1 | (r[0] & 0x20)), pens[0], false, false, shownX, shownY);
			}
		}
	}
}

// Sprites of one tile each: the ball game's, or this set of the other's
static void fewDraw(const struct ArcTiles* t, unsigned size, const uint16_t* colors, bool lifts) {
	for (unsigned i = 0; i < size; i += 4) {
		const uint8_t* const s = board.sprites + i;
		if (s[0] & 1) {
			arcDraw(&canvas, t, s[1], colors, s[0] & 4, s[0] & 2, 240 - s[3], 240 - s[2] - (lifts && s[0] & 0x10 ? 16 : 0));
		}
	}
}

static void lettersDraw(const struct ArcTiles* t, const uint16_t* one) {
	for (unsigned i = 0; i < LETTERS; i++) {
		uint8_t const more = board.letterColors[i];
		arcDraw(&canvas, t, board.letters[i] | (uint32_t) more << 8, one ? one : seen[more >> 4 & 3], false, false, (int) ((31 - i / 32) * 8), (int) (i % 32 * 8));
	}
}

static void backDraw(bool front) {
	const uint8_t* const r = board.registers;
	const uint16_t* const colors = hw.kind == BALL ? pens[1] : front ? seen[r[HOW] >> 4 & 3] : pens[r[HOW] >> 4 & 3];
	int const left = r[SCROLL_X], top = -r[SCROLL_Y];
	for (int row = 0; row < 32; row++) {
		int const y = (top + row * 16) & (MAP_SIDE - 1), shownY = y > MAP_SIDE - 16 ? y - MAP_SIDE : y;
		for (int column = 0; column < 32 && shownY < WIDTH; column++) {
			int const x = (left + column * 16) & (MAP_SIDE - 1), shownX = x > MAP_SIDE - 16 ? x - MAP_SIDE : x;
			unsigned const quarter = r[QUARTERS + (row >> 4) + (column >> 4) * 2];
			uint8_t const tile = hw.map[(quarter << 8 | (15u - (column & 15u)) << 4 | (row & 15u)) & 0x3FFF];
			if (shownX < WIDTH) {
				arcDraw(&canvas, &hw.back[hw.kind == BALL ? 0 : tile >> 7], tile & 127, colors, false, false, shownX, shownY);
			}
		}
	}
}

static void spritesDraw(void) {
	for (unsigned i = 0; i < SPRITE_BYTES; i += 4) {
		const uint8_t* const s = board.sprites + i;
		bool const two = s[0] & 0x10, flipY = s[0] & 2;
		uint32_t const code = s[1] | (s[0] & 0x60u) << 3;
		int const x = 240 - s[3], y = 240 - s[2] - (two && !flipY ? 16 : 0);
		const uint16_t* const colors = seen[s[1] >> 3 & 1];
		arcDraw(&canvas, &hw.sprites, code, colors, s[0] & 4, flipY, x, y);
		if (two) {
			arcDraw(&canvas, &hw.sprites, code + 1, colors, s[0] & 4, flipY, x, flipY ? y - 16 : y + 16);
		}
	}
}

static void lanesDraw(uint8_t behind) {
	enum { SHOWN = 1, BEHIND = 8 };
	for (unsigned i = 0; i < SPRITE_BYTES; i += 4) {
		const uint8_t* const s = board.sprites + i;
		if (!(s[0] & SHOWN) || (s[0] & BEHIND) != behind) {
			continue;
		}
		bool const two = s[0] & 0x10, flipY = s[0] & 2;
		uint32_t const code = s[1] | (s[0] & 0xE0u) << 3;
		int const x = 240 - s[3], y = 240 - s[2] - (two ? 16 : 0);
		const uint16_t* const colors = seen[s[0] >> 2 & 1];
		arcDraw(&canvas, &hw.sprites, code + (two && flipY), colors, false, flipY, x, y);
		if (two) {
			arcDraw(&canvas, &hw.sprites, code + !flipY, colors, false, flipY, x, y + 16);
		}
	}
}

static void show(void) {
	if (arcPictureSkipped) {
		return;
	}
	uint8_t const how = board.registers[HOW];
	bool turned = how & TURNED;
	arcCanvasStart(&canvas, BLACK);
	if (hw.kind == SPORT) {
		uint8_t const all = board.registers[0];
		unsigned const set = all & 0x40 ? RAM_SET : all >> 4 & 3;
		turned = all & 0x80;
		sportBack();
		lettersDraw(&hw.sets[0][set], seen[1]);
		fewDraw(&hw.sets[1][set], SPRITE_BYTES, seen[1], true);
		for (unsigned i = 0; i < HUES; i++) {
			uint8_t const v = board.shades[i];
			hw.hues[i] = (uint32_t) ((v & 7) * 0x49 >> 1) << 16 | (uint32_t) ((v >> 3 & 7) * 0x49 >> 1) << 8 | (v >> 6) * 0x55u;
		}
	} else if (hw.kind == BALL) {
		turned = false;
		if (!board.hidden) {
			backDraw(false);
		}
		lettersDraw(&hw.letters, NULL);
		fewDraw(&hw.sprites, SPRITE_BYTES / 2, seen[0], false);
	} else {
		if (!(how & NO_BACK)) {
			backDraw(false);
		}
		if (hw.lanes) {
			lanesDraw(8);
			if (!(how & NO_BACK)) {
				backDraw(true);
			}
			lanesDraw(0);
		} else {
			spritesDraw();
		}
		lettersDraw(&hw.letters, NULL);
	}
	unsigned const turn = turned ? WIDTH - 1 : 0, left = hw.kind == BALL ? 8 : 0, top = hw.kind == BALL ? 0 : TOP;
	uint32_t* to = arcPicture;
	for (unsigned y = top; y < WIDTH - top; y++) {
		for (unsigned x = left; x < WIDTH - left; x++) {
			*to++ = hw.hues[dots[(y ^ turn) * WIDTH + (x ^ turn)]];
		}
	}
}

// --- Loading ---

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) hw.mainHertz * arcCpuPercent / 100;
	board.soundClock.hertz = hw.soundHertz, board.stepClock.hertz = SOUND_HERTZ / PSG_CLOCKS;
	board.clock.base = board.soundClock.base = board.stepClock.base = BASE;
}

static void stateLoaded(void) {
	arc6502Loaded(&board.main);
	arc6502Loaded(&board.sound);
	clocksSet();
	board.clock.rest %= BASE, board.soundClock.rest %= BASE, board.stepClock.rest %= BASE;
	board.main.event = INT64_MAX;
	board.nmiAt = board.nmiAt < 0 || board.nmiAt > BASE ? 0 : board.nmiAt;
	nmiNext();
	for (unsigned n = 0; n < 2; n++) {
		psgLoaded(&board.psg[n]);
		arcStreamLoaded(&notes[n]);
	}
	board.ports &= 1;
	for (unsigned i = 0; hw.kind != WITH_ROMS && i < SET_AT; i++) {
		drawnShow(i);
	}
	windowMap();
}

static void unload(void) {
	arcTilesFree(&hw.letters);
	arcTilesFree(&hw.sprites);
	arcTilesFree(&hw.back[0]);
	arcTilesFree(&hw.back[1]);
	for (unsigned i = 0; i <= RAM_SET; i++) {
		arcTilesFree(&hw.sets[0][i]);
		arcTilesFree(&hw.sets[1][i]);
	}
	free(hw.opcodes);
	memset(&hw, 0, sizeof(hw));
}

static bool tilesLoad(void) {
	static const char* const names[RAM_SET + 1] = { "prosport_fg_gfx", "protenns_fg_gfx", "probowl_fg_gfx", "progolf_fg_gfx" };
	bool const ball = hw.kind == BALL, sport = hw.kind == SPORT;
	const struct ArcMemory* const front = arcMemory(ball ? "fg_gfx" : sport ? names[RAM_SET] : "gfx1");
	const struct ArcMemory *const few = ball ? arcMemory("sp_gfx") : front, *const back = arcMemory(ball ? "bg_gfx" : "gfx2");
	uint32_t const least = hw.kind == WITH_ROMS ? 0xC000 : 3 * THIRD;
	if (!front || front->size < least || !few || few->size < least || !back || back->size < (sport ? 0x2000 : ball ? 0x4000 : 0x6000)) {
		return false;
	}
	uint32_t const third = (uint32_t) front->size / 3;
	struct ArcLayout l = { .width = 8, .height = 8, .planes = 3, .count = third / 8, .step = 64, .plane = { 2 * third * 8, third * 8, 0 } };
	struct ArcLayout s = { .width = 16, .height = 16, .planes = 3, .count = third / 32, .step = 256, .plane = { 2 * third * 8, third * 8, 0 } };
	struct ArcLayout b[2] = { { .width = 16, .height = 16, .planes = 3, .count = 128, .step = 512, .plane = { 4, 0, (ball ? 0x2000 : 0x4000) * 8 + 4 } },
		{ .width = 16, .height = 16, .planes = 3, .count = 128, .step = 512, .plane = { 0x2000 * 8 + 4, 0x2000 * 8, 0x4000 * 8 } } };
	struct ArcLayout wide = { .width = 16, .height = 16, .planes = 3, .count = 64, .step = 512, .plane = { 4, 0, 0x1000 * 8 + 4 } };
	for (unsigned i = 0; i < 16; i++) {
		if (i < 8) {
			l.x[i] = i, l.y[i] = i * 8;
		}
		s.x[i] = i < 8 ? 128 + i : i - 8, s.y[i] = i * 8;
		b[0].x[i] = b[1].x[i] = (3 - i / 4) * 8 + i % 4, b[0].y[i] = b[1].y[i] = i * 32;
		wide.x[i] = (3 - i / 4) * 128 + i % 4, wide.y[i] = i * 8;
	}
	if (sport) {
		for (unsigned i = 0; i <= RAM_SET; i++) {
			const struct ArcMemory* const m = arcMemory(names[i]);
			if (!m || m->size != front->size || !arcTilesLoad(&hw.sets[0][i], m, &l) || !arcTilesLoad(&hw.sets[1][i], m, &s)) {
				return false;
			}
		}
		hw.drawings = front->data;
		return arcTilesLoad(&hw.back[0], back, &wide);
	}
	return arcTilesLoad(&hw.letters, front, &l) && arcTilesLoad(&hw.sprites, few, &s) && arcTilesLoad(&hw.back[0], back, &b[0])
		&& (ball || arcTilesLoad(&hw.back[1], back, &b[1]));
}

static void huesMake(const uint8_t* proms) {
	for (unsigned i = 0; i < HUES; i++) {
		uint8_t const v = proms ? proms[i] : 0;
		uint32_t const red = 0x21 * (v & 1) + 0x47 * (v >> 1 & 1) + 0x97 * (v >> 2 & 1), green = 0x21 * (v >> 3 & 1) + 0x47 * (v >> 4 & 1) + 0x97 * (v >> 5 & 1);
		hw.hues[i] = red << 16 | green << 8 | (0x52u * (v >> 6 & 1) + 0xADu * (v >> 7));
		pens[i / 8][i % 8] = (uint16_t) i, seen[i / 8][i % 8] = i % 8 ? (uint16_t) i : ARC_CLEAR;
	}
	hw.hues[BLACK] = 0;
}

// Either all of a program's bytes have their halves the other way round, or its opcodes have three pairs of bits so
static bool programPrepare(struct ArcMemory* program, bool halves) {
	if (halves) {
		for (unsigned i = 0; i < 0x10000; i++) {
			program->data[i] = (uint8_t) (program->data[i] >> 4 | program->data[i] << 4);
		}
		return true;
	}
	hw.opcodes = malloc(0x8000);
	for (unsigned i = 0; hw.opcodes && i < 0x8000; i++) {
		uint8_t const v = program->data[0x8000 + i];
		hw.opcodes[i] = (uint8_t) ((v & 0x11) | (v & 0x08) << 2 | (v & 0x20) >> 2 | (v & 0x04) << 4 | (v & 0x40) >> 4 | (v & 0x02) << 6 | (v & 0x80) >> 6);
	}
	return hw.opcodes != NULL;
}

static void busesMake(const uint8_t* sound) {
	memset(&bus, 0, sizeof(bus));
	memset(&soundBus, 0, sizeof(soundBus));
	bus.kind = hw.plain ? ARC_6502 : ARC_DECO_CPU16;
	bus.readOther = mainRead, bus.writeOther = mainWrite, bus.in = mainIn, bus.out = mainOut;
	if (hw.kind == SPORT) {
		for (unsigned i = 0; i < 2; i++) {
			arc6502Map(&bus, i * 0x2000, i * 0x2000 + 0x1FF, board.ram, board.ram);
			arc6502Map(&bus, i * 0x2000 + 0x200, i * 0x2000 + 0x2FF, board.ram + 0x200, NULL);
			arc6502Map(&bus, i * 0x2000 + 0x300, i * 0x2000 + 0x3FF, board.ram + 0x300, board.ram + 0x300);
		}
		arc6502Map(&bus, 0x0400, 0x07FF, board.ram + 0x400, board.ram + 0x400);
		arc6502Map(&bus, SET_AT, SET_AT + DRAWN - 1, board.drawn, NULL);
		arc6502Map(&bus, 0x2400, 0x2FFF, board.other, board.other);
		arc6502Map(&bus, 0x3000, 0x33FF, board.letterColors, board.letterColors);
		arc6502Map(&bus, 0x3400, 0x37FF, board.letters, board.letters);
		arc6502Map(&bus, 0x3800, 0x3FFF, board.sprites, board.sprites);
		arc6502Map(&bus, 0x4000, 0xFFFF, hw.program + 0x4000, NULL);
	} else {
		arc6502Map(&bus, 0x0000, 0x0FFF, board.ram, board.ram);
		arc6502Map(&bus, hw.kind == BALL ? 0x2000 : 0x1000, 0x3FFF, hw.program + (hw.kind == BALL ? 0xA000 : 0x9000), NULL);
		arc6502Map(&bus, hw.kind == BALL ? 0xA000 : 0x8000, 0xFFFF, hw.program + (hw.kind == BALL ? 0xA000 : 0x8000), NULL);
	}
	bus.read[hw.plain ? 0x00 : 0x80] = NULL;             // (ports lie there)
	bus.read[hw.plain ? 0xF0 : 0xA0] = hw.plain || hw.blankAt ? NULL : bus.read[0xA0];
	for (unsigned page = 0x80; hw.opcodes && page < 0x100; page++) {
		bus.opcodes[page] = hw.opcodes + (page - 0x80) * 0x100;
	}
	windowMap();
	soundBus.kind = ARC_DECO_222;
	soundBus.readOther = soundRead, soundBus.writeOther = soundWrite, soundBus.event = soundEvent, soundBus.acknowledge = soundTaken;
	arc6502Map(&soundBus, 0x0000, 0x01FF, board.soundRam, board.soundRam);
	arc6502Map(&soundBus, 0xC000, 0xFFFF, sound + 0xC000, NULL);
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "IN0", "IN1", "IN2", "IN3", "DSW1", "DSW2", "TILT" };
	memset(&hw, 0, sizeof(hw));
	const char *const machine = arcGame.set->machine, *const name = arcGame.wiredAs->name;
	bool const lanes = !strcmp(machine, "boomrang"), cab = !strcmp(machine, "kamikcab"), swapped = !strcmp(machine, "liberate");
	struct ArcMemory* const program = arcMemory("maincpu");
	const struct ArcMemory *const sound = arcMemory("audiocpu"), *const map = arcMemory("user1"), *const proms = arcMemory("proms");
	hw.kind = !strcmp(machine, "prosoccr") ? BALL : !strcmp(machine, "prosport") ? SPORT : WITH_ROMS;
	hw.mainHertz = hw.kind == BALL ? BALL_HERTZ : MAIN_HERTZ;
	hw.soundHertz = hw.kind == BALL ? BALL_HERTZ : hw.kind == SPORT ? SPORT_SOUND_HERTZ : SOUND_HERTZ;
	hw.settle = hw.kind == SPORT ? 4 : SETTLE, hw.tell = hw.kind == SPORT ? 2 : TELL;
	const struct ArcMemory* const drawings = arcMemory("shared_gfx");
	hw.plain = !strcmp(machine, "liberatb"), hw.lanes = lanes || cab, hw.portsBit = cab ? 2 : 0;
	hw.blankAt = cab && !strncmp(name, "yellowcb", 8);
	if (!(lanes || cab || swapped || hw.plain || hw.kind != WITH_ROMS) || !program || program->size < 0x10000 || !sound || sound->size < 0x10000
		|| (hw.kind != SPORT && (!map || map->size < 0x4000 || !proms || proms->size < HUES))
		|| (hw.kind == BALL && (!drawings || drawings->size < 3 * THIRD)) || !tilesLoad() || !programPrepare(program, !swapped)) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", machine);
		return false;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	hw.program = program->data, hw.map = map ? map->data : NULL;
	hw.drawings = hw.kind == BALL ? drawings->data : hw.drawings;
	hw.frame = arcMameLike ? MAME_FRAME : TICKS_LINE * LINES, hw.blank = arcMameLike ? hw.kind == SPORT ? SPORT_BLANK : MAME_BLANK : TICKS_LINE * (LINES - HEIGHT);
	hw.nmi = arcMameLike ? MAME_NMI : NMI_TICKS;
	huesMake(hw.kind == SPORT ? NULL : proms->data);
	busesMake(sound->data);
	wiring = (struct PsgWiring) { .steps = CYCLES_SAMPLE / PSG_CLOCKS };

	arcOutput.width = hw.kind == BALL ? HEIGHT : WIDTH, arcOutput.height = hw.kind == BALL ? WIDTH : HEIGHT;
	arcOutput.frameRate = (double) BASE / hw.frame;
	arcOutput.soundRate = SOUND_RATE;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { board.ram, sizeof(board.ram), 0 };
	bool const sport = hw.kind == SPORT;
	arcWatched[1] = (struct ArcWork) { board.letters, sizeof(board.letters), sport ? 0x3400 : 0x4400 };
	arcWatched[2] = (struct ArcWork) { board.letterColors, sizeof(board.letterColors), sport ? 0x3000 : 0x4000 };
	arcWatched[3] = (struct ArcWork) { board.sprites, hw.kind == BALL ? SPRITE_BYTES / 2 : SPRITE_BYTES, sport ? 0x3800 : hw.kind == BALL ? 0x4C00 : 0x4800 };
	arcWatched[4] = (struct ArcWork) { board.registers, sizeof(board.registers), 0x8000 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&notes[0]);
	arcStreamPart(&notes[1]);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	board.was = 0xFF;
	for (unsigned i = 0; hw.kind != WITH_ROMS && i < SET_AT; i++) {
		for (unsigned n = 0; hw.kind == SPORT && n < 3; n++) {
			board.drawn[n * SET_AT + i] = hw.drawings[n * THIRD + SET_AT + i];
		}
		drawnShow(i);
	}
	clocksSet();
	windowMap();
	arc6502Power(&board.main, &bus);
	arc6502Power(&board.sound, &soundBus);
	board.nmiAt = hw.nmi;
	for (unsigned n = 0; n < 2; n++) {
		static const double gains[2] = { 0.3, 0.5 };
		psgPower(&board.psg[n]);
		arcStreamSet(&notes[n], SOUND_RATE, SOUND_RATE, gains[n] * 0.5);
	}
}

// From one blank's start to the next
static void frame(void) {
	enum { COINS = 0x43 };
	clocksSet();
	bool const coin = ~(arcMameLike ? board.was : *hw.port[IN3]) & COINS;  // (MAME as it is compared here changes its ports after it has looked)
	board.was = (uint8_t) *hw.port[IN3];
	if (coin && !board.coined) {
		board.main.cpu.irq = 1;
	}
	board.coined = coin;
	nmiNext();
	arc6502Run(&board.main, &bus, cyclesBefore6502(&board.clock, hw.frame, MAME_REFRESH));
	soundTo(hw.frame);
	show();

	static int32_t sums[2 * ARC_SOUND_MAX];
	for (unsigned i = 0; i < 2; i++) {
		psgTo(&board.psg[i], &wiring, arcCycles(&board.stepClock, hw.frame), &notes[i]);
	}
	unsigned const n = (notes[0].count < notes[1].count ? notes[0].count : notes[1].count) - 1;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&notes[0], sums, n);
	arcStreamMix(&notes[1], sums, n);
	arcSoundFinish(sums, n);
	arc6502Frame(&board.main, arcClockFrame(&board.clock, hw.frame));
	arc6502Frame(&board.sound, arcClockFrame(&board.soundClock, hw.frame));
	board.nmiAt -= hw.frame;
	int64_t const steps = arcClockFrame(&board.stepClock, hw.frame);
	psgFrame(&board.psg[0], steps);
	psgFrame(&board.psg[1], steps);
}

static void mode(void) {
}

const struct ArcBoard liberateBoard = { "Data East's boards of 1983 and 1984 with a CPU16", load, unload, power, frame, mode };
