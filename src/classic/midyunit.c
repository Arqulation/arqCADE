/* Copyright (c) Alex Pasadyn, Zsolt Vasvari, Ernesto Corvi, Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's williams/midyunit.cpp, midyunit_v.cpp and midyunit_m.cpp (BSD-3-Clause). */

// The Z unit of 1988 (narc) and the Y unit of 1990 to 1992. The chip that draws copies rectangles of bytes out of its ROM into 512 lines of 512 dots:
// each may leave out the zeros, or all others, or give either a color of its own. A line that has been shown can be cleared behind the beam with
// one of the last two, so that a game with moving things doesn't have to. The kept RAM has four pages and a lock; what opens the lock also clocks
// a PLD that gives out a list of numbers, for which the games ask now and then. Two Y units were copied with a sound of their own: a Z80 and an MSM6295.

#include "midunit.h"
#include "williamssound.h"
#include "../simd.h"
#include "../adc0844.h"
#include "../oki6295.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { COMMAND, ROW_BYTES, OFFSET_LOW, OFFSET_HIGH, X, Y, WIDTH, HEIGHT, PALETTE, COLOR, REGISTERS };
enum { ROM_SIZE = 0x800000, VIDEO = 0x40000, RAM = 0x10000, KEPT = 0x4000, KEPT_PAGE = 0x1000, RAW = 0x2000, SAFE = 510 };
enum { ANSWERS = 24, ALIKE = 0x1234 };                 // ALIKE: the list is a word in RAM, wherever the game left it
enum { Z80_HERTZ = 4000000, Z80_CYCLE = 300, OKI_HERTZ = 1000000 };

struct Init {                                          // what differs from set to set, by the name of MAME's function
	const char* name;
	uint8_t bits;                                      // to a dot
	bool isWritten;                                    // as struct WilliamsWiring has it
	uint16_t first, last;                              // the RAM that is hidden in the sound program
	uint16_t resets[3];                                // what the PLD waits for, and then gives
	uint16_t answers[ANSWERS];
};
static const struct Init inits[] = {
	{ "narc", 8, false, 0xCDFF, 0xCE29, { 0 }, { 0 } },
	{ "trog", 4, true, 0x9EAF, 0x9ED9, { 0x0F00, 0x0F00, 0x0F00 }, { 0x3000, 0x1000, 0x2000, 0x0000, 0x2000, 0x3000, 0x3000, 0x1000, 0x0000, 0x0000, 0x2000, 0x3000,
		0x1000, 0x1000, 0x2000 } },
	{ "smashtv", 6, true, 0x9CF6, 0x9D21, { 0 }, { 0 } },
	{ "hiimpact", 6, false, 0x9B79, 0x9BA3, { 0x0B00, 0x0B00, 0x0B00 }, { 0x2000, 0x4000, 0x4000, 0x0000, 0x6000, 0x6000, 0x2000, 0x4000, 0x2000, 0x4000, 0x2000,
		0x0000, 0x4000, 0x6000, 0x2000 } },
	{ "shimpact", 6, false, 0x9C06, 0x9C15, { 0x0F00, 0x0E00, 0x0D00 }, { 0x0000, 0x4000, 0x2000, 0x5000, 0x2000, 0x1000, 0x4000, 0x6000, 0x3000, 0x0000, 0x2000,
		0x5000, 0x5000, 0x5000, 0x2000 } },
	{ "strkforc", 4, true, 0x9F7D, 0x9FA7, { ALIKE }, { 0 } },
	{ "mkyunit", 6, false, 0xFB9C, 0xFBC6, { 0x0D00, 0x0C00, 0x0900 }, { 0x4600, 0xF600, 0xA600, 0x0600, 0x2600, 0x9600, 0xC600, 0xE600, 0x8600, 0x7600, 0x8600,
		0x8600, 0x9600, 0xD600, 0x6600, 0xB600, 0xD600, 0xE600, 0xF600, 0x7600, 0xB600, 0xA600, 0x3600 } },
	{ "term2", 6, false, 0xFA8D, 0xFA9C, { 0x0F00, 0x0F00, 0x0F00 }, { 0x4000, 0xF000, 0xA000 } },
	{ "totcarn", 6, false, 0xFC04, 0xFC2E, { 0x0F00, 0x0F00, 0x0F00 }, { 0x4A00, 0x6A00, 0xDA00, 0x6A00, 0x9A00, 0x4A00, 0x2A00, 0x9A00, 0x1A00, 0x8A00, 0xAA00 } },
	{ "mkyawdim", 6, false, 0, 0, { 0 }, { 0 } },
};
enum { TURBO = 1, REPLACED, MIXED };                   // reads chance at one place; has other words in its program; has its pictures in another order
static const struct {                                  // sets that are like one of these but for something
	const char* name;
	const char* as;
	uint8_t what, stopAt;
	uint32_t stops;                                    // where a game writes the word that makes it stand still now and then, in MAME as here (nobody
} alike[] = {                                          // knows what it waits for): it gets a 0
	{ "mkyturbo", "mkyunit", TURBO, 0, 0 }, { "mkrep", "mkyunit", REPLACED, 0, 0 }, { "mkla3bl", "mkyunit", MIXED, 0, 0 },
	{ "term2", "term2", 0, 1, 0xFFCE6520 }, { "term2la3", "term2", 0, 0, 0xFFCE5230 }, { "term2la2", "term2", 0, 0, 0xFFCE4B80 }, { "term2la1", "term2", 0, 0, 0xFFCE33F0 },
};

static struct {
	struct Adc0844 adc;
	struct ArcZ80 cpu;                                 // the copies' sound
	struct Oki6295 oki;
	struct ArcClock okiClock;
	struct Later later;
	int64_t early;
	uint16_t raw[RAW];                                 // the palette as it is read back
	uint16_t kept[KEPT];
	uint16_t sequence[3], answer;
	uint8_t at;                                        // in the PLD's list
	uint8_t page, upper, clears;                       // the control's: the kept RAM's page, which half of a dot's word is seen, the lines that are cleared
	uint8_t held;                                      // the sound board, as the game has it
	uint8_t latch, bank, waits;                        // the copies'
	uint8_t ram[0x800];
	int64_t last;                                      // the line that was shown last, which is still to be cleared; -1 for none
} board;
static struct {
	const struct Init* init;
	uint8_t* rom;                                      // the pictures, a byte a dot
	const uint16_t* program;
	const uint32_t* ports[6];
	const uint32_t* sticks[4];
	uint16_t mask;                                     // of the colors
	uint32_t busy, told;                               // the bits of IN1 for the sound board's lines
	bool busyLow;
	uint32_t stops;                                    // where the program writes what stops it, and from where
	uint8_t stopAt;
	bool turbo, isCopy, isSecond;                      // isSecond: the newer copy
	void (*sound)(unsigned n, uint16_t data);          // a write to the sound board's two words
	struct Oki6295Rom okiRom;
} hw;
static struct ArcZ80Bus copyBus;
static struct ArcStream samples;

// --- The chip that draws ---

// A row's dots, all of which are inside the picture's row and the ROM. zeros, others: 1 the ROM's dots, 4 the color instead, 0 none
static void rowDraw(uint16_t* to, const uint8_t* from, int count, bool flipped, unsigned zeros, unsigned others, uint16_t palette, uint16_t color) {
	Dots const none = { 0 }, seenZeros = none - (uint16_t) (zeros != 0), seenOthers = none - (uint16_t) (others != 0);
	Dots const zero = none + (uint16_t) (zeros & 4 ? color : palette);
	int k = 0;
	for (; k + 8 <= count; k += 8) {
		uint64_t all;
		memcpy(&all, from + k, sizeof(all));
		if (!all && !zeros) {
			continue;
		}
		uint16_t* const at = flipped ? to - k - 7 : to + k;
		Dots const dots = dotsTurned(from + k, flipped), isZero = (Dots) (dots == 0);
		Dots const colors = dotsPick(isZero, zero, others & 4 ? none + color : dots | palette);
		dotsStore(at, dotsPick(dotsPick(isZero, seenZeros, seenOthers), colors, dotsLoad(at)));
	}
	for (; k < count; k++) {
		unsigned const how = from[k] ? others : zeros;
		if (how) {
			*(flipped ? to - k : to + k) = how & 4 ? color : palette | from[k];
		}
	}
}

static void blit(unsigned command) {
	int const width = mid.blit[WIDTH], height = mid.blit[HEIGHT];
	int row = (int16_t) mid.blit[ROW_BYTES], x = (int16_t) mid.blit[X], y = (int16_t) mid.blit[Y], wide = width, high = height;
	uint32_t from = mid.blit[OFFSET_LOW] | (uint32_t) mid.blit[OFFSET_HIGH] << 16;
	bool const flipped = command & 0x10;
	if (flipped && !hw.isCopy) {
		from -= (uint32_t) (width - 1) * 8, row = (row - width + 3) & ~3;
	} else {
		row = (row + width + 3) & ~3;
	}
	x += flipped ? width - 1 : 0;
	int down = 0, across = 0;                          // what is cut off at the top, and at the side where a row begins
	if (y < 0) {
		down = -y, high += y, y = 0;
	}
	high = y + high > MID_ROW ? MID_ROW - y : high;
	if (!flipped) {
		if (x < 0) {
			across = -x, wide += x, x = 0;
		}
		wide = x + wide > MID_ROW ? MID_ROW - x : wide;
	} else {
		if (x >= MID_ROW) {
			across = x - (MID_ROW - 1), wide -= across, x = MID_ROW - 1;
		}
		wide = x - wide < 0 ? x + !arcMameLike : wide;
	}
	from -= from >= 0x02000000 ? 0x02000000 : 0;
	uint32_t start = from >> 3;
	if (!arcMameLike) {                                // (MAME cuts an object off, but still draws it from its first dot on)
		start += (uint32_t) (down * row + across);
	}

	uint16_t const palette = (uint16_t) (mid.blit[PALETTE] << 8), color = palette | (mid.blit[COLOR] & 0xFF);
	int const step = flipped ? -1 : 1;
	unsigned const zeros = command & 5, others = command >> 1 & 5;  // each: 1 the ROM's dots, 4 the color instead
	for (int i = 0; i < high && wide > 0 && (command & 15); i++, start += (uint32_t) row) {
		uint16_t* const to = midVideo + ((size_t) (y + i) & (MID_ROW - 1)) * MID_ROW;
		if (start >= 0x06000000 && (command & 15) < 12) {
			continue;
		}
		uint32_t const place = start & (ROM_SIZE - 1);
		int const before = (uint32_t) wide > ROM_SIZE - place ? (int) (ROM_SIZE - place) : wide;  // the ROM's end
		rowDraw(to + x, hw.rom + place, before, flipped, zeros, others, palette, color);
		if (before < wide) {
			rowDraw(to + x + before * step, hw.rom, wide - before, flipped, zeros, others, palette, color);
		}
	}
	midBlit((int64_t) wide * high);
}

static void blitWrite(unsigned n, uint16_t data) {
	mid.blit[n] = data;
	if (n == COMMAND) {
		midBlitClear();
		if (data & 0x8000) {
			blit(data);
		}
	}
}

// --- Memory ---

static uint16_t videoRead(uint32_t at) {
	const uint16_t* const two = midVideo + (at >> 4 << 1 & (VIDEO - 1));
	return board.upper ? (uint16_t) (two[0] >> 8 | (two[1] & 0xFF00)) : (uint16_t) ((two[0] & 0xFF) | two[1] << 8);
}

static void videoWrite(uint32_t at, uint16_t data) {
	uint16_t* const two = midVideo + (at >> 4 << 1 & (VIDEO - 1));
	if (board.upper) {
		two[0] = (uint16_t) ((two[0] & 0xFF) | data << 8), two[1] = (two[1] & 0xFF) | (data & 0xFF00);
	} else {                                           // the palette comes from the chip that draws
		two[0] = (uint16_t) ((data & 0xFF) | mid.blit[PALETTE] << 8), two[1] = data >> 8 | (mid.blit[PALETTE] & 0xFF00);
	}
}

static uint16_t romRead(uint32_t at) {
	const uint8_t* const two = hw.rom + ((at - 0x02000000) >> 3 & (ROM_SIZE - 2));
	unsigned const word = two[0] | (unsigned) two[1] << 8;
	return (uint16_t) (hw.init->bits == 4 ? word * 0x11 : word);
}

static void keptMap(void) {
	arc34010Map(&midBus, 0x01400000, 0x0140FFFF, board.kept + board.page * KEPT_PAGE, board.kept + board.page * KEPT_PAGE);
}

static void lockWrite(uint16_t data) {
	const struct Init* const init = hw.init;
	if (!init->resets[0]) {
		return;
	}
	data &= 0x0F00;
	board.sequence[0] = board.sequence[1], board.sequence[1] = board.sequence[2], board.sequence[2] = data;
	if (init->resets[0] == ALIKE) {
		if (data == 0x0500) {
			board.answer = (uint16_t) (midRam[0xA439] << 4);
		}
		return;
	}
	if (!memcmp(board.sequence, init->resets, sizeof(board.sequence))) {
		board.at = 0;
	}
	if (board.sequence[1] & 0x0800 && !(data & 0x0800)) {
		board.answer = board.at < ANSWERS ? init->answers[board.at] : 0;
		board.at += board.at < 0xFF;
	}
}

static uint16_t inputRead(unsigned n) {
	uint32_t data = *hw.ports[n];
	if (n == 1) {
		data = williamsBusy() != hw.busyLow ? data | hw.busy : data & ~hw.busy;
		data = williamsRead() >> 8 & 1 ? data | hw.told : data & ~hw.told;
	} else if (n == 2 && hw.told) {
		data = (data & 0xFF00) | (williamsRead() & 0xFF);
	} else if (n == 2 && hw.sticks[0]) {
		data = 0xFF00 | adc0844Read(&board.adc);
	}
	return (uint16_t) data;
}

static uint16_t memoryRead(uint32_t at) {
	if (at < 0x00200000) {
		return videoRead(at);
	}
	switch (at >> 20) {
	case 0x01A:
		at = (at & ~0x00080000u) - 0x01A00000;
		return at < REGISTERS * 16 ? mid.blit[at >> 4] : 0;
	case 0x01C:
		at -= 0x01C00000;
		return at < 0x60 ? inputRead(at >> 4) : at < 0x80 ? board.answer : 0;
	default:
		if (at >= 0xFF800000) {
			return hw.turbo && at >> 4 == 0xFFFFF40 ? midChance() : hw.program[(at - 0xFF800000) >> 4];
		}
		return at >= 0x02000000 && at < 0x06000000 ? romRead(at) : 0;
	}
}

static void soundWrite(unsigned n, uint16_t data);

static void memoryWrite(uint32_t at, uint16_t data) {
	if (at < 0x00200000) {
		videoWrite(at, data);
		return;
	}
	switch (at >> 20) {
	case 0x010:                                        // the page of RAM with the word at which a game stops now and then
		midRam[at >> 4 & (RAM - 1)] = hw.stops && at == 0x010AA0E0 + 16u * hw.stopAt && mid.main.pc == hw.stops ? 0 : data;
		break;
	case 0x018:
		if (at < 0x01820000) {
			unsigned const n = at >> 4 & (RAW - 1);
			board.raw[n] = data, mid.colors[n & hw.mask] = data;
		}
		break;
	case 0x01A:
		at = (at & ~0x00080000u) - 0x01A00000;
		if (at < REGISTERS * 16) {
			blitWrite(at >> 4, data);
		}
		break;
	case 0x01C:
		if (at >= 0x01C00060 && at < 0x01C00080) {
			lockWrite(data);
		}
		break;
	case 0x01E:
		if (at < 0x01E00020) {
			soundWrite(at >> 4 & 1, data);
		}
		break;
	case 0x01F:
		if (at < 0x01F00020) {
			board.page = data >> 6 & 3, board.upper = !(data >> 5 & 1), board.clears = !(data >> 4 & 1);
			keptMap();
		}
		break;
	default:
		break;
	}
}

static void rowRead(uint32_t at, uint16_t* row) {
	uint32_t const from = at >> 3 & (VIDEO - 1), before = VIDEO - from < 2 * MID_ROW ? VIDEO - from : 2 * MID_ROW;
	memcpy(row, midVideo + from, before * sizeof(*row));
	memcpy(row + before, midVideo, (2 * MID_ROW - before) * sizeof(*row));
}

static void rowWrite(uint32_t at, const uint16_t* row) {
	uint32_t const to = at >> 3 & (VIDEO - 1), before = VIDEO - to < 2 * MID_ROW ? VIDEO - to : 2 * MID_ROW;
	memcpy(midVideo + to, row, before * sizeof(*row));
	memcpy(midVideo, row + before, (2 * MID_ROW - before) * sizeof(*row));
}

// --- The picture ---

static void clearLine(int row) {
	if (board.clears && row >= 0 && row < SAFE) {
		memcpy(midVideo + row * MID_ROW, midVideo + (SAFE + (row & 1)) * MID_ROW, MID_ROW * sizeof(midVideo[0]));
	}
}

static void lineDraw(const struct Arc34010Line* line, uint16_t* colors) {
	const uint16_t* const from = midVideo + ((size_t) line->row << 9 & (VIDEO - MID_ROW));
	uint16_t const low = hw.init->bits == 4 ? 15 : hw.init->bits == 6 ? 0xF3F : 0x1FFF, high = hw.init->bits == 4 ? 0xF0 : hw.init->bits == 6 ? 0xC0 : 0;
	unsigned at = ((unsigned) line->column << 1) & (MID_ROW - 1);
	for (int left = line->right - line->left; left > 0; at = 0) {
		int const count = left < (int) (MID_ROW - at) ? left : (int) (MID_ROW - at);
		int i = 0;
		for (; i + 8 <= count; i += 8) {
			Dots const dots = dotsLoad(from + at + i);
			dotsStore(colors + i, (dots & low) | (dots >> 8 & high));
		}
		for (; i < count; i++) {
			colors[i] = (uint16_t) ((from[at + (unsigned) i] & low) | (from[at + (unsigned) i] >> 8 & high));
		}
		colors += count, left -= count;
	}
	clearLine((int) line->row - 1);
	board.last = line->line == mid.screen.bottom ? line->row : board.last;  // (the line after it, which isn't seen, clears that one)
}

static void frameDone(int64_t units) {
	clearLine((int) board.last);
	board.last = -1;
	board.adc.done -= board.adc.done == MID_NEVER ? 0 : units;
}

// --- Sound ---

static const struct MidSound williams = { williamsPower, williamsReset, williamsCpus, williamsNext, williamsHappen, williamsMix, williamsFrame, &williamsFineUntil };

static void holdWrite(bool held) {
	if (held != board.held) {
		board.held = held;
		williamsHold(held, midNow());
	}
}

static void zunitSound(unsigned n, uint16_t data) {
	if (!n) {
		williamsWrite(data, midNow());
	}
}

static void cvsdSound(unsigned n, uint16_t data) {
	if (!n) {
		holdWrite(!(data & 0x100));
		williamsWrite((uint16_t) ((data & 0xFF) | (data & 0x200) >> 1), midNow());
	}
}

static void adpcmSound(unsigned n, uint16_t data) {
	if (!n) {
		holdWrite(!(data & 0x100));
		williamsWrite(data, midNow());
	}
}

static void term2Sound(unsigned n, uint16_t data) {    // (the lamps and the guns' kick aren't shown)
	if (!n) {
		adc0844Start(&board.adc, (data >> 12 & 3) | 4, midNow(), ADC0844_MICROSECONDS * (MID_SECOND / 1000000));
	}
	holdWrite(!(data & 0x100));
	williamsWrite(data, midNow());
}

// The copies' board

static int64_t copyNow(void) {
	int64_t const at = arcZ80Now() * Z80_CYCLE - board.early;
	return at > 0 ? at : 0;
}

static void okiTo(int64_t at) {
	oki6295To(&board.oki, &hw.okiRom, arcCycles(&board.okiClock, (uint64_t) at), &samples);
}

static uint8_t copyRead(uint16_t at) {
	switch (at >> 11) {
	case 0x9800 >> 11:
		okiTo(copyNow());
		return oki6295Read(&board.oki);
	case 0xA000 >> 11:
		board.waits = 0;
		return board.latch;
	default: return 0;
	}
}

static void copyWrite(uint16_t at, uint8_t data) {
	if (at >> 11 == 0x9800 >> 11) {
		okiTo(copyNow());
		oki6295Write(&board.oki, &hw.okiRom, data);
	} else if (at >> 11 == 0x9000 >> 11) {
		okiTo(copyNow());
		if (!hw.isSecond) {
			board.bank = data & 4 ? data & 3 : board.bank;
		} else {
			board.bank = (uint8_t) ((data >> 1 & 4) + (data & 3));
			if (!(data & 4)) {                         // its reset
				int64_t const at_ = board.oki.at;
				oki6295Power(&board.oki, true);
				board.oki.at = at_;
			}
		}
		board.oki.bank = board.bank * 0x40000u;
	}
}

static void copySound(unsigned n, uint16_t data) {
	if (!n) {
		laterAdd(&board.later, midNow(), 0, (uint8_t) data);
	}
}

static void runCopy(int64_t until) {
	arcZ80Run(&board.cpu, &copyBus, until);
}

static unsigned copyCpus(struct TurnsCpu* cpus) {
	*cpus = (struct TurnsCpu) { runCopy, &board.cpu.clock, Z80_CYCLE, NULL, (int32_t) board.early };
	return 1;
}

static int64_t copyNext(void) {
	return laterNext(&board.later);
}

static void copyHappen(int64_t now) {
	struct LaterOne one;
	while (laterTake(&board.later, now, &one)) {
		board.latch = one.data;
		if (!hw.isSecond || !board.waits) {
			board.cpu.nmi = 1;
		}
		board.waits = 1;
	}
}

static void copyReset(void) {
	arcZ80Reset(&board.cpu);
	board.cpu.nmi = board.waits = board.latch = 0;
}

static void copyPower(void) {
	arcZ80Power(&board.cpu);
	oki6295Power(&board.oki, true);
	board.okiClock.hertz = OKI_HERTZ, board.okiClock.base = (uint64_t) MID_SECOND * oki6295Clocks(true);
	arcStreamSet(&samples, (double) OKI_HERTZ / oki6295Clocks(true), arcOutput.soundRate, 16);
}

static void copyMix(int64_t units, int32_t* sums, unsigned n) {
	okiTo(units);
	arcStreamMix(&samples, sums, n);
}

static void copyFrame(int64_t units) {
	int64_t const whole = units + board.early;
	board.early = whole % Z80_CYCLE;
	arcZ80Frame(&board.cpu, whole / Z80_CYCLE);
	oki6295Frame(&board.oki, arcClockFrame(&board.okiClock, (uint64_t) units));
	laterFrame(&board.later, units);
}

static const struct MidSound copied = { copyPower, copyReset, copyCpus, copyNext, copyHappen, copyMix, copyFrame, NULL };

static void soundWrite(unsigned n, uint16_t data) {
	hw.sound(n, data);
	midStop();
}

// --- The boards ---

static int64_t next(void) {
	return board.adc.done;
}

static void happen(int64_t now) {
	if (board.adc.done <= now) {
		uint8_t levels[4];
		for (unsigned i = 0; i < 4; i++) {
			levels[i] = hw.sticks[i] ? (uint8_t) *hw.sticks[i] : 0xFF;
		}
		adc0844Done(&board.adc, levels, 4);
	}
}

static void loaded(void) {
	board.page &= 3, board.upper &= 1, board.clears &= 1, board.held &= 1, board.waits &= 1;
	board.last = board.last < 0 || board.last >= MID_ROW ? -1 : board.last;
	board.adc.done = board.adc.done < 0 ? MID_NEVER : board.adc.done, board.adc.channel &= 15, board.adc.asks &= 1;
	laterLoaded(&board.later);
	if (hw.isCopy) {
		board.early = board.early < 0 || board.early >= Z80_CYCLE ? 0 : board.early;
		board.okiClock.hertz = OKI_HERTZ, board.okiClock.base = (uint64_t) MID_SECOND * oki6295Clocks(true);
		board.okiClock.rest %= board.okiClock.base;
		arcZ80Loaded(&board.cpu);
		oki6295Loaded(&board.oki);
		board.bank &= hw.okiRom.size / 0x40000 - 1, board.oki.bank = board.bank * 0x40000u;
	}
	keptMap();
}

static void power(void) {
	static uint16_t kept[KEPT];
	memcpy(kept, board.kept, sizeof(kept));
	memset(&board, 0, sizeof(board));
	memcpy(board.kept, kept, sizeof(kept));
	adc0844Power(&board.adc);
	board.last = -1;
	board.upper = 1;
	keptMap();
}

static void reset(void) {
	board.held = 0;
}

// Two bits of a dot are together in each ROM, the lowest of a byte's four dots first; narc's have whole dots
static bool picturesLoad(char* problem, size_t size) {
	enum { QUARTER = ROM_SIZE / 4 };
	const struct ArcMemory* const pictures = arcMemory("gfx");
	hw.rom = malloc(ROM_SIZE);
	if (!hw.rom || pictures->size < ROM_SIZE) {
		snprintf(problem, size, hw.rom ? "Its pictures aren't there." : "There isn't enough memory.");
		return false;
	}
	const uint8_t* const from = pictures->data;
	for (uint32_t i = 0; i < ROM_SIZE; i++) {
		unsigned dot = 0;
		if (hw.init->bits == 8) {
			dot = from[i % 4 * QUARTER + i / 4];
		} else {
			for (unsigned k = 0; k < hw.init->bits / 2u; k++) {
				dot |= (from[k * QUARTER + i / 4] >> i % 4 * 2 & 3u) << 2 * k;
			}
		}
		hw.rom[i] = (uint8_t) dot;
	}
	return true;
}

static bool mix(void) {                                // each ROM of this copy has the bytes of two
	enum { SIZE = 0x400000, HALF = 0x200000, PART = 0x100000 };
	uint8_t* const to = arcMemory("gfx")->data;
	uint8_t* const from = malloc(SIZE);
	if (!from) {
		return false;
	}
	memcpy(from, to, SIZE);
	for (uint32_t i = 0; i < SIZE; i++) {
		to[i] = from[(i / PART % 2 ? 0 : HALF) | i % PART * 2 | (i < HALF)];
	}
	free(from);
	return true;
}

static void replace(uint16_t* program) {
	static const struct { uint32_t at; uint16_t word; } words[] = {
		{ 0x94234, 0x05A0 }, { 0x94236, 0xE660 }, { 0x94238, 0x0104 }, { 0x9637C, 0x0D3F }, { 0x9637E, 0xF343 }, { 0x96380, 0x4C00 }, { 0x9C476, 0xB5A0 },
		{ 0x9C478, 0x0030 }, { 0x9C47A, 0x1420 }, { 0x9C47C, 0xB00D }, { 0x9C47E, 0x0030 },
	};
	for (unsigned i = 0; i < sizeof(words) / sizeof(words[0]); i++) {
		program[words[i].at / 2] = words[i].word;
	}
}

static void unload(void) {
	williamsUnload();
	free(hw.rom);
	hw.rom = NULL;
}

static bool load(char* problem, size_t size) {
	static const char* const tags[6] = { "IN0", "IN1", "IN2", "DSW", "UNK0", "UNK1" };
	static const char* const sticks[4] = { "STICK0_X", "STICK0_Y", "STICK1_X", "STICK1_Y" };
	memset(&hw, 0, sizeof(hw));
	const char* init = arcGame.set->init;
	unsigned what = 0;
	for (unsigned i = 0; i < sizeof(alike) / sizeof(alike[0]); i++) {
		if (!strcmp(arcGame.set->init, alike[i].name)) {
			init = alike[i].as, what = alike[i].what, hw.stops = alike[i].stops, hw.stopAt = alike[i].stopAt;
		}
	}
	for (unsigned i = 0; i < sizeof(inits) / sizeof(inits[0]); i++) {
		hw.init = strcmp(init, inits[i].name) ? hw.init : &inits[i];
	}
	if (!hw.init) {
		snprintf(problem, size, "arqCADE doesn't know this set's board.");
		return false;
	}
	const char* const machine = arcGame.set->machine;
	hw.mask = hw.init->bits == 4 ? 0xFF : hw.init->bits == 6 ? 0xFFF : 0x1FFF;
	hw.isCopy = !strncmp(machine, "mkyawdim", 8), hw.isSecond = !strcmp(machine, "mkyawdim2");
	hw.turbo = what == TURBO;
	uint16_t* const program = (uint16_t*) (void*) arcMemory("maindata")->data;
	hw.program = program;
	if (what == REPLACED) {
		replace(program);
	}
	if ((what == MIXED && !mix()) || !picturesLoad(problem, size)) {
		return false;
	}
	for (unsigned i = 0; i < 6; i++) {
		hw.ports[i] = arcPort(tags[i]);
	}
	struct ArcPortLine lines[4];
	unsigned const count = arcPortLines("IN1", lines, 4);
	for (unsigned i = 0; i < count && i < 4; i++) {
		if (!strcmp(lines[i].name, "adpcm_irq_state_r")) {
			hw.busy = lines[i].mask, hw.busyLow = lines[i].low;
		} else if (!strcmp(lines[i].name, "narc_talkback_strobe_r")) {
			hw.told = lines[i].mask;
		}
	}

	arc34010Map(&midBus, 0x01000000, 0x010FFFFF, midRam, midRam);
	arc34010Map(&midBus, 0x01800000, 0x0181FFFF, board.raw, NULL);
	midBus.rowRead = rowRead, midBus.rowWrite = rowWrite;
	if (hw.stops) {
		midBus.write[0x010AA0E0 >> ARC_34010_PAGE] = NULL;
	}
	if (hw.turbo) {
		midBus.read[0xFFFFF400 >> ARC_34010_PAGE] = NULL;
	}
	bool isThere = true;
	if (hw.isCopy) {
		const struct ArcMemory* const sound = arcMemory("audiocpu");
		const struct ArcMemory* const voices = arcMemory("oki");
		isThere = sound->size >= 0x8000 && voices->size >= 0x100000;
		hw.okiRom = (struct Oki6295Rom) { voices->data, (uint32_t) voices->size, 0 };
		hw.sound = copySound;
		memset(&copyBus, 0, sizeof(copyBus));
		copyBus.readOther = copyRead, copyBus.writeOther = copyWrite;
		arcZ80Map(&copyBus, 0x0000, 0x7FFF, sound->data, NULL);
		arcZ80Map(&copyBus, 0x8000, 0x87FF, board.ram, board.ram);
		if (!isThere) {
			snprintf(problem, size, "Its sound isn't there.");
		}
	} else {
		bool const isCvsd = !strncmp(machine, "yunit_cvsd", 10), isNarc = !strcmp(machine, "zunit");
		struct WilliamsWiring const wiring = { isNarc ? WILLIAMS_NARC : isCvsd ? WILLIAMS_CVSD : WILLIAMS_ADPCM, isNarc ? "narcsnd" : isCvsd ? "cvsd" : "adpcm",
			MID_SECOND, 1.0, hw.init->first, hw.init->last, hw.init->isWritten };
		hw.sound = isNarc ? zunitSound : isCvsd ? cvsdSound : adpcmSound;
		isThere = williamsLoad(&wiring, problem, size);
	}
	if (!strcmp(machine, "term2")) {
		hw.sound = term2Sound;
		for (unsigned i = 0; i < 4; i++) {
			hw.sticks[i] = arcPort(sticks[i]);
		}
	}
	if (!isThere) {
		return false;
	}
	arcStatePart(&board, sizeof(board), NULL);
	if (hw.isCopy) {
		arcStreamPart(&samples);
	}
	arcKept.data = (uint8_t*) board.kept, arcKept.size = sizeof(board.kept);
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.raw, sizeof(board.raw), 0 };
	return true;
}

#define MACHINE(name_, cycle_, sound_) { .name = name_, .program = "maindata", .cycle = cycle_, .dot = 150, .clockDots = 2, .dots = 506, .left = 90, .right = 500, .lines = 289, \
	.top = 20, .bottom = 276, .video = VIDEO, .ram = RAM, .command = COMMAND, .sound = &sound_, .read = memoryRead, .write = memoryWrite, .line = lineDraw, \
	.load = load, .unload = unload, .power = power, .reset = reset, .loaded = loaded, .next = next, .happen = happen, .frame = frameDone }
const struct MidMachine midCvsd4Slow = MACHINE("yunit_cvsd_4bit_slow", 240, williams), midCvsd4Fast = MACHINE("yunit_cvsd_4bit_fast", 200, williams),
	midCvsd6Slow = MACHINE("yunit_cvsd_6bit_slow", 240, williams), midAdpcm6Fast = MACHINE("yunit_adpcm_6bit_fast", 200, williams),
	midAdpcm6Faster = MACHINE("yunit_adpcm_6bit_faster", 192, williams), midYawdim = MACHINE("mkyawdim", 240, copied), midYawdim2 = MACHINE("mkyawdim2", 240, copied);
const struct MidMachine midZunit = { .name = "zunit", .program = "maindata", .cycle = 200, .dot = 75, .clockDots = 2, .dots = 674, .left = 122, .right = 634, .lines = 433, .top = 27,
	.bottom = 427, .video = VIDEO, .ram = RAM, .command = COMMAND, .sound = &williams, .read = memoryRead, .write = memoryWrite, .line = lineDraw, .load = load,
	.unload = unload, .power = power, .reset = reset, .loaded = loaded, .next = next, .happen = happen, .frame = frameDone };
const struct MidMachine midTerm2 = { .name = "term2", .program = "maindata", .cycle = 192, .dot = 150, .clockDots = 2, .dots = 506, .left = 90, .right = 500, .lines = 289, .top = 20,
	.bottom = 276, .mirrored = true, .video = VIDEO, .ram = RAM, .command = COMMAND, .sound = &williams, .read = memoryRead, .write = memoryWrite, .line = lineDraw,
	.load = load, .unload = unload, .power = power, .reset = reset, .loaded = loaded, .next = next, .happen = happen, .frame = frameDone };
