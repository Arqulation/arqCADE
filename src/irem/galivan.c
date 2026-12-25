/* Copyright (c) Luca Elia, Olivier Galibert
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's nichibutsu/galivan.cpp (BSD-3-Clause). */

// Nichibutsu's YN and DG boards of 1985 and 1986: a Z80, a large map of 16x16 tiles that stands in ROMs, letters above it, and 64 or 128 sprites, with the
// sound that all of its boards of the time have (ncbsound.h). On the later game a 1414M4 writes the texts, and says where the map is. A copy of that game has
// neither the chip nor its ROM, and brings the map's place bit by bit.

#include "galivan.h"
#include "nb1412.h"
#include "nb1414.h"
#include "ncbcolors.h"
#include "ncbsound.h"

#include <stdio.h>
#include <string.h>

enum {
	HERTZ = 6000000,                 // a tick: a dot, and the Z80's cycle
	LINE = 384, LINES = 263, TICKS_FRAME = LINE * LINES, BLANK = 240, TOP = 16, WIDTH = 256, HEIGHT = 224,
	WORK = 0x2000, TEXT = 0x800, LIST = 0x200, BANK = 0x2000, MAP = 0x4000,
};
enum Kind { FIRST, LATER, COPY };
enum Port { PLAYER1, PLAYER2, SYSTEM, SWITCHES1, SWITCHES2, SERVICE, PORTS };
enum { TEXT_OFF = 0x80, MAP_OFF = 0x40, TEXT_BELOW = 0x20 };  // in the upper byte that says how far the map has moved across, on the first game's boards

static struct {
	struct ArcZ80 cpu;
	struct ArcClock clock;
	struct Nb1412 guard;
	struct Nb1414 writer;
	uint32_t frames;                 // pictures shown
	uint32_t serial;                 // the copy's: the bits so far
	uint32_t seed;                   // of its random numbers
	uint8_t bits;
	uint8_t place[4];                // how far the map has moved: across, down, the low byte first
	uint8_t bank, extra, flip, off, late;
	uint8_t spare[2];
	uint8_t work[WORK], text[TEXT];  // the sprites are at the RAM's start
	uint8_t list[LIST];              // as they were at the last blank
} board;
static struct {
	const uint32_t* port[PORTS];
	const uint8_t *program, *extra, *map, *banks, *texts;
	const struct ArcMemory* guard;
	unsigned bankMost, listed;
	uint8_t kind;
	struct ArcTiles letters, tiles, bodies;
	uint32_t colors[NCB_COLORS];
	uint16_t letterPens[16][16], pens[16][16], bodyPens[256][16];
} hw;
static struct ArcZ80Bus bus;
static uint16_t dots[HEIGHT * WIDTH];

// --- Drawing ---

static struct ArcCell mapCell(unsigned column, unsigned row) {
	unsigned const at = hw.kind ? column * 32 + row : row * 128 + column;
	uint8_t const low = hw.map[at], how = hw.map[at + MAP];
	return (struct ArcCell) { low | (how & 3u) << 8, hw.pens[hw.kind ? (how >> 3 & 12) | (how >> 2 & 3) : how >> 3 & 15], false, false };
}

static struct ArcCell textCell(unsigned column, unsigned row) {
	unsigned at = column * 32 + row;
	if (hw.kind && at < NB1414_ASKS) {
		at = NB1414_ASKS;            // (what the program says to the 1414M4 isn't seen: by MAME; nobody knows how the board does it)
	}
	uint8_t const low = board.text[at], how = board.text[at + 0x400];
	return (struct ArcCell) { low | (how & (hw.kind ? 3u : 1u)) << 8, hw.letterPens[hw.kind ? how >> 2 & 7 : how >> 3 & 15], false, false };
}

static void bodiesDraw(struct ArcCanvas* c) {
	for (const uint8_t* s = board.list; s < board.list + hw.listed; s += 4) {
		unsigned const tile = s[1] | (s[2] & 6u) << 7, color = s[2] >> 2 & 15;
		bool const flipX = s[2] & 0x40, flipY = s[2] & 0x80;
		int const x = s[3] - 0x80 + (s[2] & 1 ? 256 : 0), y = 240 - s[0];
		arcDraw(c, &hw.bodies, tile, hw.bodyPens[(hw.banks[tile >> 2] & 15) << 4 | color], flipX != board.flip, flipY != board.flip,
			board.flip ? 240 - x : x, (board.flip ? 240 - y : y) - TOP);
	}
}

static void textDraw(struct ArcCanvas* c) {
	arcMap(c, &hw.letters, 32, 32, 0, TOP, board.flip, board.flip, textCell);
}

static void draw(void) {
	struct ArcCanvas c = { .dots = dots, .width = WIDTH, .height = HEIGHT };
	unsigned const x = board.place[0] | board.place[1] << 8, y = board.place[2] | board.place[3] << 8;
	uint8_t const how = hw.kind ? board.off ? MAP_OFF : 0 : board.place[1];
	arcCanvasStart(&c, 0);
	if (!(how & MAP_OFF)) {
		arcMap(&c, &hw.tiles, hw.kind ? 512 : 128, hw.kind ? 32 : 128, x, y + TOP, board.flip, board.flip, mapCell);
	}
	if (how & TEXT_BELOW && !(how & TEXT_OFF)) {
		textDraw(&c);
	}
	bodiesDraw(&c);
	if (!(how & (TEXT_BELOW | TEXT_OFF))) {
		textDraw(&c);
	}
	arcCanvasShow(&c, 0, 0, hw.colors);
}

// --- The Z80's bus ---

static void banksSet(void) {
	arcZ80Map(&bus, 0xC000, 0xDFFF, hw.program + 0x10000 + board.bank * BANK, NULL);
	if (hw.kind == COPY) {
		arcZ80Map(&bus, 0x8000, 0xBFFF, hw.extra + board.extra * 0x4000, NULL);
	}
}

static uint8_t readOther(uint16_t address) {
	(void) address;
	return 0;
}

static void writeOther(uint16_t address, uint8_t data) {
	if (address >= 0xD800 && address < 0xE000 && !(hw.kind == COPY && address < 0xD820)) {
		board.text[address & (TEXT - 1)] = data;
	}
}

static uint8_t portIn(uint16_t port) {
	static const uint8_t later[6] = { PLAYER1, PLAYER2, SYSTEM, SERVICE, SWITCHES1, SWITCHES2 };
	unsigned const at = port & 0xFF;
	if (!hw.kind) {
		return at < SERVICE ? (uint8_t) *hw.port[at] : at == 0xC0 ? 0x58 : at == 0x80 && hw.guard ? nb1412Read(&board.guard, hw.guard) : 0;
	}
	if (at == 0x8A && hw.kind == COPY) {
		board.seed = 1664525 * board.seed + 1013904223;  // (what answers there nobody knows. Any number does; these are MAME's)
		return (uint8_t) (board.seed >> 16);
	}
	return at >= 0x80 && at < 0x86 ? (uint8_t) *hw.port[later[at - 0x80]] : 0;
}

static void looks(uint8_t data) {
	board.flip = data >> 2 & 1, board.off = data >> 4 & 1;
	board.bank = (uint8_t) (hw.kind ? data >> 6 : data >> 7) & (uint8_t) hw.bankMost;
	banksSet();
}

static void firstOut(unsigned at, uint8_t data) {
	switch (at) {
	case 0x40: looks(data); break;
	case 0x41: case 0x42: case 0x43: case 0x44: board.place[at - 0x41] = data; break;
	case 0x45: ncbSoundSend(arcTicks(&board.clock, arcZ80Now()), data); break;
	case 0x47: board.cpu.irq = 0; break;
	case 0x80:
		if (hw.guard) {
			nb1412Write(&board.guard, data, 0);
			board.guard.timer = board.guard.sample = INT64_MAX;  // (nobody asks for either here)
		}
		break;
	case 0x81: nb1412Select(&board.guard, data); break;
	default: break;
	}
}

static void mapPlace(unsigned x, unsigned y) {
	board.place[0] = (uint8_t) x, board.place[1] = (uint8_t) (x >> 8), board.place[2] = (uint8_t) y, board.place[3] = (uint8_t) (y >> 8);
}

static void copyOut(unsigned at, uint8_t data) {
	switch (at) {
	case 0x82: board.extra = data == 0xFF ? 1 : data ? board.extra : 0, banksSet(); break;
	case 0x84:
		board.serial |= board.bits < 32 ? (uint32_t) (data >> 7) << board.bits : 0;
		board.bits += board.bits < 32;
		break;
	case 0x86:
		mapPlace(board.serial >> 10 & 0x1FFF, board.serial & 0x3FF);
		board.serial = 0, board.bits = 0;
		break;
	default: break;
	}
}

static void portOut(uint16_t port, uint8_t data) {
	unsigned const at = port & 0xFF;
	uint64_t const now = arcTicks(&board.clock, arcZ80Now());
	if (!hw.kind) {
		firstOut(at, data);
		return;
	}
	switch (at) {
	case 0x80: looks(data); break;
	case 0x85: ncbSoundSend(now, data); break;
	case 0x86:
		if (hw.kind == LATER) {
			nb1414Run(&board.writer, board.text, TEXT, hw.texts, board.frames + (now >= (LINES - BLANK + TOP) * LINE));
			mapPlace(board.writer.x, board.writer.y);
		} else {
			copyOut(at, data);
		}
		break;
	case 0x87: board.cpu.irq = 0; break;
	default:
		if (hw.kind == COPY) {
			copyOut(at, data);
		}
		break;
	}
}

// --- Loading ---

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) HERTZ * arcCpuPercent / 100, board.clock.base = HERTZ;
}

static void stateLoaded(void) {
	clocksSet();
	board.clock.rest %= HERTZ;
	arcZ80Loaded(&board.cpu);
	nb1412Loaded(&board.guard), nb1414Loaded(&board.writer);
	board.bank &= (uint8_t) hw.bankMost, board.extra &= 1, board.flip &= 1, board.off &= 1, board.late &= 1;
	board.bits = board.bits > 32 ? 0 : board.bits;
	banksSet();
}

static void unload(void) {
	arcTilesFree(&hw.letters), arcTilesFree(&hw.tiles), arcTilesFree(&hw.bodies);
	memset(&hw, 0, sizeof(hw));
}

static bool memoriesLoad(void) {
	static const uint8_t order[4] = { 1, 0, 3, 2 };
	const struct ArcMemory *const program = arcMemory("maincpu"), *const proms = arcMemory("proms"), *const banks = arcMemory("sprpalbank_prom");
	const struct ArcMemory *const map = arcMemory("bgtiles"), *const texts = arcMemory("nb1414m4"), *const extra = arcMemory("extra_banked_rom");
	unsigned const least = hw.kind ? 4 : 2;
	if (!program || program->size < 0x10000 + least * BANK || !proms || proms->size < 0x400 || !banks || banks->size < 0x100 || !map || map->size < 2 * MAP
			|| (hw.kind == LATER && (!texts || texts->size < 0x4000)) || (hw.kind == COPY && (!extra || extra->size < 0x8000))) {
		return false;
	}
	hw.program = program->data, hw.bankMost = least - 1;
	hw.map = map->data, hw.banks = banks->data;
	hw.texts = texts ? texts->data : NULL, hw.extra = extra ? extra->data : NULL;
	ncbColors(proms->data, hw.colors);
	ncbBanked(hw.pens, 0xC0, 16);
	ncbBodyPens(proms->data + NCB_LOOKUP, hw.bodyPens, 15);
	if (hw.kind) {
		for (unsigned i = 0; i < 128; i++) {
			hw.letterPens[i >> 4][i & 15] = (i & 15) == 15 ? ARC_CLEAR : (uint16_t) i;
		}
	} else {
		ncbBanked(hw.letterPens, 0x00, 15);
	}
	return ncbTiles(&hw.letters, "chars", 8) && ncbTiles(&hw.tiles, "tiles", 16) && ncbBodies(&hw.bodies, "sprites", order);
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "P1", "P2", "SYSTEM", "DSW1", "DSW2", "SERVICE" };
	static const struct NcbSoundWires sound = { .small = true, .fm = 0.4922, .dac = { 0.2095, 0.2983 }, .ram = 0xC000, .ramEnd = 0xC7FF };
	const char* const machine = arcGame.set->machine;
	memset(&hw, 0, sizeof(hw));
	hw.kind = !strcmp(machine, "ninjemak") ? LATER : !strcmp(machine, "youmab") ? COPY : FIRST;
	bool const known = hw.kind || !strcmp(machine, "galivan") || !strcmp(machine, "dangarj");
	hw.guard = arcMemory("prot_chip");
	hw.guard = hw.guard && hw.guard->size && !(hw.guard->size & (hw.guard->size - 1)) && !strcmp(machine, "dangarj") ? hw.guard : NULL;
	if (!known || !memoriesLoad() || !ncbSoundLoad(&sound, HERTZ)) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", machine);
		return false;
	}
	hw.listed = hw.kind ? LIST : LIST / 2;
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}

	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.in = portIn, bus.out = portOut;
	arcZ80Map(&bus, 0x0000, 0xBFFF, hw.program, NULL);
	arcZ80Map(&bus, 0xE000, 0xFFFF, board.work, board.work);

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) HERTZ / TICKS_FRAME, arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { board.work, WORK, 0xE000 };
	arcWatched[1] = (struct ArcWork) { board.text, TEXT, 0xD800 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	arcZ80Power(&board.cpu);
	board.cpu.vector = 0xFF, board.cpu.event = INT64_MAX;
	board.seed = 0x9D14ABD7;
	nb1412Power(&board.guard), nb1414Power(&board.writer);
	ncbSoundPower();
	banksSet();
	board.late = arcMameLike;            // (MAME's screens start at a blank that nobody is told of)
}

// From one blank's start to the next
static void frame(void) {
	clocksSet();
	memcpy(board.list, board.work, sizeof(board.list));
	board.cpu.irq |= !board.late;
	board.late = 0;
	arcZ80Run(&board.cpu, &bus, arcCycles(&board.clock, TICKS_FRAME));
	draw();
	board.frames++;
	arcZ80Frame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
	ncbSoundFrame(TICKS_FRAME);
}

static void mode(void) {
}

const struct ArcBoard galivanBoard = { "Nichibutsu's YN and DG", load, unload, power, frame, mode };
