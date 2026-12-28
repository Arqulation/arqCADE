/* Copyright (c) Olivier Galibert
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's sega/segas24.cpp (BSD-3-Clause). */

// Sega's System 24: two 68000s that each have 256 KiB of RAM the other sees too, a floppy disk that most of its programs come
// from, a chip for timers and interrupts, and a YM2151 and a DAC for sound. On most disks' boards the second 68000 is an FD1094,
// whose encrypted program is in that RAM.
// Time is counted in dots: 656 x 424 of them at 16 MHz. A frame here goes from the end of one blank to the end of the next, which
// is when MAME draws, and when the sprites a program wrote in the blank are whole.

#include "s24.h"
#include "s16cipher.h"
#include "s24video.h"
#include "../strips.h"
#include "s5296.h"

#include "opm.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define OPM_NAME(x) s24Opm##x
#include "opm.inc"

enum {
	DOT_HERTZ = 16000000, TICKS_LINE = 656, LINES = 424, TICKS_FRAME = TICKS_LINE * LINES, LINE_BLANK = S24_HEIGHT, TURNS = 4,
	MAIN_HERTZ = 10000000, OPM_HERTZ = 4000000, SOUND_RATE = OPM_HERTZ / 64, DAC_TICKS = DOT_HERTZ / SOUND_RATE,
	RAM_WORDS = 0x20000, ROM_BANK = 0x40000, BANKS = 16,
	TIMER_FAST = 2,       // dots to a count of the timer in its fast mode
	FREE_SLOW5 = 12288,   // fifths of a dot to a count of the free counter: 10 MHz / 1536, or / 24
	FREE_FAST5 = 192, FREE_SLOW_END = 0x67,
	INDEX_FRAMES = 20,    // (MAME's: one index pulse from the disk in 20 frames, for a program that can't take more)
	DC = 12,              // how slowly the capacitor after the DAC follows
};
enum { MAIN, SUB, PROCESSORS };
// The interrupts' bits in the chip that allows them; each has the level that is one higher
enum { SPRITES_AT = 0x600000, SPRITES_END = 0x800000 };
enum { BY_OPM = 1, BY_TIMER = 2, BY_BLANK = 3, BY_SPRITES = 4, BY_FREE = 5 };
enum Kind { NOTHING, PROGRAM, MAIN_RAM, SUB_RAM, TILES, DOTS, SPRITES, COLOR_RAM, MIXER, PINS, SLOT_PINS, OPM, TIMERS, DISK, BANK, LATCHES, SLOT };
enum Slot { SLOT_NONE, SLOT_DIALS, SLOT_PEDALS };  // what is on the board for the controls

static struct {
	const uint8_t* program;
	const uint8_t* banked;      // the ROM board, NULL without one
	uint32_t bankedSize;
	uint8_t* disk;
	uint32_t diskSize, trackSize;
	const uint8_t* latchOrder;  // of the protection latch, NULL without one
	enum Slot slot;
	bool banks;                 // the ROM board's registers are there
	bool paddle, mahjong;
	const uint32_t* in[8];
	uint32_t made[2];           // ports A and C, where more than switches is on them
	const uint32_t *swing, *port1, *dial[4], *pedal[4], *keys[8];
	bool listed;                // the sprites' list is as their memory is, which the 68000s can't write by themselves then
	bool subReset, retimed;     // since the 68000 that runs was started: the second's reset ended, or the timer was set
	unsigned drawn;             // lines of this picture made so far
	uint16_t picture[S24_WIDTH * S24_HEIGHT];
} hw;

static struct {
	uint16_t ram[PROCESSORS][RAM_WORDS];
	struct S24Video video;
	struct S16Key key;
	struct S5296 io;
	int64_t timerAt, timerSet;   // when the timer runs out, and when its count was last looked at
	int64_t freeFrom, freeNext5; // when the free counter was started; its next interrupt, in fifths of a dot
	int64_t dacAt;
	int32_t dacSum, dacLow;
	uint16_t timerData, timerCount;
	uint8_t timerMode, timerOn;
	uint8_t allowed[PROCESSORS], lineTimer[PROCESSORS], lineFree[PROCESSORS];
	uint8_t inBlank, inSprites;  // the two lines that ask for interrupts of their own
	uint8_t opmAsks;
	uint8_t freeMode;
	uint8_t subRuns;
	uint8_t bank, latch;
	uint8_t dac, dacPart;
	uint8_t keyLine;
	uint8_t shift[2];            // the pedals' converters, on their way out bit by bit
	uint8_t fresh;               // power came on at this frame's start
	uint8_t disk[4];             // the controller's track, sector, data and status
	uint8_t diskHead, diskMode, diskAsks, diskWants, diskTurn;
	uint32_t diskPlace;
	int32_t diskLeft;
	uint8_t spare[4];
} board;

static struct Arc68k cpu[PROCESSORS];
static struct Arc68kBus bus[PROCESSORS];
static struct ArcClock clock_, opmClock;
static struct Opm opm;
static int64_t opmAt;
static struct ArcStream streams[2];
static unsigned running;  // which 68000 runs now

static int64_t nowTicks(void) {
	return (int64_t) arcTicks(&clock_, arc68kNow());
}

// --- Sound ---

static void opmTo(int64_t clock) {
	static int16_t out[2 * 1024];
	while (opmAt < clock) {
		int64_t const some = clock - opmAt < 64 * 1000 ? clock - opmAt : 64 * 1000;
		unsigned const n = s24OpmRun(&opm, (uint32_t) some, out);
		for (unsigned i = 0; i < n; i++) {
			arcStreamAdd(&streams[0], out[2 * i], out[2 * i + 1]);
		}
		opmAt += some;
	}
}

static uint32_t opmBehind(int64_t ticks) {
	int64_t const clock = arcCycles(&opmClock, (uint64_t) ticks);
	return clock > opmAt ? (uint32_t) (clock - opmAt) : 0;
}

// The DAC has no clock of its own: a sample is what it gave on average for as long as one of the YM2151's lasts.
static void dacTo(int64_t ticks) {
	while (board.dacAt < ticks) {
		int64_t const rest = DAC_TICKS - board.dacPart, some = ticks - board.dacAt < rest ? ticks - board.dacAt : rest;
		board.dacSum += (board.dac - 128) * (int32_t) some;
		board.dacAt += some;
		if (some < rest) {
			board.dacPart = (uint8_t) (board.dacPart + some);
			break;
		}
		int32_t const level = board.dacSum - (board.dacLow >> 8);
		board.dacLow += (int32_t) (((int64_t) board.dacSum * 256 - board.dacLow) >> DC);
		arcStreamAdd(&streams[1], level, level);
		board.dacSum = 0, board.dacPart = 0;
	}
}

// --- The timers and interrupts ---

static void interrupts(void) {
	for (unsigned i = 0; i < PROCESSORS; i++) {
		uint8_t const lines = (uint8_t) ((board.opmAsks << BY_OPM | board.inBlank << BY_BLANK | board.inSprites << BY_SPRITES) & board.allowed[i])
			| (uint8_t) (board.lineTimer[i] << BY_TIMER | board.lineFree[i] << BY_FREE);
		arc68kIrq(&cpu[i], lines ? 32 - __builtin_clz(lines) : 0);
	}
}

static int64_t steps(int64_t ticks, int64_t step) {  // rounded down
	return ticks >= 0 ? ticks / step : -((step - 1 - ticks) / step);
}

// Mode 1 counts lines, 3 a clock of 8 MHz. (Nothing is known to use 2.)
static void timerLook(int64_t now) {
	int64_t const step = board.timerMode == 1 ? TICKS_LINE : board.timerMode == 3 ? TIMER_FAST : 0;
	if (step) {
		board.timerCount = (uint16_t) (board.timerCount + steps(now, step) - steps(board.timerSet, step));
	}
	board.timerSet = now;
}

static void timerStart(uint8_t old, int64_t now) {
	int64_t const rest = 0x1000 - board.timerCount;
	if (board.timerMode == 1 || board.timerMode == 3) {
		board.timerOn = 1;
		board.timerAt = now + (rest > 0 ? rest : 0) * (board.timerMode == 1 ? TICKS_LINE : TIMER_FAST);
	} else if (old) {
		board.timerCount++;
		board.timerOn = board.timerCount == 0x1000;
		board.timerAt = now;
	}
	hw.retimed = true;
	arc68kStop();
}

static enum Kind kindAt(unsigned which, uint32_t address, uint32_t* at);

// The sprites' memory is written straight, or by spriteWrite, which then hears of it
static void spritesOpen(bool open) {
	for (unsigned which = 0; which < PROCESSORS; which++) {
		for (uint32_t page = SPRITES_AT >> ARC_68K_PAGE; page < SPRITES_END >> ARC_68K_PAGE; page++) {
			uint32_t at = 0;
			if (kindAt(which, page << ARC_68K_PAGE, &at) == SPRITES) {
				bus[which].write[page] = open ? (uint8_t*) board.video.sprite + at : NULL;
			}
		}
	}
	hw.listed = !open;
}

static void spriteWrite(uint32_t at, uint16_t data, uint16_t mask) {
	uint16_t* const to = &board.video.sprite[at >> 1];
	*to = (uint16_t) ((*to & ~mask) | (data & mask));
	spritesOpen(true);
}

static void drawLines(int top, int bottom) {
	s24Lines(&board.video, hw.drawn + (unsigned) top, hw.drawn + (unsigned) bottom, hw.picture);
}

static void drawTo(unsigned line) {
	line = line > S24_HEIGHT ? S24_HEIGHT : line;
	if (hw.drawn < line && !hw.listed) {
		s24List(&board.video);
		if (line < S24_HEIGHT) {             // (or it is of no more use)
			spritesOpen(false);
		}
	}
	if (line == S24_HEIGHT && !hw.drawn) {
		arcStrips(drawLines, S24_HEIGHT);
		hw.drawn = line;
	} else if (hw.drawn < line) {
		s24Lines(&board.video, hw.drawn, line, hw.picture);
		hw.drawn = line;
	}
}

static void timerDone(void) {
	int64_t const now = board.timerAt;
	timerLook(now);
	board.timerCount = board.timerData;
	board.timerOn = 0;
	timerStart(board.timerMode, now);
	for (unsigned i = 0; i < PROCESSORS; i++) {
		board.lineTimer[i] |= board.allowed[i] >> BY_TIMER & 1;
	}
	if (board.timerMode == 1) {  // what a program changes from here on is for the lines below
		drawTo((unsigned) (now / TICKS_LINE) + 1);
	}
}

static uint16_t timersRead(unsigned n) {
	if (n >= 2) {
		board.lineTimer[n - 2] = 0;
		interrupts();
	}
	timerLook(nowTicks());
	return board.timerCount & 0xFFF;
}

static void timersWrite(unsigned n, uint16_t data, uint16_t mask) {
	int64_t const now = nowTicks();
	if (n == 0) {
		timerLook(now);
		board.timerData = (uint16_t) (((board.timerData & ~mask) | (data & mask)) & 0xFFF);
		timerStart(board.timerMode, now);
	} else if (n == 1) {
		if (mask & 0xFF) {
			uint8_t const old = board.timerMode;
			timerLook(now);
			board.timerMode = data & 3;
			timerStart(old, now);
		}
	} else {
		board.allowed[n - 2] = data & 0x3F;
		board.lineTimer[n - 2] = 0;
		interrupts();
	}
}

static uint8_t freeCount(void) {
	int64_t const past5 = (nowTicks() - board.freeFrom) * 5;
	return (uint8_t) (board.freeMode ? past5 / FREE_SLOW5 % FREE_SLOW_END : past5 / FREE_FAST5);
}

// --- The disk ---

// Its image is whole tracks, each of which is read or written in one go. The controller's four registers: command and status,
// track, sector and data.
enum { DISK_TRACK, DISK_SECTOR, DISK_DATA, DISK_STATUS };

static uint8_t* diskByte(void) {
	return board.diskPlace < hw.diskSize ? hw.disk + board.diskPlace : NULL;
}

static void diskStep(void) {
	board.diskPlace++;
	if (!--board.diskLeft) {
		board.diskWants = 0, board.disk[DISK_STATUS] = 0, board.diskAsks = 1;
	}
}

static uint16_t diskRead(unsigned n) {
	if (!hw.trackSize) {
		return 0xFFFF;
	}
	if (n >= 4) {
		return (uint16_t) (0x90 | (board.diskAsks ? 2 : 0) | (board.diskWants ? 1 : 0) | (board.diskHead ? 0x40 : 0) | (board.diskTurn ? 0x20 : 0));
	}
	if (n == 0) {
		board.diskAsks = 0;
		return board.disk[DISK_STATUS];
	}
	uint8_t const data = board.disk[n - 1];
	if (n == 3 && board.diskWants) {
		diskStep();
		if (board.diskWants) {
			board.disk[DISK_DATA] = diskByte() ? *diskByte() : 0xFF;
		}
	}
	return data;
}

static void diskWrite(unsigned n, uint8_t data) {
	if (!hw.trackSize || n >= 4) {
		return;
	}
	if (n == 3 && board.diskWants) {
		if (diskByte()) {
			*diskByte() = data;
		}
		diskStep();
	}
	if (n) {
		board.disk[n - 1] = data;
		return;
	}
	board.diskAsks = 0;
	switch (data >> 4) {
	case 0x0:  // to track 0, or another
	case 0x1:
		board.diskHead = board.disk[DISK_TRACK] = data >> 4 ? board.disk[DISK_DATA] : 0;
		board.diskAsks = 1;
		board.disk[DISK_STATUS] = board.diskHead ? 0 : 4;
		break;
	case 0x9:  // read
	case 0xB:  // write
		board.diskPlace = hw.trackSize * (2u * board.diskHead + (data >> 3 & 1));
		board.diskLeft = (int32_t) hw.trackSize;
		board.disk[DISK_STATUS] = 3, board.diskWants = 1;
		if (data >> 4 == 0x9) {
			board.disk[DISK_DATA] = diskByte() ? *diskByte() : 0xFF;
		}
		break;
	case 0xD:  // stop
		board.diskLeft = 0, board.diskWants = 0;
		board.diskAsks = data & 1;
		board.disk[DISK_STATUS] = 0;
		break;
	default:
		break;
	}
}

// --- Controls and latches ---

static void pinsMade(void) {
	if (hw.paddle) {  // where the club's swing is, on six switches
		static const uint8_t low[16] = { 0, 1, 3, 2, 6, 4, 12, 8, 9 }, high[16] = { [9] = 1, [10] = 3, [11] = 2 };
		unsigned const at = *hw.swing >> 4 & 15;
		hw.made[0] = (*hw.port1 & 15) | (~(unsigned) low[at] << 4 & 0xF0);
		hw.made[1] = (~(unsigned) high[at] & 3) | 0xFC;
	} else if (hw.mahjong) {
		hw.made[0] = ~(1u << board.keyLine) & 0xFF;
		hw.made[1] = *hw.keys[board.keyLine];
	}
}

static void ioPins(unsigned port, uint8_t data) {
	if (port == 7) {
		dacTo(nowTicks());
		board.dac = data;
	} else if (port == 3 && hw.mahjong && (data & 4)) {
		board.keyLine = (board.keyLine + 1) & 7;
	}
}

// The I/O chip's own pins: 1 lets the second 68000 run, from its reset, and 2 low resets the YM2151.
static void ioWrite(unsigned n, uint8_t data) {
	uint8_t const old = board.io.count;
	s5296Write(&board.io, n, data, ioPins);
	uint8_t const pins = board.io.count;
	if ((old & 4) && !(pins & 4)) {
		opmTo(arcCycles(&opmClock, (uint64_t) nowTicks()));
		s24OpmReset(&opm);
	}
	if (board.subRuns != (pins >> 1 & 1) && n == 14) {
		board.subRuns = pins >> 1 & 1;
		cpu[SUB].held = !board.subRuns;
		hw.subReset = board.subRuns;
		arc68kStop();
	}
}

static uint8_t latchRead(unsigned n) {
	switch (n) {
	case 0: return hw.banks ? board.bank : 0;
	case 1: return board.freeMode;
	case 2: return freeCount();
	default: return board.latch;
	}
}

static void mapAll(void);

static void latchWrite(unsigned n, uint8_t data) {
	switch (n) {
	case 0:
		if (hw.banks && board.bank != data) {
			board.bank = data;
			mapAll();
		}
		break;
	case 1:
		board.freeFrom = nowTicks();
		board.freeMode = data & 1;
		break;
	case 2:
		board.lineFree[MAIN] = board.lineFree[SUB] = 0;
		interrupts();
		break;
	default:
		if (hw.latchOrder) {
			uint8_t turned = 0;
			for (unsigned i = 0; i < 8; i++) {
				turned |= (uint8_t) ((board.latch >> i & 1) << hw.latchOrder[i]);
			}
			board.latch = data == 0xFF ? 0 : data ^ turned;
		}
		break;
	}
}

// The dials' counters are 12 bits in two bytes, the pedals' converters send a bit at a time.
static uint8_t slotRead(unsigned at) {
	unsigned const n = at >> 1 & 7;
	if (at < 0x10 && hw.slot != SLOT_NONE && n < (hw.slot == SLOT_PEDALS ? 8u : 4u)) {
		return (uint8_t) ((*hw.dial[n >> 1] & 0xFFF) >> (n & 1 ? 8 : 0));
	}
	if (at >= 0x10 && hw.slot == SLOT_PEDALS) {
		uint8_t* const s = &board.shift[n & 1];
		uint8_t const data = *s & 0x80;
		*s = (uint8_t) (*s << 1);
		return data;
	}
	return 0;
}

static void slotWrite(unsigned at, uint8_t data) {
	if (at >= 0x10 && hw.slot == SLOT_PEDALS) {
		board.shift[at >> 1 & 1] = at >> 1 & 1 ? 0xFF : (uint8_t) *hw.pedal[data & 3];
	}
}

// --- The 68000s ---

// What is at an address, and how far into it. Only the first 512 KiB aren't the same for both.
static enum Kind kindAt(unsigned which, uint32_t address, uint32_t* at) {
	*at = address & 0x3FFFF;
	switch (address >> 20) {
	case 0x0: return address & 0x80000 ? MAIN_RAM : which == MAIN ? PROGRAM : SUB_RAM;
	case 0x1: return PROGRAM;
	case 0x2: case 0x3:
		if (address & 0x80000) {
			*at = address & 0x1FFFF;
			return DOTS;
		}
		*at = address & 0xFFFF;
		return address & 0x60000 ? NOTHING : TILES;
	case 0x4: case 0x5:
		*at = address & 0x3FFF;
		return address & 0x4000 ? MIXER : COLOR_RAM;
	case 0x6: case 0x7: return SPRITES;
	case 0x8: case 0x9:
		*at = address & 0x1FF;
		return *at < 0x40 ? PINS : *at < 0x80 ? SLOT_PINS : (*at & ~3u) == 0x100 ? OPM : NOTHING;
	case 0xA: return TIMERS;
	case 0xB: return !(address & 0x80000) ? DISK : address & 0x40000 ? LATCHES : BANK;
	case 0xC:
		*at = address & (address & 0x80000 ? 0x3FFFF : 0x1F);
		return !(address & 0x80000) ? SLOT : address & 0x40000 ? LATCHES : BANK;
	case 0xF: return address & 0x80000 ? MAIN_RAM : SUB_RAM;
	default: return NOTHING;
	}
}

static uint16_t otherRead(uint32_t address, uint16_t mask) {
	uint32_t at = 0;
	(void) mask;
	switch (kindAt(running, address, &at)) {
	case MIXER:
		return board.video.mixer[at >> 1 & 15];
	case PINS:
		pinsMade();
		return s5296Read(&board.io, at >> 1, hw.in);
	case SLOT_PINS:
		return 0xFFFF;
	case OPM:
		return at & 2 ? s24OpmStatus(&opm, opmBehind(nowTicks())) : 0xFF;
	case TIMERS:
		// This chip is on the first 68000's side, and the second waits for that one's bus, unless it is stopped: it takes 8
		// cycles to read here and not 4, which Charles MacDonald measured. One disk's program counts how long the timer takes.
		if (running == SUB && !cpu[MAIN].cpu.r.stop) {
			arc68kWait(4);
		}
		return timersRead(at >> 1 & 3);
	case DISK:
		return diskRead(at >> 1 & 7);
	case LATCHES:
		return latchRead(at >> 1 & 3);
	case SLOT:
		return slotRead(at);
	default:
		return 0;
	}
}

static void otherWrite(uint32_t address, uint16_t data, uint16_t mask) {
	uint32_t at = 0;
	switch (kindAt(running, address, &at)) {
	case SPRITES:
		spriteWrite(at, data, mask);
		break;
	case MIXER: {
		uint16_t* const m = &board.video.mixer[at >> 1 & 15];
		*m = (uint16_t) ((*m & ~mask) | (data & mask));
		break;
	}
	case TIMERS:
		timersWrite(at >> 1 & 3, data, mask);
		break;
	case PINS:
		if (mask & 0xFF) {
			ioWrite(at >> 1, (uint8_t) data);
		}
		break;
	case OPM:
		if ((mask & 0xFF) && (at & 2)) {
			opmTo(arcCycles(&opmClock, (uint64_t) nowTicks()));
			s24OpmWrite(&opm, (uint8_t) data);
			board.opmAsks = s24OpmIrq(&opm, 0) != 0;
			interrupts();
			hw.retimed = true;
			arc68kStop();
		} else if (mask & 0xFF) {
			s24OpmAddress(&opm, (uint8_t) data);
		}
		break;
	case DISK:
		if (mask & 0xFF) {
			diskWrite(at >> 1 & 7, (uint8_t) data);
		}
		break;
	case LATCHES:
		if (mask & 0xFF) {
			latchWrite(at >> 1 & 3, (uint8_t) data);
		}
		break;
	case SLOT:
		if (mask & 0xFF) {
			slotWrite(at, (uint8_t) data);
		}
		break;
	default:
		break;
	}
}

static void mapAll(void) {
	for (unsigned which = 0; which < PROCESSORS; which++) {
		for (uint32_t page = 0; page < ARC_68K_PAGES; page++) {
			uint32_t at = 0;
			uint8_t* write = NULL;
			const uint8_t* read = NULL;
			switch (kindAt(which, page << ARC_68K_PAGE, &at)) {
			case PROGRAM: read = hw.program + at; break;
			case MAIN_RAM: read = write = (uint8_t*) board.ram[MAIN] + at; break;
			case SUB_RAM: read = write = (uint8_t*) board.ram[SUB] + at; break;
			case TILES: read = write = (uint8_t*) board.video.tile + at; break;
			case DOTS: read = write = (uint8_t*) board.video.dots + at; break;
			case SPRITES: read = write = (uint8_t*) board.video.sprite + at; break;
			case COLOR_RAM: read = write = (uint8_t*) board.video.color + at; break;
			case BANK:
				at += (uint32_t) (board.bank & (BANKS - 1)) * ROM_BANK;
				read = hw.banks && at < hw.bankedSize ? hw.banked + at : NULL;
				break;
			default: break;
			}
			bus[which].read[page] = read, bus[which].write[page] = write;
		}
	}
	hw.listed = false;
	s16CipherMap();
}

static int64_t earlier(int64_t a, int64_t b) {
	return a < b ? a : b;
}

// Both 68000s and all that interrupts them
static void runTo(int64_t ticks) {
	for (;;) {
		int64_t next = ticks;
		if (board.timerOn) {
			next = earlier(next, board.timerAt);
		}
		next = earlier(next, (board.freeNext5 + 4) / 5);
		if (!board.opmAsks && ((board.allowed[MAIN] | board.allowed[SUB]) >> BY_OPM & 1)) {
			uint32_t const rest = s24OpmNextIrq(&opm);
			next = rest == UINT32_MAX ? next : earlier(next, (int64_t) arcTicks(&opmClock, opmAt + rest));
		}
		int64_t const until = next > 0 ? arcCycles(&clock_, (uint64_t) next) : 0;
		hw.retimed = false;
		for (unsigned i = 0; i < PROCESSORS && !hw.retimed; i++) {
			while (cpu[i].clock < until && !hw.retimed) {
				running = i;
				arc68kRun(&cpu[i], &bus[i], until);
				if (hw.subReset) {
					hw.subReset = false;
					cpu[SUB].clock = cpu[SUB].clock > cpu[MAIN].clock ? cpu[SUB].clock : cpu[MAIN].clock;
					s16CipherForget();
					s16CipherReset();
					running = SUB;
					arc68kReset(&cpu[SUB], &bus[SUB]);
				}
			}
		}
		if (hw.retimed) {
			continue;
		}
		if (next >= ticks && !(board.timerOn && board.timerAt <= next) && board.freeNext5 > 5 * next) {
			break;
		}
		if (board.timerOn && board.timerAt <= next) {
			timerDone();
		}
		if (board.freeNext5 <= 5 * next) {
			board.freeNext5 += FREE_SLOW5;
			for (unsigned i = 0; i < PROCESSORS; i++) {
				board.lineFree[i] |= board.freeMode & board.allowed[i] >> BY_FREE;
			}
		}
		board.opmAsks = s24OpmIrq(&opm, opmBehind(next)) != 0;
		interrupts();
	}
	board.opmAsks = s24OpmIrq(&opm, opmBehind(ticks)) != 0;
	interrupts();
}

// --- Loading ---

static void clockSet(void) {
	clock_.hertz = (uint64_t) MAIN_HERTZ * arcCpuPercent / 100, clock_.base = DOT_HERTZ;
	clock_.rest %= DOT_HERTZ;
}

static void stateLoaded(void) {
	for (unsigned i = 0; i < PROCESSORS; i++) {
		arc68kLoaded(&cpu[i]);
	}
	s24OpmLoaded(&opm);
	arcStreamLoaded(&streams[0]);
	arcStreamLoaded(&streams[1]);
	clockSet();
	opmClock.hertz = OPM_HERTZ, opmClock.base = DOT_HERTZ, opmClock.rest %= DOT_HERTZ;
	opmAt = opmAt < -100000 || opmAt > 100000 ? 0 : opmAt;
	board.dacAt = board.dacAt < -TICKS_FRAME || board.dacAt > TICKS_FRAME ? 0 : board.dacAt;
	board.freeNext5 = board.freeNext5 < 0 || board.freeNext5 > 5 * TICKS_FRAME ? FREE_SLOW5 : board.freeNext5;
	board.timerAt = board.timerOn && board.timerAt < 0 ? 0 : board.timerAt;
	board.keyLine &= 7;
	board.freeMode &= 1, board.opmAsks &= 1, board.inBlank &= 1, board.inSprites &= 1;
	for (unsigned i = 0; i < PROCESSORS; i++) {
		board.allowed[i] &= 0x3F, board.lineTimer[i] &= 1, board.lineFree[i] &= 1;
	}
	s16CipherForget();
	mapAll();
	interrupts();
}

static const struct {
	const char* machine;
	bool cipher, banks, paddle;
	enum Slot slot;
} machines[] = {
	{ "system24_floppy", false, false, false, SLOT_NONE }, { "system24_floppy_hotrod", false, false, false, SLOT_PEDALS },
	{ "system24_floppy_fd1094", true, false, false, SLOT_NONE }, { "system24_floppy_fd_upd", true, false, false, SLOT_DIALS },
	{ "system24_floppy_dcclub", true, false, true, SLOT_NONE }, { "sgmastj", true, false, true, SLOT_DIALS },
	{ "system24_floppy_rom", false, true, false, SLOT_NONE }, { "system24_rom", false, true, false, SLOT_NONE },
	{ "dcclub", false, true, true, SLOT_NONE }, { "dcclubj", false, true, true, SLOT_DIALS }, { "mahmajn", false, true, false, SLOT_NONE },
};
// Where each bit of the protection latch goes, and a track's size, by MAME's name for what it does to a set
static const struct {
	const char* init;
	uint16_t track;
	int8_t latch;
} kinds[] = {
	{ "hotrod", 0x2F00, -1 }, { "sspiritj", 0x2F00, -1 }, { "sspirits", 0x2D00, -1 }, { "sgmast", 0x2D00, -1 }, { "qsww", 0x2D00, -1 }, { "gground", 0x2D00, -1 },
	{ "crkdown", 0x2D00, -1 }, { "roughrac", 0x2D00, -1 }, { "bnzabros", 0x2D00, 0 }, { "dcclubfd", 0x2D00, 1 }, { "dcclub", 0, 1 }, { "qrouka", 0, 2 },
	{ "quizmeku", 0, 3 }, { "mahmajn", 0, 4 }, { "mahmajn2", 0, 5 }, { "qgh", 0, 6 },
};
static const uint8_t latches[7][8] = {
	{ 2, 4, 0, 5, 7, 3, 1, 6 }, { 4, 7, 3, 0, 2, 6, 5, 1 }, { 1, 6, 4, 7, 0, 5, 3, 2 }, { 0, 3, 2, 4, 6, 1, 7, 5 },
	{ 5, 1, 6, 2, 3, 7, 4, 0 }, { 6, 0, 5, 3, 1, 4, 2, 7 }, { 3, 7, 4, 0, 2, 6, 5, 1 },
};

static bool load(char* problem, size_t size) {
	const struct ArcSet* const set = arcGame.set;
	struct ArcMemory* const program = arcMemory("maincpu");
	struct ArcMemory* const disk = arcMemory("floppy");
	struct ArcMemory* const banked = arcMemory("romboard");
	memset(&hw, 0, sizeof(hw));
	int machine = -1, kind = -1;
	for (size_t i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		machine = !strcmp(set->machine, machines[i].machine) ? (int) i : machine;
	}
	for (size_t i = 0; i < sizeof(kinds) / sizeof(kinds[0]); i++) {
		kind = !strcmp(set->init, kinds[i].init) ? (int) i : kind;
	}
	if (machine < 0 || kind < 0 || !program || program->size < ROM_BANK) {
		snprintf(problem, size, "arqCADE has no board for this set (%s, %s)", set->machine, set->init);
		return false;
	}
	hw.trackSize = kinds[kind].track;
	if (hw.trackSize && (!disk || disk->size < 2 * (size_t) hw.trackSize)) {
		snprintf(problem, size, "This set's disk is missing");
		return false;
	}
	hw.latchOrder = kinds[kind].latch < 0 ? NULL : latches[kinds[kind].latch];
	hw.banks = machines[machine].banks && banked, hw.paddle = machines[machine].paddle, hw.slot = machines[machine].slot;
	hw.mahjong = !strcmp(set->machine, "mahmajn");
	arcWordsToHost(program->data, program->size);
	hw.program = program->data;
	if (hw.banks) {
		arcWordsToHost(banked->data, banked->size);
		hw.banked = banked->data, hw.bankedSize = (uint32_t) banked->size;
	}
	if (hw.trackSize) {
		hw.disk = disk->data, hw.diskSize = (uint32_t) disk->size;
	}
	static const uint32_t nothing = 0xFF;
	static const char* const wires[8] = { "P1", "P2", "P3", NULL, "SERVICE", "COINAGE", "DSW", NULL };
	for (unsigned i = 0; i < 8; i++) {
		hw.in[i] = wires[i] ? arcPort(wires[i]) : &nothing;
	}
	if (hw.paddle || hw.mahjong) {
		hw.in[0] = &hw.made[0], hw.in[2] = &hw.made[1];
	}
	hw.swing = arcPort("PADDLE"), hw.port1 = arcPort("P1");
	for (unsigned i = 0; i < 4; i++) {
		char tag[8];
		snprintf(tag, sizeof(tag), "DIAL%u", i + 1);
		hw.dial[i] = arcPort(tag);
		snprintf(tag, sizeof(tag), "PEDAL%u", i + 1);
		hw.pedal[i] = arcPort(tag);
	}
	for (unsigned i = 0; i < 8; i++) {
		char tag[8];
		snprintf(tag, sizeof(tag), i < 6 ? "MJ%u" : "P%u", i < 6 ? i : i - 5);
		hw.keys[i] = arcPort(tag);
	}
	memset(bus, 0, sizeof(bus));
	for (unsigned i = 0; i < PROCESSORS; i++) {
		bus[i].readOther = otherRead, bus[i].writeOther = otherWrite;
	}
	struct ArcMemory own = { .data = (uint8_t*) board.ram[SUB], .size = sizeof(board.ram[SUB]) };
	if (!s16CipherLoad(machines[machine].cipher ? S16_FD1094 : S16_PLAIN, &own, &bus[SUB], &board.key, problem, size)) {
		return false;
	}

	arcOutput.width = S24_WIDTH, arcOutput.height = S24_HEIGHT;
	arcOutput.frameRate = (double) DOT_HERTZ / TICKS_FRAME;
	arcOutput.soundRate = SOUND_RATE;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = (struct ArcWork) { ARC_BIG(board.ram[MAIN]), sizeof(board.ram[MAIN]), 0x080000 };
	arcWatched[0] = arcWork;
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.ram[SUB], sizeof(board.ram[SUB]), 0xF00000 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) board.video.tile, sizeof(board.video.tile), 0x200000 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) board.video.color, sizeof(board.video.color), 0x400000 };
	arcWatched[4] = (struct ArcWork) { (uint8_t*) board.video.sprite, sizeof(board.video.sprite), 0x600000 };
	arcStatePart(&board, sizeof(board), NULL);
	arcStatePart(cpu, sizeof(cpu), NULL);
	arcStatePart(&clock_, sizeof(clock_), NULL);
	arcStatePart(&opmClock, sizeof(opmClock), NULL);
	arcStatePart(&opm, sizeof(opm), NULL);
	arcStatePart(&opmAt, sizeof(opmAt), NULL);
	arcStreamPart(&streams[0]);
	arcStreamPart(&streams[1]);
	if (hw.trackSize) {  // the first two tracks are where the programs keep their settings and records
		arcKept = (struct ArcKept) { hw.disk, 2 * (size_t) hw.trackSize };
		arcStatePart(hw.disk, 2 * (size_t) hw.trackSize, NULL);
	}
	arcStatePart(NULL, 0, stateLoaded);
	return true;
}

static void unload(void) {
	s16CipherFree();
	memset(&hw, 0, sizeof(hw));
}

static void power(void) {
	memset(&board, 0, sizeof(board));
	memset(&clock_, 0, sizeof(clock_));
	clockSet();
	arcClockSet(&opmClock, OPM_HERTZ, DOT_HERTZ);
	opmAt = 0;
	s24OpmPower(&opm);
	s24OpmReset(&opm);
	arcStreamSet(&streams[0], SOUND_RATE, SOUND_RATE, 0.50);
	arcStreamSet(&streams[1], SOUND_RATE, SOUND_RATE, 0.50);
	board.dacLow = -128 * DAC_TICKS * 256;
	board.freeNext5 = FREE_SLOW5;
	board.fresh = 1;
	board.subRuns = 1;  // (as MAME has it: the pin must go low before it lets that 68000 run)
	mapAll();
	s16CipherForget();
	s16CipherReset();
	hw.drawn = 0;
	running = SUB;
	arc68kPower(&cpu[SUB], &bus[SUB]);
	cpu[SUB].held = 1;
	running = MAIN;
	arc68kPower(&cpu[MAIN], &bus[MAIN]);
	hw.subReset = false;
	interrupts();
}

static void frame(void) {
	clock_.hertz = (uint64_t) MAIN_HERTZ * arcCpuPercent / 100;
	hw.drawn = 0;
	if (hw.listed) {                         // (what isn't a 68000 may have written since)
		spritesOpen(true);
	}
	for (unsigned line = 0; line < LINES; line++) {
		board.inSprites = line == 0 && !board.fresh;
		board.inBlank = line == LINE_BLANK;
		if (line == LINE_BLANK) {
			board.diskTurn = (uint8_t) ((board.diskTurn + 1) % INDEX_FRAMES);
		}
		interrupts();
		for (unsigned k = 1; k <= TURNS; k++) {
			runTo((int64_t) line * TICKS_LINE + TICKS_LINE * k / TURNS);
		}
	}
	board.fresh = 0;
	drawTo(S24_HEIGHT);
	s24Show(&board.video, hw.picture);

	static int32_t sums[2 * ARC_SOUND_MAX];
	opmTo(arcCycles(&opmClock, TICKS_FRAME));
	dacTo(TICKS_FRAME);
	unsigned const n = streams[0].count - 1;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&streams[0], sums, n);
	arcStreamMix(&streams[1], sums, n);
	arcSoundFinish(sums, n);
	int64_t const cycles = arcClockFrame(&clock_, TICKS_FRAME);
	arc68kFrame(&cpu[MAIN], cycles);
	arc68kFrame(&cpu[SUB], cycles);
	opmAt -= arcClockFrame(&opmClock, TICKS_FRAME);
	board.timerAt -= TICKS_FRAME, board.timerSet -= TICKS_FRAME;
	board.freeFrom -= TICKS_FRAME, board.freeNext5 -= 5 * TICKS_FRAME;
	board.dacAt -= TICKS_FRAME;
}

static void mode(void) {
}

const struct ArcBoard s24Board = { "Sega System 24", load, unload, power, frame, mode };
