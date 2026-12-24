/* Copyright (c) Uki
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's upl/xxmissio.cpp (BSD-3-Clause). */

// UPL's board of 1986 for xxmissio: two Z80s with all of their RAM in common, two YM2203s whose ports have the switches and the scroll registers, a map
// that scrolls, another that doesn't, and 64 sprites. The picture has 512 dots a line; what tiles and sprites have goes 16 and 32 dots wide.

#include "xxmissio.h"
#include "../tiles.h"
#include "../ym2203.h"

#include <stdio.h>
#include <string.h>

enum {
	HERTZ = 12000000, CPU_TICKS = 4, CHIP_TICKS = 8,  // the crystal, whose ticks are the board's
	TICKS_FRAME = HERTZ / 60, TICKS_BLANK = HERTZ / 400, HALVES = 2,  // (60 Hz, the blank's 2.5 ms and the second Z80's two interrupts are guesses of MAME's)
	SLICES = 100,                    // how often the Z80s take turns in a frame
	WIDTH = 512, HEIGHT = 192, TOP = 32,
	WORK = 0x1000, VIDEO = 0x800, PALETTE = 0x300,
	CODE = 0x8000, CODE_2 = 0x4000, BANK = 0x4000, BANKS = 8,
	SAMPLE = SSG_SAMPLE / 2,
};
#define SOUND_RATE ((double) HERTZ / CHIP_TICKS / SAMPLE)
enum { BODY_PENS = 0, FRONT_PENS = 256, BACK_PENS = 512 };
enum { TO_FIRST = 0x04, TO_SECOND = 0x08, SECOND_DONE = 0x10, FIRST_DONE = 0x20, NO_BLANK = 0x02 };  // what the two Z80s tell each other, and themselves
enum Port { PLAYER1, PLAYER2, SWITCHES1, SWITCHES2, PORTS };

static struct {
	struct ArcZ80 cpu[2];
	struct ArcClock clock[2];
	struct Ym2203 opn[2];
	uint8_t work[2][WORK];
	uint8_t front[VIDEO], back[VIDEO], sprites[VIDEO], palette[PALETTE];
	uint8_t across, down, flip, status, bank;
	uint8_t late;
	uint8_t spare[2];
} board;
static struct {
	const uint32_t* port[PORTS];
	const uint8_t* banks;
	unsigned banked;                         // how many of the eight there are ROMs for
	struct ArcTiles frontTiles, backTiles, bodies;
	uint32_t colors[PALETTE];
	uint16_t pens[PALETTE / 16][16], clear[PALETTE / 16][16];
} hw;
static struct ArcZ80Bus bus[2];
static uint16_t dots[HEIGHT * WIDTH];
static struct ArcStream fm[2], tones[2];
static unsigned running;                 // which Z80

static uint64_t now(void) {
	return arcTicks(&board.clock[running], arcZ80Now());
}

// --- Drawing ---

static void colorWrite(unsigned at, uint8_t data) {  // blue, green, red, and two bits that are the lower ones of all three
	unsigned const low = data & 3;
	board.palette[at] = data;
	hw.colors[at] = ((data & 0x0C) | low) * 0x110000u | ((data >> 2 & 0x0C) | low) * 0x1100u | ((data >> 4 & 0x0C) | low) * 0x11u;
}

static struct ArcCell backCell(unsigned column, unsigned row) {
	unsigned const place = row * 32 + column, other = board.back[0x400 + place];
	return (struct ArcCell) { board.back[place] | (other & 0xC0) << 2, hw.pens[BACK_PENS / 16 + (other & 15)], false, false };
}

static struct ArcCell frontCell(unsigned column, unsigned row) {
	unsigned const place = row * 32 + column;
	return (struct ArcCell) { board.front[place], hw.clear[FRONT_PENS / 16 + (board.front[0x400 + place] & 7)], false, false };
}

static void draw(void) {
	bool const turned = board.flip;
	struct ArcCanvas c = { .dots = dots, .width = WIDTH, .height = HEIGHT };
	arcCanvasStart(&c, 0);
	arcMap(&c, &hw.backTiles, 32, 32, (board.across * 2u - (turned ? 12 : 2)) & 511, (board.down + TOP) & 255, turned, turned, backCell);
	for (unsigned at = 0; at < VIDEO; at += 32) {
		const uint8_t* const s = board.sprites + at;
		int const x = (turned ? 480 - 6 - s[1] * 2 : s[1] * 2 - 8) & 511, y = (turned ? 240 - s[2] : s[2]) - TOP;
		bool const flipX = !(s[3] & 0x10) == turned, flipY = !(s[3] & 0x20) == turned;
		unsigned const code = s[0] | (s[3] & 0x40u) << 2;
		arcDraw(&c, &hw.bodies, code, hw.clear[BODY_PENS / 16 + (s[3] & 7)], flipX, flipY, x, y);
		if (x > 480) {
			arcDraw(&c, &hw.bodies, code, hw.clear[BODY_PENS / 16 + (s[3] & 7)], flipX, flipY, x - 512, y);
		}
	}
	arcMap(&c, &hw.frontTiles, 32, 32, 0, TOP, turned, turned, frontCell);
	arcCanvasShow(&c, 0, 0, hw.colors);
}

// --- The YM2203s ---

static void chipsTo(int64_t clock) {
	for (unsigned i = 0; i < 2; i++) {
		ym2203To(&board.opn[i], clock, &fm[i], &tones[i]);
	}
}

static uint8_t chipRead(unsigned at) {
	int64_t const clock = (int64_t) (now() / CHIP_TICKS);
	struct Ym2203* const y = &board.opn[at >> 1];
	chipsTo(clock);
	uint8_t const data = ym2203Read(y, at & 1, clock);
	unsigned const port = y->address - 14u;
	// The first one's ports are the switches'.
	return at == 1 && port < 2 && !(y->psg.regs[7] >> (6 + port) & 1) ? (uint8_t) *hw.port[SWITCHES1 + port] : data;
}

static void chipWrite(unsigned at, uint8_t data) {
	int64_t const clock = (int64_t) (now() / CHIP_TICKS);
	const uint8_t* const r = board.opn[1].psg.regs;
	chipsTo(clock);
	ym2203Write(&board.opn[at >> 1], at & 1, data, clock);
	if (at == 3) {                       // (a pin of an input is high)
		board.across = r[7] & 0x40 ? r[14] : 0xFF, board.down = r[7] & 0x80 ? r[15] : 0xFF;
	}
}

// --- The Z80s' buses ---

// The second map's memory moves with its scroll register for the Z80s too.
static uint8_t* backPlace(uint16_t address) {
	return &board.back[(address & 0x7E0) | ((address + (board.across >> 3)) & 0x1F)];
}

static uint8_t readOther(uint16_t a) {
	if (a >> 11 == 0xC800 >> 11) {
		return *backPlace(a);
	}
	switch (a) {
	case 0x8000: case 0x8001: case 0x8002: case 0x8003: return chipRead(a & 3);
	case 0xA000: return (uint8_t) *hw.port[PLAYER1];
	case 0xA001: return (uint8_t) *hw.port[PLAYER2];
	case 0xA002: return (uint8_t) (board.status | (now() < TICKS_BLANK ? 0 : NO_BLANK));
	default: return a >= 0xD800 && a < 0xD800 + PALETTE ? board.palette[a - 0xD800] : 0;
	}
}

static void bankSet(void) {
	arcZ80Map(&bus[1], 0x4000, 0x7FFF, board.bank < hw.banked ? hw.banks + board.bank * BANK : NULL, NULL);
}

static void tell(uint8_t data) {
	unsigned const other = running ? 0 : 1;
	if (!data) {
		board.status |= running ? SECOND_DONE : FIRST_DONE;
	} else if (data == (running ? 0x80 : 0x40)) {
		board.status &= (uint8_t) ~(running ? TO_FIRST : TO_SECOND);
		board.cpu[other].irq = 1;
	} else if (data == (running ? 0x40 : 0x80)) {
		board.status |= running ? TO_SECOND : TO_FIRST;
	}
}

static void writeOther(uint16_t a, uint8_t data) {
	if (a >> 11 == 0xC800 >> 11) {
		*backPlace(a) = data;
	} else if (a >= 0xD800 && a < 0xD800 + PALETTE) {
		colorWrite(a - 0xD800, data);
	} else if (a >= 0x8000 && a < 0x8004) {
		chipWrite(a & 3, data);
	} else if (a == 0x8006 && running) {
		board.bank = data & (BANKS - 1);
		bankSet();
	} else if (a == 0xA002) {
		tell(data);
	} else if (a == 0xA003) {
		board.flip = data & 1;
	}
}

static uint8_t nothing(uint16_t port) {
	(void) port;
	return 0;
}

static void nowhere(uint16_t port, uint8_t data) {
	(void) port, (void) data;
}

static void taken(void) {
	board.cpu[running].irq = 0;
}

// --- Loading ---

static bool tilesLoad(void) {
	const struct ArcMemory *const first = arcMemory("chars_sprites"), *const second = arcMemory("tiles");
	if (!first || !second) {
		return false;
	}
	struct ArcLayout tile = { .width = 16, .height = 8, .planes = 4, .count = (uint32_t) first->size / 64, .step = 512, .plane = { 0, 1, 2, 3 } };
	struct ArcLayout body = { .width = 32, .height = 16, .planes = 4, .count = (uint32_t) first->size / 256, .step = 2048, .plane = { 0, 1, 2, 3 } };
	for (unsigned i = 0; i < 32; i++) {
		tile.x[i] = (i & 15) * 4, tile.y[i] = (i & 7) * 64;
		body.x[i] = i / 16 * 512 + i % 16 * 4, body.y[i] = (i & 15) / 8 * 1024 + i % 8 * 64;
	}
	struct ArcLayout back = tile;
	back.count = (uint32_t) second->size / 64;
	return arcTilesLoad(&hw.frontTiles, first, &tile) && arcTilesLoad(&hw.bodies, first, &body) && arcTilesLoad(&hw.backTiles, second, &back);
}

static void clocksSet(void) {
	for (unsigned i = 0; i < 2; i++) {
		board.clock[i].hertz = (uint64_t) (HERTZ / CPU_TICKS) * (i ? 100 : arcCpuPercent) / 100, board.clock[i].base = HERTZ;
	}
}

static void stateLoaded(void) {
	clocksSet();
	for (unsigned i = 0; i < 2; i++) {
		board.clock[i].rest %= HERTZ;
		arcZ80Loaded(&board.cpu[i]);
		ym2203Loaded(&board.opn[i]);
		arcStreamLoaded(&fm[i]), arcStreamLoaded(&tones[i]);
	}
	for (unsigned i = 0; i < PALETTE; i++) {
		colorWrite(i, board.palette[i]);
	}
	board.flip &= 1, board.late &= 1, board.bank &= BANKS - 1;
	bankSet();
}

static void unload(void) {
	arcTilesFree(&hw.frontTiles), arcTilesFree(&hw.backTiles), arcTilesFree(&hw.bodies);
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "P1", "P2", "DSW1", "DSW2" };
	const struct ArcMemory *const program = arcMemory("maincpu"), *const second = arcMemory("sub"), *const banks = arcMemory("bankedroms");
	memset(&hw, 0, sizeof(hw));
	if (strcmp(arcGame.set->machine, "xxmissio") || !program || program->size < CODE || !second || second->size < CODE_2 || !banks || banks->size < 6 * BANK
			|| !tilesLoad()) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	hw.banks = banks->data, hw.banked = (unsigned) banks->size / BANK;
	for (unsigned i = 0; i < PALETTE; i++) {
		hw.pens[i / 16][i % 16] = (uint16_t) i, hw.clear[i / 16][i % 16] = i % 16 ? (uint16_t) i : ARC_CLEAR;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}

	memset(bus, 0, sizeof(bus));
	arcZ80Map(&bus[0], 0x0000, CODE - 1, program->data, NULL);
	arcZ80Map(&bus[1], 0x0000, CODE_2 - 1, second->data, NULL);
	for (unsigned i = 0; i < 2; i++) {
		bus[i].readOther = readOther, bus[i].writeOther = writeOther, bus[i].in = nothing, bus[i].out = nowhere, bus[i].acknowledge = taken;
		arcZ80Map(&bus[i], 0xC000, 0xC7FF, board.front, board.front);
		arcZ80Map(&bus[i], 0xD000, 0xD7FF, board.sprites, board.sprites);
		arcZ80Map(&bus[i], 0xE000, 0xEFFF, board.work[i], board.work[i]);  // (what one has at E000 is at F000 for the other)
		arcZ80Map(&bus[i], 0xF000, 0xFFFF, board.work[1 - i], board.work[1 - i]);
	}

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) HERTZ / TICKS_FRAME, arcOutput.aspect = 4.0 / 3.0, arcOutput.soundRate = SOUND_RATE;
	arcWork = arcWatched[0] = (struct ArcWork) { board.work[0], WORK, 0xE000 };
	arcWatched[1] = (struct ArcWork) { board.work[1], WORK, 0xF000 };
	arcWatched[2] = (struct ArcWork) { board.back, VIDEO, 0xC800 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	for (unsigned i = 0; i < 2; i++) {
		arcStreamPart(&fm[i]), arcStreamPart(&tones[i]);
	}
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	for (unsigned i = 0; i < 2; i++) {
		arcZ80Power(&board.cpu[i]);
		board.cpu[i].event = INT64_MAX, board.cpu[i].vector = 0xFF;
		ym2203Power(&board.opn[i]);
		board.opn[i].ssg.sample = SAMPLE;
		arcStreamSet(&fm[i], (double) HERTZ / CHIP_TICKS / YM2203_FM, SOUND_RATE, 0.4);
		arcStreamSet(&tones[i], SOUND_RATE, SOUND_RATE, 0.15);
	}
	for (unsigned i = 0; i < PALETTE; i++) {
		colorWrite(i, 0);
	}
	bankSet();
	board.late = arcMameLike;        // (MAME's screens start at a blank that nobody is told of)
}

static void interrupt(unsigned which) {
	board.status &= (uint8_t) ~(which ? SECOND_DONE : FIRST_DONE);
	board.cpu[which].irq = 1;
}

// From one blank's start to the next
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	clocksSet();
	if (!board.late) {
		interrupt(0), interrupt(1);
	}
	board.late = 0;
	for (unsigned i = 1; i <= SLICES; i++) {
		for (running = 0; running < 2; running++) {
			arcZ80Run(&board.cpu[running], &bus[running], arcCycles(&board.clock[running], TICKS_FRAME / SLICES * i));
		}
		if (i == SLICES / HALVES) {
			interrupt(1);
		}
	}
	draw();
	chipsTo(TICKS_FRAME / CHIP_TICKS);

	unsigned const n = tones[0].count - 1;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	for (unsigned i = 0; i < 2; i++) {
		arcStreamMix(&fm[i], sums, n), arcStreamMix(&tones[i], sums, n);
		arcZ80Frame(&board.cpu[i], arcClockFrame(&board.clock[i], TICKS_FRAME));
		ym2203Frame(&board.opn[i], TICKS_FRAME / CHIP_TICKS);
	}
	arcSoundFinish(sums, n);
}

static void mode(void) {
}

const struct ArcBoard xxmissioBoard = { "UPL's board of 1986", load, unload, power, frame, mode };
