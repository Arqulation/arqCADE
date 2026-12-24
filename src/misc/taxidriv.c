/* Copyright (c) Nicola Salmoria
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's misc/taxidriv.cpp (BSD-3-Clause). */

// Graphic Techno's board of 1984: three Z80s that talk through 8255s, four maps of tiles and four small pictures of dots, and two AY-3-8910s

#include "taxidriv.h"
#include "../ppi.h"
#include "../psg.h"
#include "../tiles.h"

#include <stdio.h>
#include <string.h>

enum {                                                  // ticks: a third of a Z80's cycle
	FRAMES = 60, CPU_HERTZ = 4000000, BASE_HERTZ = 3 * CPU_HERTZ, TICKS_FRAME = BASE_HERTZ / FRAMES, SLICE = 64 * 3, MAME_SLICE = TICKS_FRAME / 100,
	PSG_HERTZ = 1250000, STEPS_SAMPLE = 4, MIX_HERTZ = 48000, SAMPLES = MIX_HERTZ / FRAMES, WIDTH = 256, HEIGHT = 208, TOP = 8,
	RAM = 0x800, SPARE_RAM = 0x4000, VIDEO = 0x3400, HELPER_RAM = 0x800, SOUND_RAM = 0x400, COLORS = 16, CPUS = 3, CHIPS = 2,
};
enum { MAIN, HELPER, SOUND };                          // the processors; and the first two's 8255s, before those that place the pictures
enum { RADAR = 0, MOVING = 0x800, FRONT = 0x2000, MIDDLE = 0x2400, TEXT = 0x2C00, BACK = 0x3000 };  // in the video memory
enum Port { DSW0, DSW1, DSW2, P1, P2, SERVCOIN, PORTS };
enum Tiles { TEXT_TILES, FRONT_TILES, MIDDLE_TILES, BACK_TILES, KINDS };

static struct {
	struct ArcZ80 cpu[CPUS];
	struct ArcClock clock, stepClock;
	struct Psg psg[CHIPS];
	struct ArcPpi ppi[5];
	uint8_t ram[RAM], spareRam[SPARE_RAM], video[VIDEO], helperRam[2 * HELPER_RAM], soundRam[SOUND_RAM];
	uint8_t scroll[6];                             // two maps', across and down, and a copy of the second's
	uint8_t shown[3];                              // the moving pictures' third 8255 ports: 4 is on, 1 and 2 their places' highest bits
	uint8_t late;
	uint8_t spare[6];
} board;
static struct {
	const uint32_t* port[PORTS];
	struct ArcTiles tiles[KINDS];
	uint32_t colors[COLORS];
} hw;
static struct ArcZ80Bus bus[CPUS];
static struct ArcStream notes[CHIPS];

static uint8_t line(unsigned ppi, unsigned port) {
	return arcPpiPins(&board.ppi[ppi], port, 0xFF);
}

// --- The sound ---

static uint8_t commandRead(unsigned port) {
	return port ? 0xFF : line(HELPER, 0);
}

static uint8_t strobeRead(unsigned port) {
	return port ? 0xFF : line(HELPER, 2) >> 1 & 1;
}

static struct PsgWiring const wiring[CHIPS] = { { .steps = STEPS_SAMPLE, .in = commandRead }, { .steps = STEPS_SAMPLE, .in = strobeRead } };

static void notesTo(unsigned n, uint64_t ticks) {
	psgTo(&board.psg[n], &wiring[n], arcCycles(&board.stepClock, ticks), &notes[n]);
}

static uint8_t answer(void) {                          // the first AY-3-8910's port B, which goes to the helper
	const uint8_t* const r = board.psg[0].chip.regs;
	return r[7] & 0x80 ? r[15] & 1 : 1;
}

static uint8_t soundIn(uint16_t port) {
	unsigned const at = port & 0xFF;
	return at == 1 || at == 3 ? psgRead(&board.psg[at >> 1], &wiring[at >> 1]) : 0;
}

static void soundOut(uint16_t port, uint8_t data) {
	unsigned const at = port & 0xFF, n = at >> 1;
	if (at > 3) {
		return;
	}
	if (at & 1) {
		notesTo(n, arcTicks(&board.clock, arcZ80Now()));
		psgWrite(&board.psg[n], &wiring[n], data);
	} else {
		psgAddress(&board.psg[n], data);
	}
}

// --- The other two ---

static uint8_t nowhereRead(uint16_t at) {
	(void) at;
	return 0;
}

static void nowhere(uint16_t at, uint8_t data) {
	(void) at, (void) data;
}

static uint8_t helperRead(uint16_t at) {
	if (at >= 0xE000 && at < 0xE000 + SERVCOIN) {
		return (uint8_t) *hw.port[at - 0xE000];
	} else if (at < 0xA000 || at > 0xA003) {
		return 0;
	}
	uint8_t const outside = (at & 3) == 1 ? line(MAIN, 1) : (uint8_t) ((line(MAIN, 2) & 1) << 7 | answer() << 6 | (*hw.port[SERVCOIN] & 1) << 4);
	return arcPpiRead(&board.ppi[HELPER], at & 3, outside);
}

static void helperWrite(uint16_t at, uint8_t data) {
	if (at >= 0xA000 && at <= 0xA003) {
		arcPpiWrite(&board.ppi[HELPER], at & 3, data);
	}
}

static int placesOf(uint16_t at) {                     // which of the moving pictures an address has the 8255 of, or -1
	return at == 0xF480 || at == 0xF500 || at == 0xF580 ? (at - 0xF480) >> 7 : -1;
}

static uint8_t mainRead(uint16_t at) {
	if ((at & 0xFFFC) == 0xF400) {
		return arcPpiRead(&board.ppi[MAIN], at & 3, (at & 3) == 2 ? (uint8_t) ((line(HELPER, 2) & 1) << 7) : line(HELPER, 0));
	}
	int const n = placesOf(at & 0xFFFC);
	return n < 0 ? 0 : arcPpiRead(&board.ppi[2 + n], at & 3, 0);
}

static void mainWrite(uint16_t at, uint8_t data) {
	int const n = placesOf(at & 0xFFFC);
	if ((at & 0xFFFC) == 0xF400) {
		arcPpiWrite(&board.ppi[MAIN], at & 3, data);
	} else if (n >= 0) {
		arcPpiWrite(&board.ppi[2 + n], at & 3, data);
		board.shown[n] = at & 2 ? line(2 + (unsigned) n, 2) : board.shown[n];
	} else if (at >= 0xF782 && at < 0xF788) {
		board.scroll[at - 0xF782] = data;
	}
}

static void taken(unsigned n) {
	board.cpu[n].irq = 0;
}

static void mainTaken(void) {
	taken(MAIN);
}

static void helperTaken(void) {
	taken(HELPER);
}

static void soundTaken(void) {
	taken(SOUND);
}

// --- The picture ---

static const uint16_t* pens(bool clear) {
	static uint16_t all[2][COLORS];
	for (unsigned i = 0; i < COLORS; i++) {
		all[clear][i] = i || !clear ? (uint16_t) i : ARC_CLEAR;
	}
	return all[clear];
}

static struct ArcCell textCell(unsigned column, unsigned row) {
	return (struct ArcCell) { board.video[TEXT + row * 32 + column], pens(true), false, false };
}

static struct ArcCell frontCell(unsigned column, unsigned row) {
	return (struct ArcCell) { board.video[FRONT + row * 32 + column], pens(true), false, false };
}

static struct ArcCell middleCell(unsigned column, unsigned row) {
	const uint8_t* const at = board.video + MIDDLE + row * 32 + column;
	return (struct ArcCell) { at[0] | (uint32_t) at[0x400] << 8, pens(true), false, false };
}

static struct ArcCell backCell(unsigned column, unsigned row) {
	return (struct ArcCell) { board.video[BACK + row * 32 + column], pens(false), false, false };
}

// 64 dots a line, a half byte each, of which the upper two bits count before the lower
static void dotsDraw(struct ArcCanvas* c, const uint8_t* from, unsigned lines, unsigned x, unsigned y, unsigned step) {
	for (unsigned i = 0; i < 64 * lines; i++) {
		unsigned const both = from[i / 2] >> (i & 1) * 4 & 15, color = both >> 2 ? both >> 2 : both & 3;
		unsigned const across = (i % 64 - x) & 0x1FF, down = ((i / 64 - y) & 0x1FF) - TOP;
		if (color && across < WIDTH && down < HEIGHT) {
			c->dots[down * WIDTH + across] = (uint16_t) (color * step);
		}
	}
}

// A map that is moved. In MAME what goes out on the right doesn't come in again on the left, where the last picture stays.
static void mapDraw(struct ArcCanvas* c, enum Tiles tiles, const uint8_t scroll[2], struct ArcCell (*cell)(unsigned column, unsigned row)) {
	if (!arcMameLike) {
		arcMap(c, &hw.tiles[tiles], 32, 32, scroll[0], scroll[1] + (unsigned) TOP, false, false, cell);
		return;
	}
	for (unsigned i = 0; i < 0x400; i++) {
		struct ArcCell const it = cell(i % 32, i / 32);
		arcDraw(c, &hw.tiles[tiles], it.tile, it.pens, false, false, (int) ((i % 32 * 8 - scroll[0]) & 0xFF), (int) ((i / 32 * 8 - scroll[1]) & 0xFF) - TOP);
	}
}

static void show(void) {
	static uint16_t dots[WIDTH * HEIGHT];
	struct ArcCanvas canvas = { .dots = dots, .width = WIDTH, .height = HEIGHT, .right = WIDTH, .bottom = HEIGHT };
	if (line(MAIN, 2) & 2) {                       // all but the text is off, and MAME takes the places back too: it is a guess of its driver's
		arcCanvasStart(&canvas, 0);
		memset(board.scroll, 0, 4);
		memset(board.shown, 0, sizeof(board.shown));
	} else {
		mapDraw(&canvas, BACK_TILES, board.scroll, backCell);
		mapDraw(&canvas, MIDDLE_TILES, board.scroll + 2, middleCell);
		for (unsigned n = 0; n < 3; n++) {
			if (board.shown[n] & 4) {
				dotsDraw(&canvas, board.video + MOVING + n * 0x800, 32, line(2 + n, 0) + (board.shown[n] & 1) * 256u, line(2 + n, 1) + (board.shown[n] & 2) * 128u, 1);
			}
		}
		arcMap(&canvas, &hw.tiles[FRONT_TILES], 32, 32, 0, TOP, false, false, frontCell);
		dotsDraw(&canvas, board.video + RADAR, 64, 0, 0, 2);
	}
	arcMap(&canvas, &hw.tiles[TEXT_TILES], 32, 32, 0, TOP, false, false, textCell);
	arcCanvasShow(&canvas, 0, 0, hw.colors);
}

// --- Loading ---

static void clocksSet(uint64_t rest, uint64_t stepRest) {
	arcClockSet(&board.clock, CPU_HERTZ, BASE_HERTZ);
	arcClockSet(&board.stepClock, PSG_HERTZ, (uint64_t) BASE_HERTZ * PSG_CLOCKS);
	board.clock.rest = rest % board.clock.base, board.stepClock.rest = stepRest % board.stepClock.base;
}

static void stateLoaded(void) {
	clocksSet(board.clock.rest, board.stepClock.rest);
	for (unsigned n = 0; n < CPUS; n++) {
		arcZ80Loaded(&board.cpu[n]);
	}
	for (unsigned n = 0; n < CHIPS; n++) {
		psgLoaded(&board.psg[n]);
		arcStreamLoaded(&notes[n]);
	}
	board.late &= 1;
}

static void unload(void) {
	for (unsigned i = 0; i < KINDS; i++) {
		arcTilesFree(&hw.tiles[i]);
	}
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "DSW0", "DSW1", "DSW2", "P1", "P2", "SERVCOIN" };
	static const char* const programs[CPUS] = { "maincpu", "sub", "audiocpu" };
	static uint16_t const sizes[CPUS] = { 0x8000, 0x4000, 0x2000 };
	static const char* const names[KINDS] = { "gfx1", "gfx2", "gfx3", "gfx4" };
	const struct ArcMemory* const proms = arcMemory("proms");
	const struct ArcMemory* rom[CPUS];
	bool fine = proms && proms->size >= COLORS;
	memset(&hw, 0, sizeof(hw));
	for (unsigned n = 0; n < CPUS; n++) {
		rom[n] = arcMemory(programs[n]);
		fine = fine && rom[n] && rom[n]->size >= sizes[n];
	}
	for (unsigned i = 0; i < KINDS; i++) {
		const struct ArcMemory* const m = arcMemory(names[i]);
		struct ArcLayout const layout = { 8, 8, 4, m ? (uint32_t) (m->size / 32) : 0, 256, { 0, 1, 2, 3 }, { 4, 0, 12, 8, 20, 16, 28, 24 }, { 0, 32, 64, 96, 128, 160, 192, 224 } };
		fine = fine && m && m->size >= 0x2000 && arcTilesLoad(&hw.tiles[i], m, &layout);
	}
	if (!fine) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	for (unsigned i = 0; i < COLORS; i++) {
		unsigned const bits = proms->data[i];
		hw.colors[i] = ((bits & 3) << 16 | (bits >> 2 & 3) << 8 | (bits >> 4 & 3)) * 0x55;
	}

	memset(bus, 0, sizeof(bus));
	for (unsigned n = 0; n < CPUS; n++) {
		bus[n].readOther = bus[n].in = nowhereRead, bus[n].writeOther = bus[n].out = nowhere;
		arcZ80Map(&bus[n], 0, sizes[n] - 1, rom[n]->data, NULL);
	}
	bus[MAIN].readOther = mainRead, bus[MAIN].writeOther = mainWrite, bus[MAIN].acknowledge = mainTaken;
	arcZ80Map(&bus[MAIN], 0x8000, 0xBFFF, board.spareRam, board.spareRam);
	arcZ80Map(&bus[MAIN], 0xC000, 0xF3FF, board.video, board.video);
	arcZ80Map(&bus[MAIN], 0xC800, 0xD7FF, NULL, board.video + MOVING);  // (two of the pictures can only be written)
	arcZ80Map(&bus[MAIN], 0xF800, 0xFFFF, board.ram, board.ram);
	bus[HELPER].readOther = helperRead, bus[HELPER].writeOther = helperWrite, bus[HELPER].acknowledge = helperTaken;
	arcZ80Map(&bus[HELPER], 0x6000, 0x67FF, board.helperRam, board.helperRam);
	arcZ80Map(&bus[HELPER], 0x8000, 0x87FF, board.helperRam + HELPER_RAM, board.helperRam + HELPER_RAM);
	bus[SOUND].in = soundIn, bus[SOUND].out = soundOut, bus[SOUND].acknowledge = soundTaken;
	arcZ80Map(&bus[SOUND], 0xFC00, 0xFFFF, board.soundRam, board.soundRam);

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = FRAMES;
	arcOutput.soundRate = MIX_HERTZ;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { board.ram, RAM, 0xF800 };
	arcWatched[1] = (struct ArcWork) { board.spareRam, SPARE_RAM, 0x8000 };
	arcWatched[2] = (struct ArcWork) { board.video + FRONT, VIDEO - FRONT, 0xE000 };
	arcWatched[3] = (struct ArcWork) { board.helperRam, HELPER_RAM, 0x6000 };
	arcWatched[4] = (struct ArcWork) { board.helperRam + HELPER_RAM, HELPER_RAM, 0x8000 };
	arcWatched[5] = (struct ArcWork) { board.soundRam, SOUND_RAM, 0xFC00 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&notes[0]);
	arcStreamPart(&notes[1]);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet(0, 0);
	for (unsigned n = 0; n < CPUS; n++) {
		arcZ80Power(&board.cpu[n]);
		board.cpu[n].vector = 0xFF;
	}
	for (unsigned n = 0; n < sizeof(board.ppi) / sizeof(board.ppi[0]); n++) {
		arcPpiReset(&board.ppi[n]);
	}
	for (unsigned n = 0; n < CHIPS; n++) {
		psgPower(&board.psg[n]);
		arcStreamSet(&notes[n], (double) PSG_HERTZ / PSG_CLOCKS / STEPS_SAMPLE, MIX_HERTZ, 0.25 * 0.5);
	}
	memset(board.shown, 0xFF, sizeof(board.shown));
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

// From one blank's start to the next
static void frame(void) {
	static int32_t sums[2 * SAMPLES];
	uint32_t const slice = arcMameLike ? MAME_SLICE : SLICE;  // that each of the three runs before the next one does
	for (unsigned n = 0; n < CPUS; n++) {
		board.cpu[n].irq |= !board.late;
	}
	board.late = 0;
	for (uint32_t at = 0; at < TICKS_FRAME;) {
		at = at + slice < TICKS_FRAME ? at + slice : TICKS_FRAME;
		for (unsigned n = 0; n < CPUS; n++) {
			arcZ80Run(&board.cpu[n], &bus[n], arcCycles(&board.clock, at));
		}
	}
	show();
	memset(sums, 0, sizeof(sums));
	for (unsigned n = 0; n < CHIPS; n++) {
		notesTo(n, TICKS_FRAME);
		arcStreamMix(&notes[n], sums, SAMPLES);
	}
	arcSoundFinish(sums, SAMPLES);
	int64_t const cycles = arcClockFrame(&board.clock, TICKS_FRAME), steps = arcClockFrame(&board.stepClock, TICKS_FRAME);
	for (unsigned n = 0; n < CPUS; n++) {
		arcZ80Frame(&board.cpu[n], cycles);
	}
	psgFrame(&board.psg[0], steps);
	psgFrame(&board.psg[1], steps);
}

static void mode(void) {
}

const struct ArcBoard taxidrivBoard = { "Graphic Techno's board of 1984", load, unload, power, frame, mode };
