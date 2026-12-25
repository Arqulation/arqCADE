/* Copyright (c) Nicola Salmoria
 * Copyright (c) David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's vsystem/aerofgt.cpp and vsystem/taotaido.cpp (BSD-3-Clause). */

// Video System's boards of 1992 and 1993 with the VS9108 for sprites (vsspr.h) and VS9209s for the ports: a 68000, and either two maps of small tiles
// (aerofgt) or one of large ones that has a place of its own for each line (taotaido). The sprites are seen one blank after they were written, or two.
// The sound's side is in vssound.c.

#include "aerofgt.h"
#include "vssound.h"
#include "vsspr.h"
#include "../vs9209.h"

#include <stdio.h>
#include <string.h>

enum {
	WIDTH = 320, HEIGHT = 224, LINES = 256, TICKS_LINE = 400, TICKS_FRAME = LINES * TICKS_LINE, TICKS_HERTZ = TICKS_FRAME / 100,
	MAP = 0x1000, BODIES = 0x1000, LOOKS = 0x8000, WORK = 0x8000, COLORS = 0x800, PLACES = 0x400, CLEAR = 15,  // words
};
enum Port { P1, P2, SYSTEM, DSW1, DSW2, DSW3, JP, P3, P4, PORTS, WAITS, NO_PORT };
static const struct Machine {
	const char* name;
	bool lines;                       // the one with the large tiles
	uint16_t rate;                    // blanks in a hundred seconds; 61.31 Hz has been measured
	uint32_t hertz, program;
	uint32_t maps, bodies, looks, work, palette, places;  // where they are on the bus
	uint32_t paletteSize, placesSize, looksSize;           // bytes
	uint8_t pins[2][8];               // of the VS9209s
	uint16_t bodyPens;
	uint8_t bodyColors;
} machines[] = {
	{ "aerofgt", false, 6131, 10000000, 0x80000, 0x1B2000, 0x1D0000, 0x1C0000, 0xFEF000, 0x1A0000, 0x1B0000, 0x800, 0x800, 0x8000,
		{ { NO_PORT, NO_PORT, NO_PORT, NO_PORT, NO_PORT, NO_PORT, NO_PORT, NO_PORT }, { P1, P2, SYSTEM, DSW1, DSW2, NO_PORT, WAITS, JP } }, 512, 31 },
	{ "taotaido", true, 6000, 16000000, 0x100000, 0x800000, 0xA00000, 0xC00000, 0xFE0000, 0xFFC000, 0xFFE000, 0x1000, 0x400, 0x10000,
		{ { P1, P2, SYSTEM, DSW1, DSW2, DSW3, NO_PORT, JP }, { P3, P4, NO_PORT, NO_PORT, NO_PORT, NO_PORT, NO_PORT, NO_PORT } }, 0, 63 },
};

static struct {
	struct Arc68k cpu;
	struct ArcClock clock;
	uint16_t work[WORK], maps[2 * MAP], palette[COLORS], places[PLACES], bodies[BODIES], looks[LOOKS];
	uint16_t laterBodies[2][BODIES], laterLooks[2][LOOKS];  // as they were at the last blank, and at the one before that
	uint16_t extra[9];                                      // two small pieces of RAM beside aerofgt's places
	uint16_t scrollY[2], banks[4];                          // aerofgt's; eight bits for each bank of the maps' tiles
	uint8_t bodyBanks[8];
	struct Vs9209 ports[2];
	uint8_t late;
	uint8_t spare[5];
} board;
static struct {
	const struct Machine* machine;
	const uint32_t* port[PORTS];
	uint16_t* program;
	struct ArcTiles tiles, bodies;
} hw;
static struct Arc68kBus bus;
static uint16_t dots[HEIGHT * WIDTH], numbers[COLORS];
static uint8_t there[HEIGHT * WIDTH];
static struct ArcCanvas canvas = { dots, WIDTH, HEIGHT, 0, 0, WIDTH, HEIGHT };

static inline void put(uint16_t* to, uint16_t data, uint16_t mask) {
	*to = (uint16_t) ((*to & ~mask) | (data & mask));
}

// --- The picture ---

static unsigned bankOf(unsigned n) {
	return n & 1 ? board.banks[n >> 1] & 0xFFu : board.banks[n >> 1] >> 8;
}

static void smallLine(unsigned l, int line) {
	unsigned const row = ((unsigned) line + board.scrollY[l]) & 511, x = l ? board.places[0x200] - 20u : board.places[0] - 18u;
	uint16_t* const to = dots + line * WIDTH;
	for (unsigned i = 0; i < WIDTH; i++) {
		unsigned const at = (i + x) & 511, w = board.maps[l * MAP + (row >> 3) * 64 + (at >> 3)];
		unsigned const tile = (w & 0x7FF) | bankOf(l << 2 | (w >> 11 & 3)) << 11;
		uint8_t const dot = hw.tiles.dots[(size_t) (tile % hw.tiles.count) * 64 + (row & 7) * 8 + (at & 7)];
		if (!l || dot != CLEAR) {
			to[i] = (uint16_t) (l * 256 + (w >> 13) * 16 + dot);
			there[line * WIDTH + (int) i] = l ? VS_FRONT : 0;
		}
	}
}

static void largeLine(int line) {
	unsigned const x = (board.places[2 * line] >> 4) + 30u, row = (board.places[2 * line + 1] >> 4) & 1023u;
	uint16_t* const to = dots + line * WIDTH;
	for (unsigned i = 0; i < WIDTH; i++) {
		unsigned const at = (i + x) & 2047, column = at >> 4, w = board.maps[(column & 63) | (row >> 4) << 6 | (column & 64) << 6];
		unsigned const tile = (w & 0x1FF) | bankOf(w >> 9 & 7) << 9;
		to[i] = (uint16_t) (0x300 + (w >> 12) * 16 + hw.tiles.dots[(size_t) (tile % hw.tiles.count) * 256 + (row & 15) * 16 + (at & 15)]);
	}
}

static uint32_t looked(uint32_t number) {     // (aerofgt has half as many)
	return hw.machine->lines ? board.laterLooks[1][number & (LOOKS - 1)] : board.laterLooks[0][number & (LOOKS / 2 - 1)];
}

static uint32_t banked(uint32_t number) {
	uint32_t const tile = looked(number);
	return tile > 0x3FFF ? (tile & 0x7FF) | (uint32_t) board.bodyBanks[tile >> 11 & 7] << 11 : tile;
}

static void draw(void) {
	static uint32_t hues[COLORS];
	bool const large = hw.machine->lines;
	for (unsigned i = 0; i < COLORS; i++) {
		unsigned const c = board.palette[i], red = c >> 10 & 31, green = c >> 5 & 31, blue = c & 31;
		hues[i] = (red << 3 | red >> 2) << 16 | (green << 3 | green >> 2) << 8 | (blue << 3 | blue >> 2);
	}
	for (int line = 0; line < HEIGHT; line++) {
		if (large) {
			largeLine(line);
		} else {
			smallLine(0, line), smallLine(1, line);
		}
	}
	struct VsSprites2 const all = { board.laterBodies[large], BODIES / 8, &hw.bodies, numbers + hw.machine->bodyPens, hw.machine->bodyColors,
		large ? banked : looked, 0, 0, 32, 32, NULL };
	vsSprites2Draw(&canvas, large ? NULL : there, &all);
	arcCanvasShow(&canvas, 0, 0, hues);
}

static void blankCopies(void) {
	memcpy(board.laterBodies[1], board.laterBodies[0], sizeof(board.bodies));
	memcpy(board.laterBodies[0], board.bodies, sizeof(board.bodies));
	memcpy(board.laterLooks[1], board.laterLooks[0], sizeof(board.looks));
	memcpy(board.laterLooks[0], board.looks, sizeof(board.looks));
}

// --- The bus ---

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arc68kNow());
}

static void taken(int level) {
	(void) level;
	arc68kIrq(&board.cpu, 0);
}

static uint8_t portsRead(unsigned chip, unsigned port) {
	uint8_t const which = hw.machine->pins[chip][port];
	uint8_t const pins = which == NO_PORT ? 0 : which == WAITS ? vsSoundWaits(nowTicks()) : (uint8_t) *hw.port[which];
	return vs9209Read(&board.ports[chip], port, pins);
}

static uint16_t* wordAt(uint32_t address) {  // of the memories that don't fill a page
	const struct Machine* const m = hw.machine;
	if (address - m->palette < m->paletteSize) {
		return &board.palette[(address - m->palette) >> 1];
	} else if (address - m->places < m->placesSize) {
		return &board.places[(address - m->places) >> 1];
	} else if (!m->lines && address == 0x1B0800) {
		return &board.extra[0];
	}
	return !m->lines && address >= 0x1B0FF0 && address < 0x1B1000 ? &board.extra[1 + (address >> 1 & 7)] : NULL;
}

static uint16_t readOther(uint32_t address, uint16_t mask) {
	(void) mask;
	unsigned const at = address & 0xFFFF;
	if (address >= 0xFFFF80 && address < 0xFFFFC0) {
		return at & 0x10 ? 0 : portsRead(at >> 5 & 1, at >> 1 & 7);
	} else if (address == 0xFFFFE0 && hw.machine->lines) {
		return vsSoundWaits(nowTicks());
	}
	const uint16_t* const word = wordAt(address);
	return word ? *word : 0;
}

static void writeOther(uint32_t address, uint16_t data, uint16_t mask) {
	bool const low = mask & 0x00FF, large = hw.machine->lines;
	unsigned const at = address & 0xFF;
	if (address < 0xFFFF00) {
		uint16_t* const word = wordAt(address);
		if (word) {
			put(word, data, mask);
		}
	} else if (at == 0xC0) {
		if (low) {
			vsSoundSend(nowTicks(), (uint8_t) data);
		}
	} else if (at >= 0xA0 && at < 0xC0) {
		if (low) {
			vs9209Write(&board.ports[1], at >> 1 & 15, (uint8_t) data);
		}
	} else if (large) {
		if (at >= 0x80 && at < 0xA0 && low) {
			vs9209Write(&board.ports[0], at >> 1 & 15, (uint8_t) data);
		} else if (at >= 0x08 && at < 0x10) {
			put(&board.banks[at >> 1 & 3], data, mask);
		} else if (at >= 0x40 && at < 0x48) {
			board.bodyBanks[at & 6] = mask & 0xFF00 ? (uint8_t) (data >> 8) : board.bodyBanks[at & 6];
			board.bodyBanks[(at & 7) | 1] = low ? (uint8_t) data : board.bodyBanks[(at & 7) | 1];
		}
	} else if (at >= 0x80 && at < 0x88) {
		put(&board.banks[at >> 1 & 3], data, mask);
	} else if (at == 0x88 || at == 0x90) {
		put(&board.scrollY[at == 0x90], data, mask);
	}
}

// --- Loading ---

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) hw.machine->hertz * arcCpuPercent / 100;
	board.clock.base = (uint64_t) hw.machine->rate * TICKS_HERTZ;
	board.clock.rest %= board.clock.base;
}

static void stateLoaded(void) {
	clocksSet();
	board.late &= 1;
	arc68kLoaded(&board.cpu);
}

static bool tilesLoad(struct ArcTiles* to, const char* tag, unsigned side, bool lowFirst) {
	const struct ArcMemory* const rom = arcMemory(tag);
	if (!rom || rom->size < 128) {
		return false;
	}
	struct ArcLayout l = { .width = (uint8_t) side, .height = (uint8_t) side, .planes = 4, .plane = { 0, 1, 2, 3 } };
	l.step = side * side * 4, l.count = (uint32_t) rom->size * 8 / l.step;
	for (unsigned i = 0; i < side; i++) {
		l.x[i] = (i ^ lowFirst) * 4, l.y[i] = i * side * 4;
	}
	return arcTilesLoad(to, rom, &l);
}

static void unload(void) {
	arcTilesFree(&hw.tiles), arcTilesFree(&hw.bodies);
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	static const char* const portNames[PORTS] = { "P1", "P2", "SYSTEM", "DSW1", "DSW2", "DSW3", "JP", "P3", "P4" };
	static const struct VsSoundWires sound = {
		.chip = 0x00, .bank = 0x04, .latch = 0x0C, .heard = 0x08, .banks = 4, .hertz = 5000000, .chipHertz = 8000000, .fm = 1, .psg = 0.75,
	};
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
	struct ArcMemory* const program = (struct ArcMemory*) arcMemory("maincpu");
	const struct ArcMemory* const talker = arcMemory("audiocpu");
	if (!program || program->size < m->program || !talker || talker->size < 0x20000 || !tilesLoad(&hw.tiles, m->lines ? "bgtiles" : "tiles", m->lines ? 16 : 8, m->lines)
		|| !tilesLoad(&hw.bodies, "sprites", 16, m->lines)) {
		unload();
		snprintf(problem, size, "ROMs are missing");
		return false;
	}
	hw.program = (uint16_t*) (void*) program->data;
	arcWordsToHost(program->data, program->size);
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(i == JP && !m->lines ? "JP1" : portNames[i]);
	}
	for (unsigned i = 0; i < COLORS; i++) {
		numbers[i] = (uint16_t) i;
	}
	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.acknowledge = taken;
	arc68kMap(&bus, 0, m->program - 1, hw.program, NULL);
	arc68kMap(&bus, m->maps, m->maps + sizeof(board.maps) - 1, board.maps, board.maps);
	arc68kMap(&bus, m->bodies, m->bodies + sizeof(board.bodies) - 1, board.bodies, board.bodies);
	arc68kMap(&bus, m->looks, m->looks + m->looksSize - 1, board.looks, board.looks);
	arc68kMap(&bus, m->work, m->work + sizeof(board.work) - 1, board.work, board.work);
	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.aspect = 4.0 / 3.0, arcOutput.frameRate = m->rate / 100.0;
	arcWork = (struct ArcWork) { (uint8_t*) board.work, sizeof(board.work), m->work };
	arcWatched[0] = arcWork;
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.maps, sizeof(board.maps), m->maps };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) board.bodies, sizeof(board.bodies), m->bodies };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) board.looks, m->looksSize, m->looks };
	arcWatched[4] = (struct ArcWork) { (uint8_t*) board.palette, m->paletteSize, m->palette };
	arcStatePart(&board, sizeof(board), stateLoaded);
	vsSoundLoad(&sound, talker->data, talker->data, (uint32_t) m->rate * TICKS_HERTZ);
	return true;
}

static void power(void) {
	memset(&board, 0, sizeof(board));
	board.late = arcMameLike;                // (MAME's screens start at a blank that nobody is told of)
	clocksSet();
	vsSoundPower();
	arc68kPower(&board.cpu, &bus);
}

// From one blank's start to the next
static void frame(void) {
	clocksSet();
	if (!board.late) {
		blankCopies();
		arc68kIrq(&board.cpu, 1);            // (until it is taken)
	}
	board.late = 0;
	arc68kRun(&board.cpu, &bus, arcCycles(&board.clock, TICKS_FRAME));
	draw();
	arc68kFrame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
	vsSoundFrame(TICKS_FRAME);
}

static void mode(void) {
}

const struct ArcBoard aerofgtBoard = { "Video System's boards of 1992 and 1993", load, unload, power, frame, mode };
