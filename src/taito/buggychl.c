/* Copyright (c) Ernesto Corvi, Nicola Salmoria
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's taito/buggychl.cpp (BSD-3-Clause). */

// Taito's driving board of 1984: characters whose dots are in RAM, a map of them that each line and each column scrolls by itself, for the
// road, one that stays, and 32 sprites of 64 lines, whose sizes tables in ROM make. Where nothing is drawn there can be a sky, brighter to
// one side. A 68705 guards it, and the sound is that of tones.h.

#include "buggychl.h"
#include "tones.h"
#include "../taitoguard.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
	BASE_HERTZ = 24000000, TICKS_FRAME = BASE_HERTZ / 60,  // (its authors' guess)
	CPU_HERTZ = 6000000, GUARD_HERTZ = 3000000 / 4,
	WIDTH = 256, TOP = 16, HEIGHT = 224, ROAD_WIDTH = 192,
	RAM = 0x1000, CHARACTERS = 0x2000, VIDEO = 0x800, PIECES = 0x1000, BANK = 0x2000, BANKS = 6, PIECE_LINES = 0x4000, TABLES = 0x4000,
	SPRITES = 0, COLORS = 0x80, ACROSS = 0x100, DOWN = 0x200, LISTS = 0x220,  // (what the program writes and can't read back)
	EMPTY = 0x20, WATCHDOG = 128,  // blanks
};
enum Port { SWITCH_1, SWITCH_2, SWITCH_3, IN0, IN1, WHEEL, PEDAL, PORTS };

static struct {
	struct ArcZ80 cpu;
	struct ArcClock clock, guardClock;
	struct Tones sound;
	struct TaitoGuard guard;
	uint8_t ram[RAM], characters[CHARACTERS], video[VIDEO];
	uint8_t pieces[2][PIECES];             // which characters make up the sprites
	uint8_t lists[LISTS];
	uint8_t other[0x20];
	uint8_t control, bank, half, across;   // half: of the sprites' pieces, that the program writes; across: the road, all of it
	uint8_t quiet, late;                   // blanks since the program last said that it runs
	uint8_t spare[2];
} board;
static struct {
	const uint32_t* port[PORTS];
	const uint8_t *program, *tables;
	uint8_t* dots;                         // the sprites', sixteen to a line of a piece
} hw;
static struct ArcZ80Bus bus;
static struct TaitoGuardWiring wiring;
static const struct TonesWiring tones = {
	.places = {
		{ 0x4800, 2, TONES_PSG, 0 }, { 0x4802, 2, TONES_PSG, 1 }, { 0x4810, 14, TONES_OKI, 0 }, { 0x4820, 1, TONES_ALL, 0 },
		{ 0x5000, 1, TONES_LATCH, 0 }, { 0x5001, 1, TONES_NMI_ON, 1 }, { 0x5002, 1, TONES_NMI_OFF, 0 }, { 0x5003, 1, TONES_ON, 0 },
	},
	.programEnd = 0x3FFF, .ram = 0x4000, .psgs = 2, .yamaha = true, .portLoud = true, .psgLoud = 0.5, .every = 32768,
};

static uint8_t input(enum Port n) {
	return (uint8_t) *hw.port[n];
}

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arcZ80Now());
}

static void guardTo(uint64_t ticks) {
	taitoGuardRun(arcCycles(&board.guardClock, ticks));
}

// --- The bus ---

static void bankSet(void) {
	arcZ80Map(&bus, 0xA000, 0xBFFF, hw.program + 0x10000 + (board.bank & 7) % BANKS * BANK, board.characters);
}

static void control(uint8_t data) {
	board.control = data;
	arcCoinLocks(3, data & 0x40 ? 0 : 3);
}

static uint8_t readOther(uint16_t at) {
	switch (at >> 8) {
	case 0xD4:
		guardTo(nowTicks());
		return (at & 3) == 0 ? taitoGuardRead() : (at & 3) == 1 ? (uint8_t) ((board.guard.toFull ? 0 : 1) | (board.guard.fromFull ? 2 : 0)) : 0;
	case 0xD6:
		switch (at & 0x1B) {
		case 0x00: case 0x01: case 0x02: case 0x03: return input(SWITCH_1 + (at & 3));
		case 0x08: return input(WHEEL);
		case 0x09: return (uint8_t) ((input(IN1) & 0x0F) | (input(PEDAL) & 0xF0));
		case 0x10:
			tonesTo(nowTicks());
			return tonesRead();
		case 0x11:
			tonesTo(nowTicks());
			return (uint8_t) ((board.sound.fromFull ? 1 : 0) | (board.sound.toFull ? 0 : 2));
		default: return 0;
		}
	case 0xD8: return at >= 0xD820 && at < 0xD840 ? board.other[at & 0x1F] : 0;
	default: return 0;
	}
}

static void writeOther(uint16_t at, uint8_t data) {
	switch (at >> 8) {
	case 0xD1:
		control(data);
		break;
	case 0xD2:
		board.bank = data & 7;
		bankSet();
		break;
	case 0xD3:
		if ((at & 7) == 0) {
			board.quiet = 0;
		} else if ((at & 7) == 3) {
			board.half = data >> 4 & 1;
			arcZ80Map(&bus, 0x9000, 0x9FFF, NULL, board.pieces[board.half]);
		}
		break;
	case 0xD4:
		if ((at & 3) == 0) {
			guardTo(nowTicks());
			taitoGuardWrite(data);
		}
		break;
	case 0xD5: case 0xD7:
		if (!(at & 0x80)) {
			board.lists[(at >> 8 == 0xD5 ? SPRITES : COLORS) + (at & 0x7F)] = data;
		}
		break;
	case 0xD6:
		if ((at & 0x1B) == 0x10) {
			tonesTo(nowTicks());
			tonesWrite(data);
		}
		break;
	case 0xD8:
		if (at >= 0xD820 && at < 0xD840) {
			board.other[at & 0x1F] = data;
		} else if (at >= 0xD840 && at < 0xD860) {
			board.lists[DOWN + (at & 0x1F)] = data;
		}
		break;
	case 0xDB:
		board.lists[ACROSS + (at & 0xFF)] = data;
		break;
	case 0xDC:
		board.across = at == 0xDC06 ? data : board.across;
		break;
	default:
		break;
	}
}

static uint8_t nothingIn(uint16_t port) {
	(void) port;
	return 0;
}

static void nothingOut(uint16_t port, uint8_t data) {
	(void) port, (void) data;
}

static void acknowledge(void) {
	board.cpu.irq = 0;
}

// --- The picture ---

static uint8_t picture[256][WIDTH];  // colors, of the board's 64

static void sprites(bool turnX, bool turnY) {  // the last in the list is in front
	unsigned const color = board.control & 0x10 ? 0x10 : 0x30;
	for (const uint8_t* s = board.lists + SPRITES; s < board.lists + SPRITES + 0x80; s += 4) {
		int const x = s[3] - ((s[2] & 0x80) << 1), y = 192 - s[0] + ((s[1] & 0x80) << 1);
		unsigned const size = s[1] & 0x3F, flip = s[1] >> 6 & 1;
		const uint8_t *const tall = hw.tables + (size << 6), *const wide = hw.tables + 0x2000 + (size << 3);
		const uint8_t* const pieces = board.pieces[s[2] >> 6 & 1] + ((s[2] & 0x3F) << 6);
		for (int j = 0; j < 64; j++) {
			int const line = turnY ? 255 - y - j : y + j;
			if (line < TOP || line >= TOP + HEIGHT) {
				continue;
			}
			unsigned const row = tall[j] & 7, first = (tall[j] & 0x38) ^ (flip ? 0x38 : 0);
			int to = 0;
			for (unsigned n = 0; n < 4; n++) {
				const uint8_t* const piece = pieces + first + 2 * n;
				unsigned const code = (piece[0] | (piece[1] & 7u) << 8) * 8 + ((piece[1] >> 7) ^ flip ? row ^ 7 : row);
				const uint8_t* const dots = hw.dots + code * 16;
				for (unsigned i = 0; i < 16; i++) {
					int const at = turnX ? 255 - x - to : x + to;
					if (dots[i] && at >= 0 && at < WIDTH) {
						picture[line][at] = (uint8_t) (color + dots[i]);
					}
					to += wide[7 - (2 * n + i / 8)] >> (i & 7) & 1;
				}
			}
		}
	}
}

static void show(void) {
	if (arcPictureSkipped) {
		return;
	}
	bool const turnX = board.control & 2, turnY = board.control & 1, narrow = board.control & 4, sky = board.control & 8;
	uint8_t dots[256][8][8];
	for (unsigned c = 0; c < 256; c++) {
		for (unsigned y = 0; y < 8; y++) {
			const uint8_t* const from = board.characters + c * 8 + y;
			for (unsigned x = 0; x < 8; x++) {
				dots[c][y][x] = (uint8_t) ((from[0x1800] >> x & 1) << 3 | (from[0x1000] >> x & 1) << 2 | (from[0x800] >> x & 1) << 1 | (from[0] >> x & 1));
			}
		}
	}
	unsigned const left = narrow && turnX ? WIDTH - ROAD_WIDTH : 0, right = narrow && !turnX ? ROAD_WIDTH : WIDTH;
	for (unsigned y = TOP; y < TOP + HEIGHT; y++) {
		memset(picture[y], EMPTY, WIDTH);
		for (unsigned x = left; x < right; x++) {
			unsigned const from = (x + board.lists[ACROSS + y] + board.across - 0x12) & 255, down = (y + board.lists[DOWN + (from >> 3)]) & 255;
			unsigned const column = turnX ? 255 - from : from, row = turnY ? 255 - down : down;
			picture[y][x] = EMPTY | dots[board.video[0x400 + (row >> 3) * 32 + (column >> 3)]][row & 7][column & 7];
		}
	}
	sprites(turnX, turnY);

	uint32_t colors[64];
	for (unsigned i = 0; i < 64; i++) {
		const uint8_t* const c = board.lists + COLORS + 2 * i;
		colors[i] = (c[0] & 15u) * 0x110000 | (c[1] >> 4) * 0x1100u | (c[1] & 15u) * 0x11;
	}
	for (unsigned y = TOP; y < TOP + HEIGHT; y++) {
		unsigned const row = turnY ? 255 - y : y;
		uint32_t* const to = arcPicture + (y - TOP) * WIDTH;
		int const start = (int) (colors[EMPTY] >> 8 & 255) + 0x200 - (int8_t) board.lists[ACROSS + y] - (int8_t) board.across;
		for (unsigned x = 0; x < WIDTH; x++) {
			unsigned const column = turnX ? 255 - x : x;
			uint8_t const dot = dots[board.video[(row >> 3) * 32 + (column >> 3)]][row & 7][column & 7], shown = dot ? dot : picture[y][x];
			to[x] = colors[shown];
			if (sky && shown == EMPTY) {
				int const green = (start - (int) x) / 2;
				to[x] = (to[x] & 0xFF0000) | (uint32_t) (green < 0 ? 0 : green > 255 ? 255 : green) << 8 | 0xFF;
			}
		}
	}
}

// --- The board ---

static void clocksSet(void) {
	arcClockSet(&board.clock, CPU_HERTZ, BASE_HERTZ);
	arcClockSet(&board.guardClock, GUARD_HERTZ, BASE_HERTZ);
}

static void stateLoaded(void) {
	uint64_t const rests[2] = { board.clock.rest, board.guardClock.rest };
	clocksSet();
	board.clock.rest = rests[0] % BASE_HERTZ, board.guardClock.rest = rests[1] % BASE_HERTZ;
	arcZ80Loaded(&board.cpu);
	tonesLoaded();
	taitoGuardLoaded();
	board.bank &= 7, board.half &= 1, board.late &= 1;
	bankSet();
	arcZ80Map(&bus, 0x9000, 0x9FFF, NULL, board.pieces[board.half]);
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "DSW1", "DSW2", "DSW3", "IN0", "IN1", "WHEEL", "PEDAL" };
	const struct ArcMemory *const program = arcMemory("maincpu"), *const sound = arcMemory("audiocpu"), *const guard = arcMemory("bmcu:mcu");
	const struct ArcMemory *const pieces = arcMemory("sprites"), *const tables = arcMemory("sprite_zoom_table");
	memset(&hw, 0, sizeof(hw));
	if (!program || program->size < 0x10000 + BANKS * BANK || !sound || sound->size < 0x10000 || !guard || guard->size < 0x800
			|| !pieces || pieces->size != 8 * PIECE_LINES || !tables || tables->size < TABLES) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	hw.program = program->data, hw.tables = tables->data;
	hw.dots = malloc(PIECE_LINES * 16);
	if (!hw.dots) {
		snprintf(problem, size, "Out of memory");
		return false;
	}
	for (size_t i = 0; i < PIECE_LINES * 16; i++) {  // (the first eight dots of a line are in the second ROM of a pair)
		size_t const at = i / 16 + (i & 8 ? 0 : PIECE_LINES);
		unsigned dot = 0;
		for (unsigned p = 4; p--;) {
			dot = dot << 1 | (pieces->data[p * 2 * PIECE_LINES + at] >> (i & 7) & 1);
		}
		hw.dots[i] = (uint8_t) dot;
	}

	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.in = nothingIn, bus.out = nothingOut, bus.acknowledge = acknowledge;
	arcZ80Map(&bus, 0x0000, 0x7FFF, program->data, NULL);
	arcZ80Map(&bus, 0x8000, 0x8FFF, board.ram, board.ram);
	arcZ80Map(&bus, 0xC800, 0xCFFF, board.video, board.video);
	wiring = (struct TaitoGuardWiring) { .program = guard->data };
	taitoGuardWire(&board.guard, &wiring);
	tonesWire(&board.sound, &tones, sound->data, BASE_HERTZ);

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) BASE_HERTZ / TICKS_FRAME;
	arcOutput.soundRate = TONES_RATE;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { board.ram, sizeof(board.ram), 0x8000 };
	arcWatched[1] = (struct ArcWork) { board.characters, sizeof(board.characters), 0xA000 };
	arcWatched[2] = (struct ArcWork) { board.video, sizeof(board.video), 0xC800 };
	arcWatched[3] = (struct ArcWork) { board.lists, sizeof(board.lists), 0xD500 };
	arcWatched[4] = (struct ArcWork) { board.pieces[0], sizeof(board.pieces), 0x9000 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	return true;
}

static void unload(void) {
	free(hw.dots);
	memset(&hw, 0, sizeof(hw));
}

// Its reset button's part: the watchdog's too
static void reset(void) {
	arcZ80Reset(&board.cpu);
	board.cpu.irq = 0, board.quiet = 0;
	tonesPower();
	taitoGuardPower();
}

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	arcZ80Power(&board.cpu);
	bankSet();
	arcZ80Map(&bus, 0x9000, 0x9FFF, NULL, board.pieces[0]);
	reset();
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

// From one blank's start to the next
static void frame(void) {
	if (!board.late) {
		if (++board.quiet >= WATCHDOG) {
			reset();
		}
		board.cpu.irq = 1;
	}
	board.late = 0;
	board.cpu.vector = 0xFF;
	arcZ80Run(&board.cpu, &bus, arcCycles(&board.clock, TICKS_FRAME));
	guardTo(TICKS_FRAME);
	static int32_t sums[2 * ARC_SOUND_MAX];
	arcSoundFinish(sums, tonesFrame(TICKS_FRAME, sums));
	show();
	arcZ80Frame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
	board.guard.cpu.clock -= arcClockFrame(&board.guardClock, TICKS_FRAME);
}

static void mode(void) {
}

const struct ArcBoard buggychlBoard = { "Taito's driving board of 1984", load, unload, power, frame, mode };
