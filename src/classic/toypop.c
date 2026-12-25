/* Copyright (c) Angelo Salese
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's namco/toypop.cpp (BSD-3-Clause). */

// Namco's board of 1983 with a 68000 beside its two 6809s: it paints a picture of dots in sixteen colors, which lies behind the characters and the sprites
// that the first 6809 looks after. The other one plays the eight voices.

#include "toypop.h"
#include "namcoio.h"
#include "turns.h"
#include "../cpu6809.h"
#include "../tiles.h"
#include "../wsg8.h"

#include <stdio.h>
#include <string.h>

enum { MAIN, PAINTER, SPEAKER, CPUS };
enum {
	DOTS = 6144000, LINE = 384, LINES = 264, FRAME = LINE * LINES, WIDTH = 288, HEIGHT = 224, BLANK_LINES = LINES - HEIGHT,
	UNITS = 5, LINE_UNITS = LINE * UNITS, FRAME_UNITS = FRAME * UNITS, CYCLE = 4 * UNITS, CYCLES = FRAME / 4,  // units (turns.h) to a dot
	SAMPLE = DOTS / WSG8_RATE, SAMPLES = FRAME / SAMPLE,             // dots to a sample
	MIXED = DOTS / 50 * UNITS, CALLS = DOTS / 60 * UNITS,            // MAME: when it mixes its sound; and how often the second 6809 is called
	SHARED = 0x800, PAINT = 0x50000, OWN = 0x40000, COLORS = 256,
	LOW = 0x00FF, HIGH = 0xFF00, PAINT_CALL = 6,                     // the 68000's interrupt level
};
enum { LATE_HOLD, LATE_FREE };                                      // what happens later: a reset, and its end

static struct {
	struct Arc6809 cpu[CPUS];      // (the one in the middle isn't used)
	struct Arc68k painter;
	int64_t at[CPUS];              // the same clocks, as if they ran at their own pace
	struct Later later;
	struct Wsg8 wsg;
	struct NamcoIo io[3];
	int64_t mixes, calls;          // when MAME's sound comes next, and when the second 6809 is called
	uint64_t mixedPart;            // (what is left of the time to it below a unit)
	uint8_t ram[0x2000];           // the characters and what else the first has
	uint8_t shared[SHARED];
	uint8_t called, paints, bank, flipped, late, spare[3];  // called, paints: whether the first and the 68000 are called at the blank
	uint16_t own[OWN / 2], paint[PAINT / 2];
} board;
static struct {
	bool second;                   // toypop's map
	const uint8_t* rom[CPUS];
	const uint32_t* in[9];
	struct ArcTiles tiles, sprites;
	uint16_t chars[128][4], shapes[64][4];
	uint32_t colors[COLORS];
	int64_t hair;
	struct Turns turns;
	struct Wsg8Wiring waves;
} hw;
static struct Arc6809Bus bus[CPUS];
static struct Arc68kBus wide;
static struct ArcStream voices;
static unsigned running;           // which processor
static unsigned line;              // from the blank on: the next one to begin

static int64_t units(void) {       // when the instruction began
	return (running == PAINTER ? arc68kNow() * UNITS : board.cpu[running].clock * CYCLE) * 100 / arcCpuPercent;
}

static void soundNow(void) {
	int64_t const at = units() / UNITS / SAMPLE;
	wsg8To(&board.wsg, &hw.waves, at > SAMPLES ? SAMPLES : at, &voices);
}

// --- The controllers ---

static uint8_t fromPort(unsigned which) {
	return hw.in[which] ? (uint8_t) *hw.in[which] : 0;
}

static uint8_t rightIn(unsigned port) {
	return fromPort(port);
}

static uint8_t switchesIn(unsigned port) {
	static const uint8_t which[4] = { 4, 5, 5, 4 }, shift[4] = { 4, 0, 4, 0 };
	return fromPort(which[port]) >> shift[port];
}

static uint8_t leftIn(unsigned port) {
	return port ? fromPort(5 + port) : 0;
}

static void switchesOut(unsigned port, uint8_t data) {
	board.flipped = port ? board.flipped : data & 1;
}

static void work(void) {
	static const struct NamcoIoWiring wires[3] = { { NAMCOIO_58XX, rightIn, NULL }, { NAMCOIO_56XX, switchesIn, switchesOut }, { NAMCOIO_56XX, leftIn, NULL } };
	for (unsigned i = 0; i < 3; i++) {
		namcoIoRun(&board.io[i], &wires[i]);
	}
}

// --- The 6809s' bus ---

static bool voicesAt(uint16_t at) {
	return (at & 0xFC00) == (running == SPEAKER ? 0x0000 : hw.second ? 0x6800 : 0x6000);
}

static int controllerAt(uint16_t at) {
	unsigned const offset = at - (hw.second ? 0x6000u : 0x6800u);
	return running == MAIN && offset < 0x30 ? (int) (offset >> 4) : -1;
}

static uint8_t readOther(uint16_t at) {
	if (at >= 0xFF00) {
		board.cpu[running].irq = at == 0xFFF8 ? 0 : board.cpu[running].irq;  // the vector is read: the interrupt is taken
		return hw.rom[running][at];
	}
	if (voicesAt(at)) {
		return wsg8Read(&board.wsg, &hw.waves, at);
	}
	int const chip = controllerAt(at);
	if (chip >= 0) {
		return namcoIoRead(&board.io[chip], at & 15);
	}
	if (running == MAIN && hw.second && at == 0x7000) {
		board.called = 1;
	}
	return 0;
}

static void writeOther(uint16_t at, uint8_t data) {
	int const chip = controllerAt(at);
	if (voicesAt(at)) {
		if (wsg8Heard(&hw.waves, at & 0x3FF)) {
			soundNow();
		}
		wsg8Write(&board.wsg, &hw.waves, at, data);
	} else if (chip >= 0) {
		namcoIoWrite(&board.io[chip], at & 15, data);
	} else if (running == MAIN && at >> 12 == 7) {
		board.called = hw.second ? board.called && at != 0x7000 : !(at & 0x800);
	} else if (running == MAIN && (at >> 12 == 8 || at >> 12 == 9)) {
		laterAdd(&board.later, units(), at & 0x800 ? LATE_HOLD : LATE_FREE, at >> 12 == 8 ? PAINTER : SPEAKER);
		arc6809Stop();
	} else if (running == MAIN && at >> 1 == 0xA000 >> 1) {
		board.bank = at & 1;
	}
}

// --- The 68000's bus ---

static uint8_t dotsRead(uint32_t at) {     // two dots of a word in one byte
	uint16_t const word = board.paint[at & 0x7FFF];
	return (uint8_t) ((word >> 4 & 0xF0) | (word & 0x0F));
}

static void dotsWrite(uint32_t at, uint8_t data) {
	board.paint[at & 0x7FFF] = (uint16_t) ((data & 0xF0) << 4 | (data & 0x0F));
}

static uint16_t wideRead(uint32_t at, uint16_t mask) {
	(void) mask;
	if (at >> 12 == 0x100) {
		return board.shared[at >> 1 & (SHARED - 1)];
	}
	return at >> 15 == 0x180000 >> 15 ? (uint16_t) (dotsRead(at & ~1u) << 8 | dotsRead(at | 1)) : 0;
}

static void wideWrite(uint32_t at, uint16_t data, uint16_t mask) {
	if (at >> 12 == 0x100) {
		if (mask & LOW) {
			board.shared[at >> 1 & (SHARED - 1)] = (uint8_t) data;
		}
	} else if (at >> 15 == 0x180000 >> 15) {
		if (mask & HIGH) {
			dotsWrite(at & ~1u, data >> 8);
		}
		if (mask & LOW) {
			dotsWrite(at | 1, (uint8_t) data);
		}
	} else if (at >> 20 == 3) {
		board.paints = !(at & 0x80000);
	}
}

static void wideTaken(int level) {
	(void) level;
	arc68kIrq(&board.painter, 0);
}

// --- The picture ---

static uint16_t dots[WIDTH * HEIGHT];
static struct ArcCanvas canvas = { dots, WIDTH, HEIGHT, 0, 0, 0, 0 };

static void show(void) {
	arcCanvasStart(&canvas, 0);
	uint16_t const base = board.bank ? 0xE0 : 0x60;
	const uint16_t* from = &board.paint[0x100];
	for (int y = 0; y < HEIGHT; y++) {
		uint16_t* to = &dots[board.flipped ? (HEIGHT - 1 - y) * WIDTH + WIDTH - 1 : y * WIDTH];
		int const step = board.flipped ? -1 : 1;
		for (int x = 0; x < WIDTH; x += 2, from++) {
			*to = base | (*from >> 8 & 15), to += step;
			*to = base | (*from & 15), to += step;
		}
	}
	for (int column = 0; column < 36; column++) {
		int const inner = column - 2;
		for (int row = 0; row < 28; row++) {
			unsigned const at = (unsigned) (inner & 0x20 ? row + 2 + ((inner & 31) << 5) : inner + ((row + 2) << 5));
			int const x = column * 8, y = row * 8;
			arcDraw(&canvas, &hw.tiles, board.ram[at], hw.chars[(board.ram[at + 0x400] & 63) | board.bank << 6], board.flipped, board.flipped,
				board.flipped ? WIDTH - 8 - x : x, board.flipped ? HEIGHT - 8 - y : y);
		}
	}
	const uint8_t *const a = &board.ram[0x0F80], *const b = a + 0x800, *const d = b + 0x800;  // number and color, place, and the rest of both
	for (unsigned i = 0; i < 0x80; i += 2) {
		if (d[i + 1] & 2) {
			continue;
		}
		int const wideOne = d[i] >> 2 & 1, high = d[i] >> 3 & 1;
		bool const flipX = (d[i] & 1) ^ board.flipped, flipY = (d[i] >> 1 & 1) ^ board.flipped;
		unsigned const tile = a[i] & ~(unsigned) (wideOne | high << 1);
		int const left = b[i + 1] + (d[i + 1] << 8) - 71, top = HEIGHT - 7 - b[i] - 16 * high;
		for (int y = 0; y <= high; y++) {
			for (int x = 0; x <= wideOne; x++) {
				unsigned const part = (unsigned) ((flipX ? wideOne - x : x) | (flipY ? high - y : y) << 1);
				arcDraw(&canvas, &hw.sprites, tile + part, hw.shapes[a[i + 1] & 63], flipX, flipY, left + 16 * x, top + 16 * y);
			}
		}
	}
	arcCanvasShow(&canvas, 0, 0, hw.colors);
}

// --- Turns ---

static int64_t lineAt(void) {
	return line * (int64_t) LINE_UNITS - hw.hair;
}

static int64_t next(void) {
	int64_t const first = laterNext(&board.later), second = board.calls < board.mixes ? board.calls : board.mixes;
	int64_t const third = first < second ? first : second;
	return third < lineAt() ? third : lineAt();
}

static void hold(unsigned cpu, bool held) {
	if (cpu == PAINTER) {
		if (board.painter.held && !held) {
			arc68kReset(&board.painter, &wide);
		}
		board.painter.held = held;
	} else {
		if (board.cpu[SPEAKER].held && !held) {
			running = SPEAKER;             // (it reads its vector)
			arc6809Reset(&board.cpu[SPEAKER], &bus[SPEAKER]);
		}
		board.cpu[SPEAKER].held = held;
	}
}

static void happen(int64_t until) {
	struct LaterOne one;
	for (int64_t at = next(); at <= until; at = next()) {
		if (laterTake(&board.later, at, &one)) {
			hold(one.data, one.what == LATE_HOLD);
		} else if (lineAt() <= at) {
			if (line == BLANK_LINES) {
				work();
			}
			line++;
		} else if (board.calls <= at) {
			board.cpu[SPEAKER].irq = 1;
			board.calls += CALLS;
		} else {
			board.mixes += turnsMixed(DOTS * (int64_t) UNITS, &board.mixedPart);
		}
	}
}

static void small(unsigned n, int64_t until) {
	running = n;
	arc6809Run(&board.cpu[n], &bus[n], (until * arcCpuPercent + 99) / 100);
	board.at[n] = arcCpuPercent == 100 ? board.cpu[n].clock : (board.cpu[n].clock * 100 + arcCpuPercent - 1) / arcCpuPercent;
}

static void run0(int64_t until) { small(MAIN, until); }
static void run2(int64_t until) { small(SPEAKER, until); }

static void run1(int64_t until) {
	running = PAINTER;
	arc68kRun(&board.painter, &wide, (until * arcCpuPercent + 99) / 100);
	board.at[PAINTER] = arcCpuPercent == 100 ? board.painter.clock : (board.painter.clock * 100 + arcCpuPercent - 1) / arcCpuPercent;
}

// --- The board ---

static void loadedState(void) {
	for (unsigned i = 0; i < CPUS; i++) {
		arc6809Loaded(&board.cpu[i]);
		board.at[i] = board.cpu[i].clock;
	}
	arc68kLoaded(&board.painter);
	board.at[PAINTER] = board.painter.clock;
	laterLoaded(&board.later);
	wsg8Loaded(&board.wsg);
	for (unsigned i = 0; i < 3; i++) {
		namcoIoLoaded(&board.io[i]);
	}
	arcStreamLoaded(&voices);
	board.called &= 1, board.paints &= 1, board.bank &= 1, board.flipped &= 1, board.late &= 1;
	board.mixes = board.mixes < 0 || board.mixes > MIXED ? MIXED : board.mixes;
	board.mixedPart &= UINT32_MAX;
	board.calls = board.calls < 0 || board.calls > CALLS ? CALLS : board.calls;
}

static void unload(void) {
	arcTilesFree(&hw.tiles);
	arcTilesFree(&hw.sprites);
}

static bool tilesLoad(void) {
	const struct ArcMemory *const tiles = arcMemory("tiles"), *const sprites = arcMemory("sprites");
	if (!tiles || !sprites) {
		return false;
	}
	struct ArcLayout t = { .width = 8, .height = 8, .planes = 2, .count = tiles->size / 16, .step = 128, .plane = { 0, 4 } };
	struct ArcLayout s = { .width = 16, .height = 16, .planes = 2, .count = sprites->size / 64, .step = 512, .plane = { 0, 4 } };
	for (unsigned i = 0; i < 16; i++) {
		if (i < 8) {
			t.x[i] = i < 4 ? 64 + i : i - 4, t.y[i] = 8 * i;
		}
		s.x[i] = (i & 3) + (i >> 2) * 64, s.y[i] = 8 * (i & 7) + (i >> 3) * 256;
	}
	return arcTilesLoad(&hw.tiles, tiles, &t) && arcTilesLoad(&hw.sprites, sprites, &s);
}

static void colorsLoad(const uint8_t* proms) {
	static const uint8_t parts[4] = { 0x0E, 0x1F, 0x43, 0x8F };
	for (unsigned i = 0; i < COLORS; i++) {
		for (unsigned c = 0; c < 3; c++) {
			unsigned level = 0;
			for (unsigned bit = 0; bit < 4; bit++) {
				level += proms[c << 8 | i] >> bit & 1 ? parts[bit] : 0;
			}
			hw.colors[i] = hw.colors[i] << 8 | level;
		}
		uint8_t const part = proms[0x300 + i] & 15, shape = proms[0x500 + i];
		hw.chars[i >> 2][i & 3] = i & 3 ? 0x70 | part : ARC_CLEAR;
		hw.chars[64 + (i >> 2)][i & 3] = i & 3 ? 0xF0 | part : ARC_CLEAR;
		hw.shapes[i >> 2][i & 3] = shape == 0xFF ? ARC_CLEAR : shape;
	}
}

static bool load(char* problem, size_t size) {
	static const char* const ports[9] = { "COINS", "P1_RIGHT", "P2_RIGHT", "BUTTONS", "DSW1", "DSW2", "P1_LEFT", "P2_LEFT", "SERVICE" };
	const struct ArcSet* const set = arcGame.set;
	struct ArcMemory *const main = arcMemory("maincpu"), *const speaker = arcMemory("soundcpu"), *const painter = arcMemory("sub");
	const struct ArcMemory *const proms = arcMemory("proms"), *const waves = arcMemory("namco");
	memset(&hw, 0, sizeof(hw));
	memset(bus, 0, sizeof(bus));
	memset(&wide, 0, sizeof(wide));
	bool const fine = main && main->size >= 0x8000 && speaker && speaker->size >= 0x2000 && painter && painter->size >= 0x8000
		&& proms && proms->size >= 0x600 && waves && waves->size >= 0x100;
	if (!fine || !tilesLoad()) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", set->machine);
		unload();
		return false;
	}
	colorsLoad(proms->data);
	hw.second = !strcmp(set->machine, "toypop");
	hw.waves = (struct Wsg8Wiring) { .waves = waves->data };
	for (unsigned i = 0; i < 9; i++) {
		hw.in[i] = arcPort(ports[i]);
	}
	hw.rom[MAIN] = main->data - 0x8000, hw.rom[SPEAKER] = speaker->data - 0xE000;
	for (unsigned i = 0; i < CPUS; i++) {
		bus[i].readOther = readOther, bus[i].writeOther = writeOther;
	}
	arc6809Map(&bus[MAIN], 0x0000, 0x1FFF, board.ram, board.ram);
	arc6809Map(&bus[MAIN], 0x2800, 0x2FFF, board.shared, board.shared);
	arc6809Map(&bus[MAIN], 0x8000, 0xFEFF, main->data, NULL);            // (its last page is read by readOther, which sees an interrupt being taken)
	arc6809Map(&bus[SPEAKER], 0xE000, 0xFEFF, speaker->data, NULL);
	arcWordsToHost(painter->data, 0x8000);
	wide.readOther = wideRead, wide.writeOther = wideWrite, wide.acknowledge = wideTaken;
	arc68kMap(&wide, 0x000000, 0x007FFF, painter->data, NULL);
	arc68kMap(&wide, 0x080000, 0x0BFFFF, board.own, board.own);
	arc68kMap(&wide, 0x190000, 0x1DFFFF, board.paint, board.paint);
	hw.hair = arcMameLike;
	hw.turns.cpus[0] = (struct TurnsCpu) { run0, &board.at[MAIN], CYCLE, &board.cpu[MAIN].held, 0 };
	hw.turns.cpus[1] = (struct TurnsCpu) { run1, &board.at[PAINTER], UNITS, &board.painter.held, (int32_t) hw.hair };
	hw.turns.cpus[2] = (struct TurnsCpu) { run2, &board.at[SPEAKER], CYCLE, &board.cpu[SPEAKER].held, 0 };
	hw.turns.count = CPUS, hw.turns.longest = FRAME_UNITS, hw.turns.next = next, hw.turns.happen = happen;

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) DOTS / FRAME, arcOutput.soundRate = WSG8_RATE;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = (struct ArcWork) { board.ram, sizeof(board.ram), 0 };
	arcWatched[0] = arcWork;
	arcWatched[1] = (struct ArcWork) { board.shared, SHARED, 0x2800 };
	arcWatched[2] = (struct ArcWork) { board.wsg.ram, WSG8_RAM, hw.second ? 0x6800 : 0x6000 };
	arcStatePart(&board, sizeof(board), loadedState);
	arcStreamPart(&voices);
	return true;
}

static void power(void) {
	memset(&board, 0, sizeof(board));
	running = MAIN;                        // (each reads its vector)
	arc6809Power(&board.cpu[MAIN], &bus[MAIN]);
	running = SPEAKER;
	arc6809Power(&board.cpu[SPEAKER], &bus[SPEAKER]);
	arc68kPower(&board.painter, &wide);
	board.cpu[SPEAKER].held = board.painter.held = 1;
	for (unsigned i = 0; i < 3; i++) {
		namcoIoPower(&board.io[i]);
	}
	wsg8Power(&board.wsg);
	arcStreamSet(&voices, WSG8_RATE, arcOutput.soundRate, 1.0);
	board.mixes = MIXED, board.calls = CALLS;
	board.late = arcMameLike;              // (MAME's screens start at a blank that nobody is told of)
}

static void frame(void) {
	if (!board.late) {
		board.cpu[MAIN].irq |= board.called;
		if (board.paints) {
			arc68kIrq(&board.painter, PAINT_CALL);
		}
	}
	int64_t const from = board.late ? 0 : -hw.hair;
	board.late = 0, line = 1;
	turnsRun(&hw.turns, from, FRAME_UNITS - hw.hair);
	wsg8To(&board.wsg, &hw.waves, SAMPLES, &voices);
	show();

	static int32_t sums[2 * SAMPLES];
	memset(sums, 0, sizeof(sums));
	arcStreamMix(&voices, sums, SAMPLES);
	arcSoundFinish(sums, SAMPLES);

	wsg8Frame(&board.wsg, SAMPLES);
	board.cpu[MAIN].clock -= (int64_t) CYCLES * arcCpuPercent / 100;
	board.cpu[SPEAKER].clock -= (int64_t) CYCLES * arcCpuPercent / 100;
	arc68kFrame(&board.painter, (int64_t) FRAME * arcCpuPercent / 100);
	board.at[MAIN] -= CYCLES, board.at[SPEAKER] -= CYCLES, board.at[PAINTER] -= FRAME;
	laterFrame(&board.later, FRAME_UNITS);
	board.mixes -= FRAME_UNITS, board.calls -= FRAME_UNITS;
}

static void mode(void) {
}

const struct ArcBoard toypopBoard = { "Namco's board of two 6809s and a 68000, of 1983", load, unload, power, frame, mode };
