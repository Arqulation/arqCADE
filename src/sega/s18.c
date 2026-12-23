/* Copyright (c) Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's sega/segas18.cpp and segas18_v.cpp (BSD-3-Clause). */

// Sega's System 18: System 16B's 68000 and mapper, with the Mega Drive's picture chip among its layers and a Z80 that has
// two YM3438s and an RF5C68. Time is counted in 25ths of a dot: the picture rate was measured on a board.

#include "s18.h"
#include "s16video.h"
#include "s5195.h"
#include "s5296.h"
#include "vdp5313.h"

#include "../cpu8051.h"
#include "../ppi.h"
#include "../rf5c68.h"
#include "s16cipher.h"

#include "opn.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define OPN_NAME(x) s18Opn##x
#define OPN_YM3438 1
#include "opn.inc"

enum {
	LINES = 262, TICKS_LINE = 342 * 25, TICKS_FRAME = TICKS_LINE * LINES, LINE_BLANK = S16_HEIGHT, LINE_LATCH = 261,
	TICK_HERTZ = 128200923,  // 57.23 pictures a second
	MAIN_HERTZ = 10000000, MCU_HERTZ = 8000000, Z80_HERTZ = 8000000, PCM_HERTZ = 10000000,
	OPN_STEP = 144, OPN_BUSY = 192,  // in the Z80's clocks, which are the YM3438s' too
	RAM_SIZE = 0x4000,
};

// The ROM boards, by Sega's numbers
enum RomBoard { ROMS_SHADOW, ROMS_5874, ROMS_5987, ROMS_7525 };
enum Extra { EXTRA_NONE, EXTRA_FOUR, EXTRA_GUNS, EXTRA_TRACKS };
enum Kind { AREA_ROM, AREA_ROM_BANKS, AREA_RAM, AREA_SPRITES, AREA_TILES, AREA_TEXT, AREA_COLORS, AREA_IO, AREA_VDP };

static struct {
	enum RomBoard roms;
	enum Extra extra;
	const uint8_t* program;
	uint32_t programSize;
	const uint8_t* soundRom;
	uint32_t soundSize;
	uint32_t spriteBanks;       // of 256 KiB, as the 5987 counts them
	struct S16Rom graphics;
	struct S5195Board map;
	const uint32_t* io[8];      // what is on the I/O chip's ports
	const uint32_t* more[6];    // a game's own controls
	bool vblankIrq;             // the blank interrupts the 68000 (the controller does where there is one)
	bool mcuTime;               // the controller is what runs now
	const uint8_t* mcuRom;
	unsigned drawn;             // lines of this picture made so far
	bool sprites;               // and its sprites, as their RAM is now
	uint16_t picture[S16_WIDTH * S16_HEIGHT];
} hw;

static struct {
	uint16_t ram[RAM_SIZE / 2];
	uint8_t soundRam[0x2000];
	struct S5195 chip;          // the mapper
	struct S16Key key;
	uint8_t waiting;            // the 68000's byte for the Z80 hasn't been read: its NMI line is held
	uint8_t soundBank;
	struct S5296 io;
	uint8_t mixing;             // where the other chip's picture goes among the layers
	uint8_t converter;          // what is left to read of a gun's place (an MSM6253)
	uint8_t thirdGun;           // whose places the converter's last two inputs have
	uint8_t late;               // power came on 38 lines after the blank's start, as MAME has it
	uint8_t spare[1];
	uint16_t start[6];          // where the trackballs were when their counters were cleared
	struct ArcPpi ppi;
	struct S16Video video;
	struct Vdp5313 vdp;
	struct Rf5c68 pcm;
	int64_t opnAt, pcmAt;       // how far each has run, in its own clocks from the frame's start
	int64_t busy[2];            // until when each YM3438 takes nothing more
} board;

static struct Arc68k cpu;
static struct Arc8051 mcu;
static struct Arc68kBus mainBus;
static struct ArcZ80 z80_;
static struct ArcZ80Bus soundBus;
static struct {
	struct ArcClock main, z80, pcm, mcu;
} clocks;
static struct Opn opn[2];
static struct ArcStream streams[2];

// --- The sound side ---

static void opnTo(int64_t clock) {
	while (board.opnAt + OPN_STEP <= clock) {
		int16_t a[2], b[2];
		s18OpnClock(&opn[0], a);
		s18OpnClock(&opn[1], b);
		int32_t const both = a[0] + a[1] + b[0] + b[1];
		arcStreamAdd(&streams[0], both, both);
		board.opnAt += OPN_STEP;
	}
	z80_.irq = (s18OpnReadStatus(&opn[0]) & 3) != 0;
}

static void pcmTo(int64_t clock) {
	while (board.pcmAt + RF5C68_DIVIDER <= clock) {
		int32_t out[2];
		rf5c68Clock(&board.pcm, out);
		arcStreamAdd(&streams[1], out[0] + out[1], out[0] + out[1]);
		board.pcmAt += RF5C68_DIVIDER;
	}
}

static int64_t pcmNow(void) {
	return arcCycles(&clocks.pcm, arcTicks(&clocks.z80, arcZ80Now()));
}

// The first sample after which a timer of the first YM3438 can ask for an interrupt, or an earlier one
static void soundPlan(void) {
	const struct Opn* const y = &opn[0];
	int64_t samples = INT64_MAX;
	if (y->timerA.enable && y->timerA.irq && !y->timerA.line) {
		samples = y->timerA.enable == y->timerA.enableLatch ? 0x400 - (y->timerA.counter & 0x3FF) : 1;
	}
	if (y->timerB.enable && y->timerB.irq && !y->timerB.line) {
		int64_t const b = y->timerB.enable == y->timerB.enableLatch ? (0x100 - y->timerB.counter) * 16 - (y->timerB.divider & 15) : 1;
		samples = b < samples ? b : samples;
	}
	z80_.event = samples == INT64_MAX ? INT64_MAX : board.opnAt + samples * OPN_STEP;
}

static void soundEvent(int64_t now) {
	opnTo(now);
	soundPlan();
	z80_.event = z80_.event <= now ? now + 1 : z80_.event;
}

static void mapSound(void) {
	uint32_t const at = board.soundBank * 0x2000u;
	arcZ80Map(&soundBus, 0xA000, 0xBFFF, at + 0x2000 <= hw.soundSize ? hw.soundRom + at : NULL, NULL);
}

static uint8_t soundRead(uint16_t address) {
	return (address & 0xE000) == 0xC000 ? rf5c68Read(&board.pcm, address & 0x1FFF) : 0xFF;
}

static void soundWrite(uint16_t address, uint8_t data) {
	if ((address & 0xE000) == 0xC000) {
		pcmTo(pcmNow());
		rf5c68Write(&board.pcm, address & 0x1FFF, data);
	}
}

static uint8_t soundIn(uint16_t port) {
	switch (port >> 4 & 15) {
	case 8: case 9: {
		unsigned const which = port >> 4 & 1;
		int64_t const now = arcZ80Now();
		opnTo(now);
		soundPlan();
		return (uint8_t) ((s18OpnReadStatus(&opn[which]) & 3) | (now < board.busy[which] ? 0x80 : 0));
	}
	case 12: case 13:
		board.waiting = 0;
		return board.chip.toSound;
	default:
		return 0xFF;
	}
}

static void soundOut(uint16_t port, uint8_t data) {
	switch (port >> 4 & 15) {
	case 8: case 9: {
		unsigned const which = port >> 4 & 1;
		int64_t const now = arcZ80Now();
		opnTo(now);
		s18OpnWrite(&opn[which], port & 3, data);
		if (port & 1) {
			board.busy[which] = now + OPN_BUSY;
		}
		z80_.irq = (s18OpnReadStatus(&opn[0]) & 3) != 0;
		soundPlan();
		break;
	}
	case 10: case 11:
		board.soundBank = data;
		mapSound();
		break;
	case 12: case 13:
		board.chip.fromSound = data;
		mcu.int1 = 1;
		break;
	default:
		break;
	}
}

// The time by the processor that is running, the 68000 or the controller
static uint64_t nowTicks(void) {
	return hw.mcuTime ? arcTicks(&clocks.mcu, mcu.clock) : arcTicks(&clocks.main, arc68kNow());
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

static void soundHeard(void) {
	soundSync();
	mcu.int1 = 0;
}

// --- The picture ---

static void vdpLine(unsigned y, uint8_t* out) {
	vdp5313Line(&board.vdp, y, out);
}

static void drawTo(unsigned line) {
	line = line > S16_HEIGHT ? S16_HEIGHT : line;
	if (line > hw.drawn) {
		if (!hw.sprites && board.video.shown) {
			s16Sprites(&board.video, &hw.graphics);
			hw.sprites = true;
		}
		uint8_t const place = board.mixing >> 1 & 3;
		struct S16Overlay const other = { vdpLine, place, (uint8_t) (board.mixing & 1 ? 1u << place : 0) };
		s16Lines(&board.video, &hw.graphics, board.io.count & 4 ? &other : NULL, hw.drawn, line, hw.picture);
		hw.drawn = line;
	}
}

static void drawColors(void) {
	static uint32_t rgb[2 * S16_COLORS], other[2][64];
	s16Colors(board.video.color, S16_COLORS, rgb);
	// What the VDP's own converter puts out, as measured on one: plain, and in a shadow
	static const uint8_t levels[2][8] = { { 0, 52, 87, 116, 144, 172, 206, 255 }, { 0, 29, 52, 70, 87, 101, 116, 130 } };
	for (unsigned i = 0; i < 64; i++) {
		for (unsigned dark = 0; dark < 2; dark++) {
			uint32_t color = 0;
			for (unsigned part = 0; part < 3; part++) {  // red in the lowest bits
				color = color << 8 | levels[dark][board.vdp.cram[i] >> (4 * part + 1) & 7];
			}
			other[dark][i] = color;
		}
	}
	for (unsigned i = 0; i < S16_WIDTH * S16_HEIGHT; i++) {
		uint16_t const n = hw.picture[i];
		arcPicture[i] = n == 0xFFFF ? 0 : n & S16_OVERLAY ? other[n >> 11 & 1][n & 63] : rgb[n & (2 * S16_COLORS - 1)];
	}
}

// --- The I/O chip, a 315-5296 ---

static void ioPins(unsigned port, uint8_t data) {
	if (port == 3) {  // bit 6 takes the color away, as far as is known; 1 and 0 are the coin counters
		board.video.flip = data >> 5 & 1;
	} else if (port == 7 && (hw.roms == ROMS_5874 || hw.roms == ROMS_SHADOW)) {
		for (unsigned i = 0; i < 4; i++) {
			board.video.tileBank[i] = (uint8_t) ((data & 15) * 4 + i);
			board.video.tileBank[4 + i] = (uint8_t) ((data >> 4) * 4 + i);
		}
	}
}

static void ioWrite(unsigned n, uint8_t data) {
	s5296Write(&board.io, n, data, ioPins);
	board.video.shown = board.io.count >> 1 & 1;
}

// --- What a game has of its own ---

static uint8_t gun(unsigned input) {
	unsigned const who = input < 2 ? 0 : board.thirdGun ? 2 : 1;
	uint8_t const place = (uint8_t) *hw.more[2 * who + (input & 1 ? 0 : 1)];
	return input & 1 ? place : (uint8_t) ~place;
}

static uint16_t extraRead(unsigned n) {  // n: a word's number from 0x3000
	switch (hw.extra) {
	case EXTRA_FOUR:
		if (n >= 0x10 && n < 0x13) {
			return arcPpiRead(&board.ppi, n & 3, (uint8_t) *hw.more[n & 3]);
		}
		break;
	case EXTRA_GUNS:
		if (n >= 8 && n < 12) {
			uint16_t const bit = board.converter & 0x80;
			board.converter = (uint8_t) (board.converter << 1);
			return bit | 0x7F;
		}
		break;
	case EXTRA_TRACKS:  // three µPD4701s
		if (n < 12) {
			unsigned const axis = n >> 1;
			unsigned const count = (*hw.more[axis] - board.start[axis]) & 0xFFF;
			return n & 1 ? count >> 8 : count & 0xFF;
		}
		break;
	default:
		break;
	}
	return cpu.bus;
}

static void extraWrite(unsigned n, uint8_t data) {
	switch (hw.extra) {
	case EXTRA_FOUR:
		if (n >= 0x10 && n < 0x14) {
			arcPpiWrite(&board.ppi, n & 3, data);
		}
		break;
	case EXTRA_GUNS:
		if (n >= 8 && n < 12) {
			board.converter = gun(n & 3);
		} else if (n == 0x10) {
			board.thirdGun = data & 1;
		}
		break;
	case EXTRA_TRACKS:
		if (n < 12) {
			for (unsigned i = 0; i < 2; i++) {
				unsigned const axis = (n >> 2) * 2 + i;
				board.start[axis] = *hw.more[axis] & 0xFFF;
			}
		}
		break;
	default:
		break;
	}
}

// --- The 68000's side ---

static unsigned beam(unsigned* dot) {
	uint64_t const now = nowTicks();
	*dot = (unsigned) (now % TICKS_LINE * 400 / TICKS_LINE);
	return (unsigned) ((now / TICKS_LINE + LINE_BLANK) % LINES);
}

static uint16_t mainRead(const struct S5195Area* a, uint32_t at, uint16_t mask) {
	(void) mask;
	switch (a->kind) {
	case AREA_SPRITES:
		return board.video.sprite[at >> 1];
	case AREA_IO:
		switch (at >> 12 & 3) {
		case 0: case 1:
			return (uint16_t) ((cpu.bus & 0xFF00) | s5296Read(&board.io, at >> 1, hw.io));
		case 2:
			return (uint16_t) *hw.io[at >> 1 & 1 ? 5 : 4];
		default:
			return extraRead(at >> 1 & 0x7FF);
		}
	case AREA_VDP: {
		unsigned dot, line = beam(&dot);
		return vdp5313Read(&board.vdp, at >> 1, line, dot);
	}
	default:
		return cpu.bus;
	}
}

static void bankWrite(unsigned n, uint8_t data) {
	if (n < 8) {
		board.video.tileBank[n] = hw.roms == ROMS_7525 ? (uint8_t) (((data & 0x9F) + (data & 0x80 ? 0x20 : 0)) & 0x3F)
			: (uint8_t) (data % (hw.graphics.tileCount >> 10 ? hw.graphics.tileCount >> 10 : 1));
	} else if (hw.roms == ROMS_5987) {
		bool const there = data < hw.spriteBanks;
		board.video.spriteBank[2 * (n - 8)] = there ? (uint8_t) (2 * data) : 255;
		board.video.spriteBank[2 * (n - 8) + 1] = there ? (uint8_t) (2 * data + 1) : 255;
		hw.sprites = false;
	}
}

static void mainWrite(const struct S5195Area* a, uint32_t at, uint16_t data, uint16_t mask) {
	switch (a->kind) {
	case AREA_ROM_BANKS:
		if (mask & 0xFF) {
			bankWrite(at >> 1 & 15, (uint8_t) data);
		}
		break;
	case AREA_SPRITES:
		s5195Put(&board.video.sprite[at >> 1], data, mask);
		hw.sprites = false;
		break;
	case AREA_IO:
		if (!(mask & 0xFF)) {
			break;
		}
		switch (at >> 12 & 3) {
		case 0: case 1:
			ioWrite(at >> 1, (uint8_t) data);
			break;
		case 2:
			board.mixing = (uint8_t) data;
			break;
		default:
			extraWrite(at >> 1 & 0x7FF, (uint8_t) data);
			break;
		}
		break;
	case AREA_VDP:
		if (mask != 0xFFFF) {  // (a byte is on both halves of the bus)
			data = mask & 0xFF ? (uint16_t) ((data & 0xFF) * 0x101) : (uint16_t) ((data >> 8) * 0x101);
		}
		vdp5313Write(&board.vdp, at >> 1, data, s5195Word);
		break;
	default:
		break;
	}
}

// --- The controller, an i8751 ---

static uint8_t mcuRead(uint16_t address) {
	return (address & 0xFF) < 4 ? (uint8_t) s5195Read(address & 3) : 0xFF;
}

static void mcuWrite(uint16_t address, uint8_t data) {
	if ((address & 0xFF) < 0x20) {
		s5195Write(address & 31, data);
	}
}

static struct Arc8051Bus mcuBus = { NULL, 0, mcuRead, mcuWrite, NULL, NULL };

static void mcuTo(uint64_t ticks) {
	hw.mcuTime = true;
	arc8051Run(&mcu, &mcuBus, arcCycles(&clocks.mcu, ticks));
	hw.mcuTime = false;
}

// --- Loading ---

static void stateLoaded(void) {
	arc68kLoaded(&cpu);
	arcZ80Loaded(&z80_);
	s18OpnLoaded(&opn[0]);
	s18OpnLoaded(&opn[1]);
	arc8051Loaded(&mcu);
	arcStreamLoaded(&streams[0]);
	arcStreamLoaded(&streams[1]);
	s16VideoLoaded(&board.video);
	vdp5313Loaded(&board.vdp);
	board.opnAt = board.opnAt < -100000 || board.opnAt > 100000 ? 0 : board.opnAt;
	board.pcmAt = board.pcmAt < -100000 || board.pcmAt > 100000 ? 0 : board.pcmAt;
	struct ArcClock* const all = &clocks.main;
	for (unsigned i = 0; i < sizeof(clocks) / sizeof(*all); i++) {
		all[i].base = TICK_HERTZ;
		all[i].rest %= TICK_HERTZ;
	}
	clocks.z80.hertz = Z80_HERTZ, clocks.pcm.hertz = PCM_HERTZ, clocks.mcu.hertz = MCU_HERTZ / ARC_8051_DIVIDER;
	mapSound();
	s5195Map();
	s5195Irq(board.chip.irq & 7);
	soundPlan();
}

static void area(unsigned region, enum Kind kind, uint32_t size, const void* read, void* write) {
	struct S5195Area* a = hw.map.areas;
	while (a->size) {
		a++;
	}
	*a = (struct S5195Area) { .region = (uint8_t) region, .kind = (uint8_t) kind, .size = size, .there = UINT32_MAX, .read = read, .write = write };
	if (region == 5) {  // the tiles and the text have half of it each
		a->half = 0x10000, a->at = kind == AREA_TEXT ? 0x10000 : 0;
	}
}

static void rom(unsigned region, enum Kind kind, uint32_t size, uint32_t from) {
	unsigned n = 0;
	while (hw.map.areas[n].size) {
		n++;
	}
	area(region, kind, size, hw.program + (from < hw.programSize ? from : 0), NULL);
	hw.map.areas[n].there = from < hw.programSize ? hw.programSize - from : 0;
}

static void areas(void) {
	bool const large = hw.programSize > 0x100000 && (hw.roms == ROMS_5987 || hw.roms == ROMS_7525);
	rom(0, AREA_ROM, large ? 0x100000 : 0x80000, 0);
	if (hw.roms == ROMS_SHADOW) {
		area(1, AREA_VDP, 0x10, NULL, NULL);
	} else {
		bool const wide = large && hw.roms == ROMS_5987;
		rom(1, hw.roms == ROMS_5874 ? AREA_ROM : AREA_ROM_BANKS, wide ? 0x100000 : 0x80000, wide ? 0x100000 : 0x80000);
		area(2, AREA_VDP, 0x10, NULL, NULL);
	}
	area(3, AREA_RAM, RAM_SIZE, board.ram, board.ram);
	area(4, AREA_SPRITES, 0x800, NULL, NULL);
	area(5, AREA_TILES, 2 * S16_TILE_WORDS, board.video.tile, board.video.tile);
	area(5, AREA_TEXT, 2 * S16_TEXT_WORDS, board.video.text, board.video.text);
	area(6, AREA_COLORS, 2 * S16_COLORS, board.video.color, board.video.color);
	area(7, AREA_IO, 0x4000, NULL, NULL);
}

static bool load(char* problem, size_t size) {
	const struct ArcSet* const set = arcGame.set;
	struct ArcMemory* const program = arcMemory("maincpu");
	struct ArcMemory* const tiles = arcMemory("tiles");
	struct ArcMemory* const sprites = arcMemory("sprites");
	struct ArcMemory* const sound = arcMemory("soundcpu");
	memset(&hw, 0, sizeof(hw));
	static const struct {
		const char* init;
		uint8_t roms, extra;
	} boards[] = {
		{ "generic_shad", ROMS_SHADOW, EXTRA_NONE }, { "generic_5874", ROMS_5874, EXTRA_NONE }, { "generic_5987", ROMS_5987, EXTRA_NONE },
		{ "hamaway", ROMS_7525, EXTRA_NONE }, { "ddcrew4p", ROMS_5987, EXTRA_FOUR }, { "lghost", ROMS_5987, EXTRA_GUNS }, { "wwally", ROMS_5987, EXTRA_TRACKS },
	};
	static const char* const machines[] = { "system18", "lghost", "wwally", "ddcrew4p", "system18_i8751" };
	bool known = false, machine = false;
	for (size_t i = 0; i < sizeof(boards) / sizeof(boards[0]); i++) {
		if (!strcmp(set->init, boards[i].init)) {
			hw.roms = (enum RomBoard) boards[i].roms, hw.extra = (enum Extra) boards[i].extra;
			known = true;
		}
	}
	bool const cipher = strstr(set->machine, "_fd1094") != NULL, controller = strstr(set->machine, "_i8751") != NULL;
	for (size_t i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		size_t const length = strlen(machines[i]);
		const char* const rest = set->machine + length;
		machine |= !strncmp(set->machine, machines[i], length) && (!*rest || !strcmp(rest, "_fd1094") || !strcmp(rest, "_fd1094_i8751"));
	}
	if (!known || !machine) {
		snprintf(problem, size, "arqCADE can't run this set yet (%s, %s)", set->machine, set->init);
		return false;
	}
	if (!program || !tiles || !sprites || !sound || sound->size < 0xA000 || sprites->size < 0x20000 || !s16Tiles(&hw.graphics, tiles->data, (uint32_t) tiles->size)) {
		snprintf(problem, size, "arqCADE has no board for this set");
		return false;
	}
	arcWordsToHost(program->data, program->size);
	arcWordsToHost(sprites->data, sprites->size);
	hw.program = program->data, hw.programSize = (uint32_t) program->size;
	hw.soundRom = sound->data, hw.soundSize = (uint32_t) sound->size;
	hw.spriteBanks = (uint32_t) (sprites->size >> 18);
	hw.graphics.sprites = (const uint16_t*) (const void*) sprites->data;
	hw.graphics.spriteBanks = (uint32_t) (sprites->size / 0x20000);
	hw.graphics.spriteWords = 0x400;
	hw.graphics.spriteLeft = -184;
	hw.graphics.bankShift = 10;
	hw.vblankIrq = !controller;
	if (controller) {
		const struct ArcMemory* const inside = arcMemory("mcu");
		if (!inside || inside->size < 0x1000) {
			snprintf(problem, size, "This set's protection controller is missing");
			return false;
		}
		hw.mcuRom = mcuBus.rom = inside->data, mcuBus.mask = 0xFFF;
	}
	memset(&mainBus, 0, sizeof(mainBus));
	hw.map.chip = &board.chip, hw.map.cpu = &cpu, hw.map.bus = &mainBus;
	hw.map.read = mainRead, hw.map.write = mainWrite, hw.map.sound = soundByte, hw.map.heard = soundHeard;
	s5195Load(&hw.map);
	if (!s16CipherLoad(cipher ? S16_FD1094 : S16_PLAIN, program, &mainBus, &board.key, problem, size)) {
		return false;
	}
	areas();
	static const char* const io[8] = { "P1", "P2", "P3", "", "SERVICE", "COINAGE", "DSW", "" };
	static const char* const more[][6] = {
		[EXTRA_NONE] = { "" }, [EXTRA_FOUR] = { "EXP3", "EXP4", "EXSERVICE" },
		[EXTRA_GUNS] = { "GUNX1", "GUNY1", "GUNX2", "GUNY2", "GUNX3", "GUNY3" },
		[EXTRA_TRACKS] = { "TRACKX1", "TRACKY1", "TRACKX2", "TRACKY2", "TRACKX3", "TRACKY3" },
	};
	for (unsigned i = 0; i < 8; i++) {
		hw.io[i] = arcPort(io[i]);
	}
	for (unsigned i = 0; i < 6; i++) {
		hw.more[i] = arcPort(more[hw.extra][i] ? more[hw.extra][i] : "");
	}

	memset(&soundBus, 0, sizeof(soundBus));
	soundBus.readOther = soundRead, soundBus.writeOther = soundWrite, soundBus.in = soundIn, soundBus.out = soundOut, soundBus.event = soundEvent;
	arcZ80Map(&soundBus, 0, 0x9FFF, hw.soundRom, NULL);
	arcZ80Map(&soundBus, 0xE000, 0xFFFF, board.soundRam, board.soundRam);

	arcOutput.width = S16_WIDTH, arcOutput.height = S16_HEIGHT;
	arcOutput.frameRate = (double) TICK_HERTZ / TICKS_FRAME;
	arcOutput.soundRate = (double) Z80_HERTZ / OPN_STEP;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = (struct ArcWork) { (uint8_t*) board.ram, RAM_SIZE, 0xFFC000 };
	arcWatched[0] = arcWork;
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.video.tile, sizeof(board.video.tile), 0x400000 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) board.video.text, sizeof(board.video.text), 0x410000 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) board.video.color, sizeof(board.video.color), 0x840000 };
	arcWatched[4] = (struct ArcWork) { (uint8_t*) board.video.sprite, 0x800, 0x440000 };
	arcKept = (struct ArcKept) { (uint8_t*) board.ram, RAM_SIZE };  // (its battery holds the work RAM)
	arcStatePart(&board, sizeof(board), NULL);
	arcStatePart(&cpu, sizeof(cpu), NULL);
	arcStatePart(&clocks, sizeof(clocks), NULL);
	arcStatePart(&z80_, sizeof(z80_), NULL);
	arcStatePart(opn, sizeof(opn), NULL);
	arcStatePart(&mcu, sizeof(mcu), NULL);
	arcStreamPart(&streams[0]);
	arcStreamPart(&streams[1]);
	arcStatePart(NULL, 0, stateLoaded);
	return true;
}

static void unload(void) {
	free(hw.graphics.tiles);
	s16CipherFree();
	memset(&hw, 0, sizeof(hw));
}

static void power(void) {
	static uint16_t kept[RAM_SIZE / 2];
	memcpy(kept, board.ram, sizeof(kept));  // (what the battery held, put there before)
	memset(&board, 0, sizeof(board));
	memcpy(board.ram, kept, sizeof(kept));
	s16VideoPower(&board.video);
	for (unsigned i = 0; i < 16; i++) {
		board.video.spriteBank[i] = (uint8_t) i;
	}
	for (unsigned i = 0; i < 8; i++) {
		board.video.tileBank[i] = (uint8_t) i;
	}
	arcPpiReset(&board.ppi);
	vdp5313Power(&board.vdp);
	rf5c68Power(&board.pcm);
	arcClockSet(&clocks.main, (uint64_t) MAIN_HERTZ * arcCpuPercent / 100, TICK_HERTZ);
	arcClockSet(&clocks.z80, Z80_HERTZ, TICK_HERTZ);
	arcClockSet(&clocks.pcm, PCM_HERTZ, TICK_HERTZ);
	arcClockSet(&clocks.mcu, MCU_HERTZ / ARC_8051_DIVIDER, TICK_HERTZ);
	memset(&mcu, 0, sizeof(mcu));
	arc8051Reset(&mcu);
	s18OpnPower(&opn[0]);
	s18OpnPower(&opn[1]);
	arcStreamSet(&streams[0], arcOutput.soundRate, arcOutput.soundRate, 0.40 * 2 / 3);  // (a channel's most is 8192 here, and a sixth of the whole on the chip)
	arcStreamSet(&streams[1], (double) PCM_HERTZ / RF5C68_DIVIDER, arcOutput.soundRate, 1.0);
	mapSound();
	arcZ80Power(&z80_);
	z80_.vector = 0xFF;
	z80_.event = INT64_MAX;
	s5195Map();
	s16CipherReset();
	arc68kPower(&cpu, &mainBus);
	s5195Irq(0);
	if (arcMameLike) {
		uint64_t const ticks = (uint64_t) (LINES - LINE_BLANK) * TICKS_LINE;
		board.late = 1;
		cpu.clock = arcCycles(&clocks.main, ticks), z80_.clock = arcCycles(&clocks.z80, ticks), mcu.clock = arcCycles(&clocks.mcu, ticks);
		board.opnAt = z80_.clock, board.pcmAt = arcCycles(&clocks.pcm, ticks);
	}
}

// From one blank's start to the next
static void frame(void) {
	clocks.main.hertz = (uint64_t) MAIN_HERTZ * arcCpuPercent / 100;
	hw.drawn = 0, hw.sprites = false;
	if (hw.vblankIrq && !board.late) {
		s5195Irq(4);
	}
	for (unsigned i = 0; i < LINES; i++) {
		if (LINE_BLANK + i == LINE_LATCH) {
			s16VideoLatch(&board.video);
		} else if (LINE_BLANK + i >= LINES) {
			drawTo(LINE_BLANK + i - LINES + 1);  // each line as things are at its start
		}
		if (hw.mcuRom) {
			mcu.int0 = i < LINES - LINE_BLANK && !board.late;
			mcuTo((uint64_t) i * TICKS_LINE + TICKS_LINE / 2);
		}
		arc68kRun(&cpu, &mainBus, arcCycles(&clocks.main, (uint64_t) (i + 1) * TICKS_LINE));
		arcZ80Run(&z80_, &soundBus, arcCycles(&clocks.z80, (uint64_t) (i + 1) * TICKS_LINE));
	}
	board.late = 0;
	if (hw.mcuRom) {
		mcuTo(TICKS_FRAME);
		mcu.clock -= arcClockFrame(&clocks.mcu, TICKS_FRAME);
	}
	drawColors();

	static int32_t sums[2 * ARC_SOUND_MAX];
	opnTo(arcCycles(&clocks.z80, TICKS_FRAME));
	pcmTo(arcCycles(&clocks.pcm, TICKS_FRAME));
	unsigned const n = streams[0].count - 1;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&streams[0], sums, n);
	arcStreamMix(&streams[1], sums, n);
	arcSoundFinish(sums, n);
	int64_t const past = arcClockFrame(&clocks.z80, TICKS_FRAME);
	arcZ80Frame(&z80_, past);
	board.opnAt -= past;
	for (unsigned i = 0; i < 2; i++) {
		board.busy[i] = board.busy[i] > past ? board.busy[i] - past : 0;
	}
	board.pcmAt -= arcClockFrame(&clocks.pcm, TICKS_FRAME);
	arc68kFrame(&cpu, arcClockFrame(&clocks.main, TICKS_FRAME));
	soundPlan();
}

static void mode(void) {
}

const struct ArcBoard s18Board = { "System 18", load, unload, power, frame, mode };
