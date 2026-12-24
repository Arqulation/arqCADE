/* Copyright (c) Nicola Salmoria
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's sega/deniam.cpp (BSD-3-Clause). */

// Deniam's boards of 1996 and 1997, which its makers call deniam-16b and -16c: a 68000, two maps of four pages, one of text and objects, all much as
// System 16's, with a YM3812 and an MSM6295. The first has a Z80 for these two; on the second the 68000 drives them itself.

#include "deniam.h"
#include "../tiles.h"
#include "../ym3812.h"
#include "msm6295.h"

#include <stdio.h>
#include <string.h>

enum {
	BASE_HERTZ = 75000000, TICKS_FRAME = BASE_HERTZ / 60,          // (the frame's rate is MAME's guess)
	CRYSTAL = 25000000, CPU_HERTZ = CRYSTAL / 2, SOUND_HERTZ = CRYSTAL / 4, FM_DIVIDER = 6, VOICE_DIVIDER = 24, VOICE_CLOCKS = 132,
	SPAN = 512, LEFT = 24 * 8 - 4, WIDTH = 320, HEIGHT = 224, DOTS = SPAN * HEIGHT,
	PAGE = 0x800, PAGES = 16, TEXT = 0x800, COLORS = 0x800, OBJECTS = 0x400 / 8, OBJECT_ROM = 0x400000, RAM = 0x8000, SOUND_RAM = 0x800, BANK = 0x40000,
};
enum { BACK_X = 0xA4 / 2, FRONT_X = 0xA2 / 2, BACK_Y = 0xA8 / 2, FRONT_Y = 0xA6 / 2, BACK_PAGES = 0xAC / 2, FRONT_PAGES = 0xAA / 2 };  // in the text's RAM
enum { SHOWN = 0x20 };  // of the register for the coins
enum Port { SYSTEM, P1, P2, DSW, PORTS };

static struct {
	struct Arc68k cpu;
	struct ArcZ80 sound;
	struct ArcClock clock, soundClock, fmClock, voiceClock;
	struct Ym3812 opl;
	struct Msm6295 voices;
	int64_t voicesAt;                    // how many samples the MSM6295 has made
	uint16_t ram[RAM], pages[PAGES * PAGE], text[TEXT], colors[COLORS], objects[0x800];
	uint8_t soundRam[SOUND_RAM];
	uint16_t control;
	uint8_t command, waiting;            // the latch, and whether it is still to be read
	uint8_t bank, late;
	uint8_t spare[2];
} board;
static struct {
	const uint32_t* port[PORTS];
	const uint8_t *objects, *voices;
	uint32_t voicesSize;
	bool alone;                          // the 68000 drives the sound
	unsigned across, down;               // how far off the maps are
	struct ArcTiles characters;
	uint16_t pens[2][0x80][8];           // each color's dots: all of them, and all but 0
} hw;
static struct Arc68kBus bus;
static struct ArcZ80Bus soundBus;
static struct ArcStream fm, spoken;

struct Voices { const uint8_t* rom; };
#define MSM6295_NAME(x) deniamOki##x
#define MSM6295_BUS const struct Voices
#define MSM6295_ROM(m, s, a) ((m)->rom[((a) + (uint32_t) board.bank * BANK) % hw.voicesSize])
#include "msm6295.inc"

static uint64_t now(void) {
	return arcTicks(&board.clock, arc68kNow());
}

// --- The sound ---

static void voicesTo(uint64_t ticks) {
	struct Voices const from = { hw.voices };
	int64_t const until = arcCycles(&board.voiceClock, ticks);
	while (board.voicesAt < until) {
		int32_t made[64] = { 0 };
		uint32_t const n = until - board.voicesAt < 64 ? (uint32_t) (until - board.voicesAt) : 64;
		if (!deniamOkiRun(&from, &board.voices, made, n)) {
			memset(made, 0, sizeof(made));
		}
		for (uint32_t i = 0; i < n; i++) {
			arcStreamAdd(&spoken, made[i], made[i]);
		}
		board.voicesAt += n;
	}
}

static void fmTo(uint64_t ticks) {
	ym3812To(&board.opl, arcCycles(&board.fmClock, ticks), &fm);
}

static void fmPins(void) {
	if (!hw.alone) {
		board.sound.irq = ym3812Irq(&board.opl);
		board.sound.event = arcCycles(&board.soundClock, arcTicks(&board.fmClock, ym3812Next(&board.opl)));
	}
}

static void soundTo(uint64_t ticks) {
	arcZ80Run(&board.sound, &soundBus, arcCycles(&board.soundClock, ticks));
}

static uint64_t soundNow(void) {
	return arcTicks(&board.soundClock, arcZ80Now());
}

static void soundEvent(int64_t clock) {
	fmTo(arcTicks(&board.soundClock, clock));
	fmPins();
}

static uint8_t voicesRead(uint64_t ticks) {
	voicesTo(ticks);
	return deniamOkiRead(&board.voices);
}

static void voicesWrite(uint64_t ticks, uint8_t data) {
	struct Voices const from = { hw.voices };
	voicesTo(ticks);
	deniamOkiWrite(&from, &board.voices, data);
}

static void bankWrite(uint64_t ticks, unsigned bank) {
	voicesTo(ticks);
	board.bank = (uint8_t) bank;
}

static void fmWrite(uint64_t ticks, unsigned port, uint8_t data) {
	fmTo(ticks);
	ym3812Write(&board.opl, port, data);
	fmPins();
}

static uint8_t soundIn(uint16_t port) {
	switch (port & 0xFF) {
	case 1:
		board.waiting = 0;
		return board.command;
	case 5: return voicesRead(soundNow());
	default: return 0;
	}
}

static void soundOut(uint16_t port, uint8_t data) {
	switch (port & 0xFF) {
	case 2: case 3: fmWrite(soundNow(), port & 1, data); break;
	case 5: voicesWrite(soundNow(), data); break;
	case 7: bankWrite(soundNow(), data >> 6 & 1); break;
	default: break;
	}
}

static uint8_t nothing(uint16_t at) {
	(void) at;
	return 0;
}

static void nowhere(uint16_t at, uint8_t data) {
	(void) at, (void) data;
}

// --- The 68000's bus ---

static uint16_t readOther(uint32_t address, uint16_t mask) {
	switch (address & ~1u) {
	case 0xC40000: return hw.alone && mask & 0xFF ? voicesRead(now()) : 0;
	case 0xC40002: return board.control;
	case 0xC44000: return (uint16_t) *hw.port[SYSTEM];
	case 0xC44002: return (uint16_t) *hw.port[P1];
	case 0xC44004: return (uint16_t) *hw.port[P2];
	case 0xC4400A: return (uint16_t) *hw.port[DSW];
	default: return 0;
	}
}

static void writeOther(uint32_t address, uint16_t data, uint16_t mask) {
	uint8_t const high = (uint8_t) (data >> 8);
	switch (address & ~1u) {
	case 0xC40000:
		if (hw.alone && mask & 0xFF) {
			voicesWrite(now(), (uint8_t) data);
		} else if (!hw.alone && mask & 0xFF00) {
			soundTo(now());
			board.command = high;
			board.sound.nmi |= !board.waiting, board.waiting = 1;
		}
		break;
	case 0xC40002:
		board.control = (uint16_t) ((board.control & ~mask) | (data & mask));
		break;
	case 0xC40004:
		arc68kIrq(&board.cpu, 0);
		break;
	case 0xC40006:
		if (hw.alone && mask & 0xFF) {
			bankWrite(now(), data & 1);
		}
		break;
	case 0xC40008: case 0xC4000A:
		if (hw.alone && mask & 0xFF00) {
			fmWrite(now(), address >> 1 & 1, high);
		}
		break;
	default:
		break;
	}
}

// --- The picture ---

static struct ArcCell page(unsigned pages, unsigned column, unsigned row, bool front) {
	unsigned const which = pages >> (((column >> 6) | (row >> 5) << 1) * 4) & (PAGES - 1);
	uint16_t const what = board.pages[which * PAGE + (row & 31) * 64 + (column & 63)];
	return (struct ArcCell) { .tile = what, .pens = hw.pens[front][what >> 6 & 0x7F] };
}

static struct ArcCell back(unsigned column, unsigned row) {
	return page(board.text[BACK_PAGES], column, row, false);
}

static struct ArcCell front(unsigned column, unsigned row) {
	return page(board.text[FRONT_PAGES], column, row, true);
}

static struct ArcCell text(unsigned column, unsigned row) {
	uint16_t const what = board.text[row * 64 + column];
	return (struct ArcCell) { .tile = what & 0xF1FF, .pens = hw.pens[1][what >> 9 & 7] };
}

// Which object is at each dot, the last of them on top, and before which map: only then is it decided whether a map hides it.
enum { GROUP = 14 };
static uint16_t seen[DOTS];

static void objectsDraw(void) {
	memset(seen, 0, sizeof(seen));
	for (int n = OBJECTS - 1; n >= 0; n--) {
		const uint16_t* const o = board.objects + n * 8;
		bool const turned = o[2] & 0x100;
		int const left = ((o[1] & 0x1FF) + 16 * 8 - 1) % SPAN + turned;
		uint16_t const color = (uint16_t) (0x400 | (o[4] & 0x3F) << 4 | (o[4] >> 6 & 3) << GROUP);
		uint32_t at = (o[3] | (o[4] & 0x1F00u) << 8) * 2;
		for (int y = (o[0] & 0xFF) + 1; y <= o[0] >> 8; y++) {
			at += (o[2] & 0x7Fu) * 2;        // (the first line is skipped)
			bool begun = false;
			int x = left;
			for (unsigned i = 0; i < 2 * SPAN; i++) {
				uint8_t const pair = hw.objects[(turned ? at - i / 2 : at + i / 2) & (OBJECT_ROM - 1)];
				unsigned const dot = (i & 1) == turned ? pair >> 4 : pair & 15u;
				if (dot == 15) {
					if (begun) {
						break;
					}
					begun = true;
				} else {
					if (dot && x < SPAN && y < HEIGHT && !seen[y * SPAN + x]) {
						seen[y * SPAN + x] = (uint16_t) (color | dot);
					}
					x++;
				}
			}
		}
	}
}

static void objectsShow(uint16_t* dots, unsigned group) {
	for (unsigned i = 0; i < DOTS; i++) {
		if (seen[i] && seen[i] >> GROUP == group) {
			dots[i] = seen[i] & (COLORS - 1);
		}
	}
}

static void show(void) {
	static uint16_t dots[DOTS];
	struct ArcCanvas canvas = { .dots = dots, .width = SPAN, .height = HEIGHT };
	uint32_t colors[COLORS + 1];
	for (unsigned i = 0; i < COLORS; i++) {
		unsigned const c = board.colors[i];
		unsigned const red = (c << 1 & 0x1E) | (c >> 12 & 1), green = (c >> 3 & 0x1E) | (c >> 13 & 1), blue = (c >> 7 & 0x1E) | (c >> 14 & 1);
		colors[i] = (red << 3 | red >> 2) << 16 | (green << 3 | green >> 2) << 8 | (blue << 3 | blue >> 2);
	}
	colors[COLORS] = 0;
	arcCanvasStart(&canvas, COLORS);
	if (board.control & SHOWN) {
		arcMap(&canvas, &hw.characters, 128, 64, (board.text[BACK_X] - hw.across) & 0x1FF, (board.text[BACK_Y] - hw.down) & 0xFF, false, false, back);
		objectsDraw();
		objectsShow(dots, 1);
		arcMap(&canvas, &hw.characters, 128, 64, (board.text[FRONT_X] - hw.across + 4) & 0x1FF, (board.text[FRONT_Y] - hw.down) & 0xFF, false, false, front);
		objectsShow(dots, 2);
		arcMap(&canvas, &hw.characters, 64, 32, 0, 0, false, false, text);
		objectsShow(dots, 3);
	}
	arcCanvasShow(&canvas, LEFT, 0, colors);
}

// --- Loading ---

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) CPU_HERTZ * arcCpuPercent / 100, board.soundClock.hertz = SOUND_HERTZ;
	board.clock.base = board.soundClock.base = BASE_HERTZ;
	board.fmClock.hertz = CRYSTAL, board.fmClock.base = (uint64_t) BASE_HERTZ * FM_DIVIDER;
	board.voiceClock.hertz = CRYSTAL, board.voiceClock.base = (uint64_t) BASE_HERTZ * VOICE_DIVIDER * VOICE_CLOCKS;
}

static void stateLoaded(void) {
	arc68kLoaded(&board.cpu);
	arcZ80Loaded(&board.sound);
	clocksSet();
	board.clock.rest %= board.clock.base, board.soundClock.rest %= board.soundClock.base, board.fmClock.rest %= board.fmClock.base, board.voiceClock.rest %= board.voiceClock.base;
	ym3812Loaded(&board.opl);
	deniamOkiLoaded(&board.voices);
	arcStreamLoaded(&fm);
	arcStreamLoaded(&spoken);
	board.voicesAt = 0, board.waiting &= 1, board.bank &= 1, board.late &= 1;
	fmPins();
}

static void unload(void) {
	arcTilesFree(&hw.characters);
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "SYSTEM", "P1", "P2", "DSW" };
	const struct ArcMemory *const program = arcMemory("maincpu"), *const sound = arcMemory("audiocpu"), *const characters = arcMemory("chars");
	const struct ArcMemory *const objects = arcMemory("spritegfx"), *const voices = arcMemory("oki");
	memset(&hw, 0, sizeof(hw));
	hw.alone = !strcmp(arcGame.set->machine, "deniam16c");
	uint32_t const plane = characters ? characters->size / 3 * 8 : 0;
	struct ArcLayout const layout = { 8, 8, 3, plane / 64, 64, { 2 * plane, plane, 0 }, { 0, 1, 2, 3, 4, 5, 6, 7 }, { 0, 8, 16, 24, 32, 40, 48, 56 } };
	if (!program || program->size < 0x100000 || (!hw.alone && (!sound || sound->size < 0x10000)) || !characters || characters->size < 0x180000 || !objects
			|| objects->size < OBJECT_ROM || !voices || voices->size < 2 * BANK || !arcTilesLoad(&hw.characters, characters, &layout)) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	for (unsigned i = 0; i < 0x400; i++) {
		hw.pens[0][i >> 3][i & 7] = (uint16_t) i, hw.pens[1][i >> 3][i & 7] = i & 7 ? (uint16_t) i : ARC_CLEAR;
	}
	bool const later = !strcmp(arcGame.set->init, "karianx");
	hw.across = later ? 0x10D : 0x00D, hw.down = later ? 0x80 : 0;
	hw.objects = objects->data, hw.voices = voices->data, hw.voicesSize = voices->size;

	arcWordsToHost(program->data, program->size);
	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther;
	arc68kMap(&bus, 0x000000, 0x0FFFFF, program->data, NULL);
	arc68kMap(&bus, 0x400000, 0x40FFFF, board.pages, board.pages);
	arc68kMap(&bus, 0x410000, 0x410FFF, board.text, board.text);
	arc68kMap(&bus, 0x440000, 0x440FFF, NULL, board.objects);
	arc68kMap(&bus, 0x840000, 0x840FFF, NULL, board.colors);
	arc68kMap(&bus, 0xFF0000, 0xFFFFFF, board.ram, board.ram);
	memset(&soundBus, 0, sizeof(soundBus));
	soundBus.readOther = nothing, soundBus.writeOther = nowhere, soundBus.in = soundIn, soundBus.out = soundOut, soundBus.event = soundEvent;
	if (!hw.alone) {
		arcZ80Map(&soundBus, 0x0000, 0xF7FF, sound->data, NULL);
		arcZ80Map(&soundBus, 0xF800, 0xFFFF, board.soundRam, board.soundRam);
	}

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) BASE_HERTZ / TICKS_FRAME;
	arcOutput.soundRate = (double) CRYSTAL / FM_DIVIDER / YM3812_SAMPLE;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { (uint8_t*) board.ram, sizeof(board.ram), 0xFF0000 };
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.pages, sizeof(board.pages), 0x400000 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) board.text, sizeof(board.text), 0x410000 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) board.objects, 0x800, 0x440000 };
	arcWatched[4] = (struct ArcWork) { (uint8_t*) board.colors, sizeof(board.colors), 0x840000 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&fm);
	arcStreamPart(&spoken);
	return true;
}

// --- Running ---

static void power(void) {
	double const mix = (double) CRYSTAL / FM_DIVIDER / YM3812_SAMPLE;
	memset(&board, 0, sizeof(board));
	clocksSet();
	arcZ80Power(&board.sound);
	board.sound.held = hw.alone;
	ym3812Power(&board.opl);
	deniamOkiPower(&board.voices, true);
	arcStreamSet(&fm, mix, mix, 0.60);
	arcStreamSet(&spoken, (double) CRYSTAL / VOICE_DIVIDER / VOICE_CLOCKS, mix, 1.0 * 16);
	fmPins();
	arc68kPower(&board.cpu, &bus);
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

// From one blank's start to the next
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	clocksSet();
	if (!board.late) {
		arc68kIrq(&board.cpu, 4);
	}
	board.late = 0;
	arc68kRun(&board.cpu, &bus, arcCycles(&board.clock, TICKS_FRAME));
	show();
	if (!hw.alone) {
		soundTo(TICKS_FRAME);
	}
	fmTo(TICKS_FRAME);
	voicesTo(TICKS_FRAME);
	unsigned const n = fm.count - 1;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&fm, sums, n);
	arcStreamMix(&spoken, sums, n);
	arcSoundFinish(sums, n);
	arc68kFrame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
	int64_t const passed = arcClockFrame(&board.soundClock, TICKS_FRAME);
	if (!hw.alone) {
		arcZ80Frame(&board.sound, passed);
	}
	ym3812Frame(&board.opl, arcClockFrame(&board.fmClock, TICKS_FRAME));
	board.voicesAt -= arcClockFrame(&board.voiceClock, TICKS_FRAME);
}

static void mode(void) {
}

const struct ArcBoard deniamBoard = { "Deniam's boards", load, unload, power, frame, mode };
