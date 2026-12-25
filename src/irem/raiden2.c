/* Copyright (c) Olivier Galibert, Angelo Salese, David Haywood, Tomasz Slanina
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later AND GPL-2.0-or-later
 *
 * After MAME's seibu/raiden2.cpp and seibu/raiden2_v.cpp (LGPL-2.1+). */

// Seibu's boards of 1993 to 1995 with a V30: a coprocessor (seibucop) that moves the objects in the V30's RAM, sees which of them touch, fades the
// colors and copies maps and colors to where the picture is made from (seibupicture), a chip that makes the list of sprites out of the objects, and
// the common sound side (seibusound) with a YM2151 or a YM3812 and one or two MSM6295s.

#include "raiden2.h"
#include "../cpunec.h"
#include "seibucop.h"
#include "seibupicture.h"
#include "seibusound.h"

#include <stdio.h>
#include <string.h>

enum {
	MAIN_HERTZ = 16000000, LINE = 1024, LINES = 282, TICKS_FRAME = LINE * LINES,  // (a tick is one of the V30's clocks, two of them a dot)
	WIDTH = 320, SOUND_HERTZ = 28636363 / 8, OKI_HERTZ = 28636363 / 28, SOUND_BANK = 0x401A, VECTOR = 0x30,
	RAM = 0x20000,
};
enum Kind { RAIDEN2, RAIDENDX, ZEROTEAM, XSEDAE };
enum Port { DSW, SYSTEM, PLAYERS, MORE_PLAYERS, PORTS };
static const struct Machine {
	const char* name;
	uint8_t kind;
	uint16_t height;
	bool after;                          // the picture is made at the blank's end, not at its start
	uint32_t bodies, maps, colors;       // where the program has the sprites, and what it lets the coprocessor copy
	struct SeibuPictureWires picture;
	uint8_t fore;                        // which tiles the map in front has at first
} machines[] = {
	{ "raiden2", RAIDEN2, 240, false, 0x0C000, 0x0D000, 0x1F000, { SEIBU_SEI252, UINT32_MAX, true, seibuMixedRaiden }, 6 },
	{ "raidendx", RAIDENDX, 240, false, 0x0C000, 0x0D000, 0x1F000, { SEIBU_SEI252, UINT32_MAX, true, seibuMixedRaiden }, 6 },
	{ "zeroteam", ZEROTEAM, 256, true, 0x0F000, 0x0B800, 0x0E000, { SEIBU_SEI251, 0x400000, false, seibuMixedTeam }, 2 },
	{ "xsedae", XSEDAE, 256, false, 0x0F000, 0x0B800, 0x0E000, { SEIBU_PLAIN, 0, false, NULL }, 2 },
};

static struct {
	struct ArcNec cpu;
	struct ArcClock clock;
	struct SeibuPicture picture;
	struct SeibuCop cop;
	struct SeibuObjects objects;
	uint64_t cycles;                     // the V30's, up to this frame
	uint8_t ram[RAM];
	uint16_t bank, fore;                 // of the program, and what the program wrote for the map in front
	uint16_t more[4];
	uint8_t late, spare[7];
} board;
static struct {
	const struct Machine* machine;
	const uint32_t* port[PORTS];
	const uint8_t* program;
	uint32_t size;
} hw;
static struct ArcNecBus bus;

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arcNecNow());
}

static void combine(uint16_t* to, uint16_t data, uint16_t mask) {
	*to = (uint16_t) ((*to & ~mask) | (data & mask));
}

// --- What the coprocessor sees ---

static uint16_t copRead(uint32_t at) {
	at &= 0xFFFFE;
	const uint8_t* const page = bus.read[at >> 10];
	return page ? (uint16_t) (page[at & 0x3FE] | page[(at & 0x3FE) + 1] << 8) : bus.readOther(at, 0xFFFF);
}

static void copWrite(uint32_t at, uint16_t data, uint16_t mask) {
	at &= 0xFFFFE;
	uint8_t* const page = bus.write[at >> 10];
	if (!page) {
		bus.writeOther(at, data, mask);
		return;
	}
	if (mask & 0xFF) {
		page[at & 0x3FE] = (uint8_t) data;
	}
	if (mask & 0xFF00) {
		page[(at & 0x3FE) + 1] = (uint8_t) (data >> 8);
	}
}

static void tileWrite(unsigned at, uint16_t data) {
	board.picture.cells[at % SEIBU_CELLS] = data;
}

static void colorWrite(unsigned at, uint16_t data) {
	board.picture.colors[at % SEIBU_COLORS] = data;
}

static uint64_t cyclesNow(void) {
	return board.cycles + (uint64_t) arcNecNow();
}

static const struct SeibuCopBus copBus = { copRead, copWrite, tileWrite, colorWrite, cyclesNow, false };

// --- The V30's bus ---

static void bankSet(void) {
	bool const later = hw.machine->kind == RAIDENDX;
	uint32_t const size = later ? 0x10000 : 0x20000, from = later ? 0x100000 + board.bank * size : board.bank * size;
	arcNecMap(&bus, 0x20000, 0x20000 + size - 1, from + size <= hw.size ? hw.program + from : NULL, NULL);
}

static unsigned pictureAt(uint32_t at) {
	return hw.machine->kind == RAIDENDX ? seibuPictureOther(at & 0x3E) : at & 0x3E;
}

static uint16_t readOther(uint32_t at, uint16_t mask) {
	uint16_t data = 0;
	(void) mask;
	if (at >> 10 != 1) {
		return 0;
	}
	if (at >= 0x600 && at < 0x640) {
		return seibuPictureRead(&board.picture, pictureAt(at));
	}
	if (at >= 0x700 && at < 0x720) {
		return seibuSoundRead(nowTicks(), at >> 2 & 7);
	}
	if (at >= 0x4D0 && at < 0x4D8) {
		return board.more[(at - 0x4D0) >> 1];
	}
	switch (at) {
	case 0x470: return hw.machine->kind == XSEDAE ? 0 : board.fore;
	case 0x740: return (uint16_t) *hw.port[DSW];
	case 0x744: return (uint16_t) *hw.port[PLAYERS];
	case 0x748: return hw.machine->kind >= ZEROTEAM ? (uint16_t) *hw.port[MORE_PLAYERS] : 0;
	case 0x74C: return (uint16_t) *hw.port[SYSTEM];
	default: break;
	}
	return seibuObjectsRead(&board.objects, at, &data) || seibuCopRead(&board.cop, &copBus, at, &data) ? data : 0;
}

static void foreWrite(uint16_t data, uint16_t mask) {        // the tiles of the map in front; raidendx' program has its bank here too
	unsigned const kind = hw.machine->kind;
	if (kind >= ZEROTEAM) {
		return;
	}
	combine(&board.fore, data, mask);
	if (kind == RAIDENDX) {
		board.picture.banks[SEIBU_FORE] = 4 | (board.fore >> 4 & 3);
		board.bank = board.fore >> 12;
		bankSet();
	} else if (mask & 0xFF00) {
		board.picture.banks[SEIBU_FORE] = (uint8_t) (4 | data >> 14);
	}
}

static void writeOther(uint32_t at, uint16_t data, uint16_t mask) {
	unsigned const kind = hw.machine->kind;
	if (at >> 10 != 1) {
		return;
	}
	if (at >= 0x600 && at < 0x640) {
		seibuPictureWrite(&board.picture, pictureAt(at), data, mask);
		return;
	}
	if (at >= 0x700 && at < 0x720) {
		if (mask & 0xFF) {
			seibuSoundWrite(nowTicks(), at >> 2 & 7, (uint8_t) data);
		}
		return;
	}
	if (at >= 0x4D0 && at < 0x4D8) {
		combine(&board.more[(at - 0x4D0) >> 1], data, mask);
		return;
	}
	switch (at) {
	case 0x470: foreWrite(data, mask); return;
	case 0x68E: memcpy(board.picture.bodies, board.ram + hw.machine->bodies, sizeof(board.picture.bodies)); return;
	case 0x6CA:
		if ((kind == RAIDEN2 || kind == ZEROTEAM) && mask & 0xFF00) {
			board.bank = !(data & 0x8000);
			bankSet();
		}
		return;
	case 0x6CC:
		if (kind < ZEROTEAM && mask & 0xFF) {
			board.picture.banks[SEIBU_BACK] = (uint8_t) ((data & 1) << 1), board.picture.banks[SEIBU_MID] = (uint8_t) (1 | (data & 2));
		}
		return;
	default: break;
	}
	if (!seibuObjectsWrite(&board.objects, &copBus, at, data)) {
		seibuCopWrite(&board.cop, &copBus, at, data, mask);
	}
}

static uint8_t taken(void) {
	board.cpu.irq = 0;
	return VECTOR;
}

// --- The board's side ---

static void clockSet(void) {
	board.clock.hertz = (uint64_t) MAIN_HERTZ * arcCpuPercent / 100, board.clock.base = MAIN_HERTZ;
}

static void stateLoaded(void) {
	clockSet();
	board.clock.rest %= board.clock.base;
	board.bank &= hw.machine->kind == RAIDENDX ? 15 : 1;
	seibuPictureLoaded(&board.picture);
	seibuCopLoaded(&board.cop);
	bankSet();
	arcNecLoaded(&board.cpu, &bus);
}

static void unload(void) {
	seibuPictureFree();
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	static const char* const portNames[PORTS] = { "DSW", "SYSTEM", "P1_P2", "P3_P4" };
	const char* const name = arcGame.set->machine;
	memset(&hw, 0, sizeof(hw));
	for (size_t i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		hw.machine = !strcmp(name, machines[i].name) ? &machines[i] : hw.machine;
	}
	if (!hw.machine) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", name);
		return false;
	}
	const struct Machine* const m = hw.machine;
	const struct ArcMemory* const program = arcMemory("maincpu");
	unsigned const voices = m->kind < ZEROTEAM ? 2 : 1;
	bool const small = m->kind == ZEROTEAM;          // its FM chip
	struct SeibuWires const wires = {
		.chip = small ? SEIBU_YM3812 : SEIBU_YM2151, .hertz = SOUND_HERTZ, .okiHertz = OKI_HERTZ, .voices = voices, .bank = SOUND_BANK,
		.fm = small ? 1.0 : 0.50, .spoken = 0.40,
	};
	if (!program || program->size < 0x100000 || !seibuPictureLoad(&m->picture)) {
		unload();
		snprintf(problem, size, "ROMs are missing");
		return false;
	}
	hw.program = program->data, hw.size = program->size;
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(portNames[i]);
	}
	memset(&bus, 0, sizeof(bus));
	bus.kind = ARC_V30, bus.readOther = readOther, bus.writeOther = writeOther, bus.vector = taken;
	arcNecMap(&bus, 0x00000, RAM - 1, board.ram, board.ram);
	arcNecMap(&bus, 0x00400, 0x007FF, NULL, NULL);
	arcNecMap(&bus, 0x20000, 0xFFFFF, hw.program + 0x20000, NULL);

	arcOutput.width = WIDTH, arcOutput.height = m->height;
	arcOutput.aspect = 4.0 / 3.0, arcOutput.frameRate = (double) MAIN_HERTZ / TICKS_FRAME;
	arcWork = (struct ArcWork) { board.ram, sizeof(board.ram), 0 };
	arcWatched[0] = (struct ArcWork) { board.ram + 0x800, 0xB000, 0x800 };
	arcWatched[1] = (struct ArcWork) { board.ram + m->bodies, 0x1000, m->bodies };
	arcWatched[2] = (struct ArcWork) { board.ram + m->maps, 0x2800, m->maps };
	arcWatched[3] = (struct ArcWork) { board.ram + m->colors, 0x1000, m->colors };
	arcStatePart(&board, sizeof(board), stateLoaded);
	if (!seibuSoundLoad(&wires, MAIN_HERTZ)) {
		unload();
		snprintf(problem, size, "ROMs are missing");
		return false;
	}
	return true;
}

static void power(void) {
	memset(&board, 0, sizeof(board));
	board.late = arcMameLike;                        // (MAME's screens start at a blank that nobody is told of)
	clockSet();
	seibuPicturePower(&board.picture);
	seibuCopPower(&board.cop);
	board.picture.banks[SEIBU_FORE] = hw.machine->fore, board.picture.banks[SEIBU_MID] = 1;
	board.bank = hw.machine->kind != RAIDENDX;
	bankSet();
	seibuSoundPower();
	arcNecPower(&board.cpu, &bus);
}

// From one blank's start to the next, or from one's end to the next one's
static void frame(void) {
	const struct Machine* const m = hw.machine;
	uint32_t const blank = (uint32_t) (LINES - m->height) * LINE, length = m->after && board.late ? blank : TICKS_FRAME;
	clockSet();
	if (!board.late) {
		arcNecRun(&board.cpu, &bus, arcCycles(&board.clock, m->after ? length - blank : 0));
		board.cpu.irq = 1;
	}
	board.late = 0;
	arcNecRun(&board.cpu, &bus, arcCycles(&board.clock, length));
	seibuPictureDraw(&board.picture);
	seibuSoundFrame(length);
	int64_t const passed = arcClockFrame(&board.clock, length);
	board.cycles += (uint64_t) passed;
	arcNecFrame(&board.cpu, &bus, passed);
}

static void mode(void) {
}

const struct ArcBoard raiden2Board = { "Seibu's V30 boards of 1993", load, unload, power, frame, mode };
