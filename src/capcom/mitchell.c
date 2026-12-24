/* Copyright (c) Nicola Salmoria, David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's capcom/mitchell.cpp and egghunt.cpp (BSD-3-Clause). */

// The board of 1988 to 1991 that Capcom, Mitchell and Yuga had their smaller games on: a Kabuki, one map of characters and up to 127 objects
// on a picture of 384 dots by 240, a YM2413, an MSM6295 and a serial EEPROM. Bootlegs have a second Z80 for the sound, with an MSM5205 or
// an MSM6295; and so has a later board of another maker's that is much like them.

#include "mitchell.h"
#include "kabuki.h"
#include "../dac.h"
#include "../eeprom.h"
#include "../msm5205.h"
#include "../oki6295.h"
#include "../tiles.h"
#include "../ym2413.h"
#include "../ym3812.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
	WIDTH = 384, LEFT = 64, TOP = 8, HEIGHT = 240, LINES = 256, END = TOP + HEIGHT,  // the blank starts with line END, and so does a frame
	TICKS_FRAME = 2560000, LINE = TICKS_FRAME / LINES, BLANK_US = 2500,  // the time's unit: a frame has the same number of them on every board
	RAM = 0x2000, LOOKS = 0x800, MAP = 0x1000, OBJECTS = 0x1000, COLORS = 0x800, VOICE_RAM = 0x1000,
	BANK = 0x4000, BANKS = 16, CODE = 0x50000, PENS = 128, KEYS = 10, KEPT = 128,
	SAMPLE = 72,                                             // the clocks of the YM2413, and of a Z80 as fast, to a sample of the mix
	VCK = 960, CAPTURE = 60,                                 // the MSM5205 in its Z80's cycles: a nibble's time, and how long after VCK's fall it counts
};
enum Kind { FIRST, BOOTLEG, OTHER_BOOTLEG, CARDS, OTHERS };  // Capcom's; with an MSM5205, with an MSM6295; the one without either; the other maker's
enum Inputs { PLAIN, MAHJONG, DIALS };
enum { TURNED = 4, OKI_HALF = 0x10, COLOR_HALF = 0x20 };     // of `control`
enum { VOICE_RESET = 8 };                                    // of a bootleg's voice register

struct Machine {
	const char* name;
	enum Kind kind;
	uint32_t hertz, voiceHertz, chipHertz, okiHertz;         // of its Z80, the second one, the YM2413 (or YM3812), the MSM6295: 0 for none
	uint16_t rate;                                           // pictures in 100 seconds
	bool kept;                                               // a battery is on its RAM
	bool opl;                                                // it is a YM3812
	double oki;                                              // how loud the MSM6295 is
};
static const struct Machine machines[] = {
	{ "mgakuen", FIRST, 8000000, 0, 4000000, 1000000, 6000, false, false, 0.50 },
	{ "marukin", FIRST, 8000000, 0, 4000000, 1000000, 6000, false, false, 0.30 },
	{ "pang", FIRST, 8000000, 0, 4000000, 1000000, 5742, false, false, 0.30 },
	{ "pangnv", FIRST, 8000000, 0, 4000000, 1000000, 5742, true, false, 0.30 },
	{ "spangbl", BOOTLEG, 8000000, 4000000, 4000000, 0, 5742, true, false, 0 },
	{ "mstworld2", BOOTLEG, 8000000, 4000000, 4000000, 0, 5742, true, false, 0 },
	{ "pangba", BOOTLEG, 8000000, 4000000, 4000000, 0, 5742, true, true, 0 },
	{ "mstworld", OTHER_BOOTLEG, 24000000, 6000000, 0, 990000, 6000, false, false, 0.50 },
	{ "pkladiesbl", CARDS, 6000000, 0, 3750000, 0, 5909, false, false, 0 },
	{ "egghunt", OTHERS, 6000000, 6000000, 0, 1056000, 6000, false, false, 1.0 },
};

static struct {
	struct ArcZ80 cpu, voice;
	struct ArcClock clock, voiceClock, chipClock, okiClock;
	struct Ym2413 opll;
	struct Ym3812 opl;
	struct Oki6295 oki;
	struct ArcDac dac;
	struct Msm5205 msm;
	int64_t capture;                                         // when the next nibble counts
	uint8_t looks[LOOKS], map[MAP], objects[OBJECTS], colors[2 * COLORS], voiceRam[VOICE_RAM];
	uint8_t bank, part, control, banks;                      // the program's; which of the two RAMs the program sees; and the other maker's tile banks
	uint8_t half;                                            // the interrupt came with line 240, not line 0
	uint8_t lines;                                           // the EEPROM's: select, clock, data
	uint8_t rows;                                            // of a mahjong keyboard
	uint8_t dialed, dial[2], way[2];                         // the dials are read, not the buttons; where each last started, and which way it went
	uint8_t latch, full, voiceBank, nibbles, upper, late;    // the sound's byte, and whether it is still to be read; the MSM5205's next two nibbles
	uint8_t spare[2];
} board;
static struct { uint8_t ram[RAM], eeprom[KEPT]; } kept;      // the RAM, and the EEPROM's contents for a board that keeps both
static struct Eeprom eeprom;
static struct {
	const struct Machine* machine;
	enum Inputs inputs;
	uint8_t *data, *codes, *own;                             // the program as the Z80 reads it for data and for opcodes; and what is allocated of it
	uint32_t base;                                           // ticks a second
	const uint8_t* voice;
	const uint32_t *in[3], *key[KEYS], *dial[2], *system, *switches[3];
	uint32_t blank, ready;                                   // the bits of `system` that are the picture's blank, and what the EEPROM says
	bool blankLow, fresh;                                    // the kept EEPROM is still to be put into it
	struct Oki6295Rom rom;
	struct ArcTiles characters, objects;
	uint8_t palettes;                                        // which bits of a character's color count
	uint16_t pens[PENS][16], objectPens[16][16];
	uint32_t shades[COLORS];
} hw;
static struct ArcZ80Bus bus, voiceBus;
static struct ArcStream music, said, spoken;                 // the YM2413, the MSM6295, the MSM5205
static uint16_t dots[HEIGHT * WIDTH];
static struct ArcCanvas canvas = { .dots = dots, .width = WIDTH, .height = HEIGHT };

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arcZ80Now());
}

static uint64_t voiceTicks(void) {
	return arcTicks(&board.voiceClock, arcZ80Now());
}

static bool isNamed(const char* name) {
	return !strcmp(hw.machine->name, name);
}

// --- The sound ---

static void musicTo(uint64_t ticks) {
	if (hw.machine->opl) {
		ym3812To(&board.opl, arcCycles(&board.chipClock, ticks), &music);
	} else if (hw.machine->chipHertz) {
		ym2413To(&board.opll, arcCycles(&board.chipClock, ticks), &music);
	}
}

static void musicWrite(uint64_t ticks, unsigned port, uint8_t data) {
	musicTo(ticks);
	if (hw.machine->opl) {
		ym3812Write(&board.opl, port, data);
	} else {
		ym2413Write(&board.opll, port, data);
	}
}

static void okiTo(uint64_t ticks) {
	if (hw.machine->okiHertz) {
		oki6295To(&board.oki, &hw.rom, arcCycles(&board.okiClock, ticks), &said);
	}
}

static void okiBank(uint64_t ticks, unsigned bank) {
	okiTo(ticks);
	board.oki.bank = bank << 18;
}

static unsigned voiceSample(void) {                          // the second Z80's cycles to a sample of the mix
	return hw.machine->voiceHertz / 1000000 * SAMPLE / 4;
}

static void voiceTo(uint64_t ticks) {
	if (hw.machine->voiceHertz) {
		arcZ80Run(&board.voice, &voiceBus, arcCycles(&board.voiceClock, ticks));
	}
}

static uint8_t voiceLatch(void) {
	board.full = 0;
	board.voice.irq = hw.machine->kind == OTHERS ? board.voice.irq : 0;
	return board.latch;
}

static uint8_t voiceRead(uint16_t at) {
	switch (hw.machine->kind) {
	case BOOTLEG:
		return at == 0xF800 ? voiceLatch() : 0;
	case OTHER_BOOTLEG:
		if (at == 0x9800) {
			okiTo(voiceTicks());
			return oki6295Read(&board.oki);
		}
		return at == 0xA000 ? voiceLatch() : 0;
	default:
		if (at == 0xE004) {
			okiTo(voiceTicks());
			return oki6295Read(&board.oki);
		}
		return at == 0xE000 ? voiceLatch() : at == 0xE001 ? board.voiceBank : 0;
	}
}

static void voiceBankSet(void) {
	if (hw.machine->kind == BOOTLEG) {
		arcZ80Map(&voiceBus, 0x8000, 0xBFFF, hw.voice + (board.voiceBank & 7) * BANK, NULL);
	}
}

static void voiceWrite(uint16_t at, uint8_t data) {
	enum Kind const kind = hw.machine->kind;
	if (kind == BOOTLEG && at == 0xE000) {
		board.voiceBank = data;
		voiceBankSet();
	} else if (kind == BOOTLEG && at == 0xE400) {
		board.nibbles = data;
	} else if (kind == BOOTLEG && (at & 0xFFFE) == 0xEC00) {
		musicWrite(voiceTicks(), at & 1, data);
	} else if (kind == OTHER_BOOTLEG && at == 0x9000) {
		okiBank(voiceTicks(), data & 3);
	} else if (kind == OTHERS && at == 0xE001) {
		board.voiceBank = data;
		okiBank(voiceTicks(), data >> 4 & 1);
	} else if ((kind == OTHER_BOOTLEG && at == 0x9800) || (kind == OTHERS && at == 0xE004)) {
		okiTo(voiceTicks());
		oki6295Write(&board.oki, &hw.rom, data);
	}
}

static void voiceEvent(int64_t now) {                        // the MSM5205 takes a nibble; with every second one it wants two more
	int level = 0;
	arcDacTo(&board.dac, voiceSample(), now, &spoken);
	board.upper ^= 1;
	board.voice.nmi |= board.upper;
	if (board.voiceBank & VOICE_RESET) {
		msm5205Reset(&board.msm);
	} else {
		level = msm5205Next(&board.msm, board.upper ? board.nibbles >> 4 : board.nibbles & 15);
	}
	arcDacLevels(&board.dac, (int16_t) (level * 8), (int16_t) (level * 8));
	board.voice.event += VCK;
}

static void voiceTaken(void) {
	board.voice.irq = hw.machine->kind == OTHERS ? 0 : board.voice.irq;
}

static void latchWrite(uint8_t data) {
	voiceTo(nowTicks());
	board.latch = data, board.full = 1, board.voice.irq = 1;
}

// --- The first Z80 ---

static void bankSet(void) {
	uint32_t const at = 0x10000 + board.bank * BANK;
	arcZ80Map(&bus, 0x8000, 0xBFFF, hw.data + at, NULL);
	for (unsigned page = 0; page < BANK >> 8; page++) {
		bus.fetch[0x80 + page] = hw.codes + at + (page << 8);
	}
}

static bool simple(void) {                                   // the first of these boards, whose RAMs the program sees side by side
	return isNamed("mgakuen");
}

static void partsSet(void) {
	uint8_t* const ram = board.part && !simple() ? board.objects : board.map;
	arcZ80Map(&bus, 0xD000, 0xDFFF, ram, ram);
	arcZ80Map(&bus, 0xC000, 0xC7FF, board.colors + (board.control & COLOR_HALF && !simple() ? COLORS : 0), NULL);
}

static void shadeSet(unsigned n) {
	unsigned const color = board.colors[2 * n] | board.colors[2 * n + 1] << 8;
	if (hw.machine->kind == OTHERS) {
		unsigned const r = color >> 10 & 31, g = color >> 5 & 31, b = color & 31;
		hw.shades[n] = (r << 3 | r >> 2) << 16 | (g << 3 | g >> 2) << 8 | (b << 3 | b >> 2);
	} else {
		hw.shades[n] = ((color >> 8 & 15) << 16 | (color >> 4 & 15) << 8 | (color & 15)) * 0x11;
	}
}

static uint8_t readOther(uint16_t at) {
	(void) at;
	return 0;
}

static void writeOther(uint16_t at, uint8_t data) {
	if (at >= 0xC000 && at < 0xC800) {
		unsigned const place = at - 0xC000 + (board.control & COLOR_HALF && !simple() ? COLORS : 0);
		board.colors[place] = data;
		shadeSet(place >> 1);
	}
}

static int32_t microseconds(void) {
	return (int32_t) (nowTicks() * 1000000 / hw.base);
}

static void eepromLine(unsigned line, bool on) {
	board.lines = (uint8_t) ((board.lines & ~line) | (on ? line : 0));
	eepromSet(&eeprom, board.lines & 1, board.lines & 2, board.lines & 4, microseconds());
}

static uint8_t systemRead(void) {
	uint32_t data = *hw.system;
	bool const blank = nowTicks() < (uint64_t) BLANK_US * hw.base / 1000000;
	data = (data & ~(hw.blank | hw.ready)) | (blank != hw.blankLow ? hw.blank : 0) | (hw.ready && eepromOut(&eeprom, microseconds()) ? hw.ready : 0);
	return (uint8_t) data;
}

// A dial's counter counts either way, and another bit tells which. (Where it turns round it stands still for one look: MAME's way to keep the
// games from stuttering.)
static uint8_t dialRead(unsigned n) {
	if (!board.dialed) {
		return (uint8_t) ((*hw.in[n + 1] & 0xF7) | (board.way[n] ? 8 : 0));
	}
	int const moved = (int8_t) (uint8_t) (*hw.dial[n] - board.dial[n]);
	bool const turns = moved < 0 ? board.way[n] : moved > 0 && !board.way[n];
	board.way[n] = moved ? moved > 0 : board.way[n];
	int const far = turns ? 0 : abs(moved);
	return (uint8_t) ((far > 0x3F ? 0x3F : far) << 2);
}

static uint8_t inputRead(unsigned n) {
	if (n && hw.inputs == MAHJONG) {
		for (unsigned i = 0; i < 5; i++) {
			if (board.rows & 0x80 >> i) {
				return (uint8_t) *hw.key[(n - 1) * 5 + i];
			}
		}
		return 0xFF;
	}
	return n && hw.inputs == DIALS ? dialRead(n - 1) : (uint8_t) *hw.in[n];
}

static uint8_t portIn(uint16_t port) {
	enum Kind const kind = hw.machine->kind;
	unsigned const n = port & 0xFF;
	if (kind == OTHERS) {
		return n < 3 ? (uint8_t) *hw.in[n] : n < 5 ? (uint8_t) *hw.switches[n - 3] : n == 6 ? (uint8_t) *hw.switches[2] : 0;
	}
	switch (n) {
	case 0: case 1: case 2:
		return inputRead(n);
	case 3: case 4:
		return hw.switches[n - 3] ? (uint8_t) *hw.switches[n - 3] : 0;
	case 5:
		return kind == FIRST || kind == CARDS ? (systemRead() & 0xFE) | board.half : systemRead();
	case 6:
		return hw.switches[2] ? (uint8_t) *hw.switches[2] : 0;
	default:
		return 0;
	}
}

static void otherOut(unsigned port, uint8_t data) {
	if (!port) {
		board.part = data & 1;
		partsSet();
	} else if (port == 1) {
		board.banks = data & 0x33;
	} else if (port == 3) {
		latchWrite(data);
	}
}

static void inputWrite(uint8_t data) {
	if (hw.inputs == MAHJONG) {
		board.rows = data;
	} else if (hw.inputs == DIALS && data == 8) {
		board.dial[0] = (uint8_t) *hw.dial[0], board.dial[1] = (uint8_t) *hw.dial[1];
	} else if (hw.inputs == DIALS) {
		board.dialed = data != 0x80;
	}
}

static void portOut(uint16_t port, uint8_t data) {
	enum Kind const kind = hw.machine->kind;
	unsigned const n = port & 0xFF;
	if (kind == OTHERS) {
		otherOut(n, data);
		return;
	}
	switch (n) {
	case 0:
		board.control = data;
		partsSet();
		if (kind == FIRST) {
			okiBank(nowTicks(), data >> 4 & 1);
		}
		break;
	case 1:
		if (kind == CARDS) {
			musicWrite(nowTicks(), 0, data);
		} else if (kind == FIRST) {
			inputWrite(data);
		}
		break;
	case 2:
		board.bank = data % BANKS;
		bankSet();
		break;
	case 3:
		if (kind == FIRST) {
			musicWrite(nowTicks(), 1, data);
		} else if (kind != CARDS) {
			latchWrite(data);
		}
		break;
	case 4:
		if (kind == FIRST) {
			musicWrite(nowTicks(), 0, data);
		}
		break;
	case 5:
		if (kind == FIRST) {
			okiTo(nowTicks());
			oki6295Write(&board.oki, &hw.rom, data);
		}
		break;
	case 7:
		board.part = kind == OTHER_BOOTLEG || isNamed("mstworld2") ? data & 1 : data != 0;
		partsSet();
		break;
	case 9:
		if (kind == CARDS) {
			musicWrite(nowTicks(), 1, data);
		}
		break;
	case 0x08: case 0x10: case 0x18:
		if (kind != OTHER_BOOTLEG) {
			eepromLine(n == 0x08 ? 1 : n == 0x10 ? 2 : 4, n == 0x18 ? data & 1 : data);
		}
		break;
	default:
		break;
	}
}

static void taken(void) {
	board.cpu.irq = 0;
}

// --- The picture ---

static struct ArcCell character(unsigned column, unsigned row) {
	unsigned const at = row * 64 + column, look = board.looks[at];
	uint32_t tile = board.map[2 * at] | (uint32_t) board.map[2 * at + 1] << 8;
	if (hw.machine->kind == OTHERS) {
		tile = (tile & 0x3FFF) + (tile & 0x2000 && (board.banks & 3) >= 2 ? (board.banks & 1) * 0x2000 + 0x2000 : 0);
		return (struct ArcCell) { tile, hw.pens[look & hw.palettes], false, false };
	}
	return (struct ArcCell) { tile, hw.pens[look & hw.palettes], look & 0x80, false };
}

static void show(void) {
	bool const others = hw.machine->kind == OTHERS, turn = !others && board.control & TURNED;
	const uint8_t* const list = simple() ? kept.ram + 0x1000 : board.objects;
	arcCanvasStart(&canvas, 0);
	arcMap(&canvas, &hw.characters, 64, 32, LEFT, TOP, turn, turn, character);
	for (int i = OBJECTS - 0x40; i >= 0; i -= 0x20) {        // (the list's last place isn't an object)
		const uint8_t* const o = list + i;
		int const x = o[3] + (o[1] << 4 & 0x100), y = ((o[2] + 8) & 0xFF) - 8;
		unsigned tile = o[0] | (o[1] & 0xE0) << 3;
		if (others && o[1] & 0xE0 && board.banks & 0x20) {
			tile += board.banks & 0x10 ? 0x800 : 0x400;
		}
		arcDraw(&canvas, &hw.objects, tile, hw.objectPens[o[1] & 15], turn, turn, (turn ? 496 - x : x) - LEFT, (turn ? 240 - y : y) - TOP);
	}
	arcCanvasShow(&canvas, 0, 0, hw.shades);
}

// --- The board ---

static void pensSet(void) {
	hw.palettes = simple() || hw.machine->kind == OTHERS || hw.machine->kind == OTHER_BOOTLEG ? PENS / 2 - 1 : PENS - 1;
	for (unsigned color = 0; color < PENS; color++) {
		for (unsigned dot = 0; dot < 16; dot++) {
			hw.pens[color][dot] = dot == 15 && hw.machine->kind != OTHERS ? ARC_CLEAR : (uint16_t) (color * 16 + dot);
			hw.objectPens[color % 16][dot] = dot == 15 ? ARC_CLEAR : (uint16_t) (color % 16 * 16 + dot);
		}
	}
}

static bool tilesLoad(void) {
	const struct ArcMemory *const chars = arcMemory(hw.machine->kind == OTHERS ? "gfx1" : "chars"), *const sprites = arcMemory(hw.machine->kind == OTHERS ? "gfx2" : "sprites");
	if (!chars || !sprites) {
		return false;
	}
	enum Kind const kind = hw.machine->kind;
	bool const worlds = kind == OTHER_BOOTLEG || isNamed("mstworld2"), packed = simple() || isNamed("marukin");
	uint32_t const c = (uint32_t) chars->size * 8, o = (uint32_t) sprites->size * 8;
	struct ArcLayout text = { 8, 8, 4, c / 256, 128, { c / 2 + 4, c / 2, 4, 0 }, { 0 }, { 0 } };
	struct ArcLayout four = { 16, 16, 4, o / 1024, 512, { o / 2 + 4, o / 2, 4, 0 }, { 0 }, { 0 } };
	if (packed || kind == CARDS) {                           // all four planes side by side
		text.step = 256;
		for (unsigned i = 0; i < 4; i++) {
			text.plane[i] = packed ? 12 - 4 * i : 8 * i;
		}
	} else if (kind == BOOTLEG) {
		text.plane[0] = c / 2 + 8, text.plane[2] = 8;
	} else if (kind != FIRST) {                              // one after the other
		text.step = 64;
		text.plane[0] = c / 2, text.plane[1] = c / 4 * 3, text.plane[2] = 0, text.plane[3] = c / 4;
	}
	for (unsigned i = 0; i < 16; i++) {
		if (i < 8) {
			text.x[i] = packed ? i / 4 * 16 + i % 4 : kind == FIRST ? i / 4 * 8 + i % 4 : kind == OTHER_BOOTLEG ? 7 - i : i;
			text.y[i] = i * (text.step / 8);
		}
		four.x[i] = i / 8 * 256 + i % 8 / 4 * 8 + i % 4, four.y[i] = i * 16;
	}
	if (worlds) {
		four.plane[0] = 4, four.plane[1] = 0, four.plane[2] = o / 2 + 4, four.plane[3] = o / 2;
	} else if (kind == OTHERS) {
		four.step = 256;
		four.plane[0] = o / 2, four.plane[1] = o / 4 * 3, four.plane[2] = 0, four.plane[3] = o / 4;
		for (unsigned i = 0; i < 16; i++) {
			four.x[i] = i / 8 * 128 + (i % 8 ^ 4), four.y[i] = i * 8;
		}
	}
	return arcTilesLoad(&hw.characters, chars, &text) && arcTilesLoad(&hw.objects, sprites, &four);
}

// The parts of one bootleg's program are in another order in its ROMs, for data and for opcodes
static void worldSort(uint8_t* to, const uint8_t* from) {
	static const int8_t order[20][2] = {
		{ 0, 0 }, { 1, 1 }, { -1, -1 }, { -1, -1 }, { 10, 4 }, { 5, 13 }, { 7, 17 }, { 21, 2 }, { 18, 9 }, { 15, 3 },
		{ 6, 11 }, { 19, 8 }, { -1, -1 }, { -1, -1 }, { -1, -1 }, { -1, -1 }, { 20, 20 }, { 14, 14 }, { 16, 16 }, { 12, 12 },
	};
	for (unsigned i = 0; i < 20; i++) {
		if (order[i][0] >= 0) {
			memcpy(to + i * BANK, from + order[i][0] * BANK, BANK);
			memcpy(to + CODE + i * BANK, from + order[i][1] * BANK, BANK);
		}
	}
}

static bool programLoad(void) {
	const struct ArcMemory* const program = arcMemory("maincpu");
	const char* const init = arcGame.set->init;
	bool const apart = hw.machine->kind != FIRST ? hw.machine->kind != OTHERS : !strcmp(init, "pangb") || !strcmp(init, "blockbl");
	const struct KabukiKey* const key = hw.machine->kind == FIRST ? kabukiKey(init) : NULL;
	if (!program || program->size < (hw.machine->kind == OTHERS ? 0x8000 : apart ? 2 * CODE : CODE)) {
		return false;
	}
	hw.data = hw.codes = program->data;
	if (hw.machine->kind == OTHERS) {
		return true;
	}
	if (key) {
		hw.own = kabukiProgram(key, program->data, BANKS);
		if (!hw.own) {
			return false;
		}
		hw.codes = hw.own;
	} else if (hw.machine->kind == OTHER_BOOTLEG) {
		hw.own = calloc(2, CODE);
		if (!hw.own) {
			return false;
		}
		memcpy(hw.own, program->data, 2 * CODE);
		worldSort(hw.own, program->data);
		hw.data = hw.own;
	}
	hw.codes = apart ? hw.data + CODE : hw.codes;
	return true;
}

static void clocksSet(void) {
	const struct Machine* const m = hw.machine;
	arcClockSet(&board.clock, m->hertz, hw.base);
	arcClockSet(&board.voiceClock, m->voiceHertz ? m->voiceHertz : 1, hw.base);
	arcClockSet(&board.chipClock, m->chipHertz ? m->chipHertz : 1, hw.base);
	arcClockSet(&board.okiClock, m->okiHertz ? m->okiHertz : 1, (uint64_t) hw.base * oki6295Clocks(true));
}

static void stateLoaded(void) {
	uint64_t const rests[4] = { board.clock.rest, board.voiceClock.rest, board.chipClock.rest, board.okiClock.rest };
	clocksSet();
	board.clock.rest = rests[0] % hw.base, board.voiceClock.rest = rests[1] % hw.base, board.chipClock.rest = rests[2] % hw.base;
	board.okiClock.rest = rests[3] % ((uint64_t) hw.base * oki6295Clocks(true));
	arcZ80Loaded(&board.cpu);
	if (hw.machine->voiceHertz) {
		arcZ80Loaded(&board.voice);
		arcDacLoaded(&board.dac, voiceSample());
		msm5205Loaded(&board.msm);
		arcStreamLoaded(&spoken);
		if (hw.machine->kind == BOOTLEG) {
			board.voice.event = board.voice.event < -ARC_Z80_LATE || board.voice.event > VCK ? VCK : board.voice.event;
		}
	}
	if (hw.machine->opl) {
		ym3812Loaded(&board.opl);
	} else if (hw.machine->chipHertz) {
		ym2413Loaded(&board.opll);
	}
	if (hw.machine->chipHertz) {
		arcStreamLoaded(&music);
	}
	if (hw.machine->okiHertz) {
		oki6295Loaded(&board.oki);
		arcStreamLoaded(&said);
	}
	eepromLoaded(&eeprom);
	board.bank %= BANKS, board.half &= 1, board.upper &= 1, board.late &= 1;
	bankSet();
	partsSet();
	voiceBankSet();
	for (unsigned i = 0; i < COLORS; i++) {
		shadeSet(i);
	}
}

static void unload(void) {
	arcTilesFree(&hw.characters);
	arcTilesFree(&hw.objects);
	free(hw.own);
	memset(&hw, 0, sizeof(hw));
}

static void portsFind(void) {
	enum Kind const kind = hw.machine->kind;
	const char* const init = arcGame.set->init;
	static const char* const others[] = { "DSW1", "SYSTEM", "P1", "P2", "DSW2", "UNK" };
	bool const mahjong = !strcmp(init, "mgakuen") || !strcmp(init, "mgakuen2") || !strcmp(init, "pkladies") || !strcmp(init, "marukin");
	char tag[8];
	hw.inputs = kind != FIRST ? PLAIN : mahjong ? MAHJONG : !strncmp(init, "block", 5) ? DIALS : PLAIN;
	for (unsigned i = 0; i < 3; i++) {
		snprintf(tag, sizeof(tag), "IN%u", i);
		hw.in[i] = arcPort(kind == OTHERS ? others[i] : tag);
	}
	for (unsigned i = 0; i < KEYS; i++) {
		snprintf(tag, sizeof(tag), "KEY%u", i);
		hw.key[i] = arcPort(tag);
	}
	hw.dial[0] = arcPort("DIAL1"), hw.dial[1] = arcPort("DIAL2");
	hw.system = arcPort("SYS0");
	if (kind == OTHERS) {
		hw.switches[0] = arcPort(others[3]), hw.switches[1] = arcPort(others[4]), hw.switches[2] = arcPort(others[5]);
	} else if (kind == BOOTLEG) {
		hw.switches[0] = arcPort("DSW1");
	} else if (kind != FIRST || !strcmp(init, "mgakuen")) {
		hw.switches[0] = arcPort("DSW0"), hw.switches[1] = arcPort("DSW1");
		hw.switches[2] = kind == OTHER_BOOTLEG ? arcPort("DSW2") : NULL;
	}
	struct ArcPortLine lines[4];
	unsigned const count = arcPortLines("SYS0", lines, 4);
	for (unsigned i = 0; i < count && i < 4; i++) {
		if (strstr(lines[i].name, "vblank")) {
			hw.blank = lines[i].mask, hw.blankLow = lines[i].low;
		} else if (strstr(lines[i].name, "do_read")) {
			hw.ready = lines[i].mask;
		}
	}
}

static bool load(char* problem, size_t size) {
	const struct ArcSet* const set = arcGame.set;
	const struct ArcMemory *const voice = arcMemory("audiocpu"), *const samples = arcMemory("oki"), *const first = arcMemory("eeprom");
	memset(&hw, 0, sizeof(hw));
	for (unsigned i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		hw.machine = !strcmp(machines[i].name, set->machine) ? &machines[i] : hw.machine;
	}
	const struct Machine* const m = hw.machine;
	bool const good = m && (!m->voiceHertz || (voice && voice->size >= (m->kind == BOOTLEG ? 0x20000 : 0x8000))) && (!m->okiHertz || (samples && samples->size >= 0x40000));
	if (!good || !programLoad() || !tilesLoad()) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", set->machine);
		return false;
	}
	hw.base = m->rate * (uint32_t) (TICKS_FRAME / 100);
	hw.voice = voice ? voice->data : NULL;
	hw.rom = m->okiHertz ? (struct Oki6295Rom) { samples->data, (uint32_t) samples->size, 0 } : (struct Oki6295Rom) { 0 };
	portsFind();
	pensSet();

	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.in = portIn, bus.out = portOut, bus.acknowledge = taken;
	arcZ80Map(&bus, 0x0000, 0x7FFF, hw.data, NULL);
	for (unsigned page = 0; page < 0x80; page++) {
		bus.fetch[page] = hw.codes + (page << 8);
	}
	arcZ80Map(&bus, 0xC800, 0xCFFF, board.looks, board.looks);
	arcZ80Map(&bus, 0xE000, 0xFFFF, kept.ram, kept.ram);
	memset(&voiceBus, 0, sizeof(voiceBus));
	voiceBus.readOther = voiceRead, voiceBus.writeOther = voiceWrite, voiceBus.in = readOther, voiceBus.out = writeOther;
	voiceBus.acknowledge = voiceTaken, voiceBus.event = m->kind == BOOTLEG ? voiceEvent : NULL;
	if (voice) {
		uint16_t const ram = m->kind == OTHER_BOOTLEG ? 0x8000 : 0xF000, end = m->kind == OTHER_BOOTLEG ? 0x87FF : m->kind == BOOTLEG ? 0xF4FF : 0xFFFF;
		arcZ80Map(&voiceBus, 0x0000, 0x7FFF, voice->data, NULL);
		arcZ80Map(&voiceBus, ram, end, board.voiceRam, board.voiceRam);
	}

	memset(&kept, 0, sizeof(kept));
	memset(eeprom.data, 0xFF, sizeof(eeprom.data));
	if (first && first->size >= sizeof(eeprom.data)) {
		memcpy(eeprom.data, first->data, sizeof(eeprom.data));
	}
	memcpy(kept.eeprom, eeprom.data, KEPT);
	if (m->kept) {
		arcKept = (struct ArcKept) { kept.ram, sizeof(kept) };
	} else if (m->kind != OTHER_BOOTLEG && m->kind != OTHERS) {
		arcKept = (struct ArcKept) { eeprom.data, sizeof(eeprom.data) };
	}

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = m->rate / 100.0;
	arcOutput.soundRate = (m->chipHertz ? m->chipHertz : 4000000) / (double) SAMPLE;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { kept.ram, simple() ? 0x1000 : RAM, 0xE000 };
	arcWatched[1] = (struct ArcWork) { board.map, sizeof(board.map), 0xD000 };
	arcWatched[2] = (struct ArcWork) { board.looks, sizeof(board.looks), 0xC800 };
	arcWatched[3] = (struct ArcWork) { board.colors, sizeof(board.colors), 0xC000 };
	arcWatched[4] = (struct ArcWork) { simple() ? kept.ram + 0x1000 : board.objects, OBJECTS, 0xF000 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStatePart(kept.ram, sizeof(kept.ram), NULL);
	arcStatePart(&eeprom, offsetof(struct Eeprom, data), NULL);
	if (m->chipHertz) {
		arcStreamPart(&music);
	}
	if (m->okiHertz) {
		arcStreamPart(&said);
	}
	if (m->voiceHertz) {
		arcStreamPart(&spoken);
	}
	return true;
}

static void power(void) {
	const struct Machine* const m = hw.machine;
	memset(&board, 0, sizeof(board));
	if (!m->kept) {
		memset(kept.ram, 0, sizeof(kept.ram));
	}
	hw.fresh = m->kept;
	clocksSet();
	arcZ80Power(&board.cpu);
	arcZ80Power(&board.voice);
	board.cpu.vector = board.voice.vector = 0xFF;
	ym2413Power(&board.opll);
	ym3812Power(&board.opl);
	oki6295Power(&board.oki, true);
	arcDacPower(&board.dac);
	msm5205Reset(&board.msm);
	eepromPower(&eeprom, true);
	arcStreamSet(&music, arcOutput.soundRate, arcOutput.soundRate, m->opl ? 1.0 : YM2413_LEVEL);
	arcStreamSet(&said, (double) m->okiHertz / oki6295Clocks(true), arcOutput.soundRate, m->oki * 16);
	arcStreamSet(&spoken, arcOutput.soundRate, arcOutput.soundRate, 0.50);
	if (m->kind == BOOTLEG) {
		board.voice.event = VCK + CAPTURE;
	}
	bankSet();
	partsSet();
	voiceBankSet();
	for (unsigned i = 0; i < COLORS; i++) {
		shadeSet(i);
	}
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

static void interrupt(unsigned line, bool half) {
	arcZ80Run(&board.cpu, &bus, arcCycles(&board.clock, (uint64_t) ((line + LINES - END) % LINES) * LINE));
	board.cpu.irq = 1, board.half = half;
}

// From one blank's start to the next
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	const struct Machine* const m = hw.machine;
	if (hw.fresh) {
		memcpy(eeprom.data, kept.eeprom, KEPT);
		hw.fresh = false;
	}
	if (m->kind == FIRST || m->kind == CARDS) {
		interrupt(0, false);
		interrupt(240, true);
	} else {
		board.cpu.irq |= !board.late;
	}
	board.late = 0;
	arcZ80Run(&board.cpu, &bus, arcCycles(&board.clock, TICKS_FRAME));
	voiceTo(TICKS_FRAME);
	musicTo(TICKS_FRAME);
	okiTo(TICKS_FRAME);
	show();

	int64_t const voice = arcClockFrame(&board.voiceClock, TICKS_FRAME), chip = arcClockFrame(&board.chipClock, TICKS_FRAME), oki = arcClockFrame(&board.okiClock, TICKS_FRAME);
	if (m->voiceHertz) {
		arcDacTo(&board.dac, voiceSample(), voice, &spoken);
		arcDacFrame(&board.dac, voice);
		arcZ80Frame(&board.voice, voice);
	}
	unsigned const n = (m->chipHertz ? music.count : spoken.count) - 1;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	if (m->chipHertz) {
		arcStreamMix(&music, sums, n);
		if (m->opl) {
			ym3812Frame(&board.opl, chip);
		} else {
			ym2413Frame(&board.opll, chip);
		}
	}
	if (m->okiHertz) {
		arcStreamMix(&said, sums, n);
		oki6295Frame(&board.oki, oki);
	}
	if (m->voiceHertz) {
		arcStreamMix(&spoken, sums, n);
	}
	arcSoundFinish(sums, n);
	eepromFrame(&eeprom, (int32_t) ((uint64_t) TICKS_FRAME * 1000000 / hw.base));
	memcpy(kept.eeprom, eeprom.data, KEPT);
	arcZ80Frame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
}

static void mode(void) {
}

const struct ArcBoard mitchellBoard = { "Capcom's and Mitchell's smaller board of 1988", load, unload, power, frame, mode };
