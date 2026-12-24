/* Copyright (c) Nicola Salmoria
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's atari/centiped.cpp and centiped_v.cpp (BSD-3-Clause). */

// Atari's boards of 1980 to 1982 with one map of tiles and 16 sprites, a 6502 and one or two POKEYs: centiped and milliped, warlords for four, the
// prototype mazeinv; their copies with an AY-3-8910; a kit that puts two of them on one board; and bullsdrt, made of such a board, with a 2650.

#include "centiped.h"
#include "../cpu2650.h"
#include "../cpu6502.h"
#include "../eeprom.h"
#include "../er2055.h"
#include "../pokey.h"
#include "../psg.h"
#include "../sn.h"
#include "../tiles.h"

#include <stdio.h>
#include <string.h>

enum Kind { CENTIPED, CENTIPEDJ, CENTIPDB, CATERPLR, MAGWORM, MILLIPED, MULTIPED, MAZEINV, WARLORDS, BULLSDRT };

// Time is in cycles of 1.512 MHz, as the processor has them
enum { HERTZ = 1512000, FRAME = HERTZ / 60, BAND = FRAME / 16, WIDTH = 256, HEIGHT = 240, SAMPLES = 800, WATCHDOG = 8, SPRITES = 16, CHIP_STEPS = 4, SN_STEPS = 2 };
enum { SPRITE_COLORS = 16, WARLORDS_COLORS = 32 };  // the first color of the sprites, and on warlords
enum { MAP_SIZE = 0x3C0 };
#define NEVER INT64_MAX

static struct {
	struct Arc6502 cpu;
	struct Arc2650 other;            // bullsdrt's
	struct ArcClock clock;
	struct Er2055 kept;
	struct Eeprom scores;            // multiped's
	struct Pokey pokey[2];
	struct PokeySound pokeySound[2];
	struct Psg psg;
	struct Sn sn;
	uint32_t random;
	uint8_t ram[0x400], map[0x400];  // the map and, behind it, the sprites
	uint8_t banks[0x20], spriteBank; // bullsdrt's: each column's tiles, and the sprites'
	uint8_t place[4], sign[4];       // the trackballs', as last read
	uint8_t latch[8];
	uint8_t stick;                   // mazeinv's: which one is read
	uint8_t program, tiles;          // multiped's banks
	uint8_t band, row;               // the sixteenth of the frame that comes next, and the next line to be drawn
	uint8_t scoreIn;                 // the data line to multiped's EEPROM
	uint8_t dog, late, spare[4];
	uint32_t colors[2 * WARLORDS_COLORS];
} board;

static struct {
	enum Kind kind;
	uint8_t rom[0x10000];
	const uint8_t* prom;
	struct ArcTiles tiles, sprites;
	const uint32_t *in[4], *switches[2], *track[4], *stick[4];
	struct ArcPortLine blank;
	struct PokeyWiring pokey[2];
	unsigned pokeys;
	bool hasPsg, isTurnedByProgram;  // the latter: a bit of the latch says that the picture stands on its head
} hw;
static struct Arc6502Bus bus;
static struct Arc2650Bus otherBus;
static struct ArcStream voices[2], tones;

// --- Time ---

static int64_t now(void) {           // of the access under way
	return arcTicks(&board.clock, hw.kind == BULLSDRT ? board.other.clock : board.cpu.clock - 1);
}

static uint8_t chance(void) {        // what is on wires that go nowhere: here MAME's numbers, so that comparisons with it stay in step
	board.random = 1664525 * board.random + 1013904223;
	return (uint8_t) ((board.random >> 16 | board.random << 16) % 0xFF);
}
static uint8_t loose(unsigned port) {
	return port ? 0xFF : chance();
}
static const struct PsgWiring psgWiring = { .steps = CHIP_STEPS }, looseWiring = { .steps = CHIP_STEPS, .in = loose };

static const struct PsgWiring* wiring(void) {
	return hw.kind == CENTIPDB ? &looseWiring : &psgWiring;
}

static void soundTo(int64_t at) {
	for (unsigned n = 0; n < hw.pokeys; n++) {
		pokeyTo(&board.pokey[n], &board.pokeySound[n], &hw.pokey[n], at, &voices[n]);
	}
	if (hw.hasPsg) {
		psgTo(&board.psg, wiring(), at / PSG_CLOCKS, &tones);
	} else if (hw.kind == BULLSDRT) {
		snTo(&board.sn, SN_STEPS, at / SN_CLOCKS, &tones);
	}
}

// --- Picture ---

static uint16_t dots[WIDTH * HEIGHT];
static struct ArcCanvas canvas = { dots, WIDTH, HEIGHT, 0, 0, 0, 0 };
static uint16_t pens[8][4];          // of the map's tiles

static bool isTurned(void) {
	return hw.isTurnedByProgram && board.latch[hw.kind == MILLIPED || hw.kind == MULTIPED || hw.kind == MAZEINV ? 6 : 7];
}
static bool isUpright(void) {        // warlords' picture in the cabinet that shows it in a mirror
	return hw.kind == WARLORDS && *hw.in[0] & 0x80;
}

static struct ArcCell cell(unsigned column, unsigned row) {
	unsigned const at = row << 5 | column;
	uint8_t const data = board.map[at];
	unsigned const code = data & 0x3F, high = data >> 6;
	switch (hw.kind) {
	case MILLIPED:
	case MULTIPED:
	case MAZEINV:
		return (struct ArcCell) { code + 0x40 + ((high & 1) | board.tiles << 1) * 0x80u, pens[high], isTurned(), isTurned() };
	case WARLORDS:
		return (struct ArcCell) { code, pens[(at >> 4 & 1) | (at >> 8 & 2) | (isUpright() ? 4 : 0)], high & 1, high >> 1 };
	case BULLSDRT:
		return (struct ArcCell) { code + 0x40 * (board.banks[column] & 0x0Fu), pens[0], high & 1, high >> 1 };
	default:
		return (struct ArcCell) { code + 0x40, pens[0], high & 1, high >> 1 };
	}
}

static void spritesDraw(void) {
	const uint8_t* const s = board.map + MAP_SIZE;
	for (unsigned n = 0; n < SPRITES; n++) {
		uint8_t const what = s[n], color = s[n + 0x30];
		unsigned code = (what >> 1 & 0x1F) | (what & 1) << 6;
		bool flipX = what & 0x40, flipY = what & 0x80;
		int x = s[n + 0x20], y = 240 - s[n + 0x10];
		uint16_t own[4] = { ARC_CLEAR };
		if (hw.kind == WARLORDS) {
			y += 8;
			unsigned const quarter = (y & 0x80) >> 6 | (x & 0x80) >> 7 | (isUpright() ? 4 : 0);
			for (unsigned i = 1; i < 4; i++) {
				own[i] = (uint16_t) (WARLORDS_COLORS + quarter * 4 + i);
			}
			if (isUpright()) {
				x = 248 - x, flipX = !flipX;
			}
			arcDraw(&canvas, &hw.sprites, what & 0x3F, own, flipX, flipY, x, y);
			continue;
		}
		// The sprite says itself which color each of its three kinds of dots has. The first one isn't drawn, but on bullsdrt.
		bool const hasGroups = hw.kind == MILLIPED || hw.kind == MULTIPED || hw.kind == MAZEINV;
		for (unsigned i = 1; i < 4; i++) {
			unsigned const which = color >> (2 * i - 2) & 3;
			own[i] = which || hw.kind == BULLSDRT ? (uint16_t) (SPRITE_COLORS + (hasGroups ? color >> 6 << 2 : 0) + which) : ARC_CLEAR;
		}
		if (hw.kind == MILLIPED || hw.kind == MULTIPED) {
			code |= board.tiles << 7;
			flipX = isTurned(), flipY = flipY != flipX;
		} else if (hw.kind == BULLSDRT) {
			code |= board.spriteBank * 0x20u;
			flipX = true;
		}
		arcDraw(&canvas, &hw.sprites, code % hw.sprites.count, own, flipX, flipY, x, y);
	}
}

static void drawTo(int last) {       // the lines up to that one
	if (last < board.row) {
		return;
	}
	canvas.left = 0, canvas.right = WIDTH, canvas.top = board.row, canvas.bottom = last + 1;
	arcMap(&canvas, &hw.tiles, 32, 32, 0, 0, isUpright(), false, cell);
	if (hw.kind != WARLORDS) {
		canvas.left = isTurned() ? 8 : 0, canvas.right = isTurned() ? WIDTH : WIDTH - 8;
	}
	spritesDraw();
	board.row = (uint8_t) (last + 1);
}

static uint32_t rgb(unsigned r, unsigned g, unsigned b) {
	return r << 16 | g << 8 | b;
}

static void colorSet(unsigned at, uint8_t data) {
	uint8_t const on = (uint8_t) ~data;
	unsigned r, g, b;
	if (hw.kind == MILLIPED || hw.kind == MULTIPED || hw.kind == MAZEINV) {
		r = (on >> 5 & 1) * 0x21 + (on >> 6 & 1) * 0x47 + (on >> 7) * 0x97;
		g = (on >> 3 & 1) * 0x47 + (on >> 4 & 1) * 0x97;
		b = (on & 1) * 0x21 + (on >> 1 & 1) * 0x47 + (on >> 2 & 1) * 0x97;
		at &= 0x1F;
	} else if (at & 4) {
		r = (on & 1) * 0xFF, g = (on >> 1 & 1) * 0xFF, b = (on >> 2 & 1) * 0xFF;
		if (on & 8) {                // darker: the blue, or without one the green
			*(b ? &b : &g) &= 0xC0;
		}
		at = (at & 8 ? SPRITE_COLORS : 0) | (at & 3);
	} else {
		return;
	}
	board.colors[at] = rgb(r, g, b);
}

// --- Memory ---

static uint8_t ballRead(unsigned n, unsigned port) {
	n += isTurned() ? 2 : 0;
	uint8_t const pins = (uint8_t) *hw.in[port];
	if ((hw.kind == MILLIPED || hw.kind == MULTIPED) && !board.latch[5]) {  // the switches are read, not the ball
		return (pins & 0x7F) | board.sign[n];
	}
	uint8_t const place = (uint8_t) *hw.track[n];
	if (place != board.place[n]) {
		board.sign[n] = (uint8_t) (place - board.place[n]) & 0x80;
		board.place[n] = place;
	}
	return (pins & 0x70) | (place & 0x0F) | board.sign[n];
}

static uint8_t pinsRead(unsigned port) {
	uint8_t data;
	bool const hasSwitch = hw.kind == MILLIPED || hw.kind == MULTIPED;
	if (port < 3 && port != (hasSwitch ? 2 : 1) && (hasSwitch || (hw.kind != CENTIPEDJ && hw.kind != WARLORDS && hw.kind != MAZEINV))) {
		data = ballRead(port ? 1 : 0, port);
	} else {
		data = (uint8_t) *hw.in[port];
		if (port == 2 && hasSwitch && board.latch[7]) {                   // the other player's stick, whose wires are crossed
			uint8_t const second = (uint8_t) *hw.in[3];
			data = (uint8_t) ((data & 0xF0) | (second & 0x0A) >> 1 | (second & 0x05) << 1);
		}
	}
	if (!port) {
		data = (uint8_t) ((data & ~hw.blank.mask) | ((now() < BAND) != hw.blank.low ? hw.blank.mask : 0));
	}
	return data;
}

static uint8_t voiceRead(unsigned n, unsigned at) {
	soundTo(now());
	return pokeyBoardRead(&board.pokey[n], &hw.pokey[n], at & 15);
}
static void voiceWrite(unsigned n, unsigned at, uint8_t data) {
	soundTo(now());
	pokeyBoardWrite(&board.pokey[n], &hw.pokey[n], at & 15, data);
}

static uint8_t psgGet(void) {
	soundTo(now());
	return psgRead(&board.psg, wiring());
}
static void psgPut(uint8_t data) {
	soundTo(now());
	psgWrite(&board.psg, wiring(), data);
}

static void earomSet(uint8_t data) {
	er2055Control(&board.kept, data & 8, true, !(data & 2), data & 4);
	er2055Clock(&board.kept, data & 1);
}
static void earomPut(unsigned at, uint8_t data) {
	er2055Address(&board.kept, at & 0x3F);
	er2055Data(&board.kept, data);
}

static uint8_t centipedRead(uint16_t at) {
	at &= hw.kind == CENTIPDB || hw.kind == WARLORDS ? 0x7FFF : 0x3FFF;
	if (hw.kind == WARLORDS && at >= 0x4000) {
		return at >= 0x5000 ? hw.rom[at] : 0;
	}
	at &= 0x3FFF;
	if (at < 0x0C00) {
		return at == 0x0800 || at == 0x0801 ? (uint8_t) *hw.switches[at & 1] : 0;
	}
	if (at < 0x1000) {
		return at < (hw.kind == WARLORDS ? 0x0C02 : 0x0C04) ? pinsRead(at & 3) : 0;
	}
	if (at < 0x1010) {
		switch (hw.kind) {
		case CENTIPDB: return at == 0x1001 ? psgGet() : 0;
		case CATERPLR:
			soundTo(now());
			psgAddress(&board.psg, at & 15);
			return psgGet();
		case MAGWORM: return at == 0x1003 ? psgGet() : 0;
		default: return voiceRead(0, at);
		}
	}
	if (hw.kind == WARLORDS) {
		return 0;
	}
	return at >= 0x1700 && at < 0x1740 ? er2055Read(&board.kept) : at == 0x1780 && hw.kind == CATERPLR ? chance() : 0;
}

static void centipedWrite(uint16_t at, uint8_t data) {
	if (hw.kind == WARLORDS && at & 0x4000) {
		board.dog = (at & 0x7FFF) == 0x4000 ? WATCHDOG : board.dog;
		return;
	}
	at &= 0x3FFF;
	if (at >= 0x1000 && at < 0x1010) {
		switch (hw.kind) {
		case CENTIPDB: at == 0x1000 ? psgPut(data) : at == 0x1001 ? psgAddress(&board.psg, data) : (void) 0; break;
		case CATERPLR:
			psgAddress(&board.psg, at & 15);
			psgPut(data);
			break;
		case MAGWORM: at == 0x1001 ? psgAddress(&board.psg, data) : at == 0x1003 ? psgPut(data) : (void) 0; break;
		default: voiceWrite(0, at, data); break;
		}
	} else if (at == 0x1800) {
		board.cpu.cpu.irq = 0;
	} else if (at >= 0x1C00 && at < 0x1C08) {
		board.latch[at & 7] = data >> 7;
	} else if (hw.kind == WARLORDS) {
		return;
	} else if (at >= 0x1400 && at < 0x1410) {
		colorSet(at & 15, data);
	} else if (at >= 0x1600 && at < 0x1640) {
		earomPut(at, data);
	} else if (at == 0x1680) {
		earomSet(data);
	} else if (at == 0x2000) {
		board.dog = WATCHDOG;
	}
}

static uint8_t millipedRead(uint16_t at) {
	at &= 0x7FFF;
	switch (at) {
	case 0x2000: case 0x2001: return pinsRead(at & 1);
	case 0x2010: case 0x2011: return pinsRead(2 + (at & 1));
	case 0x2020: return hw.kind == MAZEINV ? (uint8_t) *hw.stick[board.stick] : 0;
	case 0x2030: return er2055Read(&board.kept);
	default:
		return at >= 0x0400 && at < 0x0410 ? voiceRead(0, at) : at >= 0x0800 && at < 0x0810 ? voiceRead(1, at) : 0;
	}
}

static void millipedWrite(uint16_t at, uint8_t data) {
	at &= 0x7FFF;
	if (at >= 0x0400 && at < 0x0410) {
		voiceWrite(0, at, data);
	} else if (at >= 0x0800 && at < 0x0810) {
		voiceWrite(1, at, data);
	} else if (at >= 0x2480 && at < 0x24A0) {
		colorSet(at & 0x1F, hw.kind == MAZEINV ? (uint8_t) ~hw.prom[~data & 0x0F] : data);
	} else if (at >= 0x2500 && at < 0x2508) {
		board.latch[at & 7] = data >> 7;
	} else if (at >= 0x2580 && at < 0x2584 && hw.kind == MAZEINV) {
		board.stick = at & 3;
	} else if (at == 0x2600) {
		board.cpu.cpu.irq = 0;
	} else if (at == 0x2680) {
		board.dog = WATCHDOG;
	} else if (at == 0x2700 && hw.kind != MULTIPED) {
		earomSet(data);
	} else if (at >= 0x2780 && at < 0x27C0 && hw.kind != MULTIPED) {
		earomPut(at, data);
	}
}

static int32_t microseconds(void) {
	return (int32_t) (now() * 1000000 / HERTZ);
}

static uint8_t multipedRead(uint16_t at) {
	uint8_t const rom = hw.rom[board.program << 15 | (at & 0x7FFF)];
	if (at >= 0x0400 && at < 0x0800) {
		at = (uint16_t) (at + (board.program ? 0x0C00 : 0x1000));
		if (at < 0x1400) {
			return board.map[at & 0x3FF];
		}
	}
	if (at >= 0x1400 && at < 0x1410) {
		return voiceRead(0, at);
	}
	if (at >= 0x1410 && at < 0x1800) {
		return hw.rom[board.program << 15 | at];
	}
	if (at >= 0x0800 && at < 0x0810) {
		return voiceRead(1, at);
	}
	if (at >= 0xD800 && at < 0xDC00) {
		return eepromOut(&board.scores, microseconds()) ? 0x80 : 0;
	}
	unsigned const page = at >> 13;
	if (page == 5 || (page == 1 && !board.program)) {
		switch (at & 0x1FFF) {
		case 0x0000: case 0x0001: return pinsRead(at & 1);
		case 0x0010: case 0x0011: return pinsRead(2 + (at & 1));
		case 0x0030: return 0;
		default: break;
		}
	}
	return rom;
}

static void multipedWrite(uint16_t at, uint8_t data) {
	if (at >= 0x0400 && at < 0x0800) {
		at = (uint16_t) (at + (board.program ? 0x0C00 : 0x1000));
		if (at < 0x1400) {
			board.map[at & 0x3FF] = data;
		}
	}
	if (at >= 0x1400 && at < 0x1410) {
		voiceWrite(0, at, data);
	} else if (at >= 0x0800 && at < 0x0810) {
		voiceWrite(1, at, data);
	} else if (at >= 0xD000 && at < 0xD800) {
		struct Eeprom* const e = &board.scores;
		bool const bit = data & 0x80, isClock = !(at & 4), isSelect = !isClock && at & 2;
		board.scoreIn = at & 2 ? board.scoreIn : bit;
		eepromSet(e, isSelect ? bit : e->selected, isClock ? !bit : e->clock, board.scoreIn, microseconds());
	} else if (at >= 0xD800 && at < 0xDC00) {
		board.program = data >> 7;
		board.tiles = board.program | (board.tiles & 2);
	} else if (at >= 0xDC00 && at < 0xE000) {
		board.tiles = board.program | (data >> 6 & 2);
	} else if ((at & 0x6000) == 0x2000) {
		millipedWrite(at, data);
	}
}

// bullsdrt's. Its picture's memory can only be written.
static uint8_t smallRead(uint16_t at) {
	at &= 0x1FFF;
	switch (at) {
	case 0x1000: return (uint8_t) *hw.switches[0];
	case 0x1300: return (uint8_t) *hw.switches[1];
	case 0x1080: case 0x1081: case 0x1082: return pinsRead(at & 3);
	default: return at >= 0x1200 && at < 0x1240 ? er2055Read(&board.kept) : at >= 0x1BC0 && at < 0x1C00 ? board.map[at & 0x3FF] : 0;
	}
}
static void smallWrite(uint16_t at, uint8_t data) {
	at &= 0x1FFF;
	if (at >= 0x1200 && at < 0x1240) {
		earomPut(at, data);
	} else if (at == 0x1280) {
		earomSet(data);
	} else if (at >= 0x1400 && at < 0x1410) {
		colorSet(at & 15, data);
	} else if (at >= 0x1480 && at < 0x1488) {
		board.latch[at & 7] = data >> 7;
	}
}
static uint8_t smallIn(unsigned which) {     // something that the program expects to find there, in two places
	return which == ARC_2650_DATA && (board.other.pc == 0x0033 || board.other.pc == 0x6B19);
}
static void smallOut(unsigned which, uint8_t data) {
	if (which == ARC_2650_DATA) {
		soundTo(now());
		snWrite(&board.sn, data);
	}
}
static void banksOut(uint8_t port, uint8_t data) {
	if (!port) {
		board.spriteBank = data;
	} else if (port >= 0x20 && port < 0x40) {
		board.banks[port & 0x1F] = data;
	}
}

// --- The board ---

static void event(int64_t cycles) {          // a sixteenth of the frame has gone: from the blank on, which is the first
	(void) cycles;
	int const line = (int) board.band * 16 - 16;
	pokeySlice((int64_t) board.band * BAND);
	if ((line & 16)) {
		board.cpu.cpu.irq = ((line - 1) & 32) != 0;
		if (board.cpu.cpu.irq) {
			arc6502Seen(&board.cpu);
		}
	}
	drawTo(line);
	board.band++;
	board.cpu.event = board.band < 16 ? arcCycles(&board.clock, (int64_t) board.band * BAND) : NEVER;
}

static void reset(void) {
	if (hw.kind == BULLSDRT) {
		arc2650Reset(&board.other);
	} else {
		arc6502Reset(&board.cpu, &bus);
	}
	board.cpu.cpu.irq = 0;
	memset(board.latch, 0, sizeof(board.latch));
	er2055Control(&board.kept, false, true, true, false);
	er2055Clock(&board.kept, false);
	if (hw.kind == MAGWORM) {
		memset(board.ram, 0, sizeof(board.ram));
	}
	board.dog = hw.kind == BULLSDRT ? 0 : WATCHDOG;
}

static void stateLoaded(void) {
	board.clock.hertz = (uint64_t) HERTZ * arcCpuPercent / 100, board.clock.base = HERTZ;
	if (hw.kind == BULLSDRT) {
		arc2650Loaded(&board.other);
		snLoaded(&board.sn);
	} else {
		arc6502Loaded(&board.cpu);
	}
	board.cpu.event = board.other.event = NEVER;
	for (unsigned n = 0; n < hw.pokeys; n++) {
		pokeyBoardLoaded(&board.pokey[n], &board.pokeySound[n]);
	}
	if (hw.hasPsg) {
		psgLoaded(&board.psg);
	}
	er2055Loaded(&board.kept);
	if (hw.kind == MULTIPED) {
		eepromLoaded(&board.scores);
	}
	board.stick &= 3, board.program &= 1, board.tiles &= 3, board.late &= 1, board.band = 0;
	for (unsigned i = 0; i < 8; i++) {
		board.latch[i] &= 1;
	}
}

static void unload(void) {
	arcTilesFree(&hw.tiles), arcTilesFree(&hw.sprites);
	memset(&hw, 0, sizeof(hw));
}

static uint8_t paddle(unsigned n) {
	return n < 4 ? (uint8_t) *hw.stick[n] : 0;
}
static uint8_t firstSwitches(void) {
	return (uint8_t) *hw.switches[0];
}
static uint8_t secondSwitches(void) {
	return (uint8_t) *hw.switches[1];
}

static bool tilesLoad(void) {
	const struct ArcMemory* const from = arcMemory("gfx1");
	if (!from || from->size < 0x800) {
		return false;
	}
	bool const isWarlords = hw.kind == WARLORDS;
	uint32_t const half = from->size / 2;
	struct ArcLayout l = { .width = 8, .height = 8, .planes = 2, .count = isWarlords ? half / 16 : half / 8, .step = 64, .plane = { half * 8, 0 } };
	for (unsigned i = 0; i < 16; i++) {
		l.x[i] = i, l.y[i] = i * 8;
	}
	if (!arcTilesLoad(&hw.tiles, from, &l)) {
		return false;
	}
	if (isWarlords) {
		l.plane[0] += half / 2 * 8, l.plane[1] += half / 2 * 8;
	} else {
		l.height = 16, l.count = half / 16, l.step = 128;
	}
	return arcTilesLoad(&hw.sprites, from, &l);
}

static void warlordsColors(void) {   // the PROM's second half is for the cabinet that lays a colored film over a gray picture
	for (unsigned i = 0; i < 2 * WARLORDS_COLORS; i++) {
		unsigned const at = (i & 0x1C) << 2 | (i & 3) << (i < WARLORDS_COLORS ? 0 : 2), c = hw.prom[at];
		unsigned r = (c >> 2 & 1) * 0xFF, g = (c >> 1 & 1) * 0xFF, b = (c & 1) * 0xFF;
		if (at >= 0x40) {
			r = g = b = r / 0xFF * 0x4D + g / 0xFF * 0x96 + b / 0xFF * 0x1C;
		}
		board.colors[i] = rgb(r, g, b);
	}
}

// multiped's ROM has its lines crossed
static void multipedPut(const uint8_t* from) {
	static const uint8_t lines[16] = { 2, 3, 0, 12, 9, 6, 5, 10, 7, 4, 11, 8, 1, 13, 14, 15 }, bits[8] = { 7, 6, 5, 4, 3, 1, 2, 0 };
	for (unsigned i = 0; i < 0x10000; i++) {
		unsigned place = 0, data = 0;
		for (unsigned n = 0; n < 16; n++) {
			place |= (i >> lines[n] & 1) << n;
		}
		for (unsigned n = 0; n < 8; n++) {
			data |= (from[place] >> bits[n] & 1u) << n;
		}
		hw.rom[i ^ (~i << 4 & 0x1000) ^ (~i >> 3 & 0x400)] = (uint8_t) data;
	}
}

static const struct { const char* machine; enum Kind kind; } kinds[] = {
	{ "centiped", CENTIPED }, { "centipedj", CENTIPEDJ }, { "centipdb", CENTIPDB }, { "caterplr", CATERPLR }, { "magworm", MAGWORM },
	{ "milliped", MILLIPED }, { "multiped", MULTIPED }, { "mazeinv", MAZEINV }, { "warlords", WARLORDS }, { "bullsdrt", BULLSDRT },
};

static void mapSet(void) {
	memset(&bus, 0, sizeof(bus));
	bus.kind = ARC_6502;
	bus.event = event;
	unsigned const size = hw.kind == MULTIPED ? 0x10000 : hw.kind == CENTIPDB || hw.kind == WARLORDS || hw.kind == MILLIPED || hw.kind == MAZEINV ? 0x8000 : 0x4000;
	for (unsigned at = 0; at < 0x10000; at += size) {
		arc6502Map(&bus, at, at + 0x03FF, board.ram, board.ram);
		switch (hw.kind) {
		case MILLIPED:
		case MAZEINV:
			arc6502Map(&bus, at + 0x1000, at + 0x13FF, board.map, board.map);
			arc6502Map(&bus, at + (hw.kind == MAZEINV ? 0x3000 : 0x4000), at + 0x7FFF, hw.rom + (hw.kind == MAZEINV ? 0x3000 : 0x4000), NULL);
			break;
		case MULTIPED:
			arc6502Map(&bus, 0x1000, 0x13FF, board.map, board.map);
			break;
		case WARLORDS:
			arc6502Map(&bus, at + 0x0400, at + 0x07FF, board.map, board.map);
			arc6502Map(&bus, at + 0x5000, at + 0x7FFF, hw.rom + 0x5000, NULL);
			break;
		case CENTIPDB:               // (its first ROM alone isn't seen twice)
			arc6502Map(&bus, at + 0x4000, at + 0x43FF, board.ram, board.ram);
			arc6502Map(&bus, at + 0x0400, at + 0x07FF, board.map, board.map);
			arc6502Map(&bus, at + 0x4400, at + 0x47FF, board.map, board.map);
			arc6502Map(&bus, at + 0x2000, at + 0x3FFF, hw.rom + 0x2000, NULL);
			arc6502Map(&bus, at + 0x6000, at + 0x67FF, hw.rom + 0x6000, NULL);
			arc6502Map(&bus, at + 0x6800, at + 0x7FFF, hw.rom + 0x2800, NULL);
			break;
		default:
			arc6502Map(&bus, at + 0x0400, at + 0x07FF, board.map, board.map);
			arc6502Map(&bus, at + 0x2000, at + 0x3FFF, hw.rom + 0x2000, NULL);
			break;
		}
	}
	bool const hasGroups = hw.kind == MILLIPED || hw.kind == MAZEINV;
	bus.readOther = hw.kind == MULTIPED ? multipedRead : hasGroups ? millipedRead : centipedRead;
	bus.writeOther = hw.kind == MULTIPED ? multipedWrite : hasGroups ? millipedWrite : centipedWrite;

	memset(&otherBus, 0, sizeof(otherBus));
	otherBus.readOther = smallRead, otherBus.writeOther = smallWrite, otherBus.out = banksOut, otherBus.inOwn = smallIn, otherBus.outOwn = smallOut;
	for (uint16_t page = 0; page < 0x8000; page += 0x2000) {
		arc2650Map(&otherBus, page, page + 0x0FFF, hw.rom + page, NULL);
		arc2650Map(&otherBus, page + 0x1800, page + 0x1BFF, NULL, board.map);
		arc2650Map(&otherBus, page + 0x1C00, page + 0x1FFF, board.ram, board.ram);
	}
}

static bool load(char* problem, size_t size) {
	memset(&hw, 0, sizeof(hw));
	const struct ArcMemory* rom = arcMemory("maincpu");
	const struct ArcMemory *const prom = arcMemory("proms"), *const crossed = arcMemory("user1");
	bool isKnown = false;
	for (unsigned i = 0; i < sizeof(kinds) / sizeof(kinds[0]); i++) {
		if (!strcmp(kinds[i].machine, arcGame.set->machine)) {
			hw.kind = kinds[i].kind, isKnown = true;
		}
	}
	bool const needsProm = hw.kind == WARLORDS || hw.kind == MAZEINV;
	if (!isKnown || !rom || rom->size < 0x8000 || (hw.kind == MULTIPED && (!crossed || crossed->size < 0x10000)) || (needsProm && (!prom || prom->size < 0x20))
			|| (hw.kind == WARLORDS && prom->size < 0x80) || !tilesLoad()) {
		unload();
		snprintf(problem, size, "this set isn't one that the board knows");
		return false;
	}
	if (hw.kind == MULTIPED) {
		multipedPut(crossed->data);
	} else {
		memcpy(hw.rom, rom->data, rom->size < sizeof(hw.rom) ? rom->size : sizeof(hw.rom));
	}
	hw.prom = needsProm ? prom->data : NULL;
	static const char* const ins[4] = { "IN0", "IN1", "IN2", "IN3" };
	static const char* const tracks[4] = { "TRACK0_X", "TRACK0_Y", "TRACK1_X", "TRACK1_Y" };
	static const char* const sticks[4] = { "STICK0", "STICK1", "STICK2", "STICK3" };
	static const char* const paddles[4] = { "PADDLE0", "PADDLE1", "PADDLE2", "PADDLE3" };
	for (unsigned i = 0; i < 4; i++) {
		hw.in[i] = arcPort(ins[i]);
		hw.track[i] = arcPort(tracks[i]);
		hw.stick[i] = arcPort(hw.kind == WARLORDS ? paddles[i] : sticks[i]);
	}
	hw.switches[0] = arcPort("DSW1"), hw.switches[1] = arcPort("DSW2");
	arcPortLines("IN0", &hw.blank, 1);
	hw.pokeys = hw.kind == MILLIPED || hw.kind == MULTIPED || hw.kind == MAZEINV ? 2 : hw.kind == CENTIPED || hw.kind == CENTIPEDJ || hw.kind == WARLORDS;
	hw.hasPsg = hw.kind == CENTIPDB || hw.kind == CATERPLR || hw.kind == MAGWORM;
	hw.isTurnedByProgram = hw.kind != WARLORDS;
	for (unsigned n = 0; n < hw.pokeys; n++) {
		if (hw.kind == CENTIPED || hw.kind == CENTIPEDJ) {
			pokeyWire(&hw.pokey[n], POKEY_AMPLIFIED, 3.3e3, 0.01e-6, 5.0, HERTZ);
		} else {
			pokeyWire(&hw.pokey[n], POKEY_LINEAR, 0, 0, 0, HERTZ);
		}
		hw.pokey[n].coupled = true;
		if (hw.pokeys == 2) {
			hw.pokey[n].all = n ? secondSwitches : firstSwitches;
		} else if (hw.kind == WARLORDS) {
			hw.pokey[n].pot = paddle;
		}
		arcStreamPart(&voices[n]);
	}
	if (!hw.pokeys) {
		arcStreamPart(&tones);
	}

	arcOutput.aspect = 4.0 / 3.0;
	arcOutput.width = WIDTH, arcOutput.height = HEIGHT, arcOutput.frameRate = 60.0, arcOutput.soundRate = 60.0 * SAMPLES;
	mapSet();
	arcWork = (struct ArcWork) { board.ram, sizeof(board.ram), hw.kind == BULLSDRT ? 0x1C00 : 0 };
	unsigned const picture = hw.kind == BULLSDRT ? 0x1800 : hw.pokeys == 2 ? 0x1000 : 0x0400;
	arcWatched[0] = arcWork;
	arcWatched[1] = (struct ArcWork) { board.map, MAP_SIZE, picture };
	arcWatched[2] = (struct ArcWork) { board.map + MAP_SIZE, 0x40, picture + MAP_SIZE };
	arcStatePart(&board, sizeof(board), stateLoaded);
	er2055Blank(&board.kept);
	memset(board.scores.data, 0xFF, sizeof(board.scores.data));
	if (hw.kind == MULTIPED) {
		arcKept.data = board.scores.data, arcKept.size = sizeof(board.scores.data);
	} else if (hw.kind != WARLORDS) {
		arcKept.data = board.kept.bytes, arcKept.size = ER2055_SIZE;
	}
	return true;
}

static void power(void) {
	struct Er2055 const kept = board.kept;
	struct Eeprom const scores = board.scores;
	memset(&board, 0, sizeof(board));
	board.kept = kept, board.scores = scores;
	er2055Power(&board.kept);
	eepromPower(&board.scores, false);
	arcClockSet(&board.clock, (uint64_t) HERTZ * arcCpuPercent / 100, HERTZ);
	board.random = 0x9D14ABD7;
	for (unsigned c = 0; c < 8; c++) {
		for (unsigned i = 0; i < 4; i++) {
			pens[c][i] = (uint16_t) (c * 4 + i);
		}
	}
	if (hw.kind == WARLORDS) {
		warlordsColors();
	}
	for (unsigned n = 0; n < hw.pokeys; n++) {
		pokeyPower(&board.pokey[n], &board.pokeySound[n]);
		arcStreamSet(&voices[n], (double) HERTZ / POKEY_SAMPLE, arcOutput.soundRate, (hw.kind == WARLORDS ? 1.0 : 0.5) * 32768.0 / POKEY_FULL);
	}
	psgPower(&board.psg);
	snPower(&board.sn);
	if (hw.hasPsg) {
		arcStreamSet(&tones, (double) HERTZ / PSG_CLOCKS / CHIP_STEPS, arcOutput.soundRate, hw.kind == CATERPLR ? 0.5 : 1.0);
	} else if (hw.kind == BULLSDRT) {
		arcStreamSet(&tones, (double) HERTZ / SN_CLOCKS / SN_STEPS, arcOutput.soundRate, 1.0);
	}
	arc2650Power(&board.other);
	board.other.event = NEVER;
	arc6502Power(&board.cpu, &bus);
	reset();
	board.late = arcMameLike;
}

static void frame(void) {
	if (!board.late && board.dog && !--board.dog) {
		reset();
	}
	int64_t const cycles = arcCycles(&board.clock, FRAME);
	if (hw.kind == BULLSDRT) {
		arc2650Run(&board.other, &otherBus, cycles);
	} else {
		board.band = board.late ? 1 : 0;       // (when it is switched on, the blank's beginning has passed)
		board.cpu.event = arcCycles(&board.clock, (int64_t) board.band * BAND);
		arc6502Run(&board.cpu, &bus, cycles);
	}
	drawTo(HEIGHT - 1);
	board.row = 0;
	arcCanvasShow(&canvas, 0, 0, board.colors);

	static int32_t sums[2 * SAMPLES];
	memset(sums, 0, sizeof(sums));
	soundTo(FRAME);
	for (unsigned n = 0; n < hw.pokeys; n++) {
		arcStreamMix(&voices[n], sums, SAMPLES);
		pokeyBoardFrame(&board.pokeySound[n], FRAME);
	}
	if (hw.hasPsg) {
		arcStreamMix(&tones, sums, SAMPLES);
		psgFrame(&board.psg, FRAME / PSG_CLOCKS);
	} else if (hw.kind == BULLSDRT) {
		arcStreamMix(&tones, sums, SAMPLES);
		snFrame(&board.sn, FRAME / SN_CLOCKS);
	}
	arcSoundFinish(sums, SAMPLES);

	if (hw.kind == BULLSDRT) {
		arc2650Frame(&board.other, cycles);
	} else {
		arc6502Frame(&board.cpu, cycles);
	}
	if (hw.kind == MULTIPED) {
		eepromFrame(&board.scores, 1000000 / 60);
	}
	arcClockFrame(&board.clock, FRAME);
	board.band = 0, board.late = 0;
	board.cpu.event = NEVER;
}

static void mode(void) {
}

const struct ArcBoard centipedBoard = { "Atari's boards with a trackball and 16 sprites", load, unload, power, frame, mode };
