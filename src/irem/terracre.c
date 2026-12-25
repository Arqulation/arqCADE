/* Copyright (c) Carlos A. Lozano
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's nichibutsu/terracre.cpp (BSD-3-Clause). */

// Nichibutsu's TC, AT and BK boards of 1985 to 1987: a 68000, a map of 16x16 tiles that moves, one of letters above it that doesn't, 64 sprites, and the
// sound that all of its boards of the time have (ncbsound.h). The later two have a 1412M2, which the program asks for pieces of itself.

#include "terracre.h"
#include "nb1412.h"
#include "ncbcolors.h"
#include "ncbsound.h"

#include <stdio.h>
#include <string.h>

enum {
	HERTZ = 24000000, TICKS_FRAME = HERTZ / 60,  // (60 Hz is MAME's guess)
	MAIN_HERTZ = 8000000,
	WIDTH = 256, HEIGHT = 224, TOP = 16,
	WORK = 0x1000, MAP = 0x800, LIST = 0x100,    // words
};
enum Port { PORT_0, PORT_1, PORT_2, PORT_3, PORTS };
enum { TEXT_OFF = 0x1000, MAP_OFF = 0x2000 };    // in the word that says how far the map has moved across
enum { BLACK = NCB_COLORS };                     // what is there without the map

static const struct Machine {
	const char* name;
	bool later, locked, turned;                  // the AT's and BK's addresses; with the 1412M2; the ports in the other order (a copy)
	bool opn;
} machines[] = {
	{ "ym3526", false, false, false, false }, { "ym2203", false, false, false, true }, { "amazon_1412m2", true, true, false, false },
	{ "amazon_base", true, false, false, false }, { "horekidb2", true, false, true, false },
};

static struct {
	struct Arc68k cpu;
	struct ArcClock clock;
	struct Nb1412 guard;
	uint16_t across, down;
	uint8_t flip, late;
	uint8_t spare[2];
	uint16_t work[WORK], more[MAP], map[MAP], text[MAP];  // more: what the TC has beyond its map
	uint16_t list[LIST];                         // the sprites, as they were at the last blank
} board;
static struct {
	const struct Machine* machine;
	const uint32_t* port[PORTS];
	const uint8_t* banks;                        // a PROM: which colors a sprite has, by its number
	const struct ArcMemory* guard;
	struct ArcTiles letters, tiles, bodies;
	uint32_t colors[NCB_COLORS + 1];
	uint16_t letterPens[16], pens[16][16], bodyPens[256][16];
} hw;
static struct Arc68kBus bus;
static uint16_t dots[HEIGHT * WIDTH];

// --- Drawing ---

static struct ArcCell mapCell(unsigned column, unsigned row) {
	unsigned const t = board.map[column * 32 + row];
	return (struct ArcCell) { t & 0x3FF, hw.pens[t >> 11 & 15], false, false };
}

static struct ArcCell textCell(unsigned column, unsigned row) {
	return (struct ArcCell) { board.text[column * 32 + row] & 0xFF, hw.letterPens, false, false };
}

static void bodiesDraw(struct ArcCanvas* c) {
	bool const more = hw.bodies.count > 0x200;
	for (const uint16_t* s = board.list; s < board.list + LIST; s += 4) {
		unsigned const how = s[2];
		unsigned tile = s[1] & 0xFF, color = how >> 4 & 15, bank;
		if (more) {
			tile |= (how & 0x02) << 8 | (how & 0x10) << 4;
			bank = (tile & 0xFC) >> 1 | (tile & 0x200) >> 2 | (tile & 0x100) >> 8;
			color &= 14;
		} else {
			tile |= (how & 0x02) << 7;
			bank = tile >> 1;
		}
		bool const flipX = how & 4, flipY = how & 8;
		int const x = (s[3] & 0xFF) - 0x80 + (how & 1 ? 256 : 0), y = 240 - (s[0] & 0xFF);
		arcDraw(c, &hw.bodies, tile, hw.bodyPens[(hw.banks[bank] & 15) << 4 | color], flipX != board.flip, flipY != board.flip, board.flip ? 240 - x : x,
			(board.flip ? 240 - y : y) - TOP);
	}
}

static void draw(void) {
	struct ArcCanvas c = { .dots = dots, .width = WIDTH, .height = HEIGHT };
	arcCanvasStart(&c, BLACK);
	if (!(board.across & MAP_OFF)) {
		arcMap(&c, &hw.tiles, 64, 32, board.across, board.down + TOP, board.flip, board.flip, mapCell);
	}
	bodiesDraw(&c);
	if (!(board.across & TEXT_OFF)) {
		arcMap(&c, &hw.letters, 64, 32, 0, TOP, board.flip, board.flip, textCell);
	}
	arcCanvasShow(&c, 0, 0, hw.colors);
}

// --- The 68000's bus ---

static void put(uint16_t* word, uint16_t data, uint16_t mask) {
	*word = (uint16_t) ((*word & ~mask) | (data & mask));
}

static uint16_t readOther(uint32_t address, uint16_t mask) {
	unsigned const at = address & 0xFFE;
	(void) mask;
	switch (address >> 12) {
	case 0x24: case 0x44:
		return (address >> 12 == 0x44) == hw.machine->later && at < 8 ? (uint16_t) *hw.port[hw.machine->turned ? 3 - at / 2 : at / 2] : 0;
	case 0x70: return hw.machine->locked && !at ? nb1412Read(&board.guard, hw.guard) : 0;
	default: return 0;
	}
}

static void writeOther(uint32_t address, uint16_t data, uint16_t mask) {
	unsigned const page = address >> 12, at = address & 0xFFE;
	if (page == (hw.machine->later ? 0x46 : 0x26)) {
		switch (at) {
		case 0x0: board.flip = mask & 0xFF ? data >> 2 & 1 : board.flip; break;
		case 0x2: put(&board.across, data, mask); break;
		case 0x4: put(&board.down, data, mask); break;
		case 0xC: ncbSoundSend(arcTicks(&board.clock, arc68kNow()), (uint8_t) data); break;
		default: break;
		}
	} else if (page == 0x70 && hw.machine->locked && mask & 0xFF) {
		if (at == 0) {
			nb1412Write(&board.guard, (uint8_t) data, 0);
			board.guard.timer = board.guard.sample = INT64_MAX;  // (nobody asks for either here)
		} else if (at == 2) {
			nb1412Select(&board.guard, (uint8_t) data);
		}
	}
}

static void taken(int level) {
	(void) level;
	arc68kIrq(&board.cpu, 0);
}

// --- Loading ---

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) MAIN_HERTZ * arcCpuPercent / 100, board.clock.base = HERTZ;
}

static void stateLoaded(void) {
	clocksSet();
	board.clock.rest %= HERTZ;
	arc68kLoaded(&board.cpu);
	nb1412Loaded(&board.guard);
	board.flip &= 1, board.late &= 1;
}

static void unload(void) {
	arcTilesFree(&hw.letters), arcTilesFree(&hw.tiles), arcTilesFree(&hw.bodies);
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	static const char* const tags[2][PORTS] = { { "P1", "P2", "SYSTEM", "DSW" }, { "IN0", "IN1", "IN2", "IN3" } };
	static const uint8_t order[4] = { 1, 0, 3, 2 };
	const struct ArcMemory *const program = arcMemory("maincpu"), *const proms = arcMemory("proms"), *const banks = arcMemory("palbank_prom");
	memset(&hw, 0, sizeof(hw));
	for (unsigned i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		hw.machine = strcmp(arcGame.set->machine, machines[i].name) ? hw.machine : &machines[i];
	}
	const struct Machine* const m = hw.machine;
	hw.guard = arcMemory("prot_chip");
	struct NcbSoundWires const sound = { .chip = m && m->opn ? NCB_YM2203 : NCB_YM3526, .ram = 0xC000, .ramEnd = 0xCFFF,
		.fm = m && m->opn ? 0.241517 : 0.2558, .dac = { m && m->opn ? 0.219561 : 0.2326, m && m->opn ? 0.483035 : 0.5116 } };
	if (!m || !program || program->size < 0x20000 || !proms || proms->size < 0x400 || !banks || banks->size < 0x100
			|| (m->locked && (!hw.guard || !hw.guard->size || hw.guard->size & (hw.guard->size - 1)))
			|| !ncbTiles(&hw.letters, "fgtiles", 8) || !ncbTiles(&hw.tiles, "bgtiles", 16) || !ncbBodies(&hw.bodies, "sprites", order)
			|| !ncbSoundLoad(&sound, HERTZ)) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	arcWordsToHost(program->data, program->size);
	hw.banks = banks->data;
	ncbColors(proms->data, hw.colors);
	ncbBanked(hw.pens, 0xC0, 16);
	ncbBodyPens(proms->data + NCB_LOOKUP, hw.bodyPens, hw.bodies.count > 0x200 ? 15 : 0);
	for (unsigned i = 0; i < 16; i++) {
		hw.letterPens[i] = i == 15 ? ARC_CLEAR : (uint16_t) i;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[m->later][i]);
	}

	uint32_t const work = m->later ? 0x40000 : 0x20000, text = m->later ? 0x50000 : 0x28000;
	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.acknowledge = taken;
	arc68kMap(&bus, 0x00000, 0x1FFFF, program->data, NULL);
	arc68kMap(&bus, work, work + (m->later ? 0xFFF : 0x1FFF), board.work, board.work);
	arc68kMap(&bus, work + 0x2000, work + 0x2FFF, NULL, board.map);
	if (!m->later) {
		arc68kMap(&bus, 0x23000, 0x23FFF, board.more, board.more);
	}
	arc68kMap(&bus, text, text + 0xFFF, board.text, board.text);

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) HERTZ / TICKS_FRAME, arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { (uint8_t*) board.work, sizeof(board.work), work };
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.map, sizeof(board.map), work + 0x2000 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) board.text, sizeof(board.text), text };
	arcStatePart(&board, sizeof(board), stateLoaded);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	nb1412Power(&board.guard);
	ncbSoundPower();
	arc68kPower(&board.cpu, &bus);
	board.late = arcMameLike;                    // (MAME's screens start at a blank that nobody is told of)
}

// From one blank's start to the next
static void frame(void) {
	clocksSet();
	memcpy(board.list, board.work, sizeof(board.list));
	if (!board.late) {
		arc68kIrq(&board.cpu, 1);
	}
	board.late = 0;
	arc68kRun(&board.cpu, &bus, arcCycles(&board.clock, TICKS_FRAME));
	draw();
	arc68kFrame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
	ncbSoundFrame(TICKS_FRAME);
}

static void mode(void) {
}

const struct ArcBoard terracreBoard = { "Nichibutsu's TC, AT and BK", load, unload, power, frame, mode };
