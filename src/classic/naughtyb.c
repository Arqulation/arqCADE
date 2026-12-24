/* Copyright (c) Brad Oliver, Sal and John Bugliarisi, Paul Priest
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's phoenix/naughtyb.cpp and naughtyb_v.cpp (BSD-3-Clause). */

// Jaleco's boards of 1982, whose sound is that of the board in phoenix.c: a Z80, and two maps of characters that roll together between four columns
// that stand. Only a coin interrupts the program. A quiz of 1985 has its questions in ROMs beside it.

#include "blank.h"
#include "phoenix.h"
#include "phoenixsound.h"
#include "../tiles.h"
#include "../tms36xx.h"

#include <stdio.h>
#include <string.h>

enum {
	TICKS = 3000000, LINE = 192, LINES = 256, FRAME = LINE * LINES, BLANK = 32 * LINE,  // ticks: the processor's cycles. The picture's blank comes first
	WIDTH = 288, HEIGHT = 224, SIDE = 16, ROLLING = 64, ROWS = 28, FIXED = 0x700, MAP = 0x800, RAM = 0x4000,
	SOUNDS = 786, TILES = 512, SETS = 32, COLORS = 256,
};

static struct {
	struct ArcZ80 cpu;
	struct ArcClock clock, noteClock, noiseClock;
	struct Tms36xx notes;
	struct PhoenixSound noises;
	uint32_t question;         // which byte of the questions is read
	uint32_t guardPlace;       // the protection's counter
	uint8_t ram[RAM], before[MAP], behind[MAP], scroll[MAP];
	uint8_t turned, palette, bank;
	uint8_t coin;              // whether one was in its slot at the last blank
	uint8_t guard, guardReads; // the protection: bit 4 of what was written to it last, and how often it was read
	uint8_t late, spare;
} board;
static struct {
	bool isFlame, guarded;     // popflame's registers are other bits, and one set has a protection
	const uint8_t* rom;
	const struct ArcMemory* questions;
	const uint32_t *in, *other, *switches, *coins;
	struct ArcTiles behind, before;
	uint16_t pens[2][SETS][4];
	uint32_t colors[COLORS];
} hw;
static struct ArcZ80Bus bus;
static struct Tms36xxWiring const wiring = { 350, 0, { 150, 200, 0, 0, 0, 0 }, 0 };
static struct ArcStream notes, noises;

static uint64_t now(void) {
	return arcTicks(&board.clock, arcZ80Now());
}

// --- Picture: as it is at the blank ---

static void show(void) {
	static uint16_t dots[WIDTH * HEIGHT];
	static struct ArcCanvas canvas = { .dots = dots, .width = WIDTH, .height = HEIGHT };
	arcCanvasStart(&canvas, 0);
	for (unsigned at = 0; at < MAP; at++) {
		bool const rolls = at < FIXED;
		unsigned column = rolls ? at % ROLLING : (at - FIXED) % 4, row = rolls ? at / ROLLING : (at - FIXED) / 4;
		if (row >= ROWS) {
			continue;
		}
		if (board.turned) {
			column = (rolls ? ROLLING - 1 : 3) - column, row = ROWS - 1 - row;
		}
		int const x = (int) column * 8 + (!rolls ? column < 2 ? WIDTH - SIDE : -SIDE : board.turned ? board.scroll[0] - 239 : SIDE - board.scroll[0]);
		canvas.left = rolls ? SIDE : 0, canvas.right = rolls ? WIDTH - SIDE : WIDTH;
		unsigned const back = board.behind[at], front = board.before[at], set = 8u * board.palette, bank = 256u * board.bank;
		arcDraw(&canvas, &hw.behind, back + bank, hw.pens[0][back >> 5 | set], board.turned, board.turned, x, (int) row * 8);
		arcDraw(&canvas, &hw.before, front + bank, hw.pens[1][front >> 5 | set], board.turned, board.turned, x, (int) row * 8);
	}
	arcCanvasShow(&canvas, 0, 0, hw.colors);
}

// --- Sound ---

static void soundTo(uint64_t ticks) {
	tms36xxTo(&board.notes, &wiring, arcCycles(&board.noteClock, ticks), &notes);
	phoenixSoundTo(&board.noises, arcCycles(&board.noiseClock, ticks), &noises);
}

static void soundWrite(unsigned latch, uint8_t data) {
	if (data != board.noises.latch[latch]) {
		soundTo(now());
		if (latch == 1) {
			tms36xxNote(&board.notes, data >> 6 == 3 ? 2 : data >> 6, data & 0x0F);
		}
		board.noises.latch[latch] = data;
	}
}

// --- The processor ---

static uint8_t guardRead(void) {
	static const uint8_t answers[2][4] = { { 0x78, 0x68, 0x48, 0xB8 }, { 0x68, 0x60, 0x68, 0xE0 } };
	board.guardReads = (board.guardReads + 1) & 3;
	return answers[board.guard == 0x10][board.guardReads] | (board.guardPlace < 0x89);
}

static void guardWrite(uint8_t data) {
	if (data & 1) {
		board.guardPlace = 0;
	}
	board.guardPlace += data >> 3 & 1;
	board.guard = data & 0x10;
}

static uint8_t readOther(uint16_t at) {
	switch (at >> 11) {
	case 0x9000 >> 11: return hw.guarded && (at == 0x9000 || at == 0x9090) ? guardRead() : 0;
	case 0xB000 >> 11: return (uint8_t) (board.turned ? (*hw.in & 3) | (*hw.other & 0xFC) : *hw.in);
	case 0xB800 >> 11: return (uint8_t) ((*hw.switches & 0x7F) | (now() < BLANK ? 0 : 0x80));
	case 0xC000 >> 11: return hw.questions && at < 0xC003 && board.question < hw.questions->size ? hw.questions->data[board.question] : 0;
	default: return 0;
	}
}

static void writeOther(uint16_t at, uint8_t data) {
	switch (at >> 11) {
	case 0x9000 >> 11:
		soundWrite(2, data);
		board.turned = (*hw.switches & 0x80) && (data & 1);
		board.palette = data >> 1 & 3, board.bank = data >> (hw.isFlame ? 3 : 2) & 1;
		break;
	case 0xA000 >> 11: soundWrite(0, data); break;
	case 0xA800 >> 11: soundWrite(1, data); break;
	case 0xB000 >> 11:
		if (hw.guarded && at < 0xB100) {
			guardWrite(data);
		}
		break;
	case 0xC000 >> 11:
		if (at < 0xC003) {
			unsigned const shift = 8 * (at & 3);
			board.question = (board.question & ~(0xFFu << shift)) | (uint32_t) data << shift;
		}
		break;
	default: break;
	}
}

// --- The board ---

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) TICKS * arcCpuPercent / 100, board.clock.base = TICKS;
	board.noteClock.hertz = wiring.clock * TMS36XX_RATE, board.noteClock.base = TICKS;
	board.noiseClock.hertz = PHOENIX_SOUND_RATE, board.noiseClock.base = TICKS;
}

static void stateLoaded(void) {
	clocksSet();
	board.clock.rest %= board.clock.base, board.noteClock.rest %= board.noteClock.base, board.noiseClock.rest %= board.noiseClock.base;
	arcZ80Loaded(&board.cpu);
	board.cpu.event = INT64_MAX;
	tms36xxLoaded(&board.notes);
	phoenixSoundLoaded(&board.noises);
	arcStreamLoaded(&notes);
	arcStreamLoaded(&noises);
	board.turned &= 1, board.palette &= 3, board.bank &= 1, board.coin &= 1, board.guardReads &= 3, board.late &= 1;
}

static void unload(void) {
	arcTilesFree(&hw.behind);
	arcTilesFree(&hw.before);
}

static void colorsLoad(const uint8_t* proms) {
	struct ArcWire const wire = { 2, { 270, 130 }, 0, 0 };
	uint8_t levels[1][256];
	arcWires(&wire, 1, levels);
	for (unsigned i = 0; i < COLORS; i++) {
		unsigned const low = proms[i], high = proms[0x100 + i];  // red, green and blue are on lines 0, 2 and 1
		unsigned const red = levels[0][(low & 1) | (high & 1) << 1], green = levels[0][(low >> 2 & 1) | (high >> 2 & 1) << 1];
		unsigned const blue = levels[0][(low >> 1 & 1) | (high >> 1 & 1) << 1];
		unsigned const pen = (i >> 5 & 1) << 7 | (i >> 6 & 3) << 5 | (i & 7) << 2 | (i >> 3 & 3);
		hw.colors[pen] = red << 16 | green << 8 | blue;
	}
	for (unsigned set = 0; set < SETS; set++) {
		for (unsigned dot = 0; dot < 4; dot++) {
			hw.pens[0][set][dot] = (uint16_t) (set * 4 + dot);
			hw.pens[1][set][dot] = (uint16_t) (dot ? COLORS / 2 + set * 4 + dot : ARC_CLEAR);
		}
	}
}

static bool load(char* problem, size_t size) {
	const struct ArcSet* const set = arcGame.set;
	const struct ArcMemory *const program = arcMemory("maincpu"), *const behind = arcMemory("gfx1"), *const before = arcMemory("gfx2");
	const struct ArcMemory* const proms = arcMemory("proms");
	struct ArcLayout layout = { .width = 8, .height = 8, .planes = 2, .count = TILES, .step = 64, .plane = { TILES * 64, 0 } };
	for (unsigned i = 0; i < 8; i++) {
		layout.x[i] = 7 - i, layout.y[i] = 8 * i;
	}
	memset(&hw, 0, sizeof(hw));
	if (!program || program->size < 0x4000 || !proms || proms->size < 0x200) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", set->machine);
		return false;
	}
	if (!behind || !before || !arcTilesLoad(&hw.behind, behind, &layout) || !arcTilesLoad(&hw.before, before, &layout)) {
		unload();
		snprintf(problem, size, "Something of this set's picture (%s) is missing", set->machine);
		return false;
	}
	hw.isFlame = !strcmp(set->machine, "popflame"), hw.guarded = !strcmp(set->init, "popflame");
	hw.rom = program->data, hw.questions = strcmp(set->init, "trvmstr") ? NULL : arcMemory("user1");
	hw.in = arcPort("IN0"), hw.other = arcPort("IN0_COCKTAIL"), hw.switches = arcPort("DSW0"), hw.coins = arcPort("FAKE");
	colorsLoad(proms->data);
	phoenixSoundLoad(hw.isFlame ? CIRCUIT_POPFLAME : CIRCUIT_NAUGHTYB);

	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther;
	arcZ80Map(&bus, 0x0000, 0x3FFF, hw.rom, NULL);
	arcZ80Map(&bus, 0x4000, 0x7FFF, board.ram, board.ram);
	arcZ80Map(&bus, 0x8000, 0x87FF, board.before, board.before);
	arcZ80Map(&bus, 0x8800, 0x8FFF, board.behind, board.behind);
	arcZ80Map(&bus, 0x9800, 0x9FFF, board.scroll, board.scroll);

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) TICKS / FRAME, arcOutput.soundRate = SOUNDS * arcOutput.frameRate;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = (struct ArcWork) { board.ram, 0x800, 0x4000 };
	arcWatched[0] = arcWork;
	arcWatched[1] = (struct ArcWork) { board.before, MAP, 0x8000 };
	arcWatched[2] = (struct ArcWork) { board.behind, MAP, 0x8800 };
	arcWatched[3] = (struct ArcWork) { board.scroll, 1, 0x9800 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&notes);
	arcStreamPart(&noises);
	return true;
}

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	arcZ80Power(&board.cpu);
	tms36xxPower(&board.notes);
	phoenixSoundPower(&board.noises);
	arcStreamSet(&notes, wiring.clock * TMS36XX_RATE, arcOutput.soundRate, 0.6);
	arcStreamSet(&noises, PHOENIX_SOUND_RATE, arcOutput.soundRate, hw.isFlame ? 1.0 : 0.4);
	board.late = arcMameLike;              // (MAME's screens start at a blank that nobody is told of)
}

static void frame(void) {
	clocksSet();
	if (!board.late) {
		uint8_t const coin = *hw.coins & 1;
		board.cpu.nmi |= coin && !board.coin;
		board.coin = coin;
	}
	board.late = 0;
	int64_t const cycles = arcCycles(&board.clock, FRAME);
	arcZ80Run(&board.cpu, &bus, blankCycles(&board.clock, FRAME, 2 * TICKS));
	soundTo(FRAME);
	show();

	static int32_t sums[2 * SOUNDS];
	memset(sums, 0, sizeof(sums));
	arcStreamMix(&notes, sums, SOUNDS);
	arcStreamMix(&noises, sums, SOUNDS);
	arcSoundFinish(sums, SOUNDS);
	arcClockFrame(&board.clock, FRAME);
	tms36xxFrame(&board.notes, arcClockFrame(&board.noteClock, FRAME));
	phoenixSoundFrame(&board.noises, arcClockFrame(&board.noiseClock, FRAME));
	arcZ80Frame(&board.cpu, cycles);
}

static void mode(void) {
}

const struct ArcBoard naughtybBoard = { "Jaleco's board of 1982", load, unload, power, frame, mode };
