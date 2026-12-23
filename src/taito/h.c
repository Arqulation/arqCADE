/* Copyright (c) Yochizo
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's taito/taito_h.cpp and taito/taito_h_v.cpp (BSD-3-Clause). */

// Taito's H System: a 68000, Taito's sound with a YM2610, and a TC0080VCO, which draws all of the picture.

#include "h.h"
#include "taitosound.h"
#include "tc0080vco.h"

#include <stdio.h>
#include <string.h>

enum {
	BASE_HERTZ = 24000000, MAIN_HERTZ = 12000000, FRAMES_SECOND = 60, TICKS_FRAME = BASE_HERTZ / FRAMES_SECOND,
	RAM = 0x10000, COLORS = 0x400, AREAS = 8, TURNS = 100, BALLS = 4,
};
enum Kind { END, WORK, IO, IO_PAIR, SOUND, PICTURE, PALETTE };
struct Place {
	uint8_t kind;
	uint32_t first, last;
};
enum Port { DSWA, DSWB, IN0, IN1, IN2, PORTS };
struct Machine {
	const char* name;
	uint8_t level;                // the blank's interrupt
	enum { LOOK_PLAIN, LOOK_SPLIT, LOOK_MARKED } look;  // which sprites are behind the second background: none, the last of the list, or by a bit
	bool balls;                   // trackballs on the I/O chip
	uint16_t left, top, width, height;
	struct Place places[AREAS];
};
#define PLACES_ALL { WORK, 0x100000, 0x10FFFF }, { WORK, 0x110000, 0x11FFFF }, { PICTURE, 0x400000, 0x420FFF }, { PALETTE, 0x500800, 0x500FFF }
static const struct Machine machines[] = {
	{ "syvalion", 2, LOOK_PLAIN, true, 0, 48, 512, 400, { PLACES_ALL, { IO_PAIR, 0x200000, 0x200003 }, { SOUND, 0x300000, 0x300003 } } },
	{ "recordbr", 2, LOOK_SPLIT, false, 16, 32, 320, 240, { PLACES_ALL, { IO_PAIR, 0x200000, 0x200003 }, { SOUND, 0x300000, 0x300003 } } },
	{ "tetristh", 2, LOOK_SPLIT, false, 16, 32, 320, 240, { PLACES_ALL, { IO_PAIR, 0x300000, 0x300003 }, { SOUND, 0x200000, 0x200003 } } },
	{ "dleague", 1, LOOK_MARKED, false, 16, 32, 320, 240, { PLACES_ALL, { IO, 0x200000, 0x20000F }, { SOUND, 0x300000, 0x300003 } } },
};

static struct {
	struct Arc68k cpu;
	struct ArcClock clock;
	uint16_t ram[RAM / 2];
	uint16_t picture[TC0080_RAM / 2];
	uint16_t color[COLORS];
	uint8_t ball[BALLS], was[BALLS];  // how far each has turned since the last picture, and its count then
	uint8_t asks, late;
	uint8_t coins, ioPort;
	uint8_t spare[4];
} board;
static struct {
	const struct Machine* machine;
	const uint32_t* port[PORTS];
	const uint32_t* ball[BALLS];
	struct Tc0080Rom rom;
} hw;
static struct Arc68kBus bus;

// --- The 68000's bus ---

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arc68kNow());
}

static void interrupts(void) {
	arc68kIrq(&board.cpu, board.asks ? hw.machine->level : 0);
}

static void acknowledge(int level) {
	(void) level;
	board.asks = 0;
	interrupts();
}

static uint8_t ioRead(unsigned n) {
	if (hw.machine->balls && n >= 8 && n < 16) {
		uint8_t const turned = board.ball[(n - 8) >> 1];
		return n & 1 ? (turned & 0x80 ? 0xFF : 0) : turned;
	}
	return n < 4 ? (uint8_t) *hw.port[DSWA + n] : n == 4 ? board.coins : n == 7 ? (uint8_t) *hw.port[IN2] : 0xFF;
}

static void ioWrite(unsigned n, uint8_t data) {
	if (n == 4) {
		board.coins = data;
		arcCoinLocks(3, ~data);  // (and two coin counters)
	}
}

static const struct Place* placeAt(uint32_t address) {
	for (const struct Place* p = hw.machine->places; p->kind != END; p++) {
		if (address >= p->first && address <= p->last) {
			return p;
		}
	}
	return NULL;
}

static uint16_t readOther(uint32_t address, uint16_t mask) {
	const struct Place* const p = placeAt(address);
	unsigned const n = p ? (address - p->first) >> 1 : 0;
	switch (p ? p->kind : END) {
	case PALETTE:
		return board.color[n];
	case SOUND:
		if (n == 1 && (mask & 0xFF)) {
			taitoSoundTo(nowTicks());
			return taitoSoundRead();
		}
		return 0;
	case IO:
		return mask & 0xFF ? ioRead(n) : 0;
	case IO_PAIR:
		return !(mask & 0xFF) ? 0 : n ? board.ioPort : ioRead(board.ioPort);
	default:
		return 0;
	}
}

static void writeOther(uint32_t address, uint16_t data, uint16_t mask) {
	const struct Place* const p = placeAt(address);
	unsigned const n = p ? (address - p->first) >> 1 : 0;
	if (p && p->kind == PALETTE) {
		board.color[n] = (uint16_t) ((board.color[n] & ~mask) | (data & mask));
	} else if (!p || !(mask & 0xFF)) {
		return;
	} else if (p->kind == SOUND) {
		taitoSoundTo(nowTicks());
		if (n == 0) {
			taitoSoundPort((uint8_t) data);
		} else {
			taitoSoundWrite((uint8_t) data);
		}
	} else if (p->kind == IO) {
		ioWrite(n, (uint8_t) data);
	} else if (p->kind == IO_PAIR && n) {
		board.ioPort = (uint8_t) data;
	} else if (p->kind == IO_PAIR) {
		ioWrite(board.ioPort, (uint8_t) data);
	}
}

// --- Loading ---

static void stateLoaded(void) {
	arc68kLoaded(&board.cpu);
	board.clock.hertz = MAIN_HERTZ, board.clock.base = BASE_HERTZ, board.clock.rest %= BASE_HERTZ;
	taitoSoundLoaded();
	board.late &= 1, board.asks &= 1;
	interrupts();
}

static bool load(char* problem, size_t size) {
	const struct ArcSet* const set = arcGame.set;
	struct ArcMemory* const program = arcMemory("maincpu");
	const struct ArcMemory* const sound = arcMemory("audiocpu");
	const struct ArcMemory* const a = arcMemory("ymsnd:adpcma");
	const struct ArcMemory* const b = arcMemory("ymsnd:adpcmb");
	struct ArcMemory* const tiles = arcMemory("tc0080vco");
	memset(&hw, 0, sizeof(hw));
	for (size_t i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		hw.machine = !strcmp(set->machine, machines[i].name) ? &machines[i] : hw.machine;
	}
	if (!hw.machine || !program || !tiles || tiles->size < 128 || !sound || sound->size < 0x10000 || !a) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", set->machine);
		return false;
	}
	const struct Machine* const m = hw.machine;
	static const char* const tags[PORTS] = { "DSWA", "DSWB", "IN0", "IN1", "IN2" };
	static const char* const balls[BALLS] = { "P2Y", "P2X", "P1Y", "P1X" };
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	for (unsigned i = 0; i < BALLS; i++) {
		hw.ball[i] = arcPort(balls[i]);
	}
	tc0080RomSet(&hw.rom, tiles->data, (uint32_t) tiles->size);
	hw.rom.left = m->left, hw.rom.right = (uint16_t) (m->left + m->width), hw.rom.top = m->top, hw.rom.bottom = (uint16_t) (m->top + m->height);
	struct TaitoSoundRom const rom = { .kind = TAITO_2610, .program = sound->data, .programSize = (uint32_t) sound->size, .banks = 4, .z80Hertz = 4000000, .fmHertz = 8000000,
		.fmGain = 1.0, .psgGain = 0.75 * 2 / 3,  // (a PSG channel's most is half the whole here, and a third on MAME)
		.samples = { .a = a->data, .b = b ? b->data : a->data, .aSize = (uint32_t) a->size, .bSize = (uint32_t) (b ? b->size : a->size) } };
	arcOutput.soundRate = taitoSoundRate(&rom);
	taitoSoundLoad(&rom, BASE_HERTZ);

	arcWordsToHost(program->data, program->size);
	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.acknowledge = acknowledge;
	arc68kMap(&bus, 0, (uint32_t) program->size - 1, program->data, NULL);
	for (const struct Place* p = m->places; p->kind != END; p++) {
		if (p->kind == WORK || p->kind == PICTURE) {
			uint16_t* const memory = p->kind == WORK ? board.ram : board.picture;
			arc68kMap(&bus, p->first, p->last, memory, memory);
		}
	}
	arcOutput.width = m->width, arcOutput.height = m->height;
	arcOutput.frameRate = FRAMES_SECOND;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = (struct ArcWork) { (uint8_t*) board.ram, sizeof(board.ram), 0x100000 };
	arcWatched[0] = (struct ArcWork) { (uint8_t*) board.ram, 0x4000, 0x100000 };
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.picture, 0x20000, 0x400000 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) board.color, sizeof(board.color), 0x500800 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) board.picture + TC0080_SPRITES, 0x800, 0x400000 + TC0080_SPRITES };
	arcStatePart(&board, sizeof(board), stateLoaded);
	return true;
}

static void unload(void) {
	memset(&hw, 0, sizeof(hw));
}

static void clockSet(void) {
	board.clock.hertz = (uint64_t) MAIN_HERTZ * arcCpuPercent / 100, board.clock.base = BASE_HERTZ;
}

static void power(void) {
	memset(&board, 0, sizeof(board));
	clockSet();
	taitoSoundPower();
	arc68kPower(&board.cpu, &bus);
	for (unsigned i = 0; i < BALLS; i++) {
		board.was[i] = (uint8_t) *hw.ball[i];
	}
	board.late = arcMameLike;  // (its screens of this kind start at a blank that nobody is told of)
}

static uint32_t five(unsigned x) {
	return (x & 31) << 3 | (x >> 2 & 7);
}

static void show(void) {
	const struct Machine* const m = hw.machine;
	static uint16_t picture[TC0080_HEIGHT][TC0080_WIDTH];
	static uint32_t shown[COLORS];
	bool const split = m->look == LOOK_SPLIT;
	tc0080Layer(board.picture, &hw.rom, 0, true, picture);
	if (m->look != LOOK_PLAIN) {
		tc0080Sprites(board.picture, &hw.rom, split ? TC0080_LATE : TC0080_UNMARKED, split, picture);
	}
	tc0080Layer(board.picture, &hw.rom, 1, false, picture);
	tc0080Sprites(board.picture, &hw.rom, m->look == LOOK_PLAIN ? TC0080_ALL : split ? TC0080_EARLY : TC0080_MARKED, split, picture);
	tc0080Layer(board.picture, &hw.rom, TC0080_TEXT, false, picture);
	for (unsigned i = 0; i < COLORS; i++) {
		unsigned const c = board.color[i];
		shown[i] = five(c) << 16 | five(c >> 5) << 8 | five(c >> 10);
	}
	for (int y = 0; y < m->height; y++) {
		const uint16_t* const from = picture[m->top + y] + m->left;
		for (int x = 0; x < m->width; x++) {
			arcPicture[y * m->width + x] = shown[from[x] & (COLORS - 1)];
		}
	}
}

static void frame(void) {
	clockSet();
	for (unsigned i = 0; i < BALLS; i++) {
		uint8_t const now = (uint8_t) *hw.ball[i];
		board.ball[i] = (uint8_t) (now - board.was[i]), board.was[i] = now;
	}
	if (!board.late) {
		board.asks = 1;
		interrupts();
	}
	board.late = 0;
	for (unsigned turn = 1; turn <= TURNS; turn++) {
		uint64_t const until = (uint64_t) TICKS_FRAME * turn / TURNS;
		arc68kRun(&board.cpu, &bus, arcCycles(&board.clock, until));
		taitoSoundTo(until);
	}
	show();

	static int32_t sums[2 * ARC_SOUND_MAX];
	arcSoundFinish(sums, taitoSoundFrame(TICKS_FRAME, sums));
	arc68kFrame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
}

static void mode(void) {
}

const struct ArcBoard hBoard = { "Taito H System", load, unload, power, frame, mode };
