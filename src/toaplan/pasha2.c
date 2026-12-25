/* Copyright (c) Pierpaolo Prazzoli
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's misc/pasha2.cpp (BSD-3-Clause). */

// Dong Sung's board of 1998: an E1-16XT, two pictures of a byte a dot, one over the other and each twice, and two MSM6295s. Its music comes from an Atmel
// DREAM that an AT89C52 plays: nobody has worked out either's part, so there is none here, as there is none in MAME.

#include "pasha2.h"
#include "../e132.h"
#include "side.h"

#include <stdio.h>
#include <string.h>

enum {
	WIDTH = 384, HEIGHT = 240, ACROSS = 512, FRAMES = 60, TICKS = 12000000, FRAME = TICKS / FRAMES, CLOCK = 80000000,
	RAM = 0x200000, VARIABLES = 0x80000, WINDOW = 0x20000, PICTURE = 0x20000, BANK = 0x400000, BANKS = 6, COLORS = 0x200, SAMPLES = 0x40000,
};
enum { BACK_AT = 0x40000000, FRONT_AT = 0x40020000, REGISTERS_AT = 0x40060000, BANK_AT = 0x80000000, COLORS_AT = 0xE0000000 };

static struct {
	const uint8_t* banked;
	const uint32_t *coins, *switches, *inputs;
} hw;
static struct {
	struct E132 cpu;
	struct ArcClock clock;
	uint16_t color[COLORS];                  // two colors' lower bytes in a word, then, from the middle on, their upper ones
	uint8_t written, bank, late;             // which of the two pictures the program draws; the other is shown
	uint8_t samples[2];
	uint8_t spare[3];
} board;
static uint16_t ram[RAM / 2], back[2][PICTURE / 2], front[2][PICTURE / 2];
static struct E132Bus bus;

static uint32_t now(void) {
	return (uint32_t) arcTicks(&board.clock, e132Now());
}

static void pagesSet(void) {
	e132Map(&bus, BANK_AT, BANK_AT + (BANK - 1), hw.banked + (size_t) board.bank * BANK, NULL);
	e132Map(&bus, BACK_AT, BACK_AT + (PICTURE - 1), back[board.written], back[board.written]);
	e132Map(&bus, FRONT_AT, FRONT_AT + (PICTURE - 1), front[board.written], NULL);
}

// Where the program waits for the count of blanks. MAME sends its processor to sleep until the next one after each look, also after the one that saw the
// count it waited for, and so shows a picture for three blanks instead of two. For the comparison with it only
enum { BLANKS = 0x95744, WAITS = 0x8302 };

static uint16_t readOther(uint32_t address, uint16_t mask) {
	(void) mask;
	if (address < RAM) {
		int64_t const left = arcCycles(&board.clock, FRAME) - e132Now();
		if (address == BLANKS && e132Pc() == WAITS && left > 0) {
			e132Wait((unsigned) left);
		}
		return ram[address / 2];
	}
	return address - COLORS_AT < sizeof(board.color) ? board.color[(address - COLORS_AT) / 2] : 0;
}

static void writeOther(uint32_t address, uint16_t data, uint16_t mask) {
	if (address - FRONT_AT < PICTURE) {      // (a byte of FF leaves the dot as it is)
		uint16_t* const word = &front[board.written][(address - FRONT_AT) / 2];
		mask &= (uint16_t) ((data >> 8 == 0xFF ? 0 : 0xFF00) | ((data & 0xFF) == 0xFF ? 0 : 0xFF));
		*word = (uint16_t) ((*word & ~mask) | (data & mask));
	} else if (address - COLORS_AT < sizeof(board.color)) {
		uint16_t* const word = &board.color[(address - COLORS_AT) / 2];
		*word = (uint16_t) ((*word & ~mask) | (data & mask));
	} else if (address - REGISTERS_AT == 0x10000 || address - REGISTERS_AT == 0x14000) {
		board.written = address >> 14 & 1;
		pagesSet();
	}
}

static uint32_t in(uint32_t port) {
	switch (port) {
	case 0x10: e132Steady(); return *hw.coins;
	case 0x18: e132Steady(); return *hw.switches;
	case 0x20: e132Steady(); return *hw.inputs;
	case 0x38:
	case 0x39: return sideOkiRead(now(), port & 1);
	default: return 0;
	}
}

static void out(uint32_t port, uint32_t data) {
	unsigned const bank = data >> 12 & 15;
	switch (port) {
	case 0x30:
		if (data & 0x800 && bank >= 8 && bank < 8 + BANKS) {
			board.bank = (uint8_t) (bank - 8);
			pagesSet();
		}
		break;
	case 0x38:
	case 0x39: sideOkiWrite(now(), port & 1, (uint8_t) data); break;
	case 0x3A:
	case 0x3B:
		sideOkiTo(now(), port & 1);
		board.samples[port & 1] = data & 1;
		break;
	default: break;                          // 8: the lamps
	}
}

static uint32_t samplePlace(unsigned n, uint32_t at) {
	return board.samples[n] * SAMPLES + at;
}

static void taken(unsigned line) {
	e132Line(&board.cpu, line, false);
}

// --- The picture ---

static void draw(void) {
	if (arcPictureSkipped) {
		return;
	}
	uint32_t colors[COLORS];
	const uint16_t *const behind = back[!board.written], *const before = front[!board.written];
	for (unsigned i = 0; i < COLORS; i++) {
		unsigned const shift = i & 1 ? 0 : 8, w = (board.color[(COLORS + i) / 2] >> shift & 0xFF) << 8 | (board.color[i / 2] >> shift & 0xFF), red = w & 31, green = w >> 5 & 31, blue = w >> 10 & 31;
		colors[i] = (red << 3 | red >> 2) << 16 | (green << 3 | green >> 2) << 8 | (blue << 3 | blue >> 2);
	}
	for (unsigned y = 0; y < HEIGHT; y++) {
		for (unsigned x = 0; x < WIDTH; x++) {
			unsigned const at = (y * ACROSS + x) / 2, shift = x & 1 ? 0 : 8, dot = before[at] >> shift & 0xFF;
			arcPicture[y * WIDTH + x] = colors[dot ? dot : 0x100 | (behind[at] >> shift & 0xFF)];
		}
	}
}

// --- Loading ---

static void stateLoaded(void) {
	board.clock.hertz = (uint64_t) CLOCK * arcCpuPercent / 100, board.clock.base = TICKS, board.clock.rest %= TICKS;
	board.written &= 1, board.late &= 1, board.samples[0] &= 1, board.samples[1] &= 1, board.bank %= BANKS;
	e132Loaded(&board.cpu);
	sideLoaded();
	pagesSet();
}

static void unload(void) {
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	struct ArcMemory *const program = arcMemory("maincpu"), *const banked = arcMemory("bankeddata");
	struct Side const side = { .ticks = TICKS, .oki = { { "oki1", 1000000, true, 1.0 }, { "oki2", 1000000, true, 1.0 } }, .place = samplePlace };
	memset(&bus, 0, sizeof(bus));
	if (strcmp(arcGame.set->machine, "pasha2") || !program || program->size != 0x80000 || !banked || banked->size != (size_t) BANK * BANKS || !sideLoad(&side)) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	arcWordsToHost(program->data, program->size), arcWordsToHost(banked->data, banked->size);
	hw.banked = banked->data, hw.coins = arcPort("COINS"), hw.switches = arcPort("DSW"), hw.inputs = arcPort("INPUTS");
	bus.kind = E132_16X, bus.in = in, bus.out = out, bus.acknowledge = taken, bus.readOther = readOther, bus.writeOther = writeOther;
	e132Map(&bus, 0, RAM - 1, ram, ram);
	if (arcMameLike) {
		uint32_t const page = BLANKS & ~0xFFFFu;
		e132Map(&bus, page, page + 0xFFFF, NULL, ram + page / 2);
	}
	e132Map(&bus, 0u - program->size, UINT32_MAX, program->data, NULL);
	arcOutput.width = WIDTH, arcOutput.height = HEIGHT, arcOutput.frameRate = FRAMES, arcOutput.aspect = 4.0 / 3.0;

	arcWork = (struct ArcWork) { ARC_BIG(ram), sizeof(ram), 0 };
	arcWatched[0] = (struct ArcWork) { (uint8_t*) ram + VARIABLES, WINDOW, VARIABLES };
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.color, sizeof(board.color), COLORS_AT };
	arcStatePart(ram, sizeof(ram), NULL);
	arcStatePart(back, sizeof(back), NULL);
	arcStatePart(front, sizeof(front), NULL);
	arcStatePart(&board, sizeof(board), stateLoaded);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	memset(ram, 0, sizeof(ram)), memset(back, 0, sizeof(back)), memset(front, 0, sizeof(front));
	arcClockSet(&board.clock, (uint64_t) CLOCK * arcCpuPercent / 100, TICKS);
	pagesSet();
	sidePower();
	e132Power(&board.cpu, &bus);
	board.late = arcMameLike;                // (its screens start at a blank that nobody is told of)
}

static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	board.clock.hertz = (uint64_t) CLOCK * arcCpuPercent / 100;
	if (!board.late) {
		e132Line(&board.cpu, E132_INT1, true);
	}
	board.late = 0;
	e132Run(&board.cpu, &bus, arcCycles(&board.clock, FRAME));
	unsigned const n = sideFrame(FRAME, sums);
	draw();
	arcSoundFinish(sums, n);
	e132Frame(&board.cpu, arcClockFrame(&board.clock, FRAME));
}

static void mode(void) {
}

const struct ArcBoard pasha2Board = { "Dong Sung's board of 1998", load, unload, power, frame, mode };
