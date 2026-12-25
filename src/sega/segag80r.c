/* Copyright (c) Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's sega/segag80r.cpp and sega/segag80r_v.cpp (BSD-3-Clause). */

// Sega's G-80 with pictures made of dots, of 1981 to 1983: a Z80 with a chip on its board that scrambles where one instruction writes (or, in the
// last ones, with an encrypted program); characters of four colors whose patterns are in RAM; and from the second year on a second board with a
// background out of ROMs, of which there are three kinds.

#include "segag80r.h"
#include "../tiles.h"
#include "g80.h"
#include "g80sound.h"
#include "segacrpt.h"
#include "usb.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
	BASE_HERTZ = 15468480 / 4, CYCLES_LINE = 246, LINES = 262, CYCLES_FRAME = LINES * CYCLES_LINE,
	WIDTH = 256, HEIGHT = 224, COLUMNS = 32, COLORS = 128, OWN = 64,  // the background's own colors, from this one on
	CODE = 0xC000, ENCRYPTED = 0x8000, RAM = 0x800, VIDEO = 0x2000, PATTERNS = 0x800, SECOND_PLANE = 0x1000,
	WAIT = 2, EDGE_CYCLES = 238, ACCESS = 4, COIN_FRAMES = 3,
};
enum { TURNED = 0x01, COLOR_RAM = 0x02, CALLS = 0x04, GROUND_TURNED = 0x08, GROUND_COLORS = 0x40 };  // the control register
enum Ground { NONE, OUTER, PAGES, SCROLLS };
enum Port { D7D6, D5D4, D3D2, D1D0, FC, SERVICESW, PORTS };

static struct {
	struct ArcZ80 cpu;
	struct ArcClock clock;
	uint16_t across, down;                 // the background's place
	uint8_t control, turned;               // turned: as it was at the blank
	uint8_t edge, late, service;           // edge: this frame's blank was told of
	uint8_t coinsWere, coins[2];           // frames for which each coin's switch is still closed
	uint8_t bank, shown;                   // of the background
	uint8_t chosen, fixed, hit;            // the first kind's: its control, the color added to its dots, and that it has met a character
	uint8_t spare[4];
	uint8_t ram[RAM], video[VIDEO], colors[COLORS];
} board;
static struct {
	enum G80Kind kind;
	enum Ground ground;
	unsigned chip, columns, rows;          // the background's map
	const uint32_t* port[PORTS];
	const uint8_t *program, *map;
	uint8_t* opcodes;
	struct ArcTiles tiles;
	uint32_t shades[256], outer[OWN];      // what a color's byte looks like; and the first background's colors
} hw;
static struct ArcZ80Bus bus;
static uint8_t dots[HEIGHT][WIDTH];
static unsigned drawn;                     // lines of this frame's picture

// --- The picture ---

static void characters(unsigned y, uint8_t* to, bool clear) {
	bool const turn = board.turned;
	unsigned const from = turn ? HEIGHT - 1 - y : y;
	const uint8_t* const row = board.video + from / 8 * COLUMNS;
	for (unsigned column = 0; column < COLUMNS; column++, to += 8) {
		unsigned const tile = row[turn ? COLUMNS - 1 - column : column], place = PATTERNS + tile * 8 + from % 8;
		unsigned const low = board.video[place], high = board.video[place + SECOND_PLANE];
		for (unsigned x = 0; x < 8; x++) {
			unsigned const bit = turn ? x : 7 - x, dot = (high >> bit & 1) << 1 | (low >> bit & 1);
			if (dot || !clear) {
				to[x] = (uint8_t) ((tile >> 4) * 4 + dot);
			}
		}
	}
}

// Where the characters are black (whichever of their colors that is). Four screens lie side by side or one below the other.
static void outer(unsigned y, uint8_t* to) {
	bool const tall = board.chosen & 2;
	unsigned const flip = board.chosen & 1 ? 0xFF : 0, high = tall ? 1023 : 255, wide = tall ? 255 : 1023;
	unsigned const down = ((y + board.down + 22u) ^ flip) & high;  // (its own count of lines starts at the end of the picture's sync)
	const uint8_t* const map = hw.map + (board.chosen >> 6) * 0x1000u + (down >> 3 & 31) * 32 + (down >> 8) * 1024;
	for (unsigned x = 0; x < WIDTH; x++) {
		unsigned const across = (((x + board.across) ^ flip) + (tall ? 16 : 0)) & wide;
		unsigned const code = map[(across >> 3 & 31) + (across >> 8) * 1024] + (board.chosen >> 2 & 1) * 0x100u;
		uint8_t const dot = hw.tiles.dots[code * 64 + (down & 7) * 8 + (across & 7)], before = board.colors[to[x]];
		board.hit |= dot && before && to[x] >> 2 == 1;
		if (!before && !board.shown) {
			to[x] = (uint8_t) (OWN | board.fixed | dot);
		}
	}
}

// The later kinds: the first is moved by whole pages, the second to any place.
static void ground(unsigned y, uint8_t* to) {
	if (!board.shown) {
		memset(to, 0, WIDTH);
		return;
	}
	bool const turn = board.control & GROUND_TURNED, pages = hw.ground == PAGES;
	unsigned const flip = !turn ? 0 : pages ? 0xFF : 0x3FF;
	unsigned const down = (pages ? board.down + (((y ^ flip) + (flip & 0xE0)) & 0xFF) : (y + board.down) ^ flip) & (hw.rows * 8 - 1);
	const uint8_t* const map = hw.map + (down >> 3) * hw.columns;
	for (unsigned x = 0; x < WIDTH; x++) {
		unsigned const across = (pages ? board.across + (x ^ flip) : (x + board.across) ^ flip) & (hw.columns * 8 - 1);
		unsigned const code = map[across >> 3];
		to[x] = (uint8_t) (OWN | (code >> 4) << 2 | hw.tiles.dots[(code + board.bank * 0x100u) * 64 + (down & 7) * 8 + (across & 7)]);
	}
}

static void lineShow(unsigned y) {
	if (arcPictureSkipped) {
		return;
	}
	uint32_t* const to = arcPicture + y * arcOutput.width;
	for (unsigned x = 0; x < WIDTH; x++) {
		unsigned const pen = dots[y][x];
		to[x] = hw.ground == OUTER && pen >= OWN ? hw.outer[pen - OWN] : hw.shades[board.colors[pen]];
	}
}

static void linesTo(unsigned until) {
	for (; drawn < until; drawn++) {
		uint8_t* const to = dots[drawn];
		if (hw.ground >= PAGES) {
			ground(drawn, to);
		}
		characters(drawn, to, hw.ground >= PAGES);
		if (hw.ground == OUTER) {
			outer(drawn, to);
		}
		if (!arcMameLike) {
			lineShow(drawn);
		}
	}
}

static uint64_t now(void) {
	return arcTicks(&board.clock, arcZ80Now());
}

// The line that the beam is on: from the first one after the picture on, at a frame's start
static unsigned lineNow(void) {
	uint64_t const ticks = now();
	return (unsigned) ((ticks > ACCESS ? ticks - ACCESS : 0) / CYCLES_LINE + HEIGHT) % LINES;
}

// Before anything that is in the picture changes. (MAME draws it from what is there at its end.)
static void beam(void) {
	if (!arcMameLike) {
		unsigned const line = lineNow();
		linesTo(line < HEIGHT ? line : 0);
	}
}

// And this line too, for what the picture tells the program
static void beamHere(void) {
	unsigned const line = lineNow();
	linesTo(line < HEIGHT ? line + 1 : 0);
}

// --- The bus ---

static void videoWrite(unsigned at, uint8_t data) {
	uint8_t* to = at & 0x1000 && board.control & COLOR_RAM ? &board.colors[at & 0x3F] : &board.video[at];
	if (hw.ground >= PAGES) {
		bool const first = hw.kind == G80_MONSTERB && hw.ground == PAGES;  // (writes these colors into video RAM as well)
		if ((at & 0x1FC0) == (hw.kind == G80_SINDBADM ? 0x1000 : 0x1040) && board.control & (first ? GROUND_COLORS : COLOR_RAM)) {
			uint8_t* const color = &board.colors[OWN | (at & 0x3F)];
			if (*color != data) {
				beam();
				*color = data;
			}
			if (!first) {
				return;
			}
		}
	}
	if (*to != data) {
		beam();
		*to = data;
	}
}

static uint8_t memoryRead(uint16_t at) {
	arcZ80Wait(WAIT);
	if (at < CODE) {
		return hw.program[at];
	} else if (at >= 0xE000) {
		return board.video[at & (VIDEO - 1)];
	} else if ((at & 0xF800) == 0xC800) {
		return board.ram[at & (RAM - 1)];
	}
	return hw.kind == G80_PIGNEWT && at >= 0xD000 ? segaUsbProgramRead(at & 0xFFF) : 0;
}

static void memoryWrite(uint16_t at, uint8_t data) {
	arcZ80Wait(WAIT);
	if (at < CODE) {
		return;
	}
	at = g80Address(hw.chip, &bus, at);
	if (at >= 0xE000) {
		videoWrite(at & (VIDEO - 1), data);
	} else if ((at & 0xF800) == 0xC800) {
		board.ram[at & (RAM - 1)] = data;
	} else if (hw.kind == G80_PIGNEWT && at >= 0xD000) {
		segaUsbProgramWrite(at & 0xFFF, data);
	}
}

static uint8_t input(enum Port n) {
	return (uint8_t) *hw.port[n];
}

// One game's upright cabinet has its panel on other lines than the table's.
static bool uprightWiring(void) {
	return hw.kind == G80_SPACEOD && input(D3D2) & 0x04;
}

static uint8_t inputs(unsigned port) {
	uint8_t const closed = (uint8_t) ((board.coins[0] ? 0x01 : 0) | (board.coins[1] ? 0x10 : 0));
	uint8_t rows[4] = { (uint8_t) ((input(D7D6) | 0x11) & ~closed), input(D5D4), input(D3D2), input(D1D0) };
	if (uprightWiring()) {
		uint8_t const up = (uint8_t) ~input(FC);
		rows[0] |= 0x60;
		rows[1] = (uint8_t) ((rows[1] & ~0x1C) | (up & 0x20) >> 3 | (up & 0x10) >> 1 | (up & 0x08) << 1 | 0xC0);
	}
	return g80Inputs(rows, port);
}

static uint8_t inputFc(void) {
	uint8_t const fc = input(FC);
	return uprightWiring() ? (uint8_t) ((fc & 4) | (fc >> 1 & 1) | (fc & 1) << 1) : fc;
}

static uint8_t portRead(uint16_t place) {
	uint8_t const port = (uint8_t) place, video = hw.kind == G80_SINDBADM ? 0x42 : 0xBE;
	if ((port & 0xFE) == video) {
		bool const edge = board.edge && now() < EDGE_CYCLES + ACCESS;
		return port & 1 ? (uint8_t) (0xF8 | (board.control & CALLS) | board.turned << 1 | edge) : 0xFF;
	} else if ((port & 0xFC) == 0xF8) {
		return inputs(port & 3);
	} else if (port == 0xFC && hw.kind != G80_SINDBADM) {
		return inputFc();
	} else if (hw.ground == OUTER && (port & 0xF8) == 0x08) {
		beamHere();
		return 0xFE | board.hit;
	}
	return g80SoundRead(now(), port, input(FC));
}

static void outerWrite(unsigned n, uint8_t data) {
	if (n == 3) {
		beamHere();
		board.hit = 0;
		return;
	}
	beam();
	switch (n) {
	case 0:
		board.chosen = data;
		break;
	case 1:
		board.across = board.down = 0;
		break;
	case 2: {
		uint16_t* const count = board.chosen & 2 ? &board.down : &board.across;
		*count = (uint16_t) (*count + (board.chosen & 1 ? -1 : 1));
		break;
	}
	case 4:
		board.shown = data & 1;                          // (that it is not)
		break;
	case 5:
		board.fixed = data & 0x3F;
		break;
	default:
		break;
	}
}

static void groundWrite(unsigned n, uint8_t data) {
	beam();
	if (hw.ground == PAGES) {
		if (n == 4) {
			board.shown = data >> 7, board.down = (uint16_t) (data << 4 & 0x700);
			board.across = hw.kind == G80_SINDBADM ? (uint16_t) (data << 6 & 0x300) : 0;
			board.bank = data & (hw.kind == G80_SINDBADM ? 3 : 15);
		}
		return;
	}
	switch (n) {
	case 0:
		board.across = (uint16_t) ((board.across & 0x300) | data);
		break;
	case 1:
		board.across = (uint16_t) ((board.across & 0xFF) | (data << 8 & 0x300)), board.shown = data >> 7;
		break;
	case 2:
		board.down = (uint16_t) ((board.down & 0x300) | data);
		break;
	case 3:
		board.down = (uint16_t) ((board.down & 0xFF) | (data << 8 & 0x300));
		break;
	case 4:
		board.bank = (uint8_t) ((data & 9) | (data >> 2 & 2) | (data << 2 & 4));
		break;
	default:
		break;
	}
}

static void portWrite(uint16_t place, uint8_t data) {
	uint8_t const port = (uint8_t) place;
	if (port == (hw.kind == G80_SINDBADM ? 0x43 : 0xBF)) {
		beam();
		board.control = data;
		return;
	}
	if (hw.ground == OUTER && (port & 0xF8) == 0x08) {
		outerWrite(port & 7, data);
	} else if (hw.kind == G80_SINDBADM && port == 0x40) {
		board.cpu.irq = 0;
	} else if (hw.kind == G80_SINDBADM && port == 0x41) {
		groundWrite(4, data);
	} else if (hw.ground >= PAGES && hw.kind != G80_SINDBADM && port >= 0xB8 && port <= 0xBD) {
		groundWrite(port & 7, data);
	}
	g80SoundWrite(now(), port, data);
}

static void taken(void) {
	if (hw.kind != G80_SINDBADM) {
		board.cpu.irq = 0;
	}
}

// --- Loading ---

static void clockSet(void) {
	board.clock.hertz = (uint64_t) BASE_HERTZ * arcCpuPercent / 100, board.clock.base = BASE_HERTZ;
}

static void stateLoaded(void) {
	arcZ80Loaded(&board.cpu);
	board.cpu.event = INT64_MAX;
	board.clock.rest %= BASE_HERTZ;
	clockSet();
	board.turned &= 1, board.edge &= 1, board.late &= 1, board.service &= 1, board.shown &= 1, board.hit &= 1;
	board.coinsWere &= 3, board.bank &= hw.kind == G80_SINDBADM ? 3 : 15, board.fixed &= 0x3F;
	for (unsigned i = 0; i < 2; i++) {
		board.coins[i] = board.coins[i] > COIN_FRAMES ? COIN_FRAMES : board.coins[i];
	}
}

static void unload(void) {
	arcTilesFree(&hw.tiles);
	free(hw.opcodes);
	memset(&hw, 0, sizeof(hw));
}

static void colorsLoad(void) {
	static const struct ArcWire own[3] = { { 3, { 4700, 2400, 1200 }, 220, 0 }, { 3, { 4700, 2400, 1200 }, 220, 0 }, { 2, { 2000, 1000 }, 220, 0 } };
	static const struct ArcWire outside[3] = { { 2, { 1800, 1200 }, 220, 0 }, { 2, { 1800, 1200 }, 220, 0 }, { 2, { 1800, 1200 }, 220, 0 } };
	uint8_t levels[3][256];
	arcWires(own, 3, levels);
	for (unsigned i = 0; i < 256; i++) {
		hw.shades[i] = (uint32_t) levels[0][i & 7] << 16 | (uint32_t) levels[1][i >> 3 & 7] << 8 | levels[2][i >> 6];
	}
	arcWires(outside, 3, levels);
	for (unsigned i = 0; i < OWN; i++) {
		hw.outer[i] = (uint32_t) levels[0][i >> 4] << 16 | (uint32_t) levels[1][i >> 2 & 3] << 8 | levels[2][i & 3];
	}
}

// Each of a character's two planes has its own two bits of the bank: these are all sixteen of them.
static bool banksLoad(struct ArcMemory* tiles) {
	enum { HALF = 0x2000, PIECE = 0x800, BANKS = 16 };
	if (tiles->size < 2 * BANKS * PIECE) {
		return false;
	}
	uint8_t* const from = malloc(2 * HALF);
	if (!from) {
		return false;
	}
	memcpy(from, tiles->data, 2 * HALF);
	for (unsigned i = 0; i < BANKS; i++) {
		memcpy(tiles->data + i * PIECE, from + (i & 3) * PIECE, PIECE);
		memcpy(tiles->data + (BANKS + i) * PIECE, from + HALF + (i >> 2) * PIECE, PIECE);
	}
	free(from);
	return true;
}

static bool groundLoad(void) {
	struct ArcMemory* const tiles = arcMemory("gfx1");
	const struct ArcMemory* const map = arcMemory("gfx2");
	unsigned const planes = hw.ground == OUTER ? 6 : 2;
	if (!tiles || !map || (hw.kind != G80_SINDBADM && hw.ground != OUTER && !banksLoad(tiles))) {
		return false;
	}
	hw.map = map->data, hw.rows = hw.columns ? map->size / hw.columns : 0;
	if (hw.ground == OUTER ? map->size < 0x4000 : !hw.rows || hw.rows & (hw.rows - 1)) {
		return false;
	}
	uint32_t const part = tiles->size / planes * 8;
	struct ArcLayout l = { 8, 8, planes, part / 64, 64, { 0 }, { 0, 1, 2, 3, 4, 5, 6, 7 }, { 0, 8, 16, 24, 32, 40, 48, 56 } };
	for (unsigned i = 0; i < planes; i++) {
		l.plane[i] = (planes - 1 - i) * part;
	}
	return arcTilesLoad(&hw.tiles, tiles, &l) && hw.tiles.count >= (hw.ground == OUTER ? 0x200u : hw.kind == G80_SINDBADM ? 0x400u : 0x1000u);
}

static const struct Machine {
	const char* name;
	uint8_t chip;                          // the scrambling chip's number
	uint8_t kind, ground, columns;
	uint16_t z80;                          // or the encrypted Z80's
} machines[] = {
	{ "astrob", 62, G80_ASTROB, NONE, 0, 0 }, { "sega005", 70, G80_005, NONE, 0, 0 }, { "spaceod", 63, G80_SPACEOD, OUTER, 0, 0 },
	{ "monsterb", 82, G80_MONSTERB, PAGES, 32, 0 }, { "monster2", 0, G80_MONSTERB, SCROLLS, 128, 5006 },
	{ "pignewt", 63, G80_PIGNEWT, SCROLLS, 128, 0 }, { "sindbadm", 0, G80_SINDBADM, PAGES, 128, 5028 },
};

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "D7D6", "D5D4", "D3D2", "D1D0", "FC", "SERVICESW" };
	struct ArcMemory* const program = arcMemory("maincpu");
	const struct Machine* m = machines;
	const struct Machine* const end = machines + sizeof(machines) / sizeof(machines[0]);
	memset(&hw, 0, sizeof(hw));
	while (m < end && strcmp(m->name, arcGame.set->machine)) {
		m++;
	}
	bool right = m < end && program && program->size >= CODE;
	if (right) {
		hw.kind = (enum G80Kind) m->kind, hw.ground = (enum Ground) m->ground, hw.chip = m->chip, hw.columns = m->columns;
		hw.program = program->data, hw.opcodes = m->z80 ? malloc(ENCRYPTED) : NULL;
		right = (!m->z80 || (hw.opcodes && segacrptDecrypt(m->z80, program->data, hw.opcodes, ENCRYPTED))) && (hw.ground == NONE || groundLoad());
	}
	arcStatePart(&board, sizeof(board), stateLoaded);
	if (!right || !g80SoundLoad(hw.kind, BASE_HERTZ, problem, size)) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	colorsLoad();

	// Every access waits, so each goes through the board's own functions, but for opcodes.
	memset(&bus, 0, sizeof(bus));
	bus.readOther = memoryRead, bus.writeOther = memoryWrite, bus.in = portRead, bus.out = portWrite, bus.acknowledge = taken;
	for (unsigned page = 0; page < CODE >> 8; page++) {
		bus.fetch[page] = (hw.opcodes && page < ENCRYPTED >> 8 ? hw.opcodes : program->data) + (page << 8);
	}
	for (unsigned page = 0; page < RAM >> 8; page++) {
		bus.fetch[0xC8 + page] = board.ram + (page << 8);
	}
	bus.longerOf = 1;

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) BASE_HERTZ / CYCLES_FRAME;
	arcOutput.soundRate = g80SoundRate();
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { board.ram, sizeof(board.ram), 0xC800 };
	arcWatched[1] = (struct ArcWork) { board.video, sizeof(board.video), 0xE000 };
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clockSet();
	arcZ80Power(&board.cpu);
	g80SoundPower();
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

// From one blank's start to the next
static void frame(void) {
	clockSet();
	bus.longer = arcMameLike && !hw.opcodes ? 2 * WAIT : WAIT;  // (MAME has an opcode wait twice where the program isn't encrypted)
	uint8_t const switches = (uint8_t) ~input(D7D6), pushed = (uint8_t) ((switches & 1) | (switches >> 3 & 2)), tested = input(SERVICESW) & 1;
	for (unsigned i = 0; i < 2; i++) {     // a coin closes its switch for a moment
		board.coins[i] = pushed >> i & 1 && !(board.coinsWere >> i & 1) ? COIN_FRAMES : board.coins[i];
	}
	board.cpu.nmi |= tested && !board.service;
	board.coinsWere = pushed, board.service = tested;
	board.edge = !board.late;
	if (!board.late) {
		board.turned = board.control & TURNED;
		board.cpu.irq |= hw.kind == G80_SINDBADM || board.control & CALLS;
	}
	board.late = 0, drawn = 0;
	arcZ80Run(&board.cpu, &bus, arcCycles(&board.clock, CYCLES_FRAME));
	linesTo(HEIGHT);
	for (unsigned y = 0; arcMameLike && y < HEIGHT; y++) {
		lineShow(y);
	}
	g80SoundFrame(CYCLES_FRAME);
	arcZ80Frame(&board.cpu, arcClockFrame(&board.clock, CYCLES_FRAME));
	for (unsigned i = 0; i < 2; i++) {
		board.coins[i] -= board.coins[i] > 0;
	}
}

static void mode(void) {
}

const struct ArcBoard segag80rBoard = { "Sega's G-80 (raster)", load, unload, power, frame, mode };
