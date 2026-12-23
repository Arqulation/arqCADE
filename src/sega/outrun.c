/* Copyright (c) Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's sega/segaorun.cpp (BSD-3-Clause). */

// The board of Out Run, and of Super Hang-On: System 16B's mapper and layers with a second 68000 for the road, the chip that
// draws it, and a Z80 with a YM2151 and a 16-voice sample player. Out Run's has sprites that grow; the other's are System 16B's.
// Time is counted in dots. The two 68000s take turns, at most half a line long.

#include "outrun.h"
#include "s16cipher.h"
#include "s16road.h"
#include "s16video.h"
#include "s5195.h"
#include "scaler.h"
#include "segapcm.h"

#include "../adc0804.h"
#include "../ppi.h"

#include "opm.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define OPM_NAME(x) outrunOpm##x
#include "opm.inc"

enum {
	DOT_HERTZ = 25174800 / 4, TICKS_LINE = 400, LINES = 262, TICKS_FRAME = TICKS_LINE * LINES, LINE_BLANK = S16_HEIGHT, LINE_LATCH = 261,
	MAIN_HERTZ = 10000000, Z80_HERTZ = 4000000, OPM_HERTZ = 4000000, PCM_HERTZ = 4000000,
	COLORS = 0x1000, SPRITE_WORDS = 0x800, MOTOR_TICKS = DOT_HERTZ / 100, MOTOR_LEFT = 0x2000, MOTOR_RIGHT = 0xE000,
};
enum Kind { AREA_ROM, AREA_RAM, AREA_SPRITES, AREA_TILES, AREA_TEXT, AREA_COLORS, AREA_IO, AREA_CONTROL, AREA_ROAD, AREA_SUB_RAM, AREA_SUB_ROM };

static struct {
	bool hangon;                // Super Hang-On's
	const uint8_t* program;
	uint32_t programSize;
	const uint8_t* subProgram;
	uint32_t subSize;
	struct S5195Board map;
	struct S16Rom graphics;
	struct ScalerRom scaler;
	struct S16RoadRom road;
	struct SegaPcmRom pcm;
	uint8_t* samples;           // with nothing where its ROMs end, up to a power of two
	const uint32_t* in[4];
	const uint32_t* lever[8];   // NULL for an input with nothing on it
	bool subReset;              // the 68000's RESET line has gone low
	unsigned drawn;             // lines of this picture made so far
	bool sprites;               // and its sprites, as their RAM is now
	uint16_t picture[S16_WIDTH * S16_HEIGHT];
	ScalerDots dots;
} hw;

static struct {
	uint16_t ram[0x4000], subRam[0x4000], color[COLORS];
	uint16_t sprite[SPRITE_WORDS];  // the half that is drawn on Out Run
	uint8_t soundRam[0x800];
	struct S5195 chip;
	struct S16Key key;
	struct ArcPpi ppi;
	struct S16Video video;
	struct S16Road road;
	struct SegaPcm pcm;
	struct Adc0804 adc;
	uint8_t lever;              // which input the converter is on
	uint8_t waiting;            // the 68000's byte for the Z80 hasn't been read: its NMI line is held
	uint8_t blank, line;        // the interrupts asked for: the picture's end, and three lines in it
	uint8_t quiet;
	uint8_t late;               // power came on 38 lines after the blank's start, as MAME has it
	uint8_t spare[2];
	int32_t motorAt, motorStep; // the cabinet's place, and how fast it is made to turn
	int64_t motorNext;
	int64_t opmAt, pcmAt;       // how far each has run, in its own clocks from the frame's start
} board;

static struct Arc68k cpu, sub;
static struct Arc68kBus mainBus, subBus;
static struct ArcZ80 z80_;
static struct ArcZ80Bus soundBus;
static struct {
	struct ArcClock main, z80, opm, pcm;
} clocks;
static struct Opm opm;
static struct ArcStream streams[2];

// --- The sound side ---

static void opmTo(int64_t clock) {
	static int16_t out[2 * 1024];
	while (board.opmAt < clock) {
		int64_t const some = clock - board.opmAt < 64 * 1000 ? clock - board.opmAt : 64 * 1000;
		unsigned const n = outrunOpmRun(&opm, (uint32_t) some, out);
		for (unsigned i = 0; i < n; i++) {
			arcStreamAdd(&streams[0], out[2 * i], out[2 * i + 1]);
		}
		board.opmAt += some;
	}
}

static int64_t opmNow(void) {
	return arcCycles(&clocks.opm, arcTicks(&clocks.z80, arcZ80Now()));
}

static void pcmTo(int64_t clock) {
	unsigned const divider = segaPcmDivider(&hw.pcm);
	while (board.pcmAt + divider <= clock) {
		int32_t out[2];
		segaPcmClock(&board.pcm, &hw.pcm, out);
		arcStreamAdd(&streams[1], out[0], out[1]);
		board.pcmAt += divider;
	}
}

static void pcmSync(void) {
	pcmTo(arcCycles(&clocks.pcm, arcTicks(&clocks.z80, arcZ80Now())));
}

static uint8_t soundRead(uint16_t address) {
	if (address >= 0xF000 && address < 0xF800) {
		pcmSync();
		return board.pcm.ram[address & 0xFF];
	}
	return 0xFF;
}

static void soundWrite(uint16_t address, uint8_t data) {
	if (address >= 0xF000 && address < 0xF800) {
		pcmSync();
		board.pcm.ram[address & 0xFF] = data;
	}
}

static uint8_t soundIn(uint16_t port) {
	if (!(port & 0xC0)) {
		int64_t const now = opmNow();
		return port & 1 ? outrunOpmStatus(&opm, (uint32_t) (now > board.opmAt ? now - board.opmAt : 0)) : 0xFF;
	}
	if ((port & 0xC0) == 0x40) {
		board.waiting = 0;
		return board.chip.toSound;
	}
	return 0xFF;
}

static void soundOut(uint16_t port, uint8_t data) {
	if (!(port & 0xC0)) {
		if (port & 1) {
			opmTo(opmNow());
			outrunOpmWrite(&opm, data);
		} else {
			outrunOpmAddress(&opm, data);
		}
	}
}

static uint64_t nowTicks(void) {  // while the first 68000 runs
	return arcTicks(&clocks.main, arc68kNow());
}

static void soundSync(void) {
	arcZ80Run(&z80_, &soundBus, arcCycles(&clocks.z80, nowTicks()));
}

static void soundByte(uint8_t data) {
	soundSync();
	board.chip.toSound = data;
	z80_.nmi |= !board.waiting;
	board.waiting = 1;
}

static void soundHeld(bool held) {
	if (held != z80_.held) {
		soundSync();
		if (held) {
			z80_.held = 1;
		} else {
			arcZ80Reset(&z80_);
			z80_.held = 0;
		}
	}
}

// --- The picture ---

static void makeSprites(void) {
	if (hw.hangon) {
		s16Sprites(&board.video, &hw.graphics);
	} else {
		scalerChip(board.sprite, SPRITE_WORDS, &hw.scaler, 0, hw.dots);
	}
	hw.sprites = true;
}

static void drawLine(unsigned y, uint16_t* o) {
	uint8_t over[S16_WIDTH] = { 0 };
	memset(o, 0, S16_WIDTH * sizeof(*o));
	s16RoadLine(&board.road, &hw.road, y, false, o);
	s16Layer(&board.video, &hw.graphics, 1, y, false, o, over);
	s16Layer(&board.video, &hw.graphics, 0, y, false, o, over);
	s16RoadLine(&board.road, &hw.road, y, true, o);
	s16Text(&board.video, &hw.graphics, y, hw.hangon ? 8 : 4, o, over);
	if (hw.hangon) {
		const uint16_t* const dots = s16Dots(y);
		for (unsigned x = 0; x < S16_WIDTH; x++) {
			uint16_t const dot = dots[x];
			if (dot != 0xFFFF && 1u << (dot >> 10 & 3) > over[x]) {
				o[x] = (dot & 0x3F0) == 0x3F0 ? o[x] + COLORS : 0x400 | (dot & 0x3FF);
			}
		}
	} else {
		for (unsigned x = 0; x < S16_WIDTH; x++) {
			uint16_t const dot = hw.dots[y][x];
			if (dot != SCALER_NONE && 1u << (dot >> 12 & 3) > over[x]) {
				o[x] = (dot & 0x400F) == 0x400A ? o[x] + COLORS : 0x800 | (dot & 0x7FF);
			}
		}
	}
}

static void drawTo(unsigned line) {
	line = line > S16_HEIGHT ? S16_HEIGHT : line;
	if (line > hw.drawn && board.video.shown && !hw.sprites) {
		makeSprites();
	}
	for (; hw.drawn < line; hw.drawn++) {
		uint16_t* const o = hw.picture + hw.drawn * S16_WIDTH;
		if (board.video.shown) {
			drawLine(hw.drawn, o);
		} else {
			memset(o, 0xFF, S16_WIDTH * sizeof(*o));
		}
	}
}

// Something the picture depends on is about to change: what the beam has passed is as it was.
static void drawNow(void) {
	uint64_t const line = nowTicks() / TICKS_LINE;  // from the blank's start
	if (line >= LINES - LINE_BLANK) {
		drawTo((unsigned) line - (LINES - LINE_BLANK) + 1);
	}
}

static void drawColors(void) {
	static uint32_t rgb[2 * COLORS];
	s16Colors(board.color, COLORS, rgb);
	for (unsigned i = 0; i < S16_WIDTH * S16_HEIGHT; i++) {
		arcPicture[i] = hw.picture[i] == 0xFFFF ? 0 : rgb[hw.picture[i] & (2 * COLORS - 1)];
	}
}

// --- Controls ---

static uint8_t leverPlace(void) {
	const uint32_t* const from = hw.lever[board.lever & 7];
	return !hw.hangon && (board.lever & 7) == 3 ? (uint8_t) (board.motorAt >> 8) : from ? (uint8_t) *from : 0x10;
}

static void leverSync(void) {
	adc0804To(&board.adc, (int64_t) nowTicks(), leverPlace());
}

static void leverChoose(uint8_t which) {
	leverSync();
	board.lever = which;
}

static void motorTo(int64_t ticks) {
	for (; board.motorNext <= ticks; board.motorNext += MOTOR_TICKS) {
		int32_t const at = board.motorAt + 100 * board.motorStep;
		board.motorAt = at < MOTOR_LEFT ? MOTOR_LEFT : at > MOTOR_RIGHT ? MOTOR_RIGHT : at;
	}
}

// Port A: bit 6 is the converter's /INTR, 5 to 3 low where the cabinet is at its left end, its middle or its right end (MAME's
// guess at a cabinet that turns).
static uint8_t portA(void) {
	leverSync();
	motorTo((int64_t) nowTicks());
	int const at = board.motorAt >> 8 & 0xFF;
	unsigned const where = at <= 0x22 ? 0x20 : at >= 0x7E && at <= 0x82 ? 0x10 : at >= 0xDE ? 0x08 : 0;
	return (uint8_t) (0xFF ^ where ^ (board.adc.ready ? 0 : 0x40));
}

// Port B's low bits turn the cabinet. Port C: bit 5 lights the screen, 4 to 2 choose the converter's input, 0 low holds the sound
// processor in reset; the others go to the sprites and the mixing, and aren't understood.
static void ppiPins(void) {
	uint8_t const turn = arcPpiPins(&board.ppi, 1, 0) & 15, control = arcPpiPins(&board.ppi, 2, 0);
	motorTo((int64_t) nowTicks());
	board.motorStep = turn ? 8 - turn : board.motorStep;
	if (board.video.shown != (control >> 5 & 1)) {
		drawNow();
		board.video.shown = control >> 5 & 1;
	}
	leverChoose(control >> 2 & 7);
	soundHeld(!(control & 1));
}

static uint16_t portRead(uint32_t at) {
	if (hw.hangon) {
		switch (at & 0x303E) {
		case 0x1000: case 0x1002: case 0x1004: case 0x1006:
			return (uint16_t) *hw.in[at >> 1 & 3];
		case 0x3020:
			leverSync();
			return adc0804Read(&board.adc);
		default:
			return cpu.bus;
		}
	}
	switch (at & 0x70) {
	case 0x00:
		return arcPpiRead(&board.ppi, at >> 1 & 3, (at >> 1 & 3) == 0 ? portA() : 0);
	case 0x10:
		return (uint16_t) *hw.in[at >> 1 & 3];
	case 0x30:
		leverSync();
		return adc0804Read(&board.adc);
	case 0x60:
		return 0xFFFF;
	default:
		return cpu.bus;
	}
}

static void portWrite(uint32_t at, uint16_t data, uint16_t mask) {
	bool const low = mask & 0xFF;
	unsigned const place = hw.hangon ? at & 0x303E : at & 0x70;
	if (place == (hw.hangon ? 0x3020 : 0x30)) {
		leverSync();
		adc0804Start(&board.adc, (int64_t) nowTicks(), ADC0804_CLOCKS * 6);
	} else if (hw.hangon && low && place == 0) {  // bits 7 and 6 the converter's input, 5 lights the screen, 3 shakes the bar, 2 is a lamp
		leverChoose(data >> 6 & 3);
		if (board.video.shown != (data >> 5 & 1)) {
			drawNow();
			board.video.shown = data >> 5 & 1;
		}
	} else if (hw.hangon && low && place == 0x20) {
		soundHeld(!(data & 1));
	} else if (!hw.hangon && low && place == 0) {
		arcPpiWrite(&board.ppi, at >> 1 & 3, (uint8_t) data);
		ppiPins();
	} else if (!hw.hangon && low && place == 0x20) {  // bit 7 low is silence, 5 shakes the wheel, 2 and 1 are lamps
		board.quiet = !(data & 0x80);
	} else if (!hw.hangon && place == 0x70) {  // the sprites' two halves change places
		for (unsigned i = 0; i < SPRITE_WORDS; i++) {
			uint16_t const t = board.video.sprite[i];
			board.video.sprite[i] = board.sprite[i], board.sprite[i] = t;
		}
		board.video.sprite[0] = 0xFFFF;  // (MAME's, for a game that never ends its list)
		hw.sprites = false;
	}
}

static uint16_t mainRead(const struct S5195Area* a, uint32_t at, uint16_t mask) {
	(void) mask;
	switch (a->kind) {
	case AREA_SPRITES:
		return board.video.sprite[at >> 1];
	case AREA_IO:
		return portRead(at);
	case AREA_CONTROL:
		s16RoadSwap(&board.road);
		return 0xFFFF;
	default:
		return cpu.bus;
	}
}

static void roadControl(uint16_t data, uint16_t mask) {
	if (mask & 0xFF) {
		board.road.control = data & 3;
	}
}

static void mainWrite(const struct S5195Area* a, uint32_t at, uint16_t data, uint16_t mask) {
	switch (a->kind) {
	case AREA_SPRITES:
		s5195Put(&board.video.sprite[at >> 1], data, mask);
		hw.sprites = false;
		break;
	case AREA_TEXT:
		if (at >= 0xE80) {  // the layers' places and pages
			drawNow();
		}
		s5195Put(&board.video.text[at >> 1], data, mask);
		break;
	case AREA_IO:
		portWrite(at, data, mask);
		break;
	case AREA_CONTROL:
		roadControl(data, mask);
		break;
	default:
		break;
	}
}

// --- The second 68000 ---

static uint16_t subRead(uint32_t address, uint16_t mask) {
	(void) mask;
	if ((address & 0xF0000) == 0x90000) {
		s16RoadSwap(&board.road);
	}
	return 0xFFFF;
}

static void subWrite(uint32_t address, uint16_t data, uint16_t mask) {
	if ((address & 0xF0000) == 0x90000) {
		roadControl(data, mask);
	}
}

static void subMap(void) {
	for (uint32_t base = 0; base < 0x1000000; base += 0x100000) {
		arc68kMap(&subBus, base, base + hw.subSize - 1, hw.subProgram, NULL);
		for (uint32_t at = 0x60000; at < 0x80000; at += 0x8000) {
			arc68kMap(&subBus, base + at, base + at + 0x7FFF, board.subRam, board.subRam);
		}
		for (uint32_t at = 0x80000; at < 0x90000; at += 0x1000) {
			arc68kMap(&subBus, base + at, base + at + 0xFFF, board.road.ram, board.road.ram);
		}
	}
}

static void resetLine(void) {
	hw.subReset = true;
	arc68kStop();
}

static void interrupts(void) {
	int const level = board.blank ? board.line ? 6 : 4 : board.line ? 2 : 0;
	board.chip.irq = (uint8_t) level;
	arc68kIrq(&cpu, level);
	arc68kIrq(&sub, board.blank ? 4 : 0);
}

static void runTo(uint64_t ticks) {
	int64_t const until = arcCycles(&clocks.main, ticks);
	while (cpu.clock < until) {
		arc68kRun(&cpu, &mainBus, until);
		if (hw.subReset) {
			hw.subReset = false;
			sub.clock = sub.clock > cpu.clock ? sub.clock : cpu.clock;
			arc68kReset(&sub, &subBus);
		}
	}
	arc68kRun(&sub, &subBus, until);
}

// --- Loading ---

static void clocksSet(void) {
	clocks.main.hertz = (uint64_t) MAIN_HERTZ * arcCpuPercent / 100, clocks.z80.hertz = Z80_HERTZ;
	clocks.opm.hertz = OPM_HERTZ, clocks.pcm.hertz = PCM_HERTZ;
	struct ArcClock* const all = &clocks.main;
	for (unsigned i = 0; i < sizeof(clocks) / sizeof(*all); i++) {
		all[i].base = DOT_HERTZ;
		all[i].rest %= DOT_HERTZ;
	}
}

static void stateLoaded(void) {
	arc68kLoaded(&cpu);
	arc68kLoaded(&sub);
	arcZ80Loaded(&z80_);
	outrunOpmLoaded(&opm);
	arcStreamLoaded(&streams[0]);
	arcStreamLoaded(&streams[1]);
	s16VideoLoaded(&board.video);
	board.opmAt = board.opmAt < -100000 || board.opmAt > 100000 ? 0 : board.opmAt;
	board.pcmAt = board.pcmAt < -100000 || board.pcmAt > 100000 ? 0 : board.pcmAt;
	board.motorNext = board.motorNext < 0 || board.motorNext > MOTOR_TICKS ? 0 : board.motorNext;
	board.motorAt = board.motorAt < MOTOR_LEFT || board.motorAt > MOTOR_RIGHT ? 0x8000 : board.motorAt;
	board.motorStep = board.motorStep < -7 || board.motorStep > 7 ? 0 : board.motorStep;
	board.blank = board.blank != 0, board.line = board.line != 0;
	clocksSet();
	s5195Map();
	interrupts();
}

static void areas(void) {
	// (The first that fits is what answers: with the regions as short as they are at first, a ROM and not the RAM above it.)
	static const struct S5195Area places[] = {
		{ .region = 0, .kind = AREA_ROM, .size = 0x40000, .half = 0x40000 }, { .region = 0, .kind = AREA_ROM, .size = 0x20000, .half = 0x60000, .at = 0x40000 },
		{ .region = 0, .kind = AREA_RAM, .size = 0x8000, .half = 0x60000, .at = 0x60000 },
		{ .region = 1, .kind = AREA_TEXT, .size = 0x1000, .half = 0x10000, .at = 0x10000 }, { .region = 1, .kind = AREA_TILES, .size = 0x10000, .half = 0x10000 },
		{ .region = 2, .kind = AREA_COLORS, .size = 0x2000 }, { .region = 3, .kind = AREA_SPRITES, .size = 0x1000 },
		{ .region = 4, .kind = AREA_IO, .size = 0x10000, .half = 0xF0000, .at = 0x90000 },
		{ .region = 5, .kind = AREA_SUB_ROM, .size = 0x40000, .half = 0xC0000 }, { .region = 5, .kind = AREA_SUB_ROM, .size = 0x20000, .half = 0xE0000, .at = 0x40000 },
		{ .region = 5, .kind = AREA_SUB_RAM, .size = 0x8000, .half = 0xE0000, .at = 0x60000 },
		{ .region = 5, .kind = AREA_ROAD, .size = 0x1000, .half = 0xF0000, .at = 0x80000 },
		{ .region = 5, .kind = AREA_CONTROL, .size = 0x10000, .half = 0xF0000, .at = 0x90000 },
	};
	for (unsigned i = 0; i < sizeof(places) / sizeof(places[0]); i++) {
		struct S5195Area* const a = &hw.map.areas[i];
		*a = places[i];
		a->there = UINT32_MAX;
		switch (a->kind) {
		case AREA_ROM: a->read = hw.program + a->at, a->there = hw.programSize > a->at ? hw.programSize - a->at : 0; break;
		case AREA_RAM: a->read = a->write = (uint8_t*) board.ram; break;
		case AREA_TILES: a->read = a->write = (uint8_t*) board.video.tile; break;
		case AREA_TEXT: a->read = (const uint8_t*) board.video.text; break;
		case AREA_COLORS: a->read = a->write = (uint8_t*) board.color; break;
		case AREA_SPRITES: a->read = (const uint8_t*) board.video.sprite, a->write = hw.hangon ? NULL : (uint8_t*) board.video.sprite; break;
		case AREA_ROAD: a->read = a->write = (uint8_t*) board.road.ram; break;
		case AREA_SUB_RAM: a->read = a->write = (uint8_t*) board.subRam; break;
		case AREA_SUB_ROM: a->read = hw.subProgram + a->at, a->there = hw.subSize > a->at ? hw.subSize - a->at : 0; break;
		default: break;
		}
	}
}

// A copied board whose ROMs have some of their lines changed over
static void uncross(struct ArcMemory* program, struct ArcMemory* second, struct ArcMemory* road, struct ArcMemory* sound) {
	uint16_t* word = (uint16_t*) (void*) program->data;
	for (size_t i = 0; i < program->size / 2; i++) {
		unsigned const w = word[i];
		word[i] = (uint16_t) ((w & 0xE73F) | (w & 0x0800) << 1 | (w & 0x1000) >> 1 | (w & 0x40) << 1 | (w & 0x80) >> 1);
	}
	word = (uint16_t*) (void*) second->data;
	for (size_t i = 0; i < second->size / 2; i++) {
		unsigned const w = word[i];
		word[i] = (uint16_t) ((w & 0x3FF3) | (w & 0x4000) << 1 | (w & 0x8000) >> 1 | (w & 4) << 1 | (w & 8) >> 1);
	}
	for (size_t i = 0; i < road->size; i++) {
		unsigned const b = road->data[i];
		road->data[i] = (uint8_t) (i < road->size / 2 ? (b & 0x3F) | (b & 0x40) << 1 | (b & 0x80) >> 1 : (b & 0x9F) | (b & 0x20) << 1 | (b & 0x40) >> 1);
	}
	for (size_t i = 0; i < sound->size; i++) {
		unsigned const b = sound->data[i];
		sound->data[i] = (uint8_t) ((b & 0x9F) | (b & 0x20) << 1 | (b & 0x40) >> 1);
	}
}

static bool load(char* problem, size_t size) {
	const struct ArcSet* const set = arcGame.set;
	struct ArcMemory* const program = arcMemory("maincpu");
	struct ArcMemory* const second = arcMemory("subcpu");
	struct ArcMemory* const tiles = arcMemory("gfx1");
	struct ArcMemory* const sprites = arcMemory("sprites");
	struct ArcMemory* const road = arcMemory("segaic16road");
	struct ArcMemory* const sound = arcMemory("soundcpu");
	struct ArcMemory* const pcm = arcMemory("pcm");
	memset(&hw, 0, sizeof(hw));
	static const struct {
		const char* machine;
		uint8_t cipher;
	} machines[] = {
		{ "outrun", S16_PLAIN }, { "outrundx", S16_PLAIN }, { "outrun_fd1094", S16_FD1094 }, { "outrun_fd1089a", S16_FD1089A },
		{ "shangon", S16_PLAIN }, { "shangon_fd1089b", S16_FD1089B },
	};
	int cipher = -1;
	for (size_t i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		cipher = !strcmp(set->machine, machines[i].machine) ? machines[i].cipher : cipher;
	}
	bool const crossed = !strcmp(set->init, "outrunb");
	hw.hangon = !strcmp(set->init, "shangon");
	if (cipher < 0 || (!crossed && !hw.hangon && strcmp(set->init, "outrun"))) {
		snprintf(problem, size, "arqCADE can't run this set yet (%s, %s)", set->machine, set->init);
		return false;
	}
	if (!program || !second || !tiles || !sprites || !road || !sound || !pcm || !pcm->size || sound->size < 0xF000 || second->size < 0x1000) {
		snprintf(problem, size, "arqCADE has no board for this set");
		return false;
	}
	arcWordsToHost(program->data, program->size);
	arcWordsToHost(second->data, second->size);
	if (crossed) {
		uncross(program, second, road, sound);
	}
	uint32_t whole = 0x1000;
	for (; whole < pcm->size; whole *= 2) {
	}
	hw.samples = calloc(1, whole);
	if (!hw.samples || !s16Tiles(&hw.graphics, tiles->data, (uint32_t) tiles->size) || !s16RoadLoad(&hw.road, S16_ROAD_CHIP, road->data, (uint32_t) road->size)) {
		snprintf(problem, size, "There isn't enough memory");
		return false;
	}
	memcpy(hw.samples, pcm->data, pcm->size);
	hw.pcm = (struct SegaPcmRom) { .data = hw.samples, .mask = whole - 1, .voices = 16, .bankShift = 12, .bankMask = 0x70 };
	hw.program = program->data, hw.programSize = (uint32_t) program->size;
	hw.subProgram = second->data, hw.subSize = second->size < 0x60000 ? (uint32_t) second->size : 0x60000;
	hw.graphics.bankShift = 12, hw.graphics.shortCodes = hw.hangon;
	hw.graphics.spriteWords = SPRITE_WORDS, hw.graphics.spriteLeft = -184;
	if (hw.hangon) {
		arcWordsToHost(sprites->data, sprites->size);
		hw.graphics.sprites = (const uint16_t*) (const void*) sprites->data, hw.graphics.spriteBanks = (uint32_t) (sprites->size / 0x20000);
		hw.road.colors = 0x7F6, hw.road.ground = 0x7C0, hw.road.sky = 0x7C0;
	} else {
		hw.scaler = (struct ScalerRom) { sprites->data, (uint32_t) (sprites->size / 0x40000), NULL };
		hw.road.colors = 0x400, hw.road.ground = 0x420, hw.road.sky = 0x780;
	}
	memset(&mainBus, 0, sizeof(mainBus));
	hw.map.chip = &board.chip, hw.map.cpu = &cpu, hw.map.bus = &mainBus;
	hw.map.read = mainRead, hw.map.write = mainWrite, hw.map.sound = soundByte;
	s5195Load(&hw.map);
	mainBus.acknowledge = NULL;  // (these interrupts are held for a line, taken or not)
	mainBus.resets = resetLine;
	if (!s16CipherLoad((enum S16Cipher) cipher, program, &mainBus, &board.key, problem, size)) {
		return false;
	}
	memset(&subBus, 0, sizeof(subBus));
	subBus.readOther = subRead, subBus.writeOther = subWrite;
	areas();
	subMap();
	static const char* const in[4] = { "SERVICE", "UNKNOWN", "COINAGE", "DSW" };
	for (unsigned i = 0; i < 4; i++) {
		hw.in[i] = arcPort(in[i]);
	}
	for (unsigned i = 0; i < 8; i++) {
		char tag[8];
		snprintf(tag, sizeof(tag), "ADC.%u", i);
		hw.lever[i] = arcPort(tag) != arcPort("") ? arcPort(tag) : NULL;
	}

	memset(&soundBus, 0, sizeof(soundBus));
	soundBus.readOther = soundRead, soundBus.writeOther = soundWrite, soundBus.in = soundIn, soundBus.out = soundOut;
	arcZ80Map(&soundBus, 0, 0xEFFF, sound->data, NULL);
	arcZ80Map(&soundBus, 0xF800, 0xFFFF, board.soundRam, board.soundRam);

	arcOutput.width = S16_WIDTH, arcOutput.height = S16_HEIGHT;
	arcOutput.frameRate = (double) DOT_HERTZ / TICKS_FRAME;
	arcOutput.soundRate = OPM_HERTZ / 64.0;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = (struct ArcWork) { (uint8_t*) board.ram, sizeof(board.ram), 0x500000 };
	arcWatched[0] = arcWork;
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.video.tile, sizeof(board.video.tile), 0x300000 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) board.video.text, sizeof(board.video.text), 0x400000 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) board.color, sizeof(board.color), 0x200000 };
	arcWatched[4] = (struct ArcWork) { (uint8_t*) board.video.sprite, sizeof(board.video.sprite), 0x100000 };
	arcKept = (struct ArcKept) { (uint8_t*) board.ram, sizeof(board.ram) };  // (its battery holds the work RAM)
	arcStatePart(&board, sizeof(board), NULL);
	arcStatePart(&cpu, sizeof(cpu), NULL);
	arcStatePart(&sub, sizeof(sub), NULL);
	arcStatePart(&clocks, sizeof(clocks), NULL);
	arcStatePart(&z80_, sizeof(z80_), NULL);
	arcStatePart(&opm, sizeof(opm), NULL);
	arcStreamPart(&streams[0]);
	arcStreamPart(&streams[1]);
	arcStatePart(NULL, 0, stateLoaded);
	return true;
}

static void unload(void) {
	free(hw.graphics.tiles);
	free(hw.road.dots);
	free(hw.samples);
	s16CipherFree();
	memset(&hw, 0, sizeof(hw));
}

static void power(void) {
	static uint16_t kept[sizeof(board.ram) / 2];
	memcpy(kept, board.ram, sizeof(kept));  // (what the battery held, put there before)
	memset(&board, 0, sizeof(board));
	memcpy(board.ram, kept, sizeof(kept));
	s16VideoPower(&board.video);
	for (unsigned i = 0; i < 16; i++) {
		board.video.spriteBank[i] = (uint8_t) i;
	}
	if (!strcmp(arcGame.set->init, "outrunb")) {  // (without the chip, and laid out for good)
		static const uint8_t map[16] = { 0x02, 0x00, 0x0D, 0x10, 0x00, 0x12, 0x0C, 0x13, 0x08, 0x14, 0x0F, 0x20 };
		memcpy(board.chip.map + 0x10, map, sizeof(map));
	}
	memset(&clocks, 0, sizeof(clocks));
	clocksSet();
	arcPpiReset(&board.ppi);
	segaPcmPower(&board.pcm);
	outrunOpmPower(&opm);
	outrunOpmReset(&opm);
	arcStreamSet(&streams[0], arcOutput.soundRate, arcOutput.soundRate, 0.30);
	arcStreamSet(&streams[1], (double) PCM_HERTZ / segaPcmDivider(&hw.pcm), arcOutput.soundRate, 0.70);
	board.motorAt = 0x8000, board.motorNext = MOTOR_TICKS;
	arcZ80Power(&z80_);
	z80_.vector = 0xFF;
	z80_.event = INT64_MAX;
	s5195Map();
	s16CipherReset();
	arc68kPower(&sub, &subBus);
	arc68kPower(&cpu, &mainBus);
	hw.subReset = false;
	interrupts();
	if (arcMameLike) {
		uint64_t const ticks = (LINES - LINE_BLANK) * TICKS_LINE;
		board.late = 1;
		cpu.clock = sub.clock = arcCycles(&clocks.main, ticks), z80_.clock = arcCycles(&clocks.z80, ticks);
	}
}

// From one blank's start to the next
static void frame(void) {
	clocks.main.hertz = (uint64_t) MAIN_HERTZ * arcCpuPercent / 100;
	hw.drawn = 0, hw.sprites = false;
	board.blank = 0;
	interrupts();
	for (unsigned i = 0; i < LINES; i++) {
		uint64_t const start = (uint64_t) i * TICKS_LINE;
		unsigned const line = (LINE_BLANK + i) % LINES;
		if (line == LINE_LATCH) {
			s16VideoLatch(&board.video);
		}
		if (line == LINE_BLANK - 1) {
			board.blank = 1;
			interrupts();
		}
		runTo(start + TICKS_LINE / 2);
		runTo(start + S16_WIDTH);
		if ((line == 65 || line == 129 || line == 193) && !board.late) {
			board.line = 1;
			interrupts();
		}
		runTo(start + TICKS_LINE);
		if (board.line) {
			board.line = 0;
			interrupts();
		}
		arcZ80Run(&z80_, &soundBus, arcCycles(&clocks.z80, start + TICKS_LINE));
	}
#ifdef ARC_PROBE
	static int probe;
	if (probe++ < 40 || probe % 100 == 0) {
		fprintf(stderr, "%d: main pc %06X sr %d%d stop %d halt %d irq %d a7 %06X | sub pc %06X i %d stop %d halt %d a7 %06X | z80 held %d | ppi %02X %02X %02X %02X shown %d | map", probe, cpu.cpu.r.pc, cpu.cpu.r.s, cpu.cpu.r.i, cpu.cpu.r.stop, cpu.cpu.r.halt, cpu.irq, cpu.cpu.r.a[7],
			sub.cpu.r.pc, sub.cpu.r.i, sub.cpu.r.stop, sub.cpu.r.halt, sub.cpu.r.a[7], z80_.held, board.ppi.control, board.ppi.latch[0], board.ppi.latch[1], board.ppi.latch[2], board.video.shown);
		for (unsigned i = 0; i < 32; i++) {
			fprintf(stderr, " %02X", board.chip.map[i]);
		}
		fprintf(stderr, "\n");
	}
#endif
	board.late = 0;
	motorTo(TICKS_FRAME - 1);
	board.motorNext -= TICKS_FRAME;
	adc0804To(&board.adc, TICKS_FRAME, leverPlace());
	board.adc.done -= board.adc.busy ? TICKS_FRAME : board.adc.done;
	drawTo(S16_HEIGHT);
	drawColors();

	static int32_t sums[2 * ARC_SOUND_MAX];
	opmTo(arcCycles(&clocks.opm, TICKS_FRAME));
	pcmTo(arcCycles(&clocks.pcm, TICKS_FRAME));
	unsigned const n = streams[0].count - 1;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&streams[0], sums, n);
	arcStreamMix(&streams[1], sums, n);
	if (board.quiet) {
		memset(sums, 0, 2 * n * sizeof(sums[0]));
	}
	arcSoundFinish(sums, n);
	arcZ80Frame(&z80_, arcClockFrame(&clocks.z80, TICKS_FRAME));
	board.opmAt -= arcClockFrame(&clocks.opm, TICKS_FRAME);
	board.pcmAt -= arcClockFrame(&clocks.pcm, TICKS_FRAME);
	int64_t const cycles = arcClockFrame(&clocks.main, TICKS_FRAME);
	arc68kFrame(&cpu, cycles);
	arc68kFrame(&sub, cycles);
}

static void mode(void) {
}

const struct ArcBoard outrunBoard = { "Sega Out Run", load, unload, power, frame, mode };
