/* Copyright (c) Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's bally/gridlee.cpp, bally/gridlee_a.cpp and bally/gridlee_v.cpp (BSD-3-Clause). */

// Videa's board of 1983: a 6809, a picture of 256 x 240 dots in memory, two to a byte, and 32 objects of 8 x 16 dots over it, in one of 64 sets of colors that
// the program can change while the picture is drawn. A tone and two recordings are its sounds.

#include "gridlee.h"
#include "../cpu6809.h"
#include "../samples.h"

#include <stdio.h>
#include <string.h>

enum {
	DOTS = 5000000, CYCLE = 4, LINE = 320, LINES = 264, FRAME = LINE * LINES,       // times are in dots, from the start of the blank that a frame begins with
	FIRST = 16, LAST = 255, WIDTH = 256, HEIGHT = LAST - FIRST + 1, BLANK = LINES - HEIGHT,
	RAM = 0x800, PICTURE = 0x7800, KEPT = 0x100, OBJECTS = 32, SETS = 64, COLORS = 32, SOUNDS = 811,
	FIRQ_LINE = 92, IRQ_LINES = 64, ASKS = 256,     // an interrupt line is held for the visible part of its line
	PATIENCE = 3 * DOTS, CHANCES = 1 << 17,
	ACCESS = 5,                                     // the cycle of LDA and STA in which they get to the memory
};
#define NEVER INT64_MAX

static struct {
	struct Arc6809 cpu;
	struct ArcSamples recorded;
	int64_t irqOn, irqOff, firqOn, firqOff, dog;    // when these come
	uint64_t before;                                // cycles before this frame, for the board's chances
	uint8_t ram[RAM], picture[PICTURE], kept[KEPT];
	uint32_t step, fraction;                        // of the tone
	uint16_t irqLine, drawn, toned;
	uint8_t volume, latch, flipped, colors;
	uint8_t place[2], way[2];                       // of the ball: where it was, and what the program was told
	uint8_t sound[24];
	uint8_t spare[2];
} board;
static struct {
	const uint8_t *rom, *objects;
	const uint32_t *ball[4], *in[3], *switches;
	uint32_t blankBit;
	bool blankLow;
	uint32_t pens[SETS][COLORS];
	uint8_t chances[CHANCES];
} hw;
static struct Arc6809Bus bus;
static struct ArcStream tone, recordings;

// --- Time ---

static int64_t now(void) {                          // of an access
	int64_t const cycles = board.cpu.clock + ACCESS;
	return (arcCpuPercent == 100 ? cycles : cycles * 100 / arcCpuPercent) * CYCLE;
}

static int64_t beamAt(unsigned line, unsigned dot, int64_t after) {  // when it gets there next
	int64_t at = (int64_t) ((line + LINES - LAST - 1) % LINES) * LINE + dot;
	while (at <= after) {
		at += FRAME;
	}
	return at;
}

// --- The picture ---

static void drawTo(unsigned line) {                 // up to this line, as things are now
	unsigned const first = board.drawn > FIRST ? board.drawn : FIRST, last = line < LAST ? line : LAST;
	if (line < board.drawn || first > last) {
		return;
	}
	const uint32_t* const pens = hw.pens[board.colors];
	for (unsigned y = first; y <= last; y++) {
		uint32_t* const to = &arcPicture[(y - FIRST) * WIDTH];
		const uint8_t* const from = board.picture + (board.flipped ? LAST - y : y - FIRST) * (WIDTH / 2);
		for (unsigned x = 0; x < WIDTH; x++) {
			unsigned const at = board.flipped ? WIDTH - 1 - x : x;
			to[x] = pens[16 + (at & 1 ? from[at >> 1] & 15 : from[at >> 1] >> 4)];
		}
	}
	for (unsigned i = 0; i < OBJECTS; i++) {
		const uint8_t* const object = board.ram + i * 4;
		const uint8_t* from = hw.objects + 64 * object[0];
		int y = object[2] + 17 + FIRST;
		for (unsigned row = 0; row < 16; row++, y = (y + 1) & 255, from += 4) {
			int const at = board.flipped ? 271 - y : y;
			if (at < 16 + FIRST || at < (int) first || at > (int) last) {
				continue;
			}
			for (unsigned k = 0; k < 8 && object[3] + k < WIDTH; k++) {
				unsigned const dot = k & 1 ? from[k >> 1] & 15 : from[k >> 1] >> 4, x = object[3] + k;
				if (dot) {
					arcPicture[(unsigned) (at - FIRST) * WIDTH + (board.flipped ? x ^ 0xFF : x)] = pens[dot];
				}
			}
		}
	}
	board.drawn = (uint16_t) (line + 1);
}

// --- Sound ---

static void toneTo(int64_t at) {
	int64_t const until = at >= FRAME ? SOUNDS : at * SOUNDS / FRAME;
	for (; board.toned < until; board.toned++) {
		board.fraction += board.step;
		int32_t const level = board.fraction >> 23 & 1 ? board.volume * 64 : 0;
		arcStreamAdd(&tone, level, level);
	}
}

static void soundWrite(unsigned at, uint8_t data) {
	if (at >= sizeof(board.sound)) {
		return;
	}
	uint8_t const was = board.sound[at];
	switch (at) {
	case 0x04:
		if (data == 0xEF && was != 0xEF) {
			arcSampleStart(&board.recorded, 4, 1, false);
		} else if (data != 0xEF && was == 0xEF) {
			arcSampleStop(&board.recorded, 4);
		}
		break;
	case 0x0C: case 0x0D: case 0x0E: case 0x0F:
		if (data & ~was & 1) {
			if (board.sound[at - 4] < 2) {
				arcSampleStart(&board.recorded, at - 0x0C, 1u - board.sound[at - 4], false);
			}
		} else if (~data & was & 1) {
			arcSampleStop(&board.recorded, at - 0x0C);
		}
		break;
	case 0x10:                                      // the tone is 5 Hz a step
		toneTo(now());
		board.step = (uint32_t) (((uint64_t) data * 5 * FRAME << 24) / ((uint64_t) SOUNDS * DOTS));
		break;
	case 0x11:
		toneTo(now());
		board.volume = data;
		break;
	default: break;
	}
	board.sound[at] = data;
}

// --- The processor's bus ---

static uint8_t ballRead(unsigned which) {           // its sign, and a counter of 4 bits of how far it went
	uint8_t const place = (uint8_t) *hw.ball[which + (board.flipped ? 2 : 0)];
	int const way = (int8_t) (place - board.place[which]);
	if (way >= -1 && way <= 1) {
		return board.way[which];                    // (as it was told before, without the sign)
	}
	board.place[which] = place;
	board.way[which] = (uint8_t) (board.way[which] + (way < 0 ? -way : way));
	return (board.way[which] & 15) | (way < 0 ? 0x10 : 0);
}

static uint8_t readOther(uint16_t at) {
	switch (at) {
	case 0x9500: case 0x9501: return ballRead(at & 1);
	case 0x9502: return (uint8_t) *hw.in[0];
	case 0x9503: return (uint8_t) *hw.in[1];
	case 0x9600: return (uint8_t) *hw.switches;
	case 0x9700: return (uint8_t) ((*hw.in[2] & ~hw.blankBit) | ((now() < BLANK * LINE) != hw.blankLow ? hw.blankBit : 0));
	case 0x9820: {
		uint32_t const cycles = (uint32_t) (board.before + (uint64_t) (board.cpu.clock + ACCESS));
		return hw.chances[((cycles << 3) + (cycles << 2) + (cycles >> 1)) & (CHANCES - 1)];
	}
	default: return 0;
	}
}

static void writeOther(uint16_t at, uint8_t data) {
	if ((at & 0xFF8F) == 0x9000) {
		uint8_t const bit = (uint8_t) (1u << (at >> 4 & 7)), latch = data & 1 ? board.latch | bit : board.latch & (uint8_t) ~bit;
		if ((latch ^ board.latch) & 0x80) {
			board.flipped = data & 1;
		}
		board.latch = latch;
	} else if (at == 0x9200) {
		unsigned const line = (unsigned) (now() / LINE + LAST + 1) % LINES;
		if (line <= LAST) {                         // (behind the picture there is nothing left to draw)
			drawTo(line + FIRST - 1);               // as far as MAME draws with the colors that were
		}
		board.colors = data & (SETS - 1);
	} else if (at == 0x9380) {
		board.dog = now() + PATIENCE;
	} else if (at >= 0x9828 && at < 0x9940) {
		soundWrite(at - 0x9828u, data);
	}
}

// --- The board ---

static void reset(int64_t at) {
	arc6809Reset(&board.cpu, &bus);
	board.latch = 0, board.flipped = 0;
	board.irqLine = 0;
	board.irqOn = beamAt(0, 0, at), board.firqOn = beamAt(FIRQ_LINE, 0, at);
}

static int64_t next(void) {
	int64_t const times[] = { board.irqOn, board.irqOff, board.firqOn, board.firqOff, board.dog };
	int64_t first = FRAME;
	for (unsigned i = 0; i < sizeof(times) / sizeof(times[0]); i++) {
		first = times[i] < first ? times[i] : first;
	}
	return first;
}

static void happen(int64_t at) {
	if (board.irqOff <= at) {
		board.cpu.irq = 0, board.irqOff = NEVER;
	}
	if (board.firqOff <= at) {
		board.cpu.firq = 0, board.firqOff = NEVER;
	}
	if (board.irqOn <= at) {
		board.cpu.irq = 1, board.irqOff = beamAt(board.irqLine, ASKS, at);
		board.irqLine = board.irqLine == LAST + 1 ? IRQ_LINES : board.irqLine + IRQ_LINES;
		board.irqOn = beamAt(board.irqLine, 0, at);
	}
	if (board.firqOn <= at) {
		board.cpu.firq = 1, board.firqOff = beamAt(FIRQ_LINE, ASKS, at);
		board.firqOn = beamAt(FIRQ_LINE, 0, at);
	}
	if (board.dog <= at) {
		board.dog = NEVER;
		reset(at);
	}
}

static int64_t timeOf(int64_t at, int64_t most) {   // one that a state brought
	return at < 0 || at > most ? NEVER : at;
}

static void stateLoaded(void) {
	arc6809Loaded(&board.cpu);
	arcStreamLoaded(&tone);
	arcStreamLoaded(&recordings);
	board.colors &= SETS - 1, board.flipped &= 1;
	board.irqLine = board.irqLine > LAST + 1 ? 0 : board.irqLine;
	board.irqOn = timeOf(board.irqOn, FRAME), board.firqOn = timeOf(board.firqOn, FRAME);
	board.irqOff = timeOf(board.irqOff, FRAME), board.firqOff = timeOf(board.firqOff, FRAME);
	board.irqOn = board.irqOn == NEVER ? beamAt(board.irqLine, 0, -1) : board.irqOn;
	board.firqOn = board.firqOn == NEVER ? beamAt(FIRQ_LINE, 0, -1) : board.firqOn;
	board.dog = timeOf(board.dog, PATIENCE + FRAME);
	board.drawn = 0, board.toned = 0;
}

static void unload(void) {
	arcSamplesFree();
}

static bool load(char* problem, size_t size) {
	const struct ArcMemory *const program = arcMemory("maincpu"), *const objects = arcMemory("gfx1"), *const proms = arcMemory("proms");
	memset(&hw, 0, sizeof(hw));
	if (!program || program->size < 0x10000 || !objects || objects->size < 0x4000 || !proms || proms->size < 3 * SETS * COLORS) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	hw.rom = program->data, hw.objects = objects->data;
	hw.ball[0] = arcPort("TRACK0_Y"), hw.ball[1] = arcPort("TRACK0_X"), hw.ball[2] = arcPort("TRACK1_Y"), hw.ball[3] = arcPort("TRACK1_X");
	hw.in[0] = arcPort("IN0"), hw.in[1] = arcPort("IN1"), hw.in[2] = arcPort("IN2"), hw.switches = arcPort("DSW");
	struct ArcPortLine line;
	if (arcPortLines("IN2", &line, 1)) {
		hw.blankBit = line.mask, hw.blankLow = line.low;
	}
	for (unsigned i = 0; i < SETS * COLORS; i++) {
		uint32_t color = 0;
		for (unsigned part = 0; part < 3; part++) {
			color = color << 8 | (proms->data[part * SETS * COLORS + i] & 15u) * 0x11;
		}
		hw.pens[i / COLORS][i % COLORS] = color;
	}
	uint32_t x = 0;
	for (unsigned i = 0; i < CHANCES - 1; i++) {    // a shift register that goes on several steps each cycle
		hw.chances[i] = (uint8_t) (x >> 3);
		x = ((x << 7) + (x >> 10) + 0x18000) & (CHANCES - 1);
	}
	static const char* const names[] = { "bounce1", "bounce2", NULL };
	arcSamplesLoad("gridlee", names, problem, size);

	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther;
	arc6809Map(&bus, 0x0000, 0x07FF, board.ram, board.ram);
	arc6809Map(&bus, 0x0800, 0x7FFF, board.picture, board.picture);
	arc6809Map(&bus, 0x9C00, 0x9CFF, board.kept, board.kept);
	arc6809Map(&bus, 0xA000, 0xFFFF, hw.rom + 0xA000, NULL);

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) DOTS / FRAME, arcOutput.soundRate = SOUNDS * arcOutput.frameRate;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = (struct ArcWork) { board.ram, RAM, 0x0000 };
	arcWatched[0] = arcWork;
	arcWatched[1] = (struct ArcWork) { board.picture, PICTURE, 0x0800 };
	arcWatched[2] = (struct ArcWork) { board.kept, KEPT, 0x9C00 };
	arcKept = (struct ArcKept) { board.kept, KEPT };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&tone);
	arcStreamPart(&recordings);
	return true;
}

static void power(void) {
	uint8_t keep[KEPT];
	memcpy(keep, board.kept, KEPT);
	memset(&board, 0, sizeof(board));
	memcpy(board.kept, keep, KEPT);
	board.irqOff = board.firqOff = board.dog = NEVER;
	arc6809Power(&board.cpu, &bus);
	arcSamplesPower(&board.recorded);
	arcStreamSet(&tone, arcOutput.soundRate, arcOutput.soundRate, 1.0);
	arcStreamSet(&recordings, arcOutput.soundRate, arcOutput.soundRate, 0.4);
	reset(0);
}

static void frame(void) {
	for (int64_t at = next(); at < FRAME; at = next()) {
		arc6809Run(&board.cpu, &bus, at / CYCLE * arcCpuPercent / 100);
		happen(at);                                 // (nothing, where a kick has put the watchdog off meanwhile)
	}
	arc6809Run(&board.cpu, &bus, (int64_t) (FRAME / CYCLE) * arcCpuPercent / 100);
	drawTo(LAST);
	board.drawn = 0;

	static int32_t sums[2 * SOUNDS];
	memset(sums, 0, sizeof(sums));
	toneTo(FRAME);
	board.toned = 0;
	arcStreamMix(&tone, sums, SOUNDS);
	arcSamplesTo(&board.recorded, SOUNDS, (unsigned) arcOutput.soundRate, &recordings);
	arcStreamMix(&recordings, sums, SOUNDS);
	arcSoundFinish(sums, SOUNDS);

	int64_t const cycles = (int64_t) (FRAME / CYCLE) * arcCpuPercent / 100;
	board.cpu.clock -= cycles, board.before += (uint64_t) cycles;
	int64_t* const times[] = { &board.irqOn, &board.irqOff, &board.firqOn, &board.firqOff, &board.dog };
	for (unsigned i = 0; i < sizeof(times) / sizeof(times[0]); i++) {
		*times[i] -= *times[i] == NEVER ? 0 : FRAME;
	}
}

static void mode(void) {
}

const struct ArcBoard gridleeBoard = { "Videa's board of 1983", load, unload, power, frame, mode };
