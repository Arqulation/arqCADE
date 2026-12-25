/* Copyright (c) Brad Oliver, Stephane Humbert
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's taito/arkanoid.cpp, taito/arkanoid_m.cpp and taito/arkanoid_v.cpp (BSD-3-Clause). */

// A board of Taito's of 1986, and its many copies: a Z80, a YM2149, one map of characters and sixteen sprites made of them. A 68705 reads
// the dials and guards the board. The copies do without it, or have a chip in its place that answers a few questions as it would. Other
// games of the copies' makers are on boards much like them, without sprites. One of those has a second Z80 between the first and a clock,
// an RP5C01, that its program is to ask (MAME's authors took it for a guard, and that set doesn't run there).

#include "arkanoid.h"
#include "../psg.h"
#include "../rp5c01.h"
#include "../taitoguard.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
	BASE_HERTZ = 6000000, LINE_TICKS = 384, LINES_ALL = 264, TICKS_FRAME = LINES_ALL * LINE_TICKS,  // (a tick is a dot, and a clock of the Z80)
	GUARD_HERTZ = 3000000 / 4, SOUND_RATE = 46875,
	WIDTH = 256, TOP = 16, HEIGHT = 224, BLANK_LINES = LINES_ALL - HEIGHT,
	RAM = 0x800, VIDEO = 0x1000, SPRITES = 0x800, SPRITES_SIZE = 0x40, TILES = 0x1000, COLORS = 0x200, BANK = 0x4000,
	WATCHDOG = 128, WATCHDOG_LONG = 178,  // blanks (the second: three seconds, from the first time the program says that it runs)
};
enum Port { SYSTEM, SYSTEM2, BUTTONS, P1, P2, PSG_A, PSG_B, PORTS };
struct Machine {
	const char* name;
	enum { TAITO, COPY, BANKED, BANKED_CLOCK, PLAIN } board;
	bool yamaha;       // its PSG is a YM2149, at half the clock
	bool tied;         // whose outputs are one wire
	bool live;         // the program changes the sprites as the picture is drawn, from an interrupt at its first line
	uint8_t watchdog;  // 0 for none
};
static const struct Machine machines[] = {
	{ "arkanoid", TAITO, true, true, false, WATCHDOG },
	{ "p3mcu", TAITO, true, true, false, WATCHDOG },
	{ "p3mcuay", TAITO, false, true, false, WATCHDOG },
	{ "bootleg", COPY, true, true, false, WATCHDOG },
	{ "aysnd", COPY, false, true, false, WATCHDOG },
	{ "cruisin5", COPY, true, true, true, WATCHDOG },
	{ "hexa", BANKED, false, false, false, WATCHDOG_LONG },
	{ "hexaa", BANKED_CLOCK, false, false, false, WATCHDOG_LONG },
	{ "brixian", PLAIN, false, false, false, 0 },
};

static struct {
	struct ArcZ80 cpu, second;
	struct ArcClock clock, secondClock, guardClock, soundClock;
	struct TaitoGuard guard;
	struct Psg psg;
	uint8_t ram[RAM], video[VIDEO];   // the map, the sprites, and RAM
	struct Rp5c01 calendar;
	uint8_t tiles, colors, turnX, turnY;  // which half of the characters and of the colors, and whether the picture is turned round
	uint8_t dial, bank;
	uint8_t asked;                    // what a copy's program asked the chip that is in the guard's place
	uint8_t toSecond, wants, fromSecond;  // what the first Z80 gives the second, which of two things it wants, and what it gets
	uint8_t late, quiet, heard;       // blanks since the program last said that it runs, and whether it ever has
	uint8_t spare[3];
} board;
static struct {
	const struct Machine* machine;
	const uint32_t* port[PORTS];
	const uint8_t* program;
	uint64_t* tiles;                  // eight lines to each, a byte to a dot
	bool answers;                     // the copy has that chip
	bool locksHigh;                   // the coins' lock is another bit's
	bool banked;
	uint32_t shown[COLORS];
} hw;
static struct ArcZ80Bus bus, secondBus;
static struct TaitoGuardWiring wiring;
static struct PsgWiring sound;
static struct ArcStream stream;

static uint8_t input(enum Port n) {
	return (uint8_t) *hw.port[n];
}

static uint8_t dial(void) {
	return input(board.dial ? P2 : P1);
}

static uint8_t switches(unsigned port) {
	return input(port ? PSG_B : PSG_A);
}

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arcZ80Now());
}

static void guardTo(uint64_t ticks) {
	taitoGuardRun(arcCycles(&board.guardClock, ticks));
}

static void secondTo(uint64_t ticks) {
	arcZ80Run(&board.second, &secondBus, arcCycles(&board.secondClock, ticks));
}

static void soundTo(uint64_t ticks) {
	psgTo(&board.psg, &sound, arcCycles(&board.soundClock, ticks), &stream);
}

// --- The bus ---

static void bankSet(void) {
	arcZ80Map(&bus, 0x8000, 0xBFFF, hw.program + 0x10000 + board.bank * BANK, NULL);
}

static void control(uint8_t data) {
	board.turnX = data & 1, board.turnY = data >> 1 & 1, board.tiles = data >> 5 & 1;
	switch (hw.machine->board) {
	case BANKED_CLOCK:
		secondTo(nowTicks());
		board.wants = data >> 6;
		// fallthrough
	case BANKED:
		board.bank = data >> 4 & 1;
		bankSet();
		break;
	case TAITO:
		guardTo(nowTicks());
		taitoGuardHold(!(data & 0x80));
		// fallthrough
	case COPY:
		board.dial = data >> 2 & 1;
		arcCoinLocks(3, data & (hw.locksHigh ? 0x80 : 8) ? 0 : 3);
		// fallthrough
	default:
		board.colors = data >> 6 & 1;
	}
}

// What a copy's chip answers to what it was asked last. (Only what some program is known to need.)
static uint8_t answer(void) {
	static const uint8_t pairs[][2] = {
		{ 0x24, 0x9B }, { 0x36, 0x2D }, { 0x38, 0xF3 }, { 0x8A, 0xA5 }, { 0xC3, 0x1D }, { 0xE3, 0x61 }, { 0xFF, 0xE2 },
	};
	for (size_t i = 0; i < sizeof(pairs) / sizeof(pairs[0]); i++) {
		if (pairs[i][0] == board.asked) {
			return pairs[i][1];
		}
	}
	return 0;
}

static uint8_t busRead(uint16_t at) {
	if (at >> 12 == 0xF) {
		return !hw.answers ? 0 : at == 0xF002 ? answer() : at == 0xF000 && (board.asked == 0x05 || board.asked == 0x0A) ? board.asked : 0;
	}
	if (at >> 12 != 0xD) {
		return 0;
	}
	bool const taito = hw.machine->board == TAITO;
	if (!taito && (at & 0xFE2)) {  // (the copies' are taken to be at these places alone)
		return 0;
	}
	switch (at >> 3 & 3) {
	case 0:
		return at & 1 ? psgRead(&board.psg, &sound) : 0;
	case 1:
		if (at & 4) {
			if (taito) {
				guardTo(nowTicks());
				return (uint8_t) ((input(SYSTEM) & 0x3F) | (board.guard.toFull ? 0 : 0x40) | (board.guard.fromFull ? 0 : 0x80));
			}
			return input(SYSTEM);
		}
		// (On a copy: bits that its program tests, and a ninth bit of the dial.)
		return taito ? input(SYSTEM2) : hw.answers ? 0x0F | (dial() < 0x40 ? 0x20 : 0) : 0;
	case 2:
		return input(BUTTONS);
	default:
		if (taito) {
			guardTo(nowTicks());
			return taitoGuardRead();
		}
		return dial();
	}
}

static void busWrite(uint16_t at, uint8_t data) {
	bool const taito = hw.machine->board == TAITO;
	if (at >> 12 != 0xD || (!taito && (at & 0xFE2))) {
		return;
	}
	switch (at >> 3 & 3) {
	case 0:
		if (at & 1) {
			soundTo(nowTicks());
			psgWrite(&board.psg, &sound, data);
		} else {
			psgAddress(&board.psg, data);
		}
		break;
	case 1:
		control(data);
		break;
	case 2:
		board.quiet = 0, board.heard = 1;
		break;
	default:
		if (taito) {
			guardTo(nowTicks());
			taitoGuardWrite(data);
		} else {
			board.asked = data;
		}
	}
}

// The other games' boards have no more than these
static uint8_t fewRead(uint16_t at) {
	if (at == 0xF000 && hw.machine->board == BANKED_CLOCK) {
		secondTo(nowTicks());
		return board.fromSecond;
	}
	return at == 0xD001 ? psgRead(&board.psg, &sound) : 0;
}

static void fewWrite(uint16_t at, uint8_t data) {
	if (at == 0xF000 && hw.machine->board == BANKED_CLOCK) {
		secondTo(nowTicks());
		board.toSecond = data;
	} else if (at == 0xD000 || at == 0xD001 || at == 0xD008 || (at == 0xD010 && hw.machine->watchdog)) {
		busWrite(at, data);
	}
}

static void acknowledge(void) {
	board.cpu.irq = 0;
}

// The second Z80 is given a register's number and its new value, half a byte each, or gives back a register's
static uint8_t secondIn(uint16_t at) {
	switch (at >> 4 & 15) {
	case 0x9: return board.wants;
	case 0xA: return board.toSecond;
	case 0xB: return 0xF0 | rp5c01Read(&board.calendar, at & 15);
	default: return 0xFF;
	}
}

static void secondOut(uint16_t at, uint8_t data) {
	if ((at >> 4 & 15) == 0x8) {
		board.fromSecond = data;
	} else if ((at >> 4 & 15) == 0xB) {
		rp5c01Write(&board.calendar, at & 15, data & 15);
	}
}

static uint8_t nothingRead(uint16_t at) {
	(void) at;
	return 0;
}

static void nothingWrite(uint16_t at, uint8_t data) {
	(void) at, (void) data;
}

// --- Loading ---

static uint32_t level(uint8_t prom) {  // (four resistors, each about half the one before)
	return (prom & 1u) * 0x0E + (prom >> 1 & 1u) * 0x1F + (prom >> 2 & 1u) * 0x43 + (prom >> 3 & 1u) * 0x8F;
}

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) BASE_HERTZ * arcCpuPercent / 100, board.secondClock.hertz = BASE_HERTZ, board.guardClock.hertz = GUARD_HERTZ;
	board.soundClock.hertz = (hw.machine->yamaha ? 1500000 : 3000000) / PSG_CLOCKS;
	board.clock.base = board.secondClock.base = board.guardClock.base = board.soundClock.base = BASE_HERTZ;
}

static void stateLoaded(void) {
	arcZ80Loaded(&board.cpu);
	arcZ80Loaded(&board.second);
	board.clock.rest %= BASE_HERTZ, board.secondClock.rest %= BASE_HERTZ, board.guardClock.rest %= BASE_HERTZ, board.soundClock.rest %= BASE_HERTZ;
	clocksSet();
	taitoGuardLoaded();
	psgLoaded(&board.psg);
	rp5c01Loaded(&board.calendar);
	arcStreamLoaded(&stream);
	board.tiles &= 1, board.colors &= 1, board.turnX &= 1, board.turnY &= 1, board.dial &= 1, board.bank &= 1, board.late &= 1, board.wants &= 3;
	if (hw.banked) {
		bankSet();
	}
}

// A copy with its picture ROMs' wires in another order
static unsigned scrambled(unsigned tile) {
	static const uint8_t from[14] = { 0, 4, 2, 1, 3, 8, 5, 7, 6, 10, 9, 11, 12, 13 };
	unsigned to = 0;
	for (unsigned bit = 0; bit < 14; bit++) {
		to |= (tile >> from[bit] & 1) << bit;
	}
	return to ^ 0xD4;
}

static bool straighten(const struct ArcMemory* m, bool scramble) {
	size_t const plane = TILES * 8;
	hw.tiles = malloc(plane * sizeof(uint64_t));
	if (!hw.tiles) {
		return false;
	}
	for (unsigned i = 0; i < plane; i++) {
		uint64_t dots = 0;
		for (unsigned p = 0; p < 3; p++) {
			unsigned const tile = p * TILES + i / 8;
			uint64_t const line = m->data[(size_t) (scramble ? scrambled(tile) : tile) * 8 + (i & 7)];
			for (unsigned x = 0; x < 8; x++) {
				dots |= (line >> (7 - x) & 1) << (8 * x + p);
			}
		}
		hw.tiles[i] = dots;
	}
	return true;
}

static bool load(char* problem, size_t size) {
	const struct ArcSet* const set = arcGame.set;
	struct ArcMemory* const program = arcMemory("maincpu");
	const struct ArcMemory *const tiles = arcMemory("gfx1"), *const colors = arcMemory("proms");
	memset(&hw, 0, sizeof(hw));
	for (size_t i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		hw.machine = !strcmp(set->machine, machines[i].name) ? &machines[i] : hw.machine;
	}
	const struct Machine* const m = hw.machine;
	bool const banked = m && (m->board == BANKED || m->board == BANKED_CLOCK), taito = m && m->board == TAITO;
	const struct ArcMemory *const guard = taito ? arcMemory("mcu:mcu") : NULL, *const second = m && m->board == BANKED_CLOCK ? arcMemory("subcpu") : NULL;
	const struct ArcMemory* const given = m && m->board == PLAIN ? arcMemory("protdata") : NULL;
	size_t const count = banked ? 0x100 : COLORS;
	if (!m || !program || program->size < (banked ? 0x10000u + 2 * BANK : 0xC000u) || !tiles || tiles->size < TILES * 24 || !colors || colors->size < 3 * count
			|| (taito && (!guard || guard->size < 0x800)) || (m->board == BANKED_CLOCK && (!second || second->size < 0x1000))
			|| (m->board == PLAIN && (!given || given->size < 0x200))) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", set->machine);
		return false;
	}
	static const char* const tags[PORTS] = { "SYSTEM", "SYSTEM2", "BUTTONS", "P1", "P2", "UNUSED", "DSW" };
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(i == PSG_A && (banked || m->board == PLAIN) ? "INPUTS" : tags[i]);
	}
	if (!strcmp(set->init, "tetrsark")) {
		for (unsigned i = 0; i < 0x8000; i++) {
			program->data[i] ^= 0x94;
		}
	}
	hw.locksHigh = !strncmp(set->init, "tetrsark", 8);
	hw.answers = m->board == COPY && (!strncmp(set->init, "ark", 3) || !strcmp(set->init, "block2") || !strcmp(set->init, "paddle2"));
	if (!straighten(tiles, !strcmp(set->init, "block2"))) {
		snprintf(problem, size, "Out of memory");
		return false;
	}
	hw.program = program->data, hw.banked = banked;
	for (size_t i = 0; i < count; i++) {
		hw.shown[i] = level(colors->data[i]) << 16 | level(colors->data[i + count]) << 8 | level(colors->data[i + 2 * count]);
	}

	memset(&bus, 0, sizeof(bus));
	bool const few = banked || m->board == PLAIN;
	bus.readOther = few ? fewRead : busRead, bus.writeOther = few ? fewWrite : busWrite, bus.acknowledge = acknowledge;
	arcZ80Map(&bus, 0x0000, banked ? 0x7FFF : 0xBFFF, program->data, NULL);
	arcZ80Map(&bus, 0xC000, 0xC7FF, board.ram, board.ram);
	if (taito) {
		arcZ80Map(&bus, 0xC800, 0xCFFF, board.ram, board.ram);
	}
	arcZ80Map(&bus, 0xE000, m->board == BANKED ? 0xE7FF : 0xEFFF, board.video, board.video);
	memset(&secondBus, 0, sizeof(secondBus));
	secondBus.readOther = nothingRead, secondBus.writeOther = nothingWrite, secondBus.in = secondIn, secondBus.out = secondOut;
	if (second) {
		arcZ80Map(&secondBus, 0x0000, 0x0FFF, second->data, NULL);
	}
	wiring = (struct TaitoGuardWiring) { .program = guard ? guard->data : NULL, .onC = true, .in = dial };
	taitoGuardWire(&board.guard, &wiring);
	sound = (struct PsgWiring) { .yamaha = m->yamaha, .tied = m->tied, .steps = m->yamaha ? 4 : 8, .in = switches };

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) BASE_HERTZ / TICKS_FRAME;
	arcOutput.soundRate = SOUND_RATE;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { board.ram, sizeof(board.ram), 0xC000 };
	arcWatched[1] = (struct ArcWork) { board.video, sizeof(board.video), 0xE000 };
	arcStreamPart(&stream);
	arcStatePart(&board, sizeof(board), stateLoaded);
	return true;
}

static void unload(void) {
	free(hw.tiles);
	memset(&hw, 0, sizeof(hw));
}

// Its reset button's part: the watchdog's too
static void reset(void) {
	arcZ80Reset(&board.cpu);
	arcZ80Reset(&board.second);
	board.cpu.irq = 0, board.quiet = 0, board.heard = 0;
	board.tiles = board.colors = board.dial = board.asked = 0;
	if (hw.machine->board == TAITO) {
		taitoGuardPower();
	}
}

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	arcZ80Power(&board.cpu);
	arcZ80Power(&board.second);
	psgPower(&board.psg);
	arcStreamSet(&stream, SOUND_RATE, SOUND_RATE, hw.machine->tied ? hw.machine->yamaha ? 2.0 : 1.4 : 0.25);  // (the only sound there is: louder than MAME's)
	rp5c01Power(&board.calendar, arcTime());
	if (hw.machine->board == PLAIN) {  // (its 68705, of which there is no copy, puts this there as it starts, and does nothing else)
		memcpy(board.ram + 0x600, arcMemory("protdata")->data, 0x200);
	} else if (hw.banked) {
		bankSet();
	}
	reset();
	board.late = arcMameLike;  // (its screens of this kind start at a blank that nobody is told of)
}

// --- The picture ---

static void line(unsigned y) {
	if (arcPictureSkipped) {
		return;
	}
	uint8_t over[WIDTH + 16];  // (from 8 dots before the picture's first)
	uint16_t dots[WIDTH];
	unsigned const row = board.turnY ? 255 - y : y, half = board.colors * 256u;
	const uint8_t* const map = board.video + (row >> 3) * 64;
	for (unsigned column = 0; column < 32; column++) {
		unsigned const look = map[2 * column], code = map[2 * column + 1] | (look & 7) << 8 | board.tiles * 0x800u;
		const uint8_t* const from = (const uint8_t*) &hw.tiles[code * 8 + (row & 7)];
		for (unsigned x = 0; x < 8; x++) {
			dots[column * 8 + x] = (uint16_t) (half + (look & 0xF8) + from[x]);
		}
	}
	if (board.turnX) {
		for (unsigned x = 0; x < WIDTH / 2; x++) {
			uint16_t const other = dots[x];
			dots[x] = dots[WIDTH - 1 - x], dots[WIDTH - 1 - x] = other;
		}
	}
	if (hw.machine->board == TAITO || hw.machine->board == COPY) {
		memset(over, 0, sizeof(over));
		for (unsigned i = SPRITES; i < SPRITES + SPRITES_SIZE; i += 4) {  // (each two characters, one above the other)
			const uint8_t* const s = board.video + i;
			int const left = board.turnX ? 248 - s[0] : s[0], high = board.turnY ? s[1] : 240 - s[1];
			unsigned const down = y - (unsigned) high;
			if (down >= 16) {
				continue;
			}
			unsigned const code = (s[3] | (s[2] & 3u) << 8 | board.tiles * 0x400u) * 2, from = board.turnY ? 15 - down : down;
			const uint8_t* const bits = (const uint8_t*) &hw.tiles[(code + (from >> 3)) * 8 + (from & 7)];
			for (unsigned x = 0; x < 8; x++) {
				uint8_t const dot = bits[board.turnX ? 7 - x : x];
				if (dot) {
					over[left + 8 + (int) x] = (s[2] & 0xF8) | dot;
				}
			}
		}
		for (unsigned x = 0; x < WIDTH; x++) {
			dots[x] = over[x + 8] ? (uint16_t) (half + over[x + 8]) : dots[x];
		}
	}
	uint32_t* const to = arcPicture + (y - TOP) * WIDTH;
	for (unsigned x = 0; x < WIDTH; x++) {
		to[x] = hw.shown[dots[x]];
	}
}

// --- A frame, from one blank's start to the next ---

static void frame(void) {
	const struct Machine* const m = hw.machine;
	clocksSet();
	bool const late = board.late;
	board.late = 0;
	if (!late) {
		if (m->watchdog && (board.heard || m->watchdog == WATCHDOG) && ++board.quiet >= m->watchdog) {
			reset();
		}
		board.cpu.irq |= !m->live;
	}
	board.cpu.vector = 0xFF;
	for (unsigned n = 0; n < LINES_ALL; n++) {
		if (m->live && n >= BLANK_LINES) {
			board.cpu.irq |= n == BLANK_LINES && !late;
			line(TOP + n - BLANK_LINES);
		}
		uint64_t const end = (uint64_t) (n + 1) * LINE_TICKS;
		arcZ80Run(&board.cpu, &bus, arcCycles(&board.clock, end));
		if (m->board == TAITO) {
			guardTo(end);
		} else if (m->board == BANKED_CLOCK) {
			secondTo(end);
		}
	}
	soundTo(TICKS_FRAME);
	for (unsigned y = TOP; y < TOP + HEIGHT && !m->live; y++) {
		line(y);
	}

	static int32_t sums[2 * ARC_SOUND_MAX];
	unsigned const n = stream.count - 1;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&stream, sums, n);
	arcSoundFinish(sums, n);
	arcZ80Frame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
	if (m->board == TAITO) {
		board.guard.cpu.clock -= arcClockFrame(&board.guardClock, TICKS_FRAME);
	} else if (m->board == BANKED_CLOCK) {
		arcZ80Frame(&board.second, arcClockFrame(&board.secondClock, TICKS_FRAME));
		rp5c01Run(&board.calendar, TICKS_FRAME, BASE_HERTZ);
	}
	psgFrame(&board.psg, arcClockFrame(&board.soundClock, TICKS_FRAME));
}

static void mode(void) {
}

const struct ArcBoard arkanoidBoard = { "Taito's board of 1986 for a dial, and its copies", load, unload, power, frame, mode };
