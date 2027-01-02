/* Copyright (c) Juergen Buchmueller, David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * After MAME's dataeast/decocass.cpp, decocass_m.cpp, decocass_v.cpp and decocass_tape.cpp (GPL-2.0+). */

// Data East's system of 1980, whose games come on cassettes: RAM for everything, a 6502 for the game and one for two AY-3-8910, and an 8041 at the
// tape. With each tape came a cartridge that changes what the 8041 has read on its way to the game's 6502, or that has data of its own. Some
// cartridges with ROM hold many games, and need no tape.

#include "decocass.h"

#include <stdio.h>
#include <string.h>

#include "../cpu6502.h"
#include "../psg.h"
#include "../upi41.h"
#include "../slices.h"

enum {
	BASE = 12000000, DOTS_HERTZ = BASE / 2, MAIN_HERTZ = BASE / 16, SOUND_HERTZ = BASE / 24, PSG_HERTZ = BASE / 8, GUARD_HERTZ = BASE / 30,
	TICKS_LINE = 768, LINES = 272, WIDTH = 256, TOP = 8, HEIGHT = 240, FRAME = TICKS_LINE * LINES, BLANK = TICKS_LINE * (LINES - HEIGHT),
	NMI_TICKS = 8 * TICKS_LINE, SOUND_RATE = PSG_HERTZ / PSG_CLOCKS / 4,
	MAIN_RAM = 0x6000, SHAPES = 0x6000, CELLS = 0x400, BACK = 0x800, THING = 0x400, PALETTE = 0x100, SOUND_RAM = 0x1000,
	HUES = 32, SIDE = 256, MAP_SIDE = 512, PATIENCE = 16, HANDS = 8,
	ROM_BANK = 0x5000,                   // on the boards that some games had instead of a tape's worth of RAM
};
enum Port { IN0, IN1, IN2, AN0, AN1, AN2, AN3, DSW1, DSW2, HAND, PORTS = HAND + HANDS };
enum Mode { WHICH_SIDES = 3, OTHER_BANK = 4, BACK_ON = 8, LAMP = 0x20, TUNNEL = 0x40, THING_ON = 0x80 };  // of how

static struct {
	struct Arc6502 main, sound;
	struct Upi41 guard;
	struct ArcClock clock, soundClock, guardClock, stepClock;
	struct Psg psg[2];
	int64_t nmiAt;                       // in ticks
	int64_t tapeFrom;                    // when the tape was where it says, in ticks from the frame's start
	int32_t tapeAt;
	uint32_t place;                      // in the cartridge's ROM
	uint8_t ram[MAIN_RAM], shapes[SHAPES], letters[CELLS], letterColors[CELLS], back[BACK], thing[THING], palette[PALETTE], soundRam[SOUND_RAM];
	uint8_t hues[HUES];                  // as they were last written, through any of their eight addresses
	uint8_t open, kept;                  // the cartridge is; what it keeps of the last byte
	int8_t speed;                        // the tape's, backwards below 0
	uint8_t bank, hand;                  // the ROM board's; which of the keys of a panel for a tile game are looked at
	uint8_t resets, pins[2], levers[4], toSound, fromSound, told, nmiOn, nmiHigh, coins, nmiLine;
	uint8_t patience, waits, watching, flip;  // the watchdog's, in frames
	uint8_t missiles, bottom, how, backX, backLeft, backRight, partX, partY, centerX, centerY;
	uint8_t spare;
} board;
enum Cartridge { NOTHING, PROM32, TWO_HALVES, ONE_BIT_LATE, ROM32K, FIXED, MANY, MANY_LATER };
static struct {
	const uint32_t* port[PORTS];
	const uint8_t *program, *tape, *roms;
	uint8_t* cartridge;
	const char* bits;                    // what becomes of each, from the lowest
	enum Cartridge kind;
	uint32_t inCartridge;                // its bytes less one
	int32_t tapeEnd;
	uint16_t sums[256];                  // of each block of the tape
	uint8_t swap[2];                     // two bits that change places before and after
	bool hands;
} hw;
static struct Arc6502Bus bus, soundBus;
static struct Upi41Bus guardBus;
static struct PsgWiring wiring;
static struct ArcStream notes[2];

// --- The tape: 4,800 clocks a second, two of them a bit; the drive runs seven times as fast when it winds ---

enum {
	TAPE_TICKS = BASE / 4800, CLOCKS_BYTE = 16, CLEAR = 4800, CLEAR_GAP = 7200, HOLE = 12, HOLE_GAP = 1440, BLOCK_START = CLEAR + CLEAR_GAP + HOLE + HOLE_GAP,
	GAP = 34, IN_BLOCK = GAP + 1 + 1 + 256 + 2 + 1 + 1 + 1 + GAP, CLOCKS_BLOCK = IN_BLOCK * CLOCKS_BYTE,
	TAPE_HOLE = 0x20, TAPE_CLOCK = 0x40, TAPE_DATA = 0x80, DRIVE_PINS = TAPE_HOLE | TAPE_CLOCK | TAPE_DATA,
};

static int32_t tapeNow(int64_t now) {
	int64_t const gone = (now - board.tapeFrom) * (board.speed < 0 ? -board.speed : board.speed) / TAPE_TICKS, at = board.tapeAt + (board.speed < 0 ? -gone : gone);
	return at < 0 ? 0 : at > hw.tapeEnd ? hw.tapeEnd : (int32_t) at;
}

static void tapeSpeed(int64_t now, int8_t speed) {
	if (board.speed != speed) {
		board.tapeAt = tapeNow(now), board.tapeFrom = now, board.speed = speed;
	}
}

static uint8_t tapeLines(int64_t now) {
	int32_t const at = tapeNow(now), left = hw.tapeEnd - at;
	if (at < BLOCK_START || left <= BLOCK_START) {  // before or after all blocks: the clear ends, and a hole in the tape near each
		bool const after = at >= BLOCK_START;
		return at < CLEAR || (!after && at >= CLEAR + CLEAR_GAP && at < CLEAR + CLEAR_GAP + HOLE) || (after && left <= CLEAR)
			|| (after && left > CLEAR + CLEAR_GAP && left <= CLEAR + CLEAR_GAP + HOLE) ? TAPE_HOLE : 0;
	}
	enum { LEAD_IN = GAP, HEADER, DATA, SUM = DATA + 256, TRAILER = SUM + 2, LEAD_OUT, LONG_CLOCK };
	unsigned const in = (unsigned) (at - BLOCK_START), block = in / CLOCKS_BLOCK, byte = in % CLOCKS_BLOCK / CLOCKS_BYTE, bit = in % CLOCKS_BYTE / 2;
	uint8_t const lines = byte >= LEAD_IN && byte <= LEAD_OUT ? (in & 1 ? 0 : TAPE_CLOCK) : byte == LONG_CLOCK ? TAPE_CLOCK : 0;
	unsigned const value = byte == HEADER || byte == TRAILER ? 0xAA : byte >= DATA && byte < SUM ? hw.tape[(block & 255) * 256 + byte - DATA]
		: byte == SUM ? hw.sums[block & 255] >> 8 : byte == SUM + 1 ? hw.sums[block & 255] & 0xFF : 0;
	return (uint8_t) (lines | (value >> bit & 1 ? TAPE_DATA : 0));
}

static uint16_t sumAdd(uint16_t sum, uint8_t data) {
	for (unsigned bit = 0; bit < 8; bit++) {
		sum = (uint16_t) (sum >> 1 | sum << 15) ^ (data >> bit & 1 ? 0x80 : 0);
		sum ^= sum & 0x80 ? 0x0120 : 0;
	}
	return sum;
}

// The two bytes that bring a block's sum to 0: each of their bits turns certain bits of it over, whatever the rest is.
static uint16_t sumClose(uint16_t sum) {
	uint16_t turns[16] = { 0 }, bits[16] = { 0 };  // by the highest that each turns over
	for (unsigned i = 0; i <= 16; i++) {
		uint16_t bit = (uint16_t) (1u << i), turn = i < 16 ? sumAdd(sumAdd(0, (uint8_t) (bit >> 8)), (uint8_t) bit) : sumAdd(sumAdd(sum, 0), 0);
		for (unsigned k = 16; k-- > 0;) {
			if (!(turn >> k & 1)) {
				continue;
			} else if (turns[k]) {
				turn ^= turns[k], bit ^= bits[k];
			} else if (i < 16) {
				turns[k] = turn, bits[k] = bit;
				break;
			}
		}
		if (i == 16) {
			return bit;
		}
	}
	return 0;
}

static void tapePrepare(const struct ArcMemory* tape) {
	unsigned blocks = tape ? (unsigned) tape->size / 256 : 0;
	blocks = blocks > 256 ? 256 : blocks;
	for (bool empty = true; blocks && empty;) {
		for (unsigned i = 0; i < 256 && empty; i++) {
			empty = !tape->data[(blocks - 1) * 256 + i];
		}
		blocks -= empty;
	}
	for (unsigned block = 0; block < blocks; block++) {
		uint16_t sum = 0;
		for (unsigned i = 0; i < 256; i++) {
			sum = sumAdd(sum, tape->data[block * 256 + i]);
		}
		hw.sums[block] = sumClose(sum);
	}
	hw.tape = blocks ? tape->data : NULL;
	hw.tapeEnd = blocks ? 2 * BLOCK_START + (int32_t) blocks * CLOCKS_BLOCK : 0;
}

// --- The 8041 ---

static int64_t guardNow(void) {
	return (int64_t) arcTicks(&board.guardClock, board.guard.clock);
}

static uint8_t guardIn(unsigned port) {
	return port == 1 ? board.pins[0] : (uint8_t) ((board.pins[1] & ~DRIVE_PINS) | tapeLines(guardNow()));
}

static void guardOut(unsigned port, uint8_t data) {
	enum { SLOW = 4, FORWARD = 0x20, BACK = 0x10, MOVE = FORWARD | BACK };  // (pins that work when they are low)
	uint8_t const turned = data ^ board.pins[port - 1];
	board.pins[port - 1] = data;
	if (port == 1 && (turned & (SLOW | MOVE))) {
		int8_t const speed = data & SLOW ? 1 : 7;
		tapeSpeed(guardNow(), (data & MOVE) == BACK ? speed : (data & MOVE) == FORWARD ? -speed : 0);
	}
}

static bool guardTest(unsigned n) {
	(void) n;
	return false;
}

static void guardTo(uint64_t ticks) {
	enum { GUARD_HELD = 8 };
	int64_t const until = arcCycles(&board.guardClock, ticks);
	if (!(board.resets & GUARD_HELD)) {
		upi41Run(&board.guard, &guardBus, until);
	} else if (board.guard.clock < until) {
		board.guard.clock = until;
	}
}

// --- The sound ---

static void soundTo(uint64_t ticks) {
	arc6502Run(&board.sound, &soundBus, arcCycles(&board.soundClock, ticks));
}

static void nmiAsk(bool on, bool high) {
	if (on && high && !(board.nmiOn && board.nmiHigh)) {
		board.sound.cpu.nmi = true;
	}
	board.nmiOn = on, board.nmiHigh = high;
}

enum { TOLD_MAIN = 0x40, TOLD_SOUND = 0x80 };

static uint8_t soundRead(uint16_t a) {
	switch (a >> 11) {
	case 2:
		nmiAsk(true, board.nmiHigh);
		return 0xFF;
	case 3:
		board.told &= (uint8_t) ~TOLD_MAIN;
		return 0xFF;
	case 0x14: case 0x15:
		board.sound.cpu.irq = 0, board.told &= (uint8_t) ~TOLD_SOUND;
		return board.toSound;
	default:
		return 0;
	}
}

static void soundWrite(uint16_t a, uint8_t data) {
	switch (a >> 12) {
	case 1:
		if (a & 0x800) {
			board.told &= (uint8_t) ~TOLD_MAIN;
		} else {
			nmiAsk(true, board.nmiHigh);
		}
		break;
	case 2: case 6: {
		unsigned const n = a >> 14;
		psgTo(&board.psg[n], &wiring, arcCycles(&board.stepClock, arcTicks(&board.soundClock, board.sound.clock)), &notes[n]);
		psgWrite(&board.psg[n], &wiring, data);
		break;
	}
	case 4: case 8:
		psgAddress(&board.psg[a >> 15], data);
		break;
	case 12:
		board.fromSound = data, board.told |= TOLD_MAIN;
		break;
	default:
		break;
	}
}

static void nmiNext(void) {
	board.sound.event = arcCycles(&board.soundClock, (uint64_t) board.nmiAt);
}

static void soundEvent(int64_t now) {
	(void) now;
	nmiAsk(board.nmiOn, !board.nmiHigh);
	board.nmiAt += NMI_TICKS;
	nmiNext();
}

// --- The main processor ---

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, board.main.clock);
}

static bool isBlank(void) {              // for a port that is just being read: the clock has that cycle in it already
	int64_t const cycle = board.main.clock - 1;
	return !isOver(&board.clock, cycle, BLANK, DOTS_HERTZ) || isThere(&board.clock, cycle, FRAME, DOTS_HERTZ);
}

static unsigned swapped(unsigned bit) {
	return bit == hw.swap[0] ? hw.swap[1] : bit == hw.swap[1] ? hw.swap[0] : bit;
}

// Five of a byte's bits choose a byte of a PROM, which takes their places. The rest go through, or come a byte late, upside down or not.
static uint8_t promPass(uint8_t data) {
	unsigned at = 0, count = 0, out = 0;
	for (unsigned i = 0; i < 8; i++) {
		at |= hw.bits[i] == 'P' ? (data >> swapped(i) & 1u) << count++ : 0;
	}
	uint8_t const prom = hw.cartridge[at & hw.inCartridge], kept = board.kept;
	count = 0;
	for (unsigned i = 0; i < 8; i++) {
		unsigned const bit = swapped(i);
		out |= (hw.bits[i] == 'P' ? prom >> count++ & 1u : hw.bits[i] == 'D' ? data >> bit & 1u : hw.bits[i] == 'L' ? kept >> bit & 1u : ~kept >> bit & 1u) << bit;
	}
	board.kept = data;
	return (uint8_t) out;
}

// Seven bits in an order of the cartridge's own, and one that comes a byte late
static uint8_t latePass(uint8_t data) {
	unsigned out = 0;
	for (unsigned i = 0; i < 8; i++) {
		out |= (hw.bits[i] == 'L' ? board.kept & 1u : data >> (hw.bits[i] - '0') & 1u) << i;
	}
	board.kept = data;
	return (uint8_t) out;
}

static uint8_t cartridgeNext(uint32_t step) {
	uint32_t const at = board.place & hw.inCartridge;
	board.place = (at + step) & hw.inCartridge;
	return hw.cartridge[at];
}

static uint8_t cartridgeRead(unsigned a) {
	enum { REQUEST = 0x80, FLOATING = 0x60, NO_TAPE = 0x80 };
	bool const odd = a & 1;
	if (a & 2) {
		return (uint8_t) ((board.pins[0] & REQUEST ? 1 : 0) | (board.pins[1] & 7) << 1 | (tapeLines((int64_t) nowTicks()) & TAPE_HOLE ? 0x10 : 0) | FLOATING
			| (hw.tape ? 0 : NO_TAPE));
	}
	switch (hw.kind) {
	case PROM32:
		return odd ? (upi41Read(&board.guard, &guardBus, 1) & 3) | 0x7C : promPass(upi41Read(&board.guard, &guardBus, 0));
	case TWO_HALVES:
		if (board.open) {
			return odd ? hw.cartridge[board.place & hw.inCartridge] : 0xFF;
		}
		break;
	case ONE_BIT_LATE:
		if (board.open) {
			return odd ? cartridgeNext(1) : 0xFF;
		} else if (!odd) {
			return latePass(upi41Read(&board.guard, &guardBus, 0));
		}
		break;
	case ROM32K: case MANY:
		if (board.open && !odd) {
			return cartridgeNext(1);
		} else if (board.open && hw.kind == MANY) {
			cartridgeNext(0x100);
		}
		break;
	case FIXED:
		if (board.open && !odd) {
			return 0x55;
		}
		break;
	case MANY_LATER:
		return a < 2 ? cartridgeNext(odd ? 0x100 : 1) : 0xFF;
	default:
		break;
	}
	return upi41Read(&board.guard, &guardBus, odd);
}

// A command from C0 to CF opens the cartridge: from then on it takes what was the 8041's.
static void cartridgeWrite(unsigned a, uint8_t data) {
	bool const odd = a & 1;
	if (hw.kind == MANY_LATER) {
		board.place = a & 2 ? board.place : data;
		return;
	} else if ((a & 2) && (hw.kind == NOTHING || hw.kind == PROM32)) {
		return;
	}
	if (board.open) {
		switch (hw.kind) {
		case TWO_HALVES:
			if (!odd) {
				board.place = (board.place & 0x100) | data;
				return;
			}
			break;                       // (the 8041 still has the commands)
		case ONE_BIT_LATE:
			board.place = odd ? (uint32_t) data << 4 : board.place;
			return;
		case ROM32K:
			board.place = odd ? (board.place & 0xFF) | (data & 0x7Fu) << 8 : (board.place & 0x7F00) | data;
			return;
		case MANY:
			board.place = odd ? 0 : (board.place & 0xFFF00) | data;
			return;
		default:
			return;
		}
	}
	if (odd && (data & 0xF0) == 0xC0 && hw.kind != NOTHING && hw.kind != PROM32) {
		board.open = 1;
		board.place = hw.kind == TWO_HALVES ? (board.place & 0xFF) | (data & 4u) << 6 : board.place;
	}
	upi41Write(&board.guard, &guardBus, odd, data);
}

static unsigned turned(unsigned a) {
	return (a & 31) << 5 | (a >> 5 & 31);
}

static uint8_t mainRead(uint16_t a) {
	switch (a >> 8) {
	case 0xC8: case 0xC9: case 0xCA: case 0xCB:
		return board.letters[turned(a)];
	case 0xCC: case 0xCD: case 0xCE: case 0xCF:
		return board.letterColors[turned(a)];
	case 0xE3:
		return a == 0xE300 ? (uint8_t) ((*hw.port[DSW1] & 0x7F) | (isBlank() ? 0x80 : 0)) : a == 0xE301 ? (uint8_t) *hw.port[DSW2] : 0;
	case 0xE4:
		return a == 0xE414 ? 0xC0 : 0;
	case 0xE5:
		guardTo(nowTicks());
		return cartridgeRead(a & 0xFF);
	case 0xE6:
		if (hw.hands && !(a & 6)) {
			return (uint8_t) *hw.port[HAND + (a & 1) * 4 + board.hand];
		}
		return (a & 7) < 3 ? (uint8_t) *hw.port[IN0 + (a & 7)] : (a & 7) < 7 ? board.levers[(a & 7) - 3] : 0xFF;
	case 0xE7:
		soundTo(nowTicks());
		return a == 0xE700 ? board.fromSound : a == 0xE701 ? board.told : 0;
	default:
		return 0;
	}
}

static void resetsWrite(uint8_t data) {
	enum { SOUND_HELD = 1, GUARD_HELD = 8 };
	soundTo(nowTicks());
	guardTo(nowTicks());
	uint8_t const gone = board.resets & (uint8_t) ~data;
	board.resets = data;
	board.sound.held = data & SOUND_HELD;
	if (data & SOUND_HELD) {
		nmiAsk(false, board.nmiHigh);
	}
	if (gone & SOUND_HELD) {
		arc6502Reset(&board.sound, &soundBus);
	}
	if (gone & GUARD_HELD) {
		upi41Reset(&board.guard, &guardBus);
	}
}

static void registerWrite(uint8_t a, uint8_t data) {
	switch (a) {
	case 0x00: resetsWrite(data); break;
	case 0x02: board.how = data; break;
	case 0x03: board.backX = data; break;
	case 0x04: board.backLeft = data; break;
	case 0x05: board.backRight = data; break;
	case 0x06: board.partX = data; break;
	case 0x07: board.partY = data; break;
	case 0x10: board.bottom = data; break;
	case 0x11: board.centerX = data; break;
	case 0x12: board.centerY = data; break;
	case 0x13: board.hand = data >> 2 & 3; break;
	case 0x14:
		soundTo(nowTicks());
		board.toSound = data, board.told = (uint8_t) ((board.told | TOLD_SOUND) & ~TOLD_MAIN);
		board.sound.cpu.irq = 1;
		break;
	case 0x15: case 0x16:
		for (unsigned i = 0; i < 4; i++) {
			board.levers[i] = (uint8_t) *hw.port[AN0 + i];
		}
		break;
	case 0x17: board.nmiLine = 0; break;
	default: break;
	}
}

// What is written reaches the RAM behind the ROMs too.
static void bankMap(void) {
	arc6502Map(&bus, 0x6000, 0xAFFF, board.bank ? hw.roms + (board.bank - 1) * ROM_BANK : board.shapes, board.shapes);
}

static void mainWrite(uint16_t a, uint8_t data) {
	switch (a >> 8) {
	case 0xC8: case 0xC9: case 0xCA: case 0xCB:
		board.letters[turned(a)] = data;
		break;
	case 0xCC: case 0xCD: case 0xCE: case 0xCF:
		board.letterColors[turned(a)] = data;
		break;
	case 0xE0:
		board.palette[a & 0xFF] = data, board.hues[(a & (HUES - 1)) ^ 16] = data;
		break;
	case 0xE3:
		if (a == 0xE300) {
			board.patience = (data & 15) + 1, board.waits = board.patience;
		} else if (a == 0xE301) {
			bool const on = data & 8;
			board.waits = on && !board.watching ? board.patience : board.waits;
			board.watching = on, board.flip = data & 1;
		} else if (a == 0xE302) {
			board.missiles = data & 0x77;
		}
		break;
	case 0xE4:
		registerWrite((uint8_t) a, data);
		break;
	case 0xE5:
		guardTo(nowTicks());
		cartridgeWrite(a & 0xFF, data);
		break;
	case 0xE9:
		if (hw.roms && a == 0xE900 && (data & 3) != 3) {
			board.bank = data & 3;
			bankMap();
		}
		break;
	default:
		break;
	}
}

// --- The picture ---

static uint8_t dots[SIDE * SIDE], covered[SIDE * SIDE], backDots[16][256];
static bool flipped;

// Eight dots of three planes
static inline unsigned dot3(uint8_t high, uint8_t middle, uint8_t low, unsigned x) {
	return (unsigned) (high >> (7 - x) & 1) << 2 | (unsigned) (middle >> (7 - x) & 1) << 1 | (low >> (7 - x) & 1);
}

static void backPrepare(void) {
	for (unsigned tile = 0; tile < 16; tile++) {
		for (unsigned i = 0; i < 64; i++) {
			unsigned const row = i & 15, strip = 3 - (i >> 4);
			uint8_t const one = board.back[tile * 64 + i], two = board.back[0x400 + tile * 64 + i];
			for (unsigned x = 0; x < 4; x++) {
				backDots[tile][row * 16 + strip * 4 + x] = (uint8_t) ((two >> (3 - x) & 1) << 2 | (two >> (7 - x) & 1) << 1 | (one >> (3 - x) & 1));
			}
		}
	}
}

// The background is two halves of the picture with a height of their own, each out of its own rows of eight tiles in every sixteen.
static void backDraw(bool solid) {
	uint8_t const how = board.how, color = board.bottom & 0x80 ? 40 : 8;
	int const left = 256 - board.backX;
	for (int y = TOP; y < TOP + HEIGHT; y++) {
		bool const lower = y >= SIDE / 2;
		int const down = lower ? 256 - board.backRight + (how & OTHER_BANK ? 0 : 256) : board.backLeft + (how & OTHER_BANK ? 256 : 0);
		unsigned const line = ((unsigned) (y + down) & (MAP_SIDE - 1)) ^ (flipped ? MAP_SIDE - 1 : 0);
		unsigned const row = line >> 4, fine = lower ? 15 - (line & 15) : line & 15;
		bool const ours = ((row >> 3) & 1) == lower;
		unsigned const rowAt = (row & 16 ? 0x200u : 0) + (row & 8 ? 0x80 + (7 - (row & 7)) : row & 7);
		for (int x = 0; x < WIDTH; x++) {
			unsigned column = (unsigned) (x + left) & 255;
			switch (how & WHICH_SIDES) {
			case 0: break;
			case 1: column = (unsigned) (x + left + 256) & (MAP_SIDE - 1); break;
			case 2: column += 256; break;
			default: column = (unsigned) (x + left) & (MAP_SIDE - 1); break;
			}
			column ^= flipped ? MAP_SIDE - 1 : 0;
			unsigned const at = rowAt + ((15 - (column >> 4 & 15)) << 3) + (column >> 8 << 8);
			uint8_t const dot = ours ? backDots[board.back[at] >> 4][fine * 16 + (column & 15)] : 0;
			if (solid || (dot & 3)) {
				dots[y * SIDE + x] = color + dot;
			}
		}
	}
}

static void centerDraw(void) {
	unsigned const v = board.bottom, sx = board.centerX >> 2 & 0x3C;
	unsigned color = (v & 0x10 ? 4 : 0) | (v & 0x20 ? 2 : 0) | (v & 0x40 ? 1 : 0);
	color = v & 0x80 ? (color & 4) | (color << 1 & 2) | (color >> 1 & 1) : color;
	for (unsigned y = 0; y < 4; y++) {
		unsigned const at = board.centerY + y;
		if (at >= TOP && at < TOP + HEIGHT && (at & v & 3) == (board.centerY & v & 3)) {
			for (unsigned x = 0; x < WIDTH; x++) {
				if ((x & 16) || (board.centerX & 1)) {
					dots[at * SIDE + ((sx + x) & 255)] = (uint8_t) color;
				}
			}
		}
	}
}

static void lettersDraw(void) {
	unsigned const color = board.bottom & 1 ? 8 : 0, turn = flipped ? SIDE - 1 : 0;
	for (unsigned i = 0; i < CELLS; i++) {
		const uint8_t* const from = board.shapes + (board.letters[i] | (board.letterColors[i] & 3u) << 8) * 8;
		unsigned const left = (31 - i / 32) * 8, top = i % 32 * 8;
		for (unsigned y = 0; y < 8; y++) {
			uint8_t const low = from[y], middle = from[0x2000 + y], high = from[0x4000 + y];
			for (unsigned x = 0; x < 8 && (low | middle | high); x++) {
				unsigned const dot = dot3(high, middle, low, x);
				if (dot) {
					dots[((top + y) ^ turn) * SIDE + ((left + x) ^ turn)] = (uint8_t) (color + dot);
				}
			}
		}
	}
}

static void spriteDraw(unsigned code, unsigned color, bool flipX, bool flipY, int left, int top) {
	for (int y = 0; y < 16; y++) {
		int const line = top + y;
		if (line < TOP || line >= TOP + HEIGHT) {
			continue;
		}
		const uint8_t* const from = board.shapes + code * 32 + (flipY ? 15 - y : y);
		for (int x = 0; x < 16; x++) {
			unsigned const along = (unsigned) (flipX ? 15 - x : x), part = along < 8 ? 16 : 0;
			unsigned const dot = dot3(from[0x4000 + part], from[0x2000 + part], from[part], along & 7);
			int const at = left + x;
			if (dot && at >= 0 && at < WIDTH && !(covered[line * SIDE + at] & 1)) {
				dots[line * SIDE + at] = (uint8_t) (color + dot), covered[line * SIDE + at] = 1;
			}
		}
	}
}

static void spritesDraw(void) {
	unsigned const color = board.bottom & 2 ? 8 : 0;
	for (int i = 7; i >= 0; i--) {
		const uint8_t* const s = board.letters + i * 0x80;
		if (s[0] & 1) {
			int const x = 240 - s[0x60], y = 240 - s[0x40], left = flipped ? 240 - x : x, top = flipped ? 240 - y : y;
			bool const flipX = !(s[0] & 4) == flipped, flipY = !(s[0] & 2) == flipped;
			spriteDraw(s[0x20], color, flipX, flipY, left, top);
			spriteDraw(s[0x20], color, flipX, flipY, left, top + (flipped ? -256 : 256));
		}
	}
}

static void missileDraw(int fromY, int fromX, unsigned color) {
	int const top = (flipped ? fromY - 15 : 255 - fromY) - 1, left = flipped ? fromX - 15 : 255 - fromX;
	for (int x = left; x < left + 4; x++) {
		if (x >= 0 && x < WIDTH && top >= TOP && top < TOP + HEIGHT) {
			dots[top * SIDE + x] = (uint8_t) (8 | color), covered[top * SIDE + x] |= 2;
		}
	}
}

// One large thing of a color and a half to its left and right, mirrored below: a headlight, or what is left in the dark
static bool thingAt(int x, int y) {
	int const left = board.partX - 128, middle = 65 - board.partY + (board.partY > 65 ? 256 : 0), dx = x - left, dy = y - middle;
	if (dx < 0 || dx >= 128 || dy < -64 || dy >= 64) {
		return false;
	}
	unsigned const row = (unsigned) (dy < 0 ? -1 - dy : dy), along = (unsigned) (dx & 63);
	return board.thing[(63 - row) * 16 + (dx < 64 ? 8 : 0) + (7 - (along >> 3))] >> (7 - (along & 7)) & 1;
}

static void darken(void) {
	unsigned const crossing = board.how & WHICH_SIDES, v = board.bottom;
	if ((!crossing || (board.how & TUNNEL)) && !(board.how & LAMP)) {
		return;
	}
	uint8_t const color = (uint8_t) (8 | (v >> 7 & 1) << 5 | (v >> 4 & 1) << 2 | (v >> 5 & 1) << 1 | (v >> 6 & 1));
	for (int y = TOP; y < TOP + HEIGHT; y++) {
		for (int x = 0; x < WIDTH; x++) {
			unsigned const at = (unsigned) (y * SIDE + x);
			bool light = !crossing || (crossing == 1 && x >= board.backX) || (crossing == 3 && x < board.backX);
			if ((board.how & THING_ON) && thingAt(x, y)) {
				light = true;
				if ((board.how & LAMP) && !covered[at]) {
					dots[at] = color;
				}
			}
			dots[at] |= light ? 0 : 16;
		}
	}
}

static void show(void) {
	if (arcPictureSkipped) {
		return;
	}
	flipped = board.flip && (*hw.port[DSW1] & 0x40);
	memset(dots, 8, sizeof(dots));
	memset(covered, 0, sizeof(covered));
	backPrepare();
	if (board.how & BACK_ON) {
		backDraw(true);
	}
	centerDraw();
	if ((board.how & (BACK_ON | LAMP)) == BACK_ON) {
		backDraw(false);
	}
	lettersDraw();
	spritesDraw();
	for (unsigned i = 0; i < 8; i++) {
		const uint8_t* const m = board.letterColors + i * 0x80;
		missileDraw(m[0], m[0x40], board.missiles & 7);
		missileDraw(m[0x20], m[0x60], board.missiles >> 4);
	}
	darken();
	uint32_t hues[2 * HUES];
	for (unsigned i = 0; i < 2 * HUES; i++) {
		unsigned const v = (uint8_t) ~board.hues[i < HUES ? i : (i & 0x19) | (i & 2) << 1 | (i & 4) >> 1], red = v & 7, green = v >> 3 & 7, blue = v >> 6;
		hues[i] = (red << 5 | red << 2 | red >> 1) << 16 | (green << 5 | green << 2 | green >> 1) << 8 | blue * 0x55;
	}
	for (unsigned i = 0; i < WIDTH * HEIGHT; i++) {
		arcPicture[i] = hues[dots[TOP * SIDE + i] & 63];
	}
}

// --- Loading ---

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) MAIN_HERTZ * arcCpuPercent / 100;
	board.soundClock.hertz = SOUND_HERTZ, board.guardClock.hertz = GUARD_HERTZ, board.stepClock.hertz = PSG_HERTZ / PSG_CLOCKS;
	board.clock.base = board.soundClock.base = board.guardClock.base = board.stepClock.base = BASE;
}

static void stateLoaded(void) {
	arc6502Loaded(&board.main);
	arc6502Loaded(&board.sound);
	upi41Loaded(&board.guard);
	clocksSet();
	board.clock.rest %= BASE, board.soundClock.rest %= BASE, board.guardClock.rest %= BASE, board.stepClock.rest %= BASE;
	board.main.event = INT64_MAX;
	board.nmiAt = board.nmiAt < 0 || board.nmiAt > BASE ? 0 : board.nmiAt;
	nmiNext();
	board.place &= hw.inCartridge;
	board.tapeAt = board.tapeAt < 0 || board.tapeAt > hw.tapeEnd ? 0 : board.tapeAt;
	board.tapeFrom = board.tapeFrom > BASE || board.tapeFrom < -((int64_t) 1 << 48) ? 0 : board.tapeFrom;
	board.speed = board.speed < -7 || board.speed > 7 ? 0 : board.speed;
	board.missiles &= 0x77, board.hand &= 3, board.bank = hw.roms && board.bank < 3 ? board.bank : 0;
	bankMap();
	for (unsigned n = 0; n < 2; n++) {
		psgLoaded(&board.psg[n]);
		arcStreamLoaded(&notes[n]);
	}
}

static void unload(void) {
	memset(&hw, 0, sizeof(hw));
}

// Which cartridge came with a tape. Two bits change places before a PROM and after it.
static bool cartridgeFind(void) {
	static const struct {
		const char *machine, *bits;
		uint8_t swap[2];
	} proms[] = {
		{ "ctsttape", "PDPDPPDP", { 0, 0 } }, { "chwy", "PPIDPPPL", { 0, 0 } }, { "cdsteljn", "PPIDPPPL", { 0, 0 } }, { "cmanhat", "PPDPDPDP", { 0, 0 } },
		{ "cterrani", "PPIDPPLP", { 0, 0 } }, { "csuperas", "PPIDPPLP", { 4, 5 } }, { "clocknch", "PPIDPPLP", { 2, 3 } }, { "cprogolf", "PPIDPPLP", { 0, 1 } },
		{ "cprogolfj", "PPIDPPLP", { 0, 1 } }, { "cluckypo", "PPIDPPLP", { 1, 3 } }, { "ctisland", "PPIDPPLP", { 0, 2 } }, { "ctisland3", "IPPDPPLP", { 0, 0 } },
		{ "cnebula", "PPDDPDPP", { 0, 0 } }, { "castfant", "PIPDPPLP", { 0, 0 } }, { "cfboy0a1", "PPIDPLPP", { 0, 0 } }, { "cocean1a", "PPIPDPLP", { 0, 0 } },
		{ "clocknchj", "PPDIPPLP", { 0, 0 } }, { "cexplore", "PPIPPDLP", { 0, 0 } },
	}, late[] = {
		{ "cfishing", "1L234567", { 0, 0 } }, { "cppicf", "1L234567", { 0, 0 } }, { "cbtime", "L2134567", { 0, 0 } }, { "cnightst", "L3214567", { 0, 0 } },
		{ "cpsoccer", "L1432567", { 0, 0 } }, { "cfghtice", "L1534267", { 0, 0 } }, { "cprobowl", "L1243567", { 0, 0 } }, { "clapapa", "7124356L", { 0, 0 } },
		{ "cskater", "L1235467", { 0, 0 } }, { "csdtenis", "L1324657", { 0, 0 } }, { "czeroize", "L1324657", { 0, 0 } }, { "cgraplop", "L1234657", { 0, 0 } },
		{ "cgraplop2", "L1234576", { 0, 0 } }, { "cburnrub", "L1234576", { 0, 0 } },
	};
	const char *const machine = arcGame.set->machine, *const name = arcGame.wiredAs->name;
	const struct ArcMemory* const memory = arcMemory("dongle");
	size_t const bytes = memory ? memory->size : 0;
	hw.cartridge = memory ? memory->data : NULL, hw.inCartridge = bytes ? (uint32_t) bytes - 1 : 0;
	for (unsigned i = 0; bytes == 0x20 && i < sizeof(proms) / sizeof(proms[0]); i++) {
		if (!strcmp(machine, proms[i].machine)) {
			hw.kind = PROM32, hw.bits = proms[i].bits, hw.swap[0] = proms[i].swap[0], hw.swap[1] = proms[i].swap[1];
		}
	}
	for (unsigned i = 0; bytes == 0x1000 && i < sizeof(late) / sizeof(late[0]); i++) {
		if (!strcmp(machine, late[i].machine)) {
			hw.kind = ONE_BIT_LATE, hw.bits = late[i].bits;
		}
	}
	if (hw.kind == ONE_BIT_LATE && !strcmp(machine, "czeroize")) {  // nobody has read its cartridge. The game looks at two of its bytes.
		memset(hw.cartridge, 0, bytes);
		hw.cartridge[0x8A0] = 0x18, hw.cartridge[0x8A1] = 0xF7;
	}
	hw.kind = hw.kind ? hw.kind : bytes == 0x800 ? TWO_HALVES : bytes == 0x8000 ? ROM32K : bytes == 0x100000 ? (strncmp(name, "decodark", 8) ? MANY : MANY_LATER)
		: !strcmp(name, "cbdash") ? FIXED : NOTHING;
	return hw.kind || !bytes;
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "IN0", "IN1", "IN2", "AN0", "AN1", "AN2", "AN3", "DSW1", "DSW2", "P1_MP0", "P1_MP1", "P1_MP2", "P1_MP3", "P2_MP0",
		"P2_MP1", "P2_MP2", "P2_MP3" };
	const struct ArcMemory *const program = arcMemory("maincpu"), *const sound = arcMemory("audiocpu"), *const guard = arcMemory("mcu"), *const roms = arcMemory("user3");
	memset(&hw, 0, sizeof(hw));
	if (!program || program->size < 0x10000 || !sound || sound->size < 0x10000 || !guard || guard->size < 0x800 || (roms && roms->size < 2 * ROM_BANK)
		|| !cartridgeFind()) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	hw.hands = !strcmp(arcGame.set->machine, "cdsteljn");
	hw.roms = roms ? roms->data : NULL;
	tapePrepare(arcMemory("cassette"));
	hw.program = program->data;
	memset(&bus, 0, sizeof(bus));
	memset(&soundBus, 0, sizeof(soundBus));
	bus.kind = ARC_DECO_222, bus.readOther = mainRead, bus.writeOther = mainWrite;
	arc6502Map(&bus, 0x0000, 0x5FFF, board.ram, board.ram);
	arc6502Map(&bus, 0x6000, 0xBFFF, board.shapes, board.shapes);
	arc6502Map(&bus, 0xC000, 0xC3FF, board.letters, board.letters);
	arc6502Map(&bus, 0xC400, 0xC7FF, board.letterColors, board.letterColors);
	arc6502Map(&bus, 0xD000, 0xD7FF, board.back, board.back);
	arc6502Map(&bus, 0xD800, 0xDBFF, board.thing, board.thing);
	arc6502Map(&bus, 0xE000, 0xE0FF, board.palette, NULL);
	arc6502Map(&bus, 0xF000, 0xFFFF, hw.program + 0xF000, NULL);
	soundBus.kind = ARC_6502, soundBus.readOther = soundRead, soundBus.writeOther = soundWrite, soundBus.event = soundEvent;
	arc6502Map(&soundBus, 0x0000, 0x0FFF, board.soundRam, board.soundRam);
	arc6502Map(&soundBus, 0xF800, 0xFFFF, sound->data + 0xF800, NULL);
	guardBus = (struct Upi41Bus) { .program = guard->data, .in = guardIn, .out = guardOut, .test = guardTest };
	wiring = (struct PsgWiring) { .steps = 4 };

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) BASE / FRAME;
	arcOutput.soundRate = SOUND_RATE;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { board.ram, sizeof(board.ram), 0 };
	arcWatched[1] = (struct ArcWork) { board.shapes, sizeof(board.shapes), 0x6000 };
	arcWatched[2] = (struct ArcWork) { board.letters, sizeof(board.letters), 0xC000 };
	arcWatched[3] = (struct ArcWork) { board.letterColors, sizeof(board.letterColors), 0xC400 };
	arcWatched[4] = (struct ArcWork) { board.back, sizeof(board.back), 0xD000 };
	arcWatched[5] = (struct ArcWork) { board.thing, sizeof(board.thing), 0xD800 };
	arcWatched[6] = (struct ArcWork) { board.palette, sizeof(board.palette), 0xE000 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&notes[0]);
	arcStreamPart(&notes[1]);
	return true;
}

// --- Running ---

// What the reset line brings about: RAM stays as it is
static void restart(void) {
	board.resets = board.open = board.kept = 0, board.place = 0;
	tapeSpeed(0, 0);
	memset(board.levers, 0, sizeof(board.levers));
	board.told = board.nmiOn = board.nmiLine = board.watching = board.flip = 0;
	board.missiles = board.bottom = board.how = board.backX = board.backLeft = board.backRight = board.partX = board.partY = board.centerX = board.centerY = 0;
	board.sound.held = false, board.sound.cpu.irq = 0;
	upi41Reset(&board.guard, &guardBus);
}

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	arc6502Power(&board.main, &bus);
	arc6502Power(&board.sound, &soundBus);
	upi41Power(&board.guard, &guardBus);
	restart();
	board.patience = PATIENCE;
	board.coins = 0xC0;
	board.nmiHigh = !arcMameLike;        // (MAME begins it with the first line of a picture)
	board.nmiAt = NMI_TICKS;
	for (unsigned n = 0; n < 2; n++) {
		psgPower(&board.psg[n]);
		arcStreamSet(&notes[n], SOUND_RATE, SOUND_RATE, 0.4 * 0.5);
	}
}

// From one blank's start to the next
static void frame(void) {
	enum { COINS = 0xC0 };
	clocksSet();
	if (board.watching && --board.waits == 0) {
		restart();
		arc6502Reset(&board.main, &bus);
		arc6502Reset(&board.sound, &soundBus);
	}
	uint8_t const coins = *hw.port[IN2] & COINS;
	if ((board.coins & ~coins) && !board.nmiLine) {
		board.nmiLine = 1, board.main.cpu.nmi = true;
	}
	board.coins = coins;
	nmiNext();
	arc6502Run(&board.main, &bus, cyclesBefore6502(&board.clock, FRAME, DOTS_HERTZ));
	soundTo(FRAME);
	guardTo(FRAME);
	show();

	static int32_t sums[2 * ARC_SOUND_MAX];
	for (unsigned i = 0; i < 2; i++) {
		psgTo(&board.psg[i], &wiring, arcCycles(&board.stepClock, FRAME), &notes[i]);
	}
	unsigned const n = (notes[0].count < notes[1].count ? notes[0].count : notes[1].count) - 1;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&notes[0], sums, n);
	arcStreamMix(&notes[1], sums, n);
	arcSoundFinish(sums, n);
	arc6502Frame(&board.main, arcClockFrame(&board.clock, FRAME));
	arc6502Frame(&board.sound, arcClockFrame(&board.soundClock, FRAME));
	board.guard.clock -= arcClockFrame(&board.guardClock, FRAME);
	board.nmiAt -= FRAME, board.tapeFrom -= FRAME;
	int64_t const steps = arcClockFrame(&board.stepClock, FRAME);
	psgFrame(&board.psg[0], steps);
	psgFrame(&board.psg[1], steps);
}

static void mode(void) {
}

const struct ArcBoard decocassBoard = { "Data East's cassette system of 1980", load, unload, power, frame, mode };
