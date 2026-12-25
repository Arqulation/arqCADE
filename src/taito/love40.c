/* Copyright (c) Jarek Burczynski
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * After MAME's taito/40love.cpp and taito/40love_v.cpp (GPL-2.0-or-later). */

// Taito's sports boards of 1984: two pages of plain dots in four colors, that a shifter helps to fill, a map of characters over the one
// that is shown, each line of it with its own place and color, and up to 32 sprites. A 68705 guards all but a copy, and the sound is that of
// tones.h.

#include "love40.h"
#include "tones.h"
#include "../taitoguard.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
	BASE_HERTZ = 24000000, TICKS_FRAME = BASE_HERTZ / 60,  // (its authors' guess)
	CPU_HERTZ = 4000000, GUARD_HERTZ = 18432000 / 6 / 4,
	WIDTH = 256, TOP = 16, HEIGHT = 224, LEFT = 128,       // (the map is twice as wide as what is seen of it)
	RAM = 0x800, MAP = 0x800, LISTS = 0x100, PAGE = 0x4000, BANK = 0x2000, COLORS = 0x400,
	CONTROL = 0x00, SPRITES = 0x40, ROWS = 0x80, MORE = 0xC0,  // (what is where in the lists)
	CHARACTERS = 0x400, PIECES = 0x100,
};
enum Port { P1, P2, SYSTEM, SWITCH_1, SWITCH_2, SWITCH_3, PORTS };
struct Machine {
	const char* name;
	bool guarded;
	uint8_t ram, chips, map, lists;  // the pages of 256 bytes where each is
	uint8_t bank;                    // and the 8 KiB that the program chooses
	uint8_t more;                    // where the second list of sprites starts
};
static const struct Machine machines[] = {
	{ "_40love", true, 0x80, 0x88, 0x90, 0x98, 0xA0, 0xC0 },
	{ "_40lovebl", false, 0x80, 0x88, 0x90, 0x98, 0xA0, 0xC0 },
	{ "undoukai", true, 0xA0, 0xA8, 0xB0, 0xB8, 0x80, 0xE0 },
};

static struct {
	struct ArcZ80 cpu;
	struct ArcClock clock, guardClock;
	struct Tones sound;
	struct TaitoGuard guard;
	uint8_t ram[RAM], map[MAP], lists[LISTS];
	uint8_t pages[2][PAGE];
	uint16_t shift;          // the shifter's, and how far
	uint8_t places;
	uint8_t bank, control;   // control: bit 0 turned round, 2 the page that the program sees, 3 the other half of the colors, 5 nothing is shown
	uint8_t late;
	uint8_t spare[2];
} board;
static struct {
	const struct Machine* machine;
	const uint32_t* port[PORTS];
	const uint8_t* program;
	uint8_t *characters, *pieces;  // their dots, a byte each
	uint32_t colors[COLORS];
} hw;
static struct ArcZ80Bus bus;
static struct TaitoGuardWiring wiring;
static const struct TonesWiring tones = {
	.places = {
		{ 0xC800, 2, TONES_PSG, 0 }, { 0xCA00, 14, TONES_OKI, 0 }, { 0xCC00, 1, TONES_FIRST, 0 }, { 0xCE00, 1, TONES_SECOND, 0 },
		{ 0xD800, 1, TONES_LATCH, 0 }, { 0xDA00, 1, TONES_NMI_ON, 0 }, { 0xDC00, 1, TONES_NMI_OFF, 0 }, { 0xDE00, 1, TONES_DAC, 0 },
	},
	.programEnd = 0xBFFF, .ram = 0xC000, .psgs = 1, .yamaha = true, .portLoud = true, .psgLoud = 0.1, .dacLoud = 0.2, .every = 32768, .everyMame = 33333,
};

static uint8_t input(enum Port n) {
	return (uint8_t) *hw.port[n];
}

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arcZ80Now());
}

static void guardTo(uint64_t ticks) {
	if (hw.machine->guarded) {
		taitoGuardRun(arcCycles(&board.guardClock, ticks));
	}
}

// --- The bus ---

static void bankSet(void) {
	uint16_t const at = (uint16_t) (hw.machine->bank << 8);
	arcZ80Map(&bus, at, at + BANK - 1, hw.program + 0x10000 + board.bank * BANK, NULL);
}

static void pageSet(void) {
	uint8_t* const page = board.pages[board.control >> 2 & 1];
	arcZ80Map(&bus, 0xC000, 0xFFFF, page, page);
}

static uint8_t chipsRead(unsigned at) {
	bool const guarded = hw.machine->guarded;
	switch (at) {
	case 0x0:
		guardTo(nowTicks());
		return guarded ? taitoGuardRead() : 0;
	case 0x1:
		guardTo(nowTicks());
		return guarded ? (uint8_t) ((board.guard.toFull ? 0 : 1) | (board.guard.fromFull ? 2 : 0)) : 0;
	case 0x3: return (uint8_t) (board.shift >> board.places);
	case 0x4:
		tonesTo(nowTicks());
		return tonesRead();
	case 0x5:
		tonesTo(nowTicks());
		return board.sound.fromFull ? 0xFF : 0xFD;
	case 0x8: return input(SWITCH_3);
	case 0x9: return input(P1);
	case 0xA: return input(SYSTEM);
	case 0xB: return input(P2);
	case 0xC: return input(SWITCH_1);
	case 0xD: return input(SWITCH_2);
	default: return 0;
	}
}

static void chipsWrite(unsigned at, uint8_t data) {
	switch (at) {
	case 0x0:
		if (hw.machine->guarded) {
			guardTo(nowTicks());
			taitoGuardWrite(data);
		}
		break;
	case 0x1:
		board.places = ~data & 7;
		break;
	case 0x2:
		board.bank = data & 1;
		bankSet();
		break;
	case 0x3:
		board.shift = (uint16_t) (board.shift >> 8 | data << 7);
		break;
	case 0x4:
		tonesTo(nowTicks());
		tonesWrite(data);
		break;
	case 0xC:
		board.control = data;
		pageSet();
		break;
	default:
		break;
	}
}

static uint8_t readOther(uint16_t at) {
	unsigned const page = at >> 8, low = at & 0xFF;
	if (page == hw.machine->chips && low < 0x10) {
		return chipsRead(low);
	}
	return page == hw.machine->lists && (low < MORE || low >= hw.machine->more) ? board.lists[low] : 0;
}

static void writeOther(uint16_t at, uint8_t data) {
	unsigned const page = at >> 8, low = at & 0xFF;
	if (page == hw.machine->chips && low < 0x10) {
		chipsWrite(low, data);
	} else if (page == hw.machine->lists && (low < MORE || low >= hw.machine->more)) {
		board.lists[low] = data;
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

static void sprites(const uint8_t* list, const uint8_t* end) {  // the last in the list is in front
	bool const turned = board.control & 1;
	for (const uint8_t* s = list; s < end; s += 4) {
		int const x = turned ? 240 - s[3] : s[3], y = turned ? s[0] + 1 : 241 - s[0];
		const uint8_t* const dots = hw.pieces + ((s[1] & 0x3F) | (s[2] & 0x18) << 3) * 256;
		const uint32_t* const colors = hw.colors + 0x80 + (s[2] & 7) * 16;
		unsigned const flipX = (s[1] & 0x40 ? 15 : 0) ^ (turned ? 15 : 0), flipY = (s[1] & 0x80 ? 15 : 0) ^ (turned ? 15 : 0);
		for (int j = 0; j < 16; j++) {
			if (y + j < TOP || y + j >= TOP + HEIGHT) {
				continue;
			}
			uint32_t* const to = arcPicture + (y + j - TOP) * WIDTH;
			for (int i = 0; i < 16; i++) {
				uint8_t const dot = dots[((unsigned) j ^ flipY) * 16 + ((unsigned) i ^ flipX)];
				if (dot && x + i >= 0 && x + i < WIDTH) {
					to[x + i] = colors[dot];
				}
			}
		}
	}
}

static void show(void) {
	if (arcPictureSkipped) {
		return;
	}
	static const uint16_t paints[4] = { 0x000, 0x1E3, 0x16C, 0x1EC };
	bool const turned = board.control & 1;
	unsigned const half = board.control & 8 ? 0x200 : 0;
	if (board.control & 0x20) {
		for (unsigned i = 0; i < WIDTH * HEIGHT; i++) {
			arcPicture[i] = 0;
		}
		return;
	}
	const uint8_t* const page = board.pages[board.control & 4 ? 0 : 1];  // (the one that the program doesn't see)
	unsigned const down = board.lists[CONTROL + 1];
	for (unsigned y = TOP; y < TOP + HEIGHT; y++) {
		uint32_t* const to = arcPicture + (y - TOP) * WIDTH;
		const uint8_t* const dots = page + (turned ? y : 255 - y) * 32;
		for (unsigned x = 0; x < WIDTH; x++) {
			unsigned const at = turned ? x : 255 - x;
			to[x] = hw.colors[half | paints[(dots[at >> 3] >> (at & 7) & 1) << 1 | (dots[0x2000 + (at >> 3)] >> (at & 7) & 1)]];
		}
		unsigned const row = (turned ? down - y : y - 1 + down) & 255;
		const uint8_t* const how = board.lists + ROWS + (row >> 3) * 2;
		const uint8_t* const codes = board.map + (row >> 3) * 64;
		unsigned const across = (how[0] & 0x80u) << 1 | how[1], look = how[0];
		unsigned const from = turned ? 511 + 0x51 + across - LEFT : across - 0x50 + LEFT;
		const uint32_t* const colors = hw.colors + half + (look & 7) * 16;
		for (unsigned x = 0; x < WIDTH; x++) {
			unsigned const at = (turned ? from - x : from + x) & 511;
			unsigned code = codes[at >> 3];
			if (look & 0x20 && code >= 0xC0) {
				code = (code & 0x3F) | (look & 0x18) << 3 | 0x100;
			}
			uint8_t const dot = hw.characters[((code | (look & 0x40) << 3) * 8 + (row & 7)) * 8 + (at & 7)];
			to[x] = dot ? colors[dot] : to[x];
		}
	}
	sprites(board.lists + SPRITES, board.lists + SPRITES + 0x40);
	sprites(board.lists + hw.machine->more, board.lists + LISTS);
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
	if (hw.machine->guarded) {
		taitoGuardLoaded();
	}
	board.bank &= 1, board.places &= 7, board.late &= 1;
	bankSet();
	pageSet();
}

// The dots of characters or sprites, four bits each: two in one half of the ROMs, two in the other; from: where a row's bytes are
static void dotsOf(uint8_t* to, const struct ArcMemory* rom, unsigned things, unsigned size) {
	size_t const half = rom->size / 2, bytes = size * size / 4;
	for (unsigned n = 0; n < things; n++) {
		for (unsigned y = 0; y < size; y++) {
			for (unsigned x = 0; x < size; x++) {
				size_t const at = n * bytes + (y >> 3) * 32 + (y & 7) * 2 + (x >> 3) * 16 + (x >> 2 & 1);
				unsigned const low = rom->data[at] >> (4 + (x & 3)) & 1, other = rom->data[at] >> (x & 3) & 1;
				unsigned const high = rom->data[half + at] >> (4 + (x & 3)) & 1, highest = rom->data[half + at] >> (x & 3) & 1;
				*to++ = (uint8_t) (high << 3 | highest << 2 | low << 1 | other);
			}
		}
	}
}

static unsigned level(unsigned bits) {  // (four resistors)
	return (bits & 1 ? 0x0E : 0) + (bits & 2 ? 0x1F : 0) + (bits & 4 ? 0x43 : 0) + (bits & 8 ? 0x8F : 0);
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "P1", "P2", "SYSTEM", "DSW1", "DSW2", "DSW3" };
	const struct ArcSet* const set = arcGame.set;
	memset(&hw, 0, sizeof(hw));
	for (unsigned i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		hw.machine = !strcmp(machines[i].name, set->machine) ? &machines[i] : hw.machine;
	}
	const struct Machine* const m = hw.machine;
	const struct ArcMemory *const program = arcMemory("maincpu"), *const sound = arcMemory("audiocpu");
	const struct ArcMemory *const pieces = arcMemory("gfx1"), *const characters = arcMemory("gfx2"), *const colors = arcMemory("proms");
	const struct ArcMemory* const guard = m && m->guarded ? arcMemory("bmcu:mcu") : NULL;
	if (!m || !program || program->size < 0x10000 + 2 * BANK || !sound || sound->size < 0x10000 || !pieces || pieces->size != 0x8000
			|| !characters || characters->size != 0x8000 || !colors || colors->size < 3 * COLORS || (m->guarded && (!guard || guard->size < 0x800))) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", set->machine);
		return false;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	hw.program = program->data;
	hw.characters = malloc(CHARACTERS * 64 + PIECES * 256);
	if (!hw.characters) {
		snprintf(problem, size, "Out of memory");
		return false;
	}
	hw.pieces = hw.characters + CHARACTERS * 64;
	dotsOf(hw.characters, characters, CHARACTERS, 8);
	dotsOf(hw.pieces, pieces, PIECES, 16);
	for (unsigned i = 0; i < COLORS; i++) {
		hw.colors[i] = level(colors->data[i]) << 16 | level(colors->data[COLORS + i]) << 8 | level(colors->data[2 * COLORS + i]);
	}

	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.in = nothingIn, bus.out = nothingOut, bus.acknowledge = acknowledge;
	arcZ80Map(&bus, 0x0000, 0x7FFF, program->data, NULL);
	arcZ80Map(&bus, (uint16_t) (m->ram << 8), (uint16_t) ((m->ram << 8) + RAM - 1), board.ram, board.ram);
	arcZ80Map(&bus, (uint16_t) (m->map << 8), (uint16_t) ((m->map << 8) + MAP - 1), board.map, board.map);
	if (m->guarded) {
		wiring = (struct TaitoGuardWiring) { .program = guard->data };
		taitoGuardWire(&board.guard, &wiring);
	}
	tonesWire(&board.sound, &tones, sound->data, BASE_HERTZ);

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) BASE_HERTZ / TICKS_FRAME;
	arcOutput.soundRate = TONES_RATE;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { board.ram, sizeof(board.ram), (uint32_t) m->ram << 8 };
	arcWatched[1] = (struct ArcWork) { board.map, sizeof(board.map), (uint32_t) m->map << 8 };
	arcWatched[2] = (struct ArcWork) { board.lists, sizeof(board.lists), (uint32_t) m->lists << 8 };
	arcWatched[3] = (struct ArcWork) { board.pages[0], sizeof(board.pages), 0xC000 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	return true;
}

static void unload(void) {
	free(hw.characters);
	memset(&hw, 0, sizeof(hw));
}

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	arcZ80Power(&board.cpu);
	tonesPower();
	if (hw.machine->guarded) {
		taitoGuardPower();
	}
	bankSet();
	pageSet();
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

// From one blank's start to the next
static void frame(void) {
	board.cpu.irq |= !board.late;
	board.late = 0;
	board.cpu.vector = 0xFF;
	arcZ80Run(&board.cpu, &bus, arcCycles(&board.clock, TICKS_FRAME));
	guardTo(TICKS_FRAME);
	static int32_t sums[2 * ARC_SOUND_MAX];
	arcSoundFinish(sums, tonesFrame(TICKS_FRAME, sums));
	show();
	arcZ80Frame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
	int64_t const guard = arcClockFrame(&board.guardClock, TICKS_FRAME);
	if (hw.machine->guarded) {
		board.guard.cpu.clock -= guard;
	}
}

static void mode(void) {
}

const struct ArcBoard love40Board = { "Taito's sports boards of 1984", load, unload, power, frame, mode };
