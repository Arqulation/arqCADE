/* Copyright (c) Alex Pasadyn, Zsolt Vasvari, Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's gottlieb/exterm.cpp and shared/gottlieb_a.cpp (BSD-3-Clause). */

// Gottlieb's board of 1989 with two TMS34010s. The first has the program and draws the background, a word a dot: a color out of 32,768 or one of the
// 2,048 that it can set. It loads the second through that one's host port, which then draws what moves, a byte a dot, over the background.
// Its sound board has two 6502s: one with a DAC whose loudness another one sets, one with two AY-3-8913s and a YM2151.

#include "exterm.h"

#include "../cpu34010.h"
#include "../cpu6502.h"
#include "../dac.h"
#include "../psg.h"
#include "../ym2151.h"
#include "turns.h"
#include "../simd.h"

#include <stdio.h>
#include <string.h>

enum {
	SECOND = 10000000,                                   // the board's ticks: two to a cycle of a TMS34010 or a dot, five to one of a 6502
	DOT = 2, CYCLE = 5, SOUND_HERTZ = SECOND / CYCLE,
	LINE = 318, LINES = 264, WIDTH = 256, ROWS = 240,
	SHOWN_WIDTH = 400, SHOWN_HEIGHT = 300,
	VIDEO = 0x10000, RAM = 0x40000, OTHER_RAM = 0x80000, // words
	COLORS = 0x800, KEPT = 0x800,
	STEPS = 16, PSG_STEPS = 4, FM_CLOCKS = 2,            // of the DAC and the PSGs to a sample; of the YM2151 to a cycle of a 6502
	NMI_TICKS = 256 * (SECOND / 250000), NMI_LONG = SECOND / 250000,
	SOUND_RATE = 48000,
};
#define NEVER INT64_MAX
enum { MAIN, DRAWER, SOUND, OTHER, CPUS };
enum What { COMMAND, STRIKE };                           // what happens later: a command for the sounds, and an NMI from one of their processors to the other

static struct {
	struct Arc34010 main, drawer;
	struct Arc34010Screen screen;
	struct Arc6502 sound, other;                         // the one with the DAC, and the one with the tones
	struct Ym2151 fm;
	struct Psg psg[2];
	struct ArcDac dac;
	struct Later later;
	struct ArcClock soundClock;
	int64_t at[CPUS];
	int64_t strikes, calm, dog;                          // when the sounds' timer strikes next, when its NMI line falls, and when the watchdog loses patience
	int64_t early;                                       // ticks by which the last frame ended behind the 6502s' cycle
	uint16_t colors[COLORS], kept[KEPT];
	uint8_t soundRam[0x800], otherRam[0x800];
	uint16_t last;                                       // of the output port
	uint8_t ball[2], aim[2];                             // where the balls were, and how far they have gone since the program last cleared it
	uint8_t heard[2], command;                           // what each of the sounds' processors reads, and the last one
	uint8_t control, notes, rate, volume, level, struck, nmi;
	uint8_t late;
	uint8_t rest;                                        // cycles of the PSGs' next step that the last frame had already
	uint8_t spare[3];
} board;
static uint16_t video[VIDEO], ram[RAM], otherVideo[VIDEO], otherRam[OTHER_RAM];
static struct {
	const uint16_t* program;
	const uint32_t *in[2], *ball[2], *switches;
	struct ArcClock clock;                               // of the TMS34010s, as the option for their speed has it
	struct Turns turns;
	int64_t past;                                        // of the frame that is made
} hw;
static struct Arc34010Bus bus, drawerBus;
static struct Arc6502Bus soundBus, otherBus;
static struct ArcStream drum, fm, tones[2];
static uint32_t shown[SHOWN_HEIGHT][SHOWN_WIDTH];        // numbers of colors beside MAME, the colors themselves else
static int running = -1;

// --- Time ---

static int64_t paced(int64_t clock) {
	return arcCpuPercent == 100 ? clock : (clock * 100 + arcCpuPercent - 1) / arcCpuPercent;
}

static int64_t cycleNow(void) {                          // of the sound's processor that runs, or of the first
	const struct Arc6502* const p = running == OTHER ? &board.other : &board.sound;
	return p->clock > 0 ? p->clock - (running >= SOUND) : 0;
}

static int64_t ticksNow(void) {
	return running == MAIN ? paced(arc34010Now(&board.main)) * DOT : running >= SOUND ? cycleNow() * CYCLE - board.early : hw.past;
}

// --- The first TMS34010 ---

static void drawerTo(void) {                             // the second one comes up to where the first one is
	arc34010Run(&board.drawer, &drawerBus, arc34010Now(&board.main));
	board.at[DRAWER] = paced(board.drawer.clock);
}

static uint16_t ballRead(unsigned which) {
	uint8_t const at = (uint8_t) *hw.ball[which];
	uint8_t moved = (uint8_t) (board.ball[which] - at);
	board.ball[which] = at;
	moved |= moved & 0x80 ? 0x20 : 0;                    // (it counts to 64)
	board.aim[which] = (board.aim[which] + moved) & 0x3F;
	return (uint16_t) ((*hw.in[which] & 0xC0FF) | board.aim[which] << 8);
}

static uint16_t readOther(uint32_t address) {
	switch (address >> 23 & 7) {
	case 0: return video[address >> 4 & (VIDEO - 1)];    // (behind its registers)
	case 2:
		if (address & 0x400000) {
			unsigned const port = address >> 18 & 15;
			return port < 2 ? ballRead(port) : port == 2 ? (uint16_t) *hw.switches : 0;
		}
		drawerTo();
		return arc34010HostRead(&board.drawer, &drawerBus, address >> 20 & 3);
	case 3: return board.colors[address >> 4 & (COLORS - 1)];
	case 5: return board.kept[address >> 4 & (KEPT - 1)];
	default: return 0;
	}
}

static void outputWrite(uint16_t data) {
	uint16_t const rises = data & (uint16_t) ~board.last;
	board.last = data;
	if (rises & 1) {
		board.aim[0] = 0;
	}
	if (rises & 2) {
		board.aim[1] = 0;
	}
	if (rises & 0x2000) {
		drawerTo();
		arc34010Reset(&board.drawer, &drawerBus);
	}
}

static void writeOther(uint32_t address, uint16_t data) {
	switch (address >> 23 & 7) {
	case 0: video[address >> 4 & (VIDEO - 1)] = data; break;
	case 2:
		if (!(address & 0x400000)) {
			drawerTo();
			arc34010HostWrite(&board.drawer, &drawerBus, address >> 20 & 3, data, 0xFFFF);
			break;
		}
		switch (address >> 18 & 15) {
		case 4: outputWrite(data); break;
		case 6:
			laterAdd(&board.later, ticksNow(), COMMAND, (uint8_t) data);
			arc34010Stop(&board.main);
			break;
		case 7: board.dog = ticksNow() + 3 * (int64_t) SECOND; break;
		default: break;
		}
		break;
	case 3: board.colors[address >> 4 & (COLORS - 1)] = data; break;
	case 5: board.kept[address >> 4 & (KEPT - 1)] = data; break;
	default: break;
	}
}

// All of the second one's memory is mapped, but for what is behind its registers
static uint16_t drawerRead(uint32_t address) {
	return otherVideo[address >> 4 & (VIDEO - 1)];
}
static void drawerWrite(uint32_t address, uint16_t data) {
	otherVideo[address >> 4 & (VIDEO - 1)] = data;
}

// A row of either's video memory has 256 words
static void rowRead(const uint16_t* from, uint32_t address, uint16_t* row) {
	for (unsigned i = 0; i < 256; i++) {
		row[i] = from[((address >> 4) + i) & (VIDEO - 1)];
	}
}
static void rowWrite(uint16_t* to, uint32_t address, const uint16_t* row) {
	for (unsigned i = 0; i < 256; i++) {
		to[((address >> 4) + i) & (VIDEO - 1)] = row[i];
	}
}
static void mainRow(uint32_t address, uint16_t* row) {
	rowRead(video, address, row);
}
static void mainRowBack(uint32_t address, const uint16_t* row) {
	rowWrite(video, address, row);
}
static void drawerRow(uint32_t address, uint16_t* row) {
	rowRead(otherVideo, address, row);
}
static void drawerRowBack(uint32_t address, const uint16_t* row) {
	rowWrite(otherVideo, address, row);
}

// --- Picture ---

static uint32_t colorOf(uint32_t number) {               // the 2,048 that can be set, and behind them all that there are
	unsigned const word = number < COLORS ? board.colors[number] : number - COLORS;
	uint32_t const r = word >> 10 & 31, g = word >> 5 & 31, b = word & 31;
	return (r << 3 | r >> 2) << 16 | (g << 3 | g >> 2) << 8 | (b << 3 | b >> 2);
}

static uint32_t dotOf(uint16_t under, uint8_t over) {
	return (under & 0xE000) == 0xE000 ? under & 0x7FFu : over ? over : under & 0x8000 ? under & 0x7FFu : under + 0x800u;
}

// So many bytes of a row that repeats after 'size' of them (a power of two), from one of them on
static void rowCopy(uint8_t* to, const void* row, unsigned size, unsigned from, unsigned count) {
	for (unsigned now; count; count -= now, to += now, from += now) {
		from &= size - 1;
		now = size - from < count ? size - from : count;
		memcpy(to, (const uint8_t*) row + from, now);
	}
}

// As dotOf and colorOf, for a whole line. at: which dot of the row is the first that is seen; width: how many the row has
static void lineDraw(uint32_t* to, const uint16_t* under, unsigned column, const uint16_t* over, unsigned overColumn, int at, int width) {
	uint16_t dots[SHOWN_WIDTH + 8], words[SHOWN_WIDTH + 8];
	uint8_t above[SHOWN_WIDTH + 8] = { 0 };
	int const first = at < 0 ? -at : 0, last = width - at < SHOWN_WIDTH ? width - at : SHOWN_WIDTH;
	for (int x = 0; x < SHOWN_WIDTH; x++) {
		words[x] = board.colors[0];
	}
	if (first < last) {
		unsigned const count = (unsigned) (last - first), from = (unsigned) (at + first);
		rowCopy((uint8_t*) dots, under, 0x200, (column + from) * 2, count * 2);
		if (over) {
			rowCopy(above, over, 0x100, (overColumn & ~1u) + from, count);
		}
		uint16_t found[SHOWN_WIDTH + 8];
		for (unsigned i = 0; i < count; i += 8) {
			uint64_t eight;
			memcpy(&eight, above + i, sizeof(eight));
			Dots const below = dotsLoad(dots + i), top = dotsBytes(eight);
			Dots const isTop = (Dots) (top != 0) & (Dots) (below < 0xE000), number = dotsPick(isTop, top, below & 0x7FF);
			Dots const set = isTop | (Dots) (below >= 0x8000);  // (the others are colors themselves)
			dotsStore(found + i, dotsPick(set, number | 0x8000, below));
		}
		for (unsigned i = 0; i < count; i++) {
			words[(unsigned) first + i] = found[i] & 0x8000 ? board.colors[found[i] & (COLORS - 1)] : found[i];
		}
	}
	for (int x = 0; x < SHOWN_WIDTH; x++) {
		uint32_t const word = words[x], r = word >> 10 & 31, g = word >> 5 & 31, b = word & 31;
		to[x] = (r << 3 | r >> 2) << 16 | (g << 3 | g >> 2) << 8 | (b << 3 | b >> 2);
	}
}

static void draw(const struct Arc34010Line* line) {
	int const y = line->line - board.screen.top;
	if (y < 0 || y >= SHOWN_HEIGHT) {
		return;
	}
	struct Arc34010Line look;
	arc34010LineLook(&board.drawer, &drawerBus, &look);
	bool const isOver = look.on && line->line >= look.top && line->line < look.bottom && look.left < look.right;
	const uint16_t* const under = video + ((uint32_t) line->row << 8 & 0xFF00);
	const uint16_t* const over = otherVideo + ((((uint32_t) look.row << 8) + ((uint32_t) look.repeat << 7)) & 0xFF80);
	if (!arcMameLike) {
		lineDraw(shown[y], under, (unsigned) line->column, isOver ? over : NULL, (unsigned) look.column, board.screen.left - line->left,
			line->on ? line->right - line->left : 0);
		return;
	}
	for (int x = 0; x < SHOWN_WIDTH; x++) {
		int const at = x + board.screen.left - line->left;
		uint32_t dot = 0;
		if (line->on && at >= 0 && at < ((line->right - line->left + 1) & ~1)) {
			uint16_t const two = isOver ? over[((look.column >> 1) + (at >> 1)) & 0x7F] : 0;
			dot = dotOf(under[(line->column + at) & 0xFF], (uint8_t) (at & 1 ? two >> 8 : two));
		}
		if (at >= line->right - line->left) {
			dot = 0;
		}
		shown[y][x] = dot;                               // (MAME gives a whole picture the colors that there are at its end)
	}
}

static void show(void) {
	int const width = board.screen.right - board.screen.left + 1, height = board.screen.bottom - board.screen.top + 1;
	arcOutput.width = width < SHOWN_WIDTH ? width : SHOWN_WIDTH, arcOutput.height = height < SHOWN_HEIGHT ? height : SHOWN_HEIGHT;
	uint32_t* to = arcPicture;
	for (int y = 0; y < arcOutput.height; y++) {
		for (int x = 0; x < arcOutput.width; x++) {
			*to++ = arcMameLike ? colorOf(shown[y][x]) : shown[y][x];
		}
	}
}

// --- Sound ---

static const struct PsgWiring wiring = { .steps = PSG_STEPS };

static void tonesTo(unsigned n) {
	psgTo(&board.psg[n], &wiring, (cycleNow() + board.rest) / PSG_CLOCKS, &tones[n]);
}

static uint8_t soundRead(uint16_t at) {                  // the one with the DAC
	if (at >= 0x4000 && at < 0x8000) {
		board.sound.cpu.irq = 0;
		return board.heard[0];
	}
	return 0xFF;
}

static void soundWrite(uint16_t at, uint8_t data) {
	if (at >= 0x8000 && at < 0xC000) {
		arcDacTo(&board.dac, STEPS, cycleNow(), &drum);
		if (at & 1) {
			board.level = data;
		} else {
			board.volume = data;
		}
		int16_t const level = (int16_t) (board.volume * (board.level - 128));
		arcDacLevels(&board.dac, level, level);
	}
}

static void otherNmi(void) {
	bool const line = board.struck && board.control & 1;
	if (line && !board.nmi) {
		board.other.cpu.nmi = true;
		if (running < 0) {
			arc6502Seen(&board.other);
		}
	}
	board.nmi = line;
}

static void controlWrite(uint8_t data) {
	uint8_t const falls = board.control & (uint8_t) ~data;
	board.control = data;
	otherNmi();
	if (falls & 4) {                                     // the PSG that bit 3 selects takes a register's number or its data
		unsigned const n = data & 8 ? 0 : 1;
		if (data & 0x10) {
			psgAddress(&board.psg[n], board.notes);
		} else {
			tonesTo(n);
			psgWrite(&board.psg[n], &wiring, board.notes);
		}
	}
}

static void strike(void) {                               // the other one is to look for a command
	laterAdd(&board.later, ticksNow(), STRIKE, 0);
	arc6502Stop();
}

static uint8_t otherRead(uint16_t at) {
	switch (at >> 11) {
	case 0x0D:
		board.other.cpu.irq = 0;
		return board.heard[1];
	case 0x0E: strike(); return 0xFF;
	default: return 0xFF;
	}
}

static void otherWrite(uint16_t at, uint8_t data) {
	switch (at >> 11) {
	case 0x08: case 0x09: case 0x0A: case 0x0B:
		ym2151ToOne(&board.fm, cycleNow() * FM_CLOCKS, &fm);
		ym2151Write(&board.fm, board.control >> 7, data);
		break;
	case 0x0C: board.rate = data; break;
	case 0x0E: strike(); break;
	case 0x10: case 0x11: case 0x12: case 0x13: board.notes = data; break;
	case 0x14: case 0x15: case 0x16: case 0x17: controlWrite(data); break;
	default: break;
	}
}

static void commandTake(uint8_t data) {                  // (one that is all ones says that the next is a new one)
	if (data != 0xFF) {
		board.heard[0] = board.heard[1] = data;
		if (board.command == 0xFF) {
			board.sound.cpu.irq = board.other.cpu.irq = 1;
			arc6502Seen(&board.sound);
			arc6502Seen(&board.other);
		}
	}
	board.command = data;
}

// --- Turns ---

static void reset(void) {
	arc34010Reset(&board.main, &bus);
	arc34010Reset(&board.drawer, &drawerBus);
	arc6502Reset(&board.sound, &soundBus);
	arc6502Reset(&board.other, &otherBus);
	ym2151Reset(&board.fm);
	for (unsigned n = 0; n < 2; n++) {
		psgPower(&board.psg[n]);
	}
	board.dog = NEVER;
}

static int64_t next(void) {
	int64_t const times[] = { laterNext(&board.later), board.strikes, board.calm, board.dog };
	int64_t first = times[0];
	for (unsigned i = 1; i < sizeof(times) / sizeof(times[0]); i++) {
		first = times[i] < first ? times[i] : first;
	}
	return first;
}

static void happen(int64_t now) {
	struct LaterOne one;
	for (int64_t at = next(); at <= now; at = next()) {
		if (laterTake(&board.later, at, &one)) {
			if (one.what == STRIKE) {
				board.sound.cpu.nmi = true;
				arc6502Seen(&board.sound);
			} else {
				commandTake(one.data);
			}
		} else if (board.strikes <= at) {
			board.struck = 1;
			otherNmi();
			board.calm = at + NMI_LONG;
			board.strikes = at + (int64_t) NMI_TICKS * (256 - board.rate);
		} else if (board.calm <= at) {
			board.struck = 0, board.calm = NEVER;
			otherNmi();
		} else {
			reset();
		}
	}
}

static void runMain(int64_t until) {
	running = MAIN;
	arc34010Run(&board.main, &bus, (until * arcCpuPercent + 99) / 100);
	running = -1;
	board.at[MAIN] = paced(board.main.clock);
}

static void runDrawer(int64_t until) {
	running = DRAWER;
	arc34010Run(&board.drawer, &drawerBus, (until * arcCpuPercent + 99) / 100);
	running = -1;
	board.at[DRAWER] = paced(board.drawer.clock);
}

static void runSound(int64_t until) {
	running = SOUND;
	arc6502Run(&board.sound, &soundBus, until);
	running = -1;
	board.at[SOUND] = board.sound.clock;
}

static void runOther(int64_t until) {
	running = OTHER;
	arc6502Run(&board.other, &otherBus, until);
	running = -1;
	board.at[OTHER] = board.other.clock;
}

static void runTo(int64_t until) {
	turnsRun(&hw.turns, hw.past, until);
	hw.past = until;
}

// --- The board ---

static void screenSet(struct Arc34010Screen* s) {
	arc34010ScreenSet(s, LINE * DOT, LINE, 0, WIDTH, LINES, 0, ROWS);
}

static void clocksSet(void) {
	hw.clock.hertz = arcCpuPercent, hw.clock.base = DOT * 100, hw.clock.rest = 0;
	board.soundClock.hertz = SOUND_RATE, board.soundClock.base = SECOND;
}

static void streamsSet(void) {
	arcStreamSet(&drum, (double) SOUND_HERTZ / STEPS, SOUND_RATE, 0.5);
	arcStreamSet(&fm, (double) SOUND_HERTZ * FM_CLOCKS / YM2151_SAMPLE, SOUND_RATE, 0.75);
	for (unsigned n = 0; n < 2; n++) {
		arcStreamSet(&tones[n], (double) SOUND_HERTZ / PSG_CLOCKS / PSG_STEPS, SOUND_RATE, 0.25);
	}
}

static void loaded(void) {
	struct Arc34010Screen usual;
	screenSet(&usual);
	board.early = board.early < 0 || board.early >= CYCLE ? 0 : board.early;
	board.strikes = board.strikes < 0 ? 0 : board.strikes, board.calm = board.calm < 0 ? NEVER : board.calm, board.dog = board.dog < 0 ? NEVER : board.dog;
	board.soundClock.rest %= SECOND;
	clocksSet();
	arc34010Loaded(&board.main, &bus);
	arc34010Loaded(&board.drawer, &drawerBus);
	arc34010ScreenLoaded(&board.screen, &usual);
	arc6502Loaded(&board.sound);
	arc6502Loaded(&board.other);
	ym2151Loaded(&board.fm);
	arcDacLoaded(&board.dac, STEPS);
	laterLoaded(&board.later);
	arcStreamLoaded(&drum);
	arcStreamLoaded(&fm);
	for (unsigned n = 0; n < 2; n++) {
		psgLoaded(&board.psg[n]);
		arcStreamLoaded(&tones[n]);
	}
	board.at[MAIN] = paced(board.main.clock), board.at[DRAWER] = paced(board.drawer.clock);
	board.at[SOUND] = board.sound.clock, board.at[OTHER] = board.other.clock;
	board.aim[0] &= 0x3F, board.aim[1] &= 0x3F, board.struck &= 1, board.nmi &= 1, board.late &= 1, board.rest %= PSG_CLOCKS;
}

static void mapSet(const uint16_t* program) {
	memset(&bus, 0, sizeof(bus));
	memset(&drawerBus, 0, sizeof(drawerBus));
	for (uint64_t at = 0; at < UINT64_C(1) << 32; at += 0x10000) {  // much of an address isn't looked at
		uint32_t const page = (uint32_t) at, end = page + 0xFFFF;
		if (page == 0xC0000000) {                                    // the processors' own registers
			continue;
		}
		switch (page >> 23 & 7) {
		case 0: arc34010Map(&bus, page, end, video + (page >> 4 & (VIDEO - 1)), video + (page >> 4 & (VIDEO - 1))); break;
		case 1: arc34010Map(&bus, page, end, ram + (page >> 4 & (RAM - 1)), ram + (page >> 4 & (RAM - 1))); break;
		case 6: case 7: arc34010Map(&bus, page, end, program + (page >> 4 & 0xFFFFF), NULL); break;
		default: break;
		}
		uint16_t* const place = page & 0x04000000 ? otherRam + (page >> 4 & (OTHER_RAM - 1)) : otherVideo + (page >> 4 & (VIDEO - 1));
		arc34010Map(&drawerBus, page, end, place, place);
	}
	bus.readOther = readOther, bus.writeOther = writeOther, bus.rowRead = mainRow, bus.rowWrite = mainRowBack, bus.draw = draw;
	drawerBus.readOther = drawerRead, drawerBus.writeOther = drawerWrite, drawerBus.rowRead = drawerRow, drawerBus.rowWrite = drawerRowBack;
	drawerBus.halted = true;
	bus.clock = drawerBus.clock = &hw.clock, bus.videoTicks = drawerBus.videoTicks = DOT, bus.dots = drawerBus.dots = 1;
}

static bool load(char* problem, size_t size) {
	const struct ArcMemory *const program = arcMemory("maincpu"), *const sound = arcMemory("p5sound:audiocpu"), *const other = arcMemory("p5sound:speechcpu");
	memset(&hw, 0, sizeof(hw));
	if (program->size < 0x200000 || sound->size < 0x10000 || other->size < 0x10000) {
		snprintf(problem, size, "Something of this set is missing");
		return false;
	}
	hw.in[0] = arcPort("P1"), hw.in[1] = arcPort("P2"), hw.switches = arcPort("DSW");
	hw.ball[0] = arcPort("DIAL0"), hw.ball[1] = arcPort("DIAL1");
	mapSet((const uint16_t*) (const void*) program->data);
	memset(&soundBus, 0, sizeof(soundBus));
	memset(&otherBus, 0, sizeof(otherBus));
	soundBus.readOther = soundRead, soundBus.writeOther = soundWrite;
	otherBus.readOther = otherRead, otherBus.writeOther = otherWrite;
	for (unsigned at = 0; at < 0x4000; at += 0x800) {
		arc6502Map(&soundBus, at, at + 0x7FF, board.soundRam, board.soundRam);
		if (at < 0x2000) {
			arc6502Map(&otherBus, at, at + 0x7FF, board.otherRam, board.otherRam);
		}
	}
	arc6502Map(&soundBus, 0x8000, 0xFFFF, sound->data + 0x8000, NULL);
	arc6502Map(&otherBus, 0x8000, 0xFFFF, other->data + 0x8000, NULL);

	arcOutput.width = WIDTH, arcOutput.height = ROWS;
	arcOutput.frameRate = (double) SECOND / (LINE * DOT * LINES), arcOutput.soundRate = SOUND_RATE;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = (struct ArcWork) { (uint8_t*) ram, sizeof(ram), 0 };
	arcWatched[0] = arcWork;
	arcWatched[1] = (struct ArcWork) { (uint8_t*) video, sizeof(video), 0 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) otherVideo, sizeof(otherVideo), 0 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) board.colors, sizeof(board.colors), 0 };
	arcKept = (struct ArcKept) { (uint8_t*) board.kept, sizeof(board.kept) };
	arcStatePart(&board, sizeof(board), loaded);
	arcStatePart(video, sizeof(video), NULL);
	arcStatePart(ram, sizeof(ram), NULL);
	arcStatePart(otherVideo, sizeof(otherVideo), NULL);
	arcStatePart(otherRam, sizeof(otherRam), NULL);
	arcStreamPart(&drum);
	arcStreamPart(&fm);
	arcStreamPart(&tones[0]);
	arcStreamPart(&tones[1]);
	return true;
}

static void power(void) {
	uint16_t kept[KEPT];
	memcpy(kept, board.kept, sizeof(kept));
	memset(&board, 0, sizeof(board));
	memcpy(board.kept, kept, sizeof(kept));
	memset(video, 0, sizeof(video));
	memset(ram, 0, sizeof(ram));
	memset(otherVideo, 0, sizeof(otherVideo));
	memset(otherRam, 0, sizeof(otherRam));
	memset(shown, 0, sizeof(shown));
	clocksSet();
	screenSet(&board.screen);
	streamsSet();
	arc34010Power(&board.main, &bus);
	arc34010Power(&board.drawer, &drawerBus);
	arc6502Power(&board.sound, &soundBus);
	arc6502Power(&board.other, &otherBus);
	board.sound.event = board.other.event = NEVER;
	arcDacPower(&board.dac);
	ym2151Power(&board.fm);
	for (unsigned n = 0; n < 2; n++) {
		psgPower(&board.psg[n]);
	}
	board.strikes = (int64_t) NMI_TICKS * 256, board.calm = board.dog = NEVER;
	board.late = arcMameLike;
}

// From one blank to the next, as the first one's registers have it; the second one counts the same lines for itself
static int64_t picture(void) {
	struct Arc34010Screen* const s = &board.screen;
	int64_t now = 0;
	for (;;) {
		bool const isMain = board.main.due <= board.drawer.due;
		struct Arc34010* const p = isMain ? &board.main : &board.drawer;
		if (p->due >= s->line * s->lines) {
			break;
		}
		now = p->due > now ? p->due : now;
		runTo(now);
		arc34010LineStart(p, isMain ? &bus : &drawerBus, s, now);
	}
	now = s->line * s->lines > now ? s->line * s->lines : now;
	runTo(now);
	return now;
}

static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	clocksSet();
	hw.turns = (struct Turns) { .cpus = { { runMain, &board.at[MAIN], DOT, NULL, 0 }, { runDrawer, &board.at[DRAWER], DOT, NULL, 0 },
		{ runSound, &board.at[SOUND], CYCLE, NULL, (int32_t) board.early }, { runOther, &board.at[OTHER], CYCLE, NULL, (int32_t) board.early } },
		.count = CPUS, .longest = SECOND / 6000, .next = next, .happen = happen };
	hw.past = 0;
	int64_t const ticks = picture();
	show();

	int64_t const samples = arcClockFrame(&board.soundClock, (uint64_t) ticks), whole = ticks + board.early, cycles = whole / CYCLE;
	unsigned const n = samples < ARC_SOUND_MAX ? (unsigned) samples : ARC_SOUND_MAX;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcDacTo(&board.dac, STEPS, cycles, &drum);
	arcStreamMix(&drum, sums, n);
	ym2151ToOne(&board.fm, cycles * FM_CLOCKS, &fm);
	arcStreamMix(&fm, sums, n);
	for (unsigned i = 0; i < 2; i++) {
		psgTo(&board.psg[i], &wiring, (cycles + board.rest) / PSG_CLOCKS, &tones[i]);
		arcStreamMix(&tones[i], sums, n);
	}
	arcSoundFinish(sums, n);

	int64_t const main = ticks / DOT * arcCpuPercent / 100;
	arc34010Frame(&board.main, main, ticks);
	arc34010Frame(&board.drawer, main, ticks);
	arc6502Frame(&board.sound, cycles);
	arc6502Frame(&board.other, cycles);
	board.at[MAIN] = paced(board.main.clock), board.at[DRAWER] = paced(board.drawer.clock);
	board.at[SOUND] = board.sound.clock, board.at[OTHER] = board.other.clock;
	arcDacFrame(&board.dac, cycles);
	ym2151Frame(&board.fm, cycles * FM_CLOCKS);
	for (unsigned i = 0; i < 2; i++) {
		psgFrame(&board.psg[i], (cycles + board.rest) / PSG_CLOCKS);
	}
	board.rest = (uint8_t) ((cycles + board.rest) % PSG_CLOCKS);
	board.early = whole % CYCLE;
	board.strikes -= ticks;
	board.calm -= board.calm == NEVER ? 0 : ticks, board.dog -= board.dog == NEVER ? 0 : ticks;
	laterFrame(&board.later, ticks);
	board.late = 0;
}

static void nothing(void) {
}

const struct ArcBoard extermBoard = { "Gottlieb's board of 1989 with two TMS34010s", load, nothing, power, frame, nothing };
