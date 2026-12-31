/* Copyright (c) Luca Elia, David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's seta/seta2.cpp (BSD-3-Clause). */

// A TMP68301, the X1-020 for the picture and the X1-010 with banks for the sound. The boards differ in where things lie, and in what they have beside
// them: an EEPROM, a battery, rows of mahjong keys, light guns, what gives out tickets or medals.

#include "seta2.h"
#include "../eeprom.h"
#include "../ticket.h"
#include "../tmp68301.h"
#include "../x1010.h"
#include "../x1020.h"

#include <stddef.h>
#include <stdio.h>
#include <string.h>

enum {
	RATE = 60, SOUND_RATE = 48000, LINES = 256, DOTS = 512, TICKS_DOT = 20, TICKS_LINE = DOTS * TICKS_DOT, TICKS_FRAME = LINES * TICKS_LINE,
	TICKS_SECOND = RATE * TICKS_FRAME, TICKS_BLANK = TICKS_SECOND / 400,  // (2,500 us: MAME's guess)
	DOG_SECONDS = 3, FRAME_US = 1000000 / RATE, HEIGHT_MOST = 240,
	MEMORY_PAGE = 0x10000, MEMORY_PAGES = 5, INPUTS = 8, ROWS = 5, KEYS = 0x3F,
	TICKET_TICKS = TICKS_SECOND / 5,
};
enum { VIDEO_COLORS = 0x40000, VIDEO_MORE = 0x50000, VIDEO_REGS = 0x60000, DARK = 0x30 / 2 };
enum { PIN_BLANK, PIN_LINE, PIN_TICK };
#define NEVER INT64_MAX

enum Has { HAS_SETTINGS = 1, HAS_BATTERY = 2, HAS_KEYS = 4, HAS_GUNS = 8, HAS_CHECK = 0x10, HAS_SLOW_CRYSTAL = 0x20, HAS_TICKETS = 0x40, HAS_HOPPER = 0x80 };
struct Input {
	uint32_t at;
	const char* tag;
};
static const struct Machine {
	const char* name;
	uint16_t width, height;
	uint32_t video, sound, banks, dog;          // where these are
	uint8_t has;
	uint8_t memories;
	uint32_t memory[MEMORY_PAGES - 1][2];       // beside the first 64 KB at 200000: where, and its last byte
	struct Input inputs[INPUTS];
} machines[] = {
	{ "gundamex", 384, 224, 0xC00000, 0xB00000, 0xE00010, 0x70000C, HAS_SETTINGS | HAS_SLOW_CRYSTAL, 0, { { 0 } },
		{ { 0x600000, "DSW1" }, { 0x600002, "DSW2" }, { 0x700000, "P1" }, { 0x700002, "P2" }, { 0x700004, "SYSTEM" }, { 0x700008, "IN0" },
			{ 0x70000A, "IN1" } } },
	{ "grdians", 304, 232, 0xC00000, 0xB00000, 0xE00010, 0x70000C, 0, 1, { { 0x304000, 0x30FFFF } },
		{ { 0x600000, "DSW1" }, { 0x600002, "DSW2" }, { 0x700000, "P1" }, { 0x700002, "P2" }, { 0x700004, "SYSTEM" } } },
	{ "grdiansa", 304, 232, 0xC00000, 0xB00000, 0xE00010, 0x70000C, HAS_SLOW_CRYSTAL, 1, { { 0x304000, 0x30FFFF } },
		{ { 0x600000, "DSW1" }, { 0x600002, "DSW2" }, { 0x700000, "P1" }, { 0x700002, "P2" }, { 0x700004, "SYSTEM" } } },
	{ "mj4simai", 384, 240, 0xC00000, 0xB00000, 0x600300, 0x600006, HAS_KEYS, 0, { { 0 } },
		{ { 0x600100, "SYSTEM" }, { 0x600300, "DSW1" }, { 0x600302, "DSW2" } } },
	{ "myangel", 376, 240, 0xC00000, 0xB00000, 0x700310, 0x700006, 0, 0, { { 0 } },
		{ { 0x700000, "P1" }, { 0x700002, "P2" }, { 0x700004, "SYSTEM" }, { 0x700300, "DSW1" }, { 0x700302, "DSW2" } } },
	{ "myangel2", 376, 240, 0xD00000, 0xB00000, 0x600300, 0x600006, 0, 0, { { 0 } },
		{ { 0x600000, "P1" }, { 0x600002, "P2" }, { 0x600004, "SYSTEM" }, { 0x600300, "DSW1" }, { 0x600302, "DSW2" } } },
	{ "pzlbowl", 384, 240, 0x800000, 0x900000, 0x400300, 0x500006, HAS_CHECK, 0, { { 0 } },
		{ { 0x500000, "P1" }, { 0x500002, "P2" }, { 0x500004, "SYSTEM" }, { 0x400300, "DSW1" }, { 0x400302, "DSW2" } } },
	{ "penbros", 320, 224, 0xB00000, 0xA00000, 0x500300, 0x600006, 0, 4,
		{ { 0x210000, 0x21FFFF }, { 0x220000, 0x22FFFF }, { 0x230000, 0x23FFFF }, { 0x300000, 0x30FFFF } },
		{ { 0x600000, "P1" }, { 0x600002, "P2" }, { 0x600004, "SYSTEM" }, { 0x500300, "DSW1" }, { 0x500302, "DSW2" } } },
	{ "reelquak", 320, 240, 0xC00000, 0xB00000, 0x400300, 0x400006, HAS_BATTERY | HAS_TICKETS, 1, { { 0x300000, 0x303FFF } },
		{ { 0x400000, "P1" }, { 0x400002, "TICKET" }, { 0x400004, "SYSTEM" }, { 0x400300, "DSW1" }, { 0x400302, "DSW2" } } },
	{ "telpacfl", 384, 240, 0xB00000, 0x900000, 0xE00010, 0xD00006, HAS_BATTERY | HAS_HOPPER, 1, { { 0x300000, 0x303FFF } },
		{ { 0x600000, "DSW1" }, { 0x600002, "DSW2" }, { 0x700000, "COIN" }, { 0x700002, "P1" }, { 0x700004, "SERVICE" }, { 0x700006, "UNKNOWN" } } },
	{ "samshoot", 320, 240, 0x800000, 0x900000, 0x400300, 0x700006, HAS_BATTERY | HAS_GUNS, 1, { { 0x300000, 0x30FFFF } },
		{ { 0x500000, "GUN1" }, { 0x580000, "GUN2" }, { 0x700000, "TRIGGER" }, { 0x700002, "PUMP" }, { 0x700004, "COIN" }, { 0x400000, "DSW1" },
			{ 0x400002, "BUTTONS" } } },
};

static struct {
	struct Arc68k cpu;
	struct Tmp68301 own;
	struct ArcClock clock, waveClock, mixClock;
	struct X1010 waves;
	struct X1020 video;
	struct Eeprom settings;
	struct ArcTicket ticket;
	int64_t line;                     // when the X1-020 asks next, or NEVER; in ticks, as the next
	int64_t dog;                      // when the watchdog resets the board, or NEVER
	uint32_t random;
	uint16_t colors[MEMORY_PAGE / 2];
	uint8_t bank[X1010_PARTS];        // of the samples
	uint8_t rows;                     // of keys, those chosen
	uint8_t blank;                    // the picture is dark between two frames
	uint8_t replan;                   // the 68000 was stopped to look at what is next
	uint8_t late;
	uint8_t spare[4];
} board;
static uint16_t memory[MEMORY_PAGES][MEMORY_PAGE / 2];  // the program's own, and more that some boards have
static uint16_t more[MEMORY_PAGE / 2];                  // behind the colors
static struct {
	const struct Machine* is;
	struct X1010Rom samples;
	struct X1020Rom tiles;
	uint32_t banks;                   // of 128 KB that the samples have
	const uint16_t* program;
	uint32_t words;
	const uint32_t *input[INPUTS], *key[2 * ROWS], *switches, *knob;
} hw;
static uint16_t picture[LINES][X1020_WIDTH];
static int drawn;                     // lines of the present picture
static uint32_t shades[0x8000];       // the 32,768 colors that there are
static struct Arc68kBus bus;
static struct ArcStream waves;

static uint64_t now(void) {
	return arcTicks(&board.clock, arc68kNow());
}

static int32_t microseconds(uint64_t ticks) {
	return (int32_t) (ticks * FRAME_US / TICKS_FRAME);
}

// --- Sound ---

static void wavesTo(uint64_t ticks) {
	uint32_t i = waves.count;
	for (x1010To(&board.waves, &hw.samples, arcCycles(&board.waveClock, ticks), &waves); i < waves.count; i++) {
		waves.left[i] = waves.right[i] = waves.left[i] + waves.right[i];  // (one speaker)
	}
}

static void banksSet(void) {
	for (unsigned i = 0; i < X1010_PARTS; i++) {
		hw.samples.part[i] = board.bank[i] % hw.banks * X1010_PART;
	}
}

// --- The picture ---

static void pictureTo(int line) {
	if (line > drawn) {
		x1020Draw(&board.video, &hw.tiles, drawn, line, hw.is->width, picture);
		drawn = line;
	}
}

static void pictureShow(void) {
	if (arcPictureSkipped) {
		return;
	}
	for (unsigned y = 0; y < hw.is->height; y++) {
		uint32_t* const to = arcPicture + (size_t) y * hw.is->width;
		for (unsigned x = 0; x < hw.is->width; x++) {
			to[x] = shades[board.colors[picture[y][x]] & 0x7FFF];
		}
	}
}

// A line of the picture by the ticks since the blank began, and where it begins
static unsigned lineAt(uint64_t ticks) {
	return (unsigned) (hw.is->height + (ticks + TICKS_DOT / 2) / TICKS_LINE) % LINES;
}

// The chip's interrupt is planned when the program writes to its register. Asked for in the very line that is being shown, it comes half a line later
// (MAME's way; the programs ask for line 0 once more when they are there).
static void linePlan(uint64_t ticks) {
	unsigned const line = board.video.regs[X1020_LINE] % LINES;
	uint64_t const dot = (ticks + TICKS_DOT / 2) % TICKS_LINE / TICKS_DOT;
	uint64_t at = (uint64_t) ((line + LINES - hw.is->height) % LINES) * TICKS_LINE + (line == lineAt(ticks) ? (dot + DOTS / 2) * TICKS_DOT : 0);
	while (at <= ticks + TICKS_DOT / 2) {
		at += TICKS_FRAME;
	}
	board.line = (int64_t) at;
}

// --- The processor's own parts ---

static void asks(void) {
	arc68kIrq(&board.cpu, tmp68301Level(&board.own));
}

static int vector(int level) {
	enum { NUMBER = 0x1F };
	(void) level;
	int const n = tmp68301Vector(&board.own);
	if ((n & NUMBER) == PIN_LINE || (n & NUMBER) == PIN_TICK) {  // (these stay on until they are taken)
		tmp68301Pin(&board.own, (unsigned) (n & NUMBER), false);
	}
	asks();
	return n;
}

static uint16_t linesRead(void) {
	if (hw.is->has & HAS_SETTINGS) {
		return eepromOut(&board.settings, microseconds(now())) ? 8 : 0;
	}
	if (hw.is->has & HAS_HOPPER) {
		return (uint16_t) *hw.knob;
	}
	return hw.is->has & HAS_GUNS && !arcMameLike ? (uint16_t) *hw.switches : 0xFFFF;  // (MAME has the second switches at the lines that are written)
}

static void linesWrite(uint16_t data) {
	if (hw.is->has & HAS_SETTINGS) {
		eepromSet(&board.settings, data & 4, data & 2, data & 1, microseconds(now()));
	} else if (hw.is->has & HAS_TICKETS) {
		arcTicketMotor(&board.ticket, (int64_t) now(), TICKET_TICKS, data >> 8 & 1);
	}
}

static struct Tmp68301Port const port = { linesRead, linesWrite };

static void ownStops(void) {
	asks();
	board.replan = 1;
	arc68kStop();
}

// --- The 68000's bus, where it isn't memory ---

static uint16_t keysRead(unsigned half) {
	unsigned pressed = KEYS;
	for (unsigned i = 0; i < ROWS; i++) {
		pressed &= board.rows >> i & 1 ? *hw.key[half * ROWS + i] : KEYS;
	}
	return (uint16_t) (0xFFC0 | pressed);
}

// The same numbers as a table in the ROM has, one after the other; the program keeps its place there in its RAM
static uint16_t checkRead(void) {
	uint32_t const at = ((uint32_t) memory[0][0xBA16 / 2] << 16 | memory[0][0xBA18 / 2]) / 2 - 1;
	return at < hw.words ? hw.program[at] & 0xFF : 0;
}

static uint16_t inputRead(uint32_t at) {
	enum { SHOWS = 0x80 };
	for (unsigned i = 0; i < INPUTS && hw.is->inputs[i].tag; i++) {
		if (hw.is->inputs[i].at == at) {
			uint16_t data = (uint16_t) *hw.input[i];
			if (hw.is->has & HAS_CHECK && at == 0x500004) {  // (the picture's blank, as on other boards with the chip; a random number to MAME)
				if (arcMameLike) {
					board.random = 1664525 * board.random + 1013904223;
				}
				data = (uint16_t) ((data & 0x7F) | (arcMameLike ? board.random >> 16 & SHOWS : board.blank ? 0 : SHOWS));
			}
			if (hw.is->has & HAS_TICKETS && at == 0x400002) {
				data = (uint16_t) ((data & ~1) | arcTicketOut(&board.ticket, (int64_t) now(), TICKET_TICKS));
			} else if (hw.is->has & HAS_HOPPER && at == 0x700002) {
				data = (uint16_t) ((data & ~8) | arcHopperOut(&board.ticket, (int64_t) now(), TICKET_TICKS) << 3);
			}
			return data;
		}
	}
	return 0;
}

static void dogKicked(void) {
	bool const slept = board.dog == NEVER;
	board.dog = (int64_t) now() + (int64_t) DOG_SECONDS * TICKS_SECOND;
	if (slept) {
		board.replan = 1;
		arc68kStop();
	}
}

static uint16_t readOther(uint32_t at, uint16_t mask) {
	(void) mask;
	at &= 0xFFFFFE;
	if (at >= TMP68301_AT) {
		tmp68301To(&board.own, arc68kNow());
		uint16_t const data = tmp68301Read(&board.own, &port, at, arc68kNow());
		asks();
		return data;
	} else if (at - hw.is->video - VIDEO_REGS < 2 * X1020_REGS) {
		return board.video.regs[(at - hw.is->video - VIDEO_REGS) / 2];
	} else if (at - hw.is->sound < X1010_SPACE) {
		wavesTo(now());
		return x1010ReadWord(&board.waves, (at - hw.is->sound) / 2);
	} else if (at == hw.is->dog && !(hw.is->has & HAS_SETTINGS)) {
		dogKicked();
		return 0;
	} else if (hw.is->has & HAS_KEYS && (at & ~2u) == 0x600000) {
		return keysRead(at >> 1 & 1);
	} else if (hw.is->has & HAS_CHECK && at == 0x700000) {
		return checkRead();
	}
	return inputRead(at);
}

static void videoWrite(unsigned reg, uint16_t data, uint16_t mask) {
	uint64_t const ticks = now();
	x1020Write(&board.video, reg, data, mask);
	if (reg == X1020_ASKS) {
		linePlan(ticks);
		board.replan = 1;
		arc68kStop();
	}
}

static void writeOther(uint32_t at, uint16_t data, uint16_t mask) {
	at &= 0xFFFFFE;
	if (at >= TMP68301_AT) {
		tmp68301To(&board.own, arc68kNow());
		tmp68301Write(&board.own, &port, at, data, mask, arc68kNow());
		ownStops();
	} else if (at - hw.is->video - VIDEO_REGS < 2 * X1020_REGS) {
		videoWrite((at - hw.is->video - VIDEO_REGS) / 2, data, mask);
	} else if (at - hw.is->sound < X1010_SPACE) {
		wavesTo(now());
		x1010WriteWord(&board.waves, (at - hw.is->sound) / 2, data, mask);
	} else if (at - hw.is->banks < 2 * X1010_PARTS && mask & 0xFF) {
		wavesTo(now());
		board.bank[(at - hw.is->banks) / 2] = (uint8_t) data;
		banksSet();
	} else if (at == hw.is->dog && hw.is->has & HAS_SETTINGS) {
		dogKicked();
	} else if (hw.is->has & HAS_KEYS && at == 0x600004 && mask & 0xFF) {
		board.rows = (uint8_t) data;
	} else if (hw.is->has & HAS_GUNS && at == 0x700004 && mask & 0xFF) {
		arcCoinLocks(3, ~data >> 6 & 3);
	} else if (hw.is->has & HAS_HOPPER && at == 0x70000C && mask & 0xFF) {
		arcHopperMotor(&board.ticket, (int64_t) now(), TICKET_TICKS, data >> 3 & 1);
	} else if (hw.is->has & HAS_HOPPER && at == 0x800000 && mask & 0xFF) {
		arcCoinLocks(3, ~data >> 2 & 3);
	}
}

// --- Loading ---

static void clocksSet(void) {
	enum { CRYSTAL = 50000000, PARTS = 3, SLOW_CRYSTAL = 32530470, SLOW_PARTS = 2 };
	bool const slow = hw.is->has & HAS_SLOW_CRYSTAL;
	uint64_t const hertz = slow ? SLOW_CRYSTAL : CRYSTAL, parts = (uint64_t) TICKS_SECOND * (slow ? SLOW_PARTS : PARTS);
	arcClockRate(&board.clock, hertz * arcCpuPercent, parts * 100);
	arcClockRate(&board.waveClock, hertz, parts * X1010_SAMPLE);
	arcClockRate(&board.mixClock, SOUND_RATE, TICKS_SECOND);
}

static double waveRate(void) {
	return (double) board.waveClock.hertz / (double) board.waveClock.base * TICKS_SECOND;
}

static void stateLoaded(void) {
	clocksSet();
	banksSet();
	arc68kLoaded(&board.cpu);
	tmp68301Loaded(&board.own);
	x1010Loaded(&board.waves);
	eepromLoaded(&board.settings);
	if (hw.is->has & HAS_HOPPER) {
		arcHopperLoaded(&board.ticket, TICKET_TICKS);
	} else {
		arcTicketLoaded(&board.ticket);
	}
	arcStreamLoaded(&waves);
	board.line = board.line == NEVER || (board.line >= 0 && board.line <= 3 * (int64_t) TICKS_FRAME) ? board.line : NEVER;
	board.dog = board.dog == NEVER || (board.dog >= 0 && board.dog <= (int64_t) DOG_SECONDS * TICKS_SECOND + TICKS_FRAME) ? board.dog : NEVER;
	board.blank &= 1, board.late &= 1, board.replan = 0;
}

static void unload(void) {
	memset(&hw, 0, sizeof(hw));
}

static void mapMake(void) {
	const struct Machine* const m = hw.is;
	uint16_t* const ram = board.video.ram;
	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.vector = vector;
	uint32_t const size = hw.words * 2;
	arc68kMap(&bus, 0, (size < 0x200000 ? size : 0x200000) - 1, hw.program, NULL);
	if (size == 0x600000) {
		arc68kMap(&bus, 0x500000, 0x57FFFF, hw.program + 0x500000 / 2, NULL);
	}
	arc68kMap(&bus, 0x200000, 0x20FFFF, memory[0], memory[0]);
	for (unsigned i = 0; i < m->memories; i++) {
		arc68kMap(&bus, m->memory[i][0], m->memory[i][1], memory[i + 1], memory[i + 1]);
	}
	arc68kMap(&bus, m->video, m->video + X1020_RAM - 1, ram, ram);
	arc68kMap(&bus, m->video + VIDEO_COLORS, m->video + VIDEO_COLORS + MEMORY_PAGE - 1, board.colors, board.colors);
	arc68kMap(&bus, m->video + VIDEO_MORE, m->video + VIDEO_MORE + MEMORY_PAGE - 1, more, more);
}

static void inputsFind(void) {
	for (unsigned i = 0; i < INPUTS && hw.is->inputs[i].tag; i++) {
		hw.input[i] = arcPort(hw.is->inputs[i].tag);
	}
	for (unsigned i = 0; i < 2 * ROWS; i++) {
		char tag[] = "KEY0";
		tag[3] = (char) ('0' + i);
		hw.key[i] = arcPort(tag);
	}
	hw.switches = arcPort("DSW2"), hw.knob = arcPort("KNOB");
}

static void keptSet(void) {
	const struct ArcMemory* const first = arcMemory("eeprom");
	uint8_t* const settings = board.settings.data;
	size_t const size = sizeof(board.settings.data);
	memset(settings, 0xFF, size);
	if (first && first->size == size) {
		memcpy(settings, first->data, size);
	}
	arcKept = hw.is->has & HAS_SETTINGS ? (struct ArcKept) { settings, size }
		: hw.is->has & HAS_BATTERY ? (struct ArcKept) { (uint8_t*) memory[1], hw.is->memory[0][1] + 1 - hw.is->memory[0][0] } : (struct ArcKept) { NULL, 0 };
}

static bool load(char* problem, size_t size) {
	struct ArcMemory *const program = arcMemory("maincpu"), *const tiles = arcMemory("video");
	const struct ArcMemory* const samples = arcMemory("x1snd");
	memset(&hw, 0, sizeof(hw));
	for (unsigned i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		hw.is = strcmp(arcGame.set->machine, machines[i].name) ? hw.is : &machines[i];
	}
	if (!hw.is || !program || program->size < 0x100000 || !tiles || !tiles->size || !samples || samples->size < X1010_PART) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	arcWordsToHost(program->data, program->size);
	hw.program = (const uint16_t*) (const void*) program->data, hw.words = (uint32_t) (program->size / 2);
	hw.samples = (struct X1010Rom) { .data = samples->data, .size = (uint32_t) samples->size };
	hw.banks = (uint32_t) (samples->size / X1010_PART);
	x1020Load(&hw.tiles, tiles->data, tiles->size);
	for (unsigned i = 0; i < sizeof(shades) / sizeof(shades[0]); i++) {
		unsigned const r = i >> 10, g = i >> 5 & 31, b = i & 31;
		shades[i] = (r << 3 | r >> 2) << 16 | (g << 3 | g >> 2) << 8 | (b << 3 | b >> 2);
	}
	memset(memory, 0, sizeof(memory));
	mapMake();
	inputsFind();
	keptSet();

	arcOutput.width = hw.is->width, arcOutput.height = hw.is->height;
	arcOutput.frameRate = RATE;
	arcOutput.soundRate = SOUND_RATE;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { ARC_BIG(memory[0]), sizeof(memory[0]), 0x200000 };
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.colors, sizeof(board.colors), 0 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) board.video.ram, sizeof(board.video.ram), 0 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) board.video.regs, sizeof(board.video.regs), 0 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStatePart(memory, (1u + hw.is->memories) * sizeof(memory[0]), NULL);
	arcStatePart(more, sizeof(more), NULL);
	arcStreamPart(&waves);
	return true;
}

// --- Running ---

static void power(void) {
	uint8_t settings[sizeof(board.settings.data)];
	memcpy(settings, board.settings.data, sizeof(settings));
	memset(&board, 0, sizeof(board));
	memcpy(board.settings.data, settings, sizeof(settings));
	for (unsigned i = 0; i < MEMORY_PAGES; i++) {
		if (i != 1 || !(hw.is->has & HAS_BATTERY)) {
			memset(memory[i], 0, sizeof(memory[i]));
		}
	}
	memset(more, 0, sizeof(more));
	clocksSet();
	banksSet();
	eepromPower(&board.settings, EEPROM_WORDS);
	x1010Power(&board.waves);
	x1020Power(&board.video);
	arcStreamSet(&waves, waveRate(), SOUND_RATE, X1010_LEVEL);
	tmp68301Power(&board.own);
	arc68kPower(&board.cpu, &bus);
	board.line = board.dog = NEVER;
	board.random = 0x9D14ABD7;
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

// The watchdog's: the memories stay as they are
static void restart(void) {
	board.dog = NEVER;
	tmp68301Reset(&board.own);
	arc68kReset(&board.cpu, &bus);
}

static int64_t sooner(int64_t a, int64_t b) {
	return a < b ? a : b;
}

static int64_t cyclesAt(int64_t ticks) {
	return ticks == NEVER ? NEVER : arcCycles(&board.clock, (uint64_t) ticks);
}

static void run(int64_t end) {
	do {
		int64_t const blank = board.blank ? cyclesAt(TICKS_BLANK) : NEVER, line = cyclesAt(board.line), dog = cyclesAt(board.dog);
		int64_t const next = sooner(sooner(sooner(end, tmp68301Next(&board.own)), sooner(blank, line)), dog);
		board.replan = 0;
		arc68kRun(&board.cpu, &bus, next);
		if (board.replan && board.cpu.clock < next) {
			continue;
		}
		tmp68301To(&board.own, board.cpu.clock);
		if (board.cpu.clock >= blank) {
			board.blank = 0;
			tmp68301Pin(&board.own, PIN_BLANK, false);
		}
		if (board.cpu.clock >= line && board.line != NEVER) {
			unsigned const at = lineAt((uint64_t) board.line);
			board.line = NEVER;
			if (board.video.regs[X1020_ASKS] & 1) {
				pictureTo(at < hw.is->height ? (int) at : 0);
				tmp68301Pin(&board.own, PIN_LINE, true);
			}
		}
		if (board.cpu.clock >= dog && board.dog != NEVER) {
			restart();
		}
		asks();
	} while (board.cpu.clock < end);
}

// From one blank's start to the next
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	clocksSet();
	drawn = 0;
	if (!board.late) {
		board.blank = 1;
		tmp68301Pin(&board.own, PIN_BLANK, true);
		if (hw.is->has & HAS_GUNS) {
			tmp68301Pin(&board.own, PIN_TICK, true);
		}
		asks();
	}
	board.late = 0;
	run(arcCycles(&board.clock, TICKS_FRAME));
	pictureTo(hw.is->height);
	pictureShow();

	unsigned const samples = (unsigned) arcClockFrame(&board.mixClock, TICKS_FRAME);
	wavesTo(TICKS_FRAME);
	memset(sums, 0, sizeof(sums));
	arcStreamMix(&waves, sums, samples);
	arcSoundFinish(sums, samples);
	x1010Frame(&board.waves, arcClockFrame(&board.waveClock, TICKS_FRAME));
	eepromFrame(&board.settings, FRAME_US);
	if (hw.is->has & HAS_HOPPER) {
		arcHopperFrame(&board.ticket, TICKS_FRAME);
	} else {
		arcTicketFrame(&board.ticket, TICKS_FRAME);
	}
	board.line -= board.line == NEVER ? 0 : TICKS_FRAME;
	board.dog -= board.dog == NEVER ? 0 : TICKS_FRAME;
	int64_t const cycles = arcClockFrame(&board.clock, TICKS_FRAME);
	arc68kFrame(&board.cpu, cycles);
	tmp68301Frame(&board.own, cycles);
}

static void mode(void) {
}

const struct ArcBoard seta2Board = { "Seta's boards with the X1-020", load, unload, power, frame, mode };
