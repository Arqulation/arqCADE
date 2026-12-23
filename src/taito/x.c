/* Copyright (c) Howie Cohen, Yochizo, Bryan McPhail, Nicola Salmoria
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's taito/taito_x.cpp (BSD-3-Clause). */

// Taito's X System: a 68000, Taito's sound, and Seta's sprite chips for all of the picture. One game has a C-Chip.

#include "x.h"
#include "../x1001.h"
#include "cchip.h"
#include "taitosound.h"

#include <stdio.h>
#include <string.h>

enum {
	BASE_HERTZ = 48000000, MAIN_HERTZ = 8000000, SOUND_HERTZ = 4000000, RAM = 0x4000, COLORS = 0x800, BACK_COLOR = 0x1F0, TURNS = 100,
	X_COLORS = 0xB00000, X_LINES = 0xD00000, X_CONTROL = 0xD00600, X_CODES = 0xE00000, X_RAM = 0xF00000, X_SWITCHES = 0x500000, X_SOUND = 0x800000, X_INPUTS = 0x900000,
};
enum Port { DSWA, DSWB, IN0, IN1, IN2, PORTS };
struct Machine {
	const char* name;
	uint32_t frame;               // 1/48,000,000ths of a second from a blank to the next
	uint8_t level;                // the blank's interrupt
	bool chip, fm2151;            // a C-Chip; a YM2151, with no samples
	uint8_t top, height;
	int8_t downTurned;
	bool openLow;                 // the coin slots' locks are open at 0, where the others' are at 1
};
static const struct Machine machines[] = {
	{ "superman", 835800, 6, true, false, 8, 240, -0x12, true },  // 57.43 Hz
	{ "daisenpu", 800000, 2, false, true, 16, 224, -0x12, false },
	{ "gigandes", 800000, 2, false, false, 8, 240, -0x0A, false },
	{ "ballbros", 800000, 2, false, false, 8, 240, -0x0A, false },
	{ "kyustrkr", 800000, 2, false, false, 8, 240, -0x0A, true },
};

static struct {
	struct Arc68k cpu;
	struct ArcClock clock;
	struct X1001 sprites;
	uint16_t ram[RAM / 2];
	uint16_t color[COLORS];
	uint8_t asks, late;
	uint8_t spare[6];
} board;
static struct {
	const struct Machine* machine;
	const uint32_t* port[PORTS];
	struct X1001Rom rom;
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

static uint16_t readOther(uint32_t address, uint16_t mask) {
	unsigned const n = (address & 0xFFF) >> 1;
	switch (address & 0xFFF000) {
	case X_LINES:
		return n < X1001_LINES ? board.sprites.lines[n] : n < X1001_LINES + 4 ? board.sprites.control[n - X1001_LINES] : 0;
	case X_SWITCHES:
		return n < 4 ? (*hw.port[DSWA + (n >> 1)] >> (n & 1 ? 4 : 0)) & 15 : 0;
	case X_SOUND:
		if (n == 1 && (mask & 0xFF)) {
			taitoSoundTo(nowTicks());
			return taitoSoundRead();
		}
		return 0;
	case X_INPUTS:
		if (hw.machine->chip && (mask & 0xFF)) {
			cchipTo(nowTicks());
			return cchipRead(n);
		}
		return !hw.machine->chip && n < 3 ? (uint16_t) *hw.port[IN0 + n] : 0;
	default:
		return 0;
	}
}

// Bits 0 and 1 are the coin counters, 2 and 3 the coin slots' locks.
static void coinsWrite(uint8_t data) {
	arcCoinLocks(3, (hw.machine->openLow ? data : ~data) >> 2);
}

static void writeOther(uint32_t address, uint16_t data, uint16_t mask) {
	unsigned const n = (address & 0xFFF) >> 1;
	if (!(mask & 0xFF)) {
		return;
	}
	switch (address & 0xFFF000) {
	case X_LINES:
		if (n < X1001_LINES) {
			board.sprites.lines[n] = (uint8_t) data;
		} else if (n < X1001_LINES + 4) {
			board.sprites.control[n - X1001_LINES] = (uint8_t) data;
		}
		break;
	case X_SOUND:
		taitoSoundTo(nowTicks());
		if (n == 0) {
			taitoSoundPort((uint8_t) data);
		} else if (n == 1) {
			taitoSoundWrite((uint8_t) data);
		}
		break;
	case X_INPUTS:
		if (hw.machine->chip) {
			cchipTo(nowTicks());
			cchipWrite(n, (uint8_t) data);
		} else if (n == 4) {
			coinsWrite((uint8_t) data);
		}
		break;
	default:
		break;
	}
}

static uint8_t chipIn(unsigned n) {
	return n < 2 ? (uint8_t) *hw.port[IN0 + n] : n == 3 ? (uint8_t) *hw.port[IN2] : 0xFF;
}

static void chipOut(unsigned n, uint8_t data) {
	if (n == 2) {
		coinsWrite(data);
	}
}

// --- Loading ---

static void stateLoaded(void) {
	arc68kLoaded(&board.cpu);
	board.clock.hertz = MAIN_HERTZ, board.clock.base = BASE_HERTZ, board.clock.rest %= BASE_HERTZ;
	taitoSoundLoaded();
	if (hw.machine->chip) {
		cchipLoaded();
	}
	board.late &= 1, board.asks &= 1;
	interrupts();
}

static bool sounds(char* problem, size_t size) {
	const struct ArcMemory* const sound = arcMemory("audiocpu");
	const struct ArcMemory* const a = arcMemory("ymsnd:adpcma");
	const struct ArcMemory* const b = arcMemory("ymsnd:adpcmb");
	bool const old = hw.machine->fm2151;
	if (!sound || sound->size < 0x8000 || (!old && !a)) {
		snprintf(problem, size, "This set has no sound ROMs that arqCADE knows");
		return false;
	}
	struct TaitoSoundRom rom = { .kind = old ? TAITO_2151 : TAITO_2610, .like2610 = old, .program = sound->data, .programSize = (uint32_t) sound->size,
		.banks = (uint8_t) (sound->size / 0x4000), .z80Hertz = SOUND_HERTZ, .fmHertz = old ? 4000000 : 8000000, .fmGain = old ? 0.45 : 1.0,
		.psgGain = 0.75 * 2 / 3 };  // (a PSG channel's most is half the whole here, and a third on MAME)
	if (!old) {
		rom.samples = (struct Ym2610Rom) { .a = a->data, .b = b ? b->data : a->data, .aSize = (uint32_t) a->size, .bSize = (uint32_t) (b ? b->size : a->size) };
	}
	arcOutput.soundRate = taitoSoundRate(&rom);
	taitoSoundLoad(&rom, BASE_HERTZ);
	return true;
}

// Four blocks of 8 x 8 dots, four bytes to a line: a bit of all eight dots each
static void straighten(struct ArcMemory* m) {
	for (size_t at = 0; at + 128 <= m->size; at += 128) {
		uint8_t from[128];
		uint64_t lines[16];
		memcpy(from, m->data + at, sizeof(from));
		for (unsigned y = 0; y < 16; y++) {
			lines[y] = 0;
			for (unsigned x = 0; x < 16; x++) {
				const uint8_t* const p = from + (y >> 3) * 64 + (x >> 3) * 32 + (y & 7) * 4;
				unsigned const bit = 7 - (x & 7);
				lines[y] |= (uint64_t) ((p[0] >> bit & 1u) << 3 | (p[1] >> bit & 1u) << 2 | (p[2] >> bit & 1u) << 1 | (p[3] >> bit & 1u)) << (4 * x);
			}
		}
		memcpy(m->data + at, lines, sizeof(lines));
	}
}

static bool load(char* problem, size_t size) {
	const struct ArcSet* const set = arcGame.set;
	struct ArcMemory* const program = arcMemory("maincpu");
	struct ArcMemory* const tiles = arcMemory("gfx1");
	memset(&hw, 0, sizeof(hw));
	for (size_t i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		hw.machine = !strcmp(set->machine, machines[i].name) ? &machines[i] : hw.machine;
	}
	if (!hw.machine || !program || !tiles || tiles->size < 128) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", set->machine);
		return false;
	}
	const struct Machine* const m = hw.machine;
	static const char* const tags[PORTS] = { "DSWA", "DSWB", "IN0", "IN1", "IN2" };
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	static const struct CchipWires wires = { chipIn, chipOut };
	if (!sounds(problem, size) || (m->chip && !cchipLoad(8000000, BASE_HERTZ, &wires, problem, size))) {
		return false;
	}
	straighten(tiles);
	hw.rom = (struct X1001Rom) { .tiles = (const uint64_t*) (const void*) tiles->data, .count = (uint32_t) (tiles->size / 128), .bank = 0x1000, .top = m->top,
		.bottom = (uint16_t) (m->top + m->height), .width = 384, .down = 0x0E, .downTurned = m->downTurned, .backDown = -1, .backDownTurned = 1 };

	arcWordsToHost(program->data, program->size);
	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.acknowledge = acknowledge;
	arc68kMap(&bus, 0, (uint32_t) program->size - 1, program->data, NULL);
	arc68kMap(&bus, X_COLORS, X_COLORS + sizeof(board.color) - 1, board.color, board.color);
	arc68kMap(&bus, X_CODES, X_CODES + sizeof(board.sprites.codes) - 1, board.sprites.codes, board.sprites.codes);
	arc68kMap(&bus, X_RAM, X_RAM + sizeof(board.ram) - 1, board.ram, board.ram);

	arcOutput.width = hw.rom.width, arcOutput.height = m->height;
	arcOutput.frameRate = (double) BASE_HERTZ / m->frame;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { (uint8_t*) board.ram, sizeof(board.ram), X_RAM };
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.sprites.codes, sizeof(board.sprites.codes), X_CODES };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) board.color, sizeof(board.color), X_COLORS };
	arcStatePart(&board, sizeof(board), stateLoaded);
	return true;
}

static void unload(void) {
	if (hw.machine && hw.machine->chip) {
		cchipUnload();
	}
	memset(&hw, 0, sizeof(hw));
}

static void clockSet(void) {
	board.clock.hertz = (uint64_t) MAIN_HERTZ * arcCpuPercent / 100, board.clock.base = BASE_HERTZ;
}

static void power(void) {
	memset(&board, 0, sizeof(board));
	clockSet();
	x1001Power(&board.sprites);
	taitoSoundPower();
	if (hw.machine->chip) {
		cchipPower();
	}
	arc68kPower(&board.cpu, &bus);
	board.late = arcMameLike;  // (its screens of this kind start at a blank that nobody is told of)
}

static uint32_t five(unsigned x) {
	return (x & 31) << 3 | (x >> 2 & 7);
}

static void show(void) {
	static uint16_t picture[X1001_HEIGHT][X1001_WIDTH];
	static uint32_t shown[COLORS];
	for (int y = hw.rom.top; y < hw.rom.bottom; y++) {
		for (int x = 0; x < hw.rom.width; x++) {
			picture[y][x] = BACK_COLOR;
		}
	}
	x1001Draw(&board.sprites, &hw.rom, picture);
	for (unsigned i = 0; i < COLORS; i++) {
		unsigned const c = board.color[i];
		shown[i] = five(c >> 10) << 16 | five(c >> 5) << 8 | five(c);
	}
	uint32_t* to = arcPicture;
	for (int y = hw.rom.top; y < hw.rom.bottom; y++) {
		for (int x = 0; x < hw.rom.width; x++) {
			*to++ = shown[picture[y][x] & (COLORS - 1)];
		}
	}
}

static void frame(void) {
	uint32_t const length = hw.machine->frame;
	clockSet();
	if (!board.late) {
		board.asks = 1;
		interrupts();
		if (hw.machine->chip) {
			cchipInterrupt();
		}
	}
	board.late = 0;
	for (unsigned turn = 1; turn <= TURNS; turn++) {
		uint64_t const until = (uint64_t) length * turn / TURNS;
		arc68kRun(&board.cpu, &bus, arcCycles(&board.clock, until));
		taitoSoundTo(until);
	}
	show();

	static int32_t sums[2 * ARC_SOUND_MAX];
	arcSoundFinish(sums, taitoSoundFrame(length, sums));
	if (hw.machine->chip) {
		cchipFrame(length);
	}
	arc68kFrame(&board.cpu, arcClockFrame(&board.clock, length));
}

static void mode(void) {
}

const struct ArcBoard xBoardTaito = { "Taito X System", load, unload, power, frame, mode };
