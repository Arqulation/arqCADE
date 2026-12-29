/* Copyright (c) Luca Elia
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's kaneko/sandscrp.cpp (BSD-3-Clause). */

// FACE's board Z03VA-001 of 1992 with Kaneko's chips: a VIEW2 for two maps of tiles, a Pandora for the sprites, which are between the tiles of lower and of
// higher priority, and a CALC1. Beside the 68000 is a Z80 with an MSM6295 and a YM2203, whose ports the switches are on.

#include "sandscrp.h"
#include "calc.h"
#include "dog.h"
#include "pandora.h"
#include "side.h"
#include "view2.h"
#include "../simd.h"

#include <stdio.h>
#include <string.h>

enum {
	WIDTH = 256, HEIGHT = 224, TOP = 16,
	LINES = 256, LINE = 1000, HERTZ = 60 * LINES * LINE,     // (nobody has measured its picture: 60 a second is a guess)
	CLOCK = 12000000, SOUND_CLOCK = 4000000, VOICE_CLOCK = 2000000,
	RAM = 0x8000, COLORS = 0x800, BANK = 0x4000,
	IN_FRONT = 8,                                            // the first of view2Line's depths that is before the sprites
};
enum { SPRITES_DONE = 1 << 3, BLANK = 1 << 5 };              // what asks for the interrupt (and bit 4, which nobody has seen used)

static struct {
	const uint32_t *inputs[4], *switches[2];
	const uint8_t* soundRom;
	struct View2Wiring maps;
	struct ArcTiles sprites;
	struct PandoraWiring pandora;
} hw;
static struct {
	struct Arc68k m68;
	struct ArcClock clock;
	struct Dog dog;
	uint16_t ram[RAM], color[COLORS];
	uint8_t causes;
	uint8_t full[2];                                         // the latches to the Z80 and from it, or so either processor has said
	uint8_t bank;                                            // of the Z80's ROM
	uint8_t late;
	uint8_t spare[3];
} board;
static struct View2 maps;
static struct Pandora pandora;
static struct Calc calc;
static struct Arc68kBus bus;

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arc68kNow());
}

// --- The 68000's bus ---

static void causesSet(uint8_t causes) {
	board.causes = causes;
	arc68kIrq(&board.m68, causes ? 1 : 0);
}

static uint16_t readOther(uint32_t address, uint16_t mask) {
	unsigned const at = (address & 0xFFFF) >> 1;
	(void) mask;
	switch (address >> 16) {
	case 0x20: return at < 0x10 ? calcRead(&calc, CALC1, at) : 0;
	case 0x30: return at < VIEW2_REGISTERS ? maps.registers[at] : 0;
	case 0x50: return at < PANDORA_LIST ? pandora.list[at] * 0x101 : 0;  // (its program tests for the byte in both halves)
	case 0x80: return at ? 0 : board.causes;
	case 0xB0: return at < 4 ? (uint16_t) *hw.inputs[at] : 0;
	case 0xE0:
		if (!at) {
			uint8_t const answer = sideAnswered(nowTicks());
			board.full[1] = 0;
			return answer;
		}
		return 0;
	case 0xE4:
		sideTo(nowTicks());
		return at ? 0 : (uint16_t) (board.full[0] << 7 | board.full[1] << 6);
	case 0xEC:
		if (!at) {
			dogHears(&board.dog, nowTicks(), HERTZ);
		}
		return 0;
	default: return 0;
	}
}

static void writeOther(uint32_t address, uint16_t data, uint16_t mask) {
	unsigned const at = (address & 0xFFFF) >> 1;
	bool const low = mask & 0x00FF;
	switch (address >> 16) {
	case 0x10:
		if (low && !at) {
			causesSet((uint8_t) (board.causes & ~data));
		}
		break;
	case 0x20:
		if (at < 0x10) {
			calcWrite(&calc, CALC1, at, data);
		}
		break;
	case 0x30:
		if (at < VIEW2_REGISTERS) {
			maps.registers[at] = (uint16_t) ((maps.registers[at] & ~mask) | (data & mask));
		}
		break;
	case 0x50:
		if (at < PANDORA_LIST) {
			pandora.list[at] = (uint8_t) (low ? data : data >> 8);
		}
		break;
	case 0xE0:
		if (low && !at) {
			sideCommand(nowTicks(), (uint8_t) data);
			board.full[0] = 1;
		}
		break;
	case 0xE4:
		if (low && !at) {
			sideTo(nowTicks());
			board.full[0] = data >> 7 & 1, board.full[1] = data >> 6 & 1;
		}
		break;
	default: break;
	}
}

// --- The Z80's ---

static void bankSet(void) {
	arcZ80Map(&sideBus, 0x8000, 0xBFFF, hw.soundRom + board.bank * BANK, NULL);
}

static uint8_t switchesIn(unsigned n, unsigned port) {
	(void) n;
	return (uint8_t) *hw.switches[port];
}

static uint8_t soundIn(uint16_t port) {
	switch (port & 0xFF) {
	case 0x02: case 0x03: return sideChipRead(sideNow(), 0, port & 1);
	case 0x07: board.full[0] = 0; return sideTake();
	case 0x08: return (uint8_t) (board.full[1] << 7 | board.full[0] << 6);
	default: return 0;
	}
}

static void soundOut(uint16_t port, uint8_t data) {
	switch (port & 0xFF) {
	case 0x00: board.bank = data & 7; bankSet(); break;
	case 0x02: case 0x03: sideChipWrite(sideNow(), 0, port & 1, data); break;
	case 0x04: sideOkiWrite(sideNow(), 0, data); break;
	case 0x06: sideAnswer(data); board.full[1] = 1; break;
	default: break;
	}
}

// --- The picture ---

static uint32_t colorOf(uint16_t x) {
	unsigned const green = x >> 10 & 31, red = x >> 5 & 31, blue = x & 31;
	return (red << 3 | red >> 2) << 16 | (green << 3 | green >> 2) << 8 | (blue << 3 | blue >> 2);
}

static void show(void) {
	if (arcPictureSkipped) {
		return;
	}
	for (int y = 0; y < HEIGHT; y++) {
		uint16_t dots[WIDTH] = { 0 };
		uint8_t front[WIDTH] = { 0 };
		const uint8_t* const sprite = pandora.dots[pandora.seen] + (y + TOP) * PANDORA_SIDE;
		uint32_t* const out = arcPicture + y * WIDTH;
		view2Line(&maps, &hw.maps, y, WIDTH, dots, front);
		uint16_t words[WIDTH];
		for (int x = 0; x < WIDTH; x += 8) {
			Dots const own = dotsWide(sprite + x), above = (Dots) (own != 0) & (Dots) (dotsWide(front + x) < IN_FRONT);
			dotsStore(words + x, dotsPick(above, own, dotsLoad(dots + x)) & (COLORS - 1));
		}
		for (int x = 0; x < WIDTH; x++) {
			words[x] = board.color[words[x]];
		}
		for (int x = 0; x < WIDTH; x++) {
			out[x] = colorOf(words[x]);
		}
	}
}

// --- Loading ---

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) CLOCK * arcCpuPercent / 100, board.clock.base = HERTZ;
}

static void stateLoaded(void) {
	arc68kLoaded(&board.m68);
	board.clock.rest %= HERTZ;
	clocksSet();
	dogLoaded(&board.dog, HERTZ);
	board.late &= 1, board.bank &= 7, board.full[0] &= 1, board.full[1] &= 1;
	pandoraLoaded(&pandora);
	sideLoaded();
	bankSet();
}

static bool partsLoad(void) {
	static const struct Side with = { .ticks = HERTZ, .hertz = SOUND_CLOCK, .latch = SIDE_NMI, .chip = SIDE_2203, .chips = 1, .asks = true, .chipHertz = SOUND_CLOCK,
		.gain = 0.5, .psgGain = 0.5, .oki = { { "oki", VOICE_CLOCK, true, 0.5 } }, .pins = switchesIn };
	struct ArcMemory* const rom = arcMemory("maincpu");
	const struct ArcMemory* const sound = arcMemory("audiocpu");
	hw.maps = (struct View2Wiring) { .colors = 0x400, .right = 0x5B, .down = TOP, .turnedDown = 32, .chips = 1 };
	hw.pandora = (struct PandoraWiring) { .tiles = &hw.sprites };
	if (!rom || rom->size < 0x80000 || !sound || sound->size < 8 * BANK || !view2Load(&hw.maps, "view2") || !pandoraTiles(&hw.sprites, "sprites", false) ||
		!sideLoad(&with)) {
		return false;
	}
	arcWordsToHost(rom->data, rom->size);
	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther;
	arc68kMap(&bus, 0x000000, 0x07FFFF, rom->data, NULL);
	arc68kMap(&bus, 0x400000, 0x403FFF, maps.memory, maps.memory);
	arc68kMap(&bus, 0x600000, 0x600FFF, board.color, board.color);
	arc68kMap(&bus, 0x700000, 0x70FFFF, board.ram, board.ram);
	hw.soundRom = sound->data;
	arcZ80Map(&sideBus, 0x0000, 0x7FFF, hw.soundRom, NULL);
	arcZ80Map(&sideBus, 0xC000, 0xDFFF, sideRam, sideRam);
	sideBus.in = soundIn, sideBus.out = soundOut;
	return true;
}

static void unload(void) {
	arcTilesFree(&hw.maps.tiles);
	arcTilesFree(&hw.sprites);
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	static const char *const inputs[4] = { "P1", "P2", "SYSTEM", "UNK" }, *const switches[2] = { "DSW1", "DSW2" };
	memset(&hw, 0, sizeof(hw));
	if (strcmp(arcGame.set->machine, "sandscrp") || !partsLoad()) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	for (unsigned i = 0; i < 4; i++) {
		hw.inputs[i] = arcPort(inputs[i]);
		if (i < 2) {
			hw.switches[i] = arcPort(switches[i]);
		}
	}
	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) HERTZ / LINE / LINES;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = (struct ArcWork) { ARC_BIG(board.ram), sizeof(board.ram), 0x700000 };
	arcWatched[0] = arcWork;
	arcWatched[1] = (struct ArcWork) { (uint8_t*) maps.memory, sizeof(maps.memory), 0x400000 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) board.color, sizeof(board.color), 0x600000 };
	arcWatched[3] = (struct ArcWork) { pandora.list, sizeof(pandora.list), 0 };
	arcStatePart(&maps, sizeof(maps), NULL);
	arcStatePart(&pandora, sizeof(pandora), NULL);
	arcStatePart(&calc, sizeof(calc), NULL);
	arcStatePart(&board, sizeof(board), stateLoaded);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	memset(&maps, 0, sizeof(maps));
	clocksSet();
	pandoraPower(&pandora);
	calcPower(&calc);
	sidePower();
	bankSet();
	arc68kPower(&board.m68, &bus);
	dogPower(&board.dog, true, HERTZ);
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

static void runTo(uint32_t ticks) {
	for (int64_t at = board.dog.bites; at <= ticks; at = board.dog.bites) {
		arc68kRun(&board.m68, &bus, arcCycles(&board.clock, (uint64_t) at));
		if (board.dog.bites == at) {  // the program hasn't been heard on the way
			sideReset((uint64_t) at);
			pandoraPower(&pandora);
			arc68kReset(&board.m68, &bus);
			dogHears(&board.dog, (uint64_t) at, HERTZ);
		}
	}
	arc68kRun(&board.m68, &bus, arcCycles(&board.clock, ticks));
}

// From one blank's start to the next
static void frame(void) {
	enum { END = LINES * LINE };
	static int32_t sums[2 * ARC_SOUND_MAX];
	clocksSet();
	if (!board.late) {
		pandoraBlank(&pandora, &hw.pandora);
		causesSet(board.causes | SPRITES_DONE | BLANK);
	}
	board.late = 0;
	runTo(END);
	unsigned const n = sideFrame(END, sums);
	show();
	arcSoundFinish(sums, n);
	arc68kFrame(&board.m68, arcClockFrame(&board.clock, END));
	dogFrame(&board.dog, END);
}

static void mode(void) {
}

const struct ArcBoard sandscrpBoard = { "FACE's Z03VA-001 with Kaneko's chips", load, unload, power, frame, mode };
