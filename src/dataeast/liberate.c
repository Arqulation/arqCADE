/* Copyright (c) Bryan McPhail
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's dataeast/liberate.cpp, liberate.h and liberate_v.cpp (BSD-3-Clause). */

// Data East's boards of 1983 and 1984 whose game runs on a CPU16: a background out of ROM, in four quarters that registers choose, sprites, and
// letters over both. A 6502 plays two AY-3-8912.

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
	uint8_t spare[4];
} board;
static struct {
	const uint32_t* port[PORTS];
	bool lanes;                          // boomrang's kind: some sprites go behind the background's dots
	bool plain;                          // a copy with an ordinary 6502, whose ports are elsewhere
	bool blankAt;                        // yellowcbj looks for the blank at an address of its own
	uint8_t portsBit;                    // of what is written to the CPU16's port
	struct ArcTiles letters, sprites, back[2];
	const uint8_t *program, *map;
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
	return a == 0xB000 ? board.latch : 0;
}

static void soundWrite(uint16_t a, uint8_t data) {
	if (a == 0x3000 || a == 0x7000) {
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
	if (hw.plain) {
		return a < 0x100 ? a == 0xFE ? port(IN0, false) : board.ram[a] : a >= 0xF000 && a < 0xF005 ? portRead(a & 15) : hw.program[a];
	} else if (a >= 0x8000 && a < 0x8010 && board.ports) {
		return portRead(a & 15);
	}
	return a >= 0x8000 ? hw.blankAt && a == 0xA000 ? port(IN0, false) : hw.program[a] : 0;
}

static void mainWrite(uint16_t a, uint8_t data) {
	if (a < 0x8000 || (a & 0x7FF0) != (hw.plain ? 0x7000 : 0)) {
		return;
	}
	board.registers[a & 15] = data;
	if ((a & 15) == SETTLE) {
		board.main.cpu.irq = 0;
	} else if ((a & 15) == TELL) {
		soundTo(nowTicks());
		board.latch = data, board.sound.cpu.irq = 1;
	}
}

static void windowMap(void) {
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

static void backDraw(bool front) {
	const uint8_t* const r = board.registers;
	const uint16_t* const colors = front ? seen[r[HOW] >> 4 & 3] : pens[r[HOW] >> 4 & 3];
	int const left = r[SCROLL_X], top = -r[SCROLL_Y];
	for (int row = 0; row < 32; row++) {
		int const y = (top + row * 16) & (MAP_SIDE - 1), shownY = y > MAP_SIDE - 16 ? y - MAP_SIDE : y;
		for (int column = 0; column < 32 && shownY < WIDTH; column++) {
			int const x = (left + column * 16) & (MAP_SIDE - 1), shownX = x > MAP_SIDE - 16 ? x - MAP_SIDE : x;
			unsigned const quarter = r[QUARTERS + (row >> 4) + (column >> 4) * 2];
			uint8_t const tile = hw.map[(quarter << 8 | (15u - (column & 15u)) << 4 | (row & 15u)) & 0x3FFF];
			if (shownX < WIDTH) {
				arcDraw(&canvas, &hw.back[tile >> 7], tile & 127, colors, false, false, shownX, shownY);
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
	arcCanvasStart(&canvas, BLACK);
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
	for (unsigned i = 0; i < LETTERS; i++) {
		uint8_t const more = board.letterColors[i];
		arcDraw(&canvas, &hw.letters, board.letters[i] | (uint32_t) more << 8, seen[more >> 4 & 3], false, false, (int) ((31 - i / 32) * 8), (int) (i % 32 * 8));
	}
	unsigned const turn = how & TURNED ? WIDTH - 1 : 0;
	uint32_t* to = arcPicture;
	for (unsigned y = TOP; y < TOP + HEIGHT; y++) {
		for (unsigned x = 0; x < WIDTH; x++) {
			*to++ = hw.hues[dots[(y ^ turn) * WIDTH + (x ^ turn)]];
		}
	}
}

// --- Loading ---

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) MAIN_HERTZ * arcCpuPercent / 100;
	board.soundClock.hertz = SOUND_HERTZ, board.stepClock.hertz = SOUND_HERTZ / PSG_CLOCKS;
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
	windowMap();
}

static void unload(void) {
	arcTilesFree(&hw.letters);
	arcTilesFree(&hw.sprites);
	arcTilesFree(&hw.back[0]);
	arcTilesFree(&hw.back[1]);
	free(hw.opcodes);
	memset(&hw, 0, sizeof(hw));
}

static bool tilesLoad(void) {
	const struct ArcMemory *const front = arcMemory("gfx1"), *const back = arcMemory("gfx2");
	if (!front || front->size < 0xC000 || !back || back->size < 0x6000) {
		return false;
	}
	uint32_t const third = (uint32_t) front->size / 3;
	struct ArcLayout l = { .width = 8, .height = 8, .planes = 3, .count = third / 8, .step = 64, .plane = { 2 * third * 8, third * 8, 0 } };
	struct ArcLayout s = { .width = 16, .height = 16, .planes = 3, .count = third / 32, .step = 256, .plane = { 2 * third * 8, third * 8, 0 } };
	struct ArcLayout b[2] = { { .width = 16, .height = 16, .planes = 3, .count = 128, .step = 512, .plane = { 4, 0, 0x4000 * 8 + 4 } },
		{ .width = 16, .height = 16, .planes = 3, .count = 128, .step = 512, .plane = { 0x2000 * 8 + 4, 0x2000 * 8, 0x4000 * 8 } } };
	for (unsigned i = 0; i < 16; i++) {
		if (i < 8) {
			l.x[i] = i, l.y[i] = i * 8;
		}
		s.x[i] = i < 8 ? 128 + i : i - 8, s.y[i] = i * 8;
		b[0].x[i] = b[1].x[i] = (3 - i / 4) * 8 + i % 4, b[0].y[i] = b[1].y[i] = i * 32;
	}
	return arcTilesLoad(&hw.letters, front, &l) && arcTilesLoad(&hw.sprites, front, &s) && arcTilesLoad(&hw.back[0], back, &b[0])
		&& arcTilesLoad(&hw.back[1], back, &b[1]);
}

static void huesMake(const uint8_t* proms) {
	for (unsigned i = 0; i < HUES; i++) {
		uint8_t const v = proms[i];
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
	arc6502Map(&bus, 0x0000, 0x0FFF, board.ram, board.ram);
	arc6502Map(&bus, 0x1000, 0x3FFF, hw.program + 0x9000, NULL);
	arc6502Map(&bus, 0x8000, 0xFFFF, hw.program + 0x8000, NULL);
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
	const char *const machine = arcGame.set->machine, *const name = arcGame.set->name;
	bool const lanes = !strcmp(machine, "boomrang"), cab = !strcmp(machine, "kamikcab"), swapped = !strcmp(machine, "liberate");
	struct ArcMemory* const program = arcMemory("maincpu");
	const struct ArcMemory *const sound = arcMemory("audiocpu"), *const map = arcMemory("user1"), *const proms = arcMemory("proms");
	hw.plain = !strcmp(machine, "liberatb"), hw.lanes = lanes || cab, hw.portsBit = cab ? 2 : 0;
	hw.blankAt = cab && !strncmp(name, "yellowcb", 8);
	if (!(lanes || cab || swapped || hw.plain) || !program || program->size < 0x10000 || !sound || sound->size < 0x10000 || !map || map->size < 0x4000 || !proms
		|| proms->size < HUES || !tilesLoad() || !programPrepare(program, !swapped)) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", machine);
		return false;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	hw.program = program->data, hw.map = map->data;
	hw.frame = arcMameLike ? MAME_FRAME : TICKS_LINE * LINES, hw.blank = arcMameLike ? MAME_BLANK : TICKS_LINE * (LINES - HEIGHT);
	hw.nmi = arcMameLike ? MAME_NMI : NMI_TICKS;
	huesMake(proms->data);
	busesMake(sound->data);
	wiring = (struct PsgWiring) { .steps = CYCLES_SAMPLE / PSG_CLOCKS };

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) BASE / hw.frame;
	arcOutput.soundRate = SOUND_RATE;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { board.ram, sizeof(board.ram), 0 };
	arcWatched[1] = (struct ArcWork) { board.letters, sizeof(board.letters), 0x4400 };
	arcWatched[2] = (struct ArcWork) { board.letterColors, sizeof(board.letterColors), 0x4000 };
	arcWatched[3] = (struct ArcWork) { board.sprites, sizeof(board.sprites), 0x4800 };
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
