/* Copyright (c) Brad Oliver
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's cinematronics/jack.cpp (BSD-3-Clause). */

// A board of 1981 to 1985 that several makers used: two Z80s, one map of 8 x 8 tiles, sprites of the same tiles, 32 colors in RAM, and an AY-3-8910 that
// the second Z80 plays; it waits by a counter on one of the chip's ports. Quiz games have a chip in place of the sprites that scrambles the addresses of
// their questions. A later board has a third plane, colors in PROMs, and columns that scroll by themselves.

#include "jack.h"

#include "../psg.h"
#include "../tiles.h"
#include "blank.h"

#include <stdio.h>
#include <string.h>

enum {
	TICKS = 6000000, LINE = 384, FRAME = LINE * 264, WIDTH = 256, SIDE = 32,  // ticks: dots. The picture's blank comes first
	SOUNDS = 811, PSG_STEPS = 4, HERTZ = TICKS / 2, PSG_HERTZ = 1500000, BEAT = TICKS / 250, CIRCLE = 40960,
	WORK = 0x2000, SPRITES = 0x80, TILES = 0x400, COLORS = 256, QUESTIONS = 0x80000, ACCESS = 3,
};
enum Kind { JACK, QUIZ, COLUMNS };

static struct {
	struct ArcZ80 cpu, audio;
	struct ArcClock clock, audioClock, stepClock;
	struct Psg psg;
	int64_t beat;              // when the next of the 250 interrupts a second comes, in ticks
	uint32_t past;             // the second processor's cycles before this frame, modulo CIRCLE
	uint8_t work[WORK], sprites[SPRITES], scroll[SPRITES], tiles[TILES], colors[TILES], audioRam[0x400], palette[32];
	uint8_t moved[16];         // the questions' lowest four address lines
	uint16_t page;
	uint8_t rom;
	uint8_t latch, isNew;      // the command, and that nobody has read it
	uint8_t bank, asks, turned, late;
} board;
static struct {
	enum Kind kind;
	bool countsFast;           // the counter on the AY's port is a plain one
	unsigned top, height;
	uint8_t banks;             // which bits choose the palettes' quarter
	const uint32_t *in[6];
	const uint8_t* questions;
	struct ArcTiles tiles;
	uint32_t colors[COLORS];   // of the later board
	uint16_t pens[2][COLORS];  // the second one's first in each color is clear
} hw;
static struct ArcZ80Bus bus, audioBus;
static struct ArcStream notes;
static bool audioRuns;

static uint64_t now(void) {
	return arcTicks(&board.clock, arcZ80Now());
}

// --- Picture: as it is at the blank ---

static const uint16_t* pensOf(bool isSprite, unsigned color) {
	return hw.pens[isSprite] + (hw.kind == COLUMNS ? (color | board.bank) * 8 : color * 4);
}

static uint32_t colorOf(unsigned pen) {
	if (hw.kind == COLUMNS) {
		return hw.colors[pen & (COLORS - 1)];
	}
	unsigned const data = (uint8_t) ~board.palette[pen & 31], r = data & 7, g = data >> 3 & 7, b = data >> 6;
	return (uint32_t) (r << 5 | r << 2 | r >> 1) << 16 | (uint32_t) (g << 5 | g << 2 | g >> 1) << 8 | b * 0x55;
}

static void show(void) {
	if (arcPictureSkipped) {
		return;
	}
	enum { SIZE = 256 };
	static uint16_t dots[SIZE * WIDTH];
	struct ArcCanvas c = { .dots = dots, .width = WIDTH, .height = SIZE };
	bool const later = hw.kind == COLUMNS;
	arcCanvasStart(&c, 0);
	for (unsigned column = 0; column < SIDE; column++) {   // each at its own height on the later board
		int const down = later ? board.scroll[column * 4] : 0;
		for (unsigned row = 0; row < SIDE; row++) {
			unsigned const n = column * SIDE + (SIDE - 1 - row), color = board.colors[n];
			unsigned const tile = board.tiles[n] | (later ? (color & 3) << 8 : (color & 0x18) << 5);
			const uint16_t* const pens = pensOf(false, later ? color >> 3 & 7 : color & 7);
			int const y = ((int) row * 8 + down) & (SIZE - 1);
			arcDraw(&c, &hw.tiles, tile, pens, false, false, (int) column * 8, y);
			if (y > SIZE - 8) {
				arcDraw(&c, &hw.tiles, tile, pens, false, false, (int) column * 8, y - SIZE);
			}
		}
	}
	for (int at = SPRITES - 4; at >= 0 && hw.kind != QUIZ; at -= 4) {
		const uint8_t* const o = board.sprites + at;
		unsigned const tile = o[2] | (later ? (o[3] & 3u) << 8 : (o[3] & 8u) << 5);
		arcDraw(&c, &hw.tiles, tile, pensOf(true, later ? o[3] >> 3 & 7 : o[3] & 7), o[3] & 0x80, o[3] & 0x40, o[1], o[0]);
	}
	uint32_t* to = arcPicture;
	for (unsigned y = hw.top; y < hw.top + hw.height; y++) {
		const uint16_t* const from = dots + (size_t) (board.turned ? SIZE - 1 - y : y) * WIDTH;
		for (unsigned x = 0; x < WIDTH; x++) {
			*to++ = colorOf(from[board.turned ? WIDTH - 1 - x : x]);
		}
	}
}

// --- Sound ---

static uint8_t psgIn(unsigned port) {                  // the command, and the time that the program waits by
	static const uint8_t counts[10] = { 0, 2, 4, 6, 8, 1, 3, 5, 7, 9 };
	uint32_t const cycles = board.past + (uint32_t) arcZ80Now() - ACCESS;
	if (!port) {
		board.isNew = 0, board.audio.irq = 0;
		return board.latch;
	} else if (hw.countsFast) {
		return (uint8_t) (cycles / 32);
	}
	unsigned const count = cycles / 512 % 20, tens = counts[count / 2];
	return (uint8_t) ((tens & 1) << 7 | (tens >> 3 & 1) << 6 | (count & 1) << 4 | (tens >> 2 & 1) << 3);
}

static const struct PsgWiring wiring = { .steps = PSG_STEPS, .in = psgIn };

static void psgUpTo(uint64_t ticks) {
	psgTo(&board.psg, &wiring, arcCycles(&board.stepClock, ticks), &notes);
}

static uint8_t audioIn(uint16_t port) {
	return (port & 0xFF) == 0x40 ? psgRead(&board.psg, &wiring) : 0;
}

static void audioOut(uint16_t port, uint8_t data) {
	if ((port & 0xFF) == 0x40) {
		psgUpTo(arcTicks(&board.audioClock, arcZ80Now()));
		psgWrite(&board.psg, &wiring, data);
	} else if ((port & 0xFF) == 0x80) {
		psgAddress(&board.psg, data);
	}
}

static void audioTaken(void) {
	board.audio.irq = 0;
}

static void audioTo(uint64_t ticks) {
	if (!audioRuns) {
		audioRuns = true;
		arcZ80Run(&board.audio, &audioBus, arcCycles(&board.audioClock, ticks));
		audioRuns = false;
	}
}

// --- The first processor ---

static uint8_t questionRead(uint16_t at) {             // two of its four kinds of address set it up
	switch (at >> 10 & 3) {
	case 2: board.moved[at & 15] = at >> 4 & 15; return 0;
	case 3: board.rom = at & 7, board.page = (uint16_t) ((at & 0xF8) << 7); return 0;
	default: return hw.questions[(size_t) 0x8000 * (board.rom + (at >> 10 & 1) * 8u) | board.page | (at & 0x3F0) | board.moved[at & 15]];
	}
}

static uint8_t readOther(uint16_t at) {
	bool const later = hw.kind == COLUMNS;
	if (at >= 0xB000 && at < 0xB080 && hw.kind != QUIZ) {
		return board.sprites[at & 0x7F];
	} else if (at >= 0xB080 && at < 0xB100 && later) {
		return board.scroll[at & 0x7F];
	} else if (at >= 0xB500 && at < (later ? 0xB505 : 0xB506)) {
		return (uint8_t) *hw.in[at & 7];
	} else if (at == 0xB506 || at == 0xB507) {
		board.turned = at & 1;
	} else if (hw.kind == QUIZ && at >= 0xC000 && at < 0xD000) {
		return questionRead(at);
	}
	return 0;
}

static void writeOther(uint16_t at, uint8_t data) {
	bool const later = hw.kind == COLUMNS;
	if (at >= 0xB000 && at < 0xB080 && hw.kind != QUIZ) {
		board.sprites[at & 0x7F] = data;
	} else if (at >= 0xB080 && at < 0xB100 && later) {
		board.scroll[at & 0x7F] = data;
	} else if (at == 0xB400) {
		audioTo(now());
		board.latch = data;
		board.audio.irq |= !board.isNew;
		board.isNew = 1;
	} else if (at == 0xB506 || at == 0xB507) {
		board.turned = at & 1;
	} else if (at >= 0xB600 && at < 0xB620 && !later) {
		board.palette[at & 31] = data;
	} else if (at == 0xB700 && later) {
		board.bank = data & hw.banks, board.asks = data >> 5 & 1, board.turned = data >> 7;
	}
}

static void taken(void) {
	board.cpu.irq = 0;
}

static void eventSet(void) {
	board.cpu.event = hw.kind != COLUMNS ? INT64_MAX : board.beat > 0 ? arcCycles(&board.clock, (uint64_t) board.beat) : 0;
}

static void beat(int64_t now_) {                       // the later board's interrupts
	(void) now_;
	board.cpu.irq = 1;
	board.beat += BEAT;
	eventSet();
}

// --- The board ---

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) HERTZ * arcCpuPercent / 100, board.clock.base = TICKS;
	board.audioClock.hertz = HERTZ, board.audioClock.base = TICKS;
	board.stepClock.hertz = PSG_HERTZ / PSG_CLOCKS, board.stepClock.base = TICKS;
}

static void stateLoaded(void) {
	clocksSet();
	board.clock.rest %= TICKS, board.audioClock.rest %= TICKS, board.stepClock.rest %= TICKS;
	arcZ80Loaded(&board.cpu);
	arcZ80Loaded(&board.audio);
	board.beat = board.beat < -LINE || board.beat > BEAT ? BEAT : board.beat;
	eventSet();
	board.audio.event = INT64_MAX;
	psgLoaded(&board.psg);
	arcStreamLoaded(&notes);
	board.past %= CIRCLE;
	board.rom &= 7, board.bank &= hw.banks, board.isNew &= 1, board.asks &= 1, board.turned &= 1, board.late &= 1;
	for (unsigned i = 0; i < 16; i++) {
		board.moved[i] &= 15;
	}
}

static void unload(void) {
	arcTilesFree(&hw.tiles);
}

static uint8_t swapped(uint8_t data, bool isTurned) {  // the program's lines of data, the outer two of which may be exchanged
	unsigned const inner = (data >> 2 & 1) << 6 | (data >> 5 & 1) << 5 | (data >> 1 & 1) << 4 | (data >> 3 & 1) << 3 | (data >> 6 & 1) << 2 | (data >> 4 & 1) << 1;
	return (uint8_t) (inner | (isTurned ? (data & 1) << 7 | data >> 7 : data & 0x81));
}

static uint8_t opcodes[0x4000];                        // an encrypted program's, which differ from its data

static void programsMake(uint8_t* program) {           // what the encrypted ones say
	if (!strcmp(arcGame.set->init, "treahunt")) {
		for (unsigned at = 0; at < sizeof(opcodes); at++) {
			opcodes[at] = swapped(program[at], at & 0x1000) ^ (!(at & 0x1000) || !(at & 4) ? 0x81 : 0);
		}
	} else if (!strcmp(arcGame.set->init, "striv")) {
		for (unsigned at = 0; at < 0x4000; at++) {
			program[at] = swapped(program[at], !(at & 4)) ^ (at & 4 ? 1 : at & 0x1000 ? 0x81 : 0);
		}
	} else if (!strcmp(arcGame.set->init, "loverboy")) {  // (a chip nobody has seen into sends the program here; its own jump goes nowhere)
		program[0x13] = 0x01, program[0x12] = 0x9D;
	}
}

static bool load(char* problem, size_t size) {
	static const char* const tags[6] = { "DSW1", "DSW2", "IN0", "IN1", "IN2", "IN3" };
	static const char* const quick[] = { "zzyzzyxx", "joinem", "unclepoo" };
	const char* const machine = arcGame.set->machine;
	const struct ArcMemory *const program = arcMemory("maincpu"), *const audio = arcMemory("audiocpu"), *const tiles = arcMemory("gfx");
	const struct ArcMemory *const proms = arcMemory("proms"), *const questions = arcMemory("questions");
	memset(&hw, 0, sizeof(hw));
	bool const isUnclepoo = !strcmp(machine, "unclepoo");
	hw.kind = !strcmp(machine, "striv") ? QUIZ : isUnclepoo || !strcmp(machine, "joinem") || !strcmp(machine, "loverboy") ? COLUMNS : JACK;
	bool const later = hw.kind == COLUMNS;
	unsigned const planes = later ? 3 : 2;
	if (!program || !audio || !tiles || (later && !proms) || (hw.kind == QUIZ && !questions) || program->size < 0x10000 || audio->size < 0x2000 || !tiles->size || (later && proms->size < 0x40) || (hw.kind == QUIZ && questions->size < QUESTIONS)) {
		snprintf(problem, size, "Something of this set (%s) is missing", machine);
		return false;
	}
	for (unsigned i = 0; i < 3; i++) {
		hw.countsFast |= !strcmp(machine, quick[i]);
	}
	hw.top = isUnclepoo ? 8 : 16, hw.height = isUnclepoo ? 240 : 224;
	hw.banks = isUnclepoo ? 0x18 : 0;
	unsigned const plane = (unsigned) tiles->size / planes;
	struct ArcLayout layout = { .width = 8, .height = 8, .planes = (uint8_t) planes, .count = plane / 8, .step = 64 };
	for (unsigned i = 0; i < 8; i++) {
		layout.x[i] = i, layout.y[i] = i * 8;
		if (i < planes) {
			layout.plane[i] = i * plane * 8;
		}
	}
	if (!arcTilesLoad(&hw.tiles, tiles, &layout)) {
		snprintf(problem, size, "Its tiles aren't there.");
		return false;
	}
	for (unsigned i = 0; i < COLORS; i++) {
		hw.pens[0][i] = (uint16_t) i, hw.pens[1][i] = i % (1u << planes) ? (uint16_t) i : ARC_CLEAR;
		unsigned const data = later && i < proms->size ? proms->data[i] : 0;
		unsigned const r = 0x21 * (data & 1) + 0x47 * (data >> 1 & 1) + 0x97 * (data >> 2 & 1), g = 0x21 * (data >> 3 & 1) + 0x47 * (data >> 4 & 1) + 0x97 * (data >> 5 & 1);
		hw.colors[i] = (uint32_t) r << 16 | (uint32_t) g << 8 | (0x52 * (data >> 6 & 1) + 0xAD * (data >> 7));
	}
	hw.questions = questions ? questions->data : NULL;
	for (unsigned i = 0; i < 6; i++) {
		hw.in[i] = arcPort(tags[i]);
	}
	programsMake(program->data);
	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.acknowledge = taken, bus.event = later ? beat : NULL;
	if (later) {
		arcZ80Map(&bus, 0x0000, 0x7FFF, program->data, NULL);
		arcZ80Map(&bus, 0x8000, isUnclepoo ? 0x97FF : 0x8FFF, board.work, board.work);
	} else {
		arcZ80Map(&bus, 0x0000, 0x3FFF, program->data, NULL);
		arcZ80Map(&bus, 0x4000, 0x5FFF, board.work, board.work);
		arcZ80Map(&bus, hw.kind == QUIZ ? 0xD000 : 0xC000, 0xFFFF, program->data + (hw.kind == QUIZ ? 0xD000 : 0xC000), NULL);
	}
	arcZ80Map(&bus, 0xB800, 0xBBFF, board.tiles, board.tiles);
	arcZ80Map(&bus, 0xBC00, 0xBFFF, board.colors, board.colors);
	for (unsigned page = 0; page < 0x40 && !strcmp(arcGame.set->init, "treahunt"); page++) {
		bus.fetch[page] = opcodes + page * 256;
	}
	memset(&audioBus, 0, sizeof(audioBus));
	audioBus.in = audioIn, audioBus.out = audioOut, audioBus.acknowledge = audioTaken;
	arcZ80Map(&audioBus, 0x0000, 0x1FFF, audio->data, NULL);
	arcZ80Map(&audioBus, 0x4000, 0x43FF, board.audioRam, board.audioRam);

	arcOutput.width = WIDTH, arcOutput.height = (int) hw.height;
	arcOutput.frameRate = (double) TICKS / FRAME, arcOutput.soundRate = SOUNDS * arcOutput.frameRate;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = (struct ArcWork) { board.work, WORK, later ? 0x8000 : 0x4000 };
	arcWatched[0] = arcWork;
	arcWatched[1] = (struct ArcWork) { board.tiles, TILES, 0xB800 };
	arcWatched[2] = (struct ArcWork) { board.colors, TILES, 0xBC00 };
	arcWatched[3] = (struct ArcWork) { board.sprites, SPRITES, 0xB000 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&notes);
	return true;
}

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	arcZ80Power(&board.cpu);
	arcZ80Power(&board.audio);
	board.cpu.vector = board.audio.vector = 0xFF;
	board.beat = BEAT;
	psgPower(&board.psg);
	arcStreamSet(&notes, (double) PSG_HERTZ / PSG_CLOCKS / PSG_STEPS, arcOutput.soundRate, 0.5);
	if (hw.kind != COLUMNS) {
		memset(board.palette, 0xFF, sizeof(board.palette));  // black
	}
	board.late = arcMameLike;                         // (MAME's screens start at a blank that nobody is told of)
}

static void frame(void) {
	clocksSet();
	eventSet();
	if (!board.late) {
		board.cpu.irq |= hw.kind != COLUMNS, board.cpu.nmi |= hw.kind == COLUMNS && board.asks;
	}
	board.late = 0;
	int64_t const cycles = arcCycles(&board.clock, FRAME), sounds = arcCycles(&board.audioClock, FRAME), steps = arcCycles(&board.stepClock, FRAME);
	arcZ80Run(&board.cpu, &bus, blankCycles(&board.clock, FRAME, TICKS));
	show();

	static int32_t sums[2 * SOUNDS];
	memset(sums, 0, sizeof(sums));
	audioTo(FRAME);
	psgUpTo(FRAME);
	arcStreamMix(&notes, sums, SOUNDS);
	arcSoundFinish(sums, SOUNDS);
	arcClockFrame(&board.clock, FRAME);
	arcClockFrame(&board.audioClock, FRAME);
	arcClockFrame(&board.stepClock, FRAME);
	arcZ80Frame(&board.cpu, cycles);
	arcZ80Frame(&board.audio, sounds);
	psgFrame(&board.psg, steps);
	board.beat -= hw.kind == COLUMNS ? FRAME : 0;
	board.past = (uint32_t) ((board.past + (uint64_t) sounds) % CIRCLE);
}

static void mode(void) {
}

const struct ArcBoard jackBoard = { "Hara's board", load, unload, power, frame, mode };
