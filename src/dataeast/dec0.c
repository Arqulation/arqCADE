/* Copyright (c) Bryan McPhail
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's dataeast/dec0.cpp, dataeast/dec0_m.cpp, dataeast/dec0_v.cpp and dataeast/dec0.h (BSD-3-Clause). */

// Data East's boards of 1987 to 1990 with a 68000: three BAC 06s with a map each, the first for text, an MXC 06 for sprites, and a 6502 for the
// sound. PALs decide what is over what, and one register helps them, so each game has its own rules. So has each its own guard: an 8751 that
// answers commands, or a HuC6280 that shares a RAM with the 68000 and works for it. The later two put the HuC6280 in the 6502's place; one of
// them moves its picture's memories, and its sound chips, about in four steps.

#include "dec0.h"
#include "../cpu8051.h"
#include "../upd4701.h"
#include "bac06.h"
#include "decosound.h"
#include "../slices.h"

#include <stdio.h>
#include <string.h>

enum {
	BASE_HERTZ = 12000000, TICKS_LINE = 2 * 384, LINES = 272, TICKS_FRAME = TICKS_LINE * LINES,
	WIDTH = BAC06_WIDTH, TOP = 8, HEIGHT = 240, TICKS_BLANK = TICKS_LINE * (LINES - HEIGHT),
	CPU_HERTZ = 10000000, GUARD_HERTZ = 8000000, DOTS_HERTZ = BASE_HERTZ / 2,
	HELPER_HERTZ = 21477272, HELPER_MAME = HELPER_HERTZ / 16 * 3,  // the HuC6280 beside the 68000: ticks of its crystal
	NEAR = 8, BUSY = 48000,                // the turns of the 68000 and a guard that has been asked: until it answers, or for 4 ms
	RAM_SIZE = 0x4000, SPRITE_WORDS = 0x400, COLORS = 0x400, SHARED = 0x800,
};
enum { TEXT, FIRST, SECOND, MAPS };
enum Port { INPUTS, SYSTEM, SWITCHES, KNOB_1, KNOB_2, TRACK_0, TRACK_1, TRACK_2, TRACK_3, VBLANK, PORTS };
enum { ASKS_BLANK = 1, ASKS_GUARD = 2, ASKS_HELPER = 4 };

enum Kind { PLAIN, SLYSPY, MIDRES };                       // whose memory map it has
enum Guard { GUARD_NONE, GUARD_8751, GUARD_TABLE, GUARD_ROBOCOP, GUARD_HIPPODRM };
enum Rule {                                                // what is over what
	RULE_HBARREL, RULE_BANDIT, RULE_BADDUDES, RULE_BIRDTRY, RULE_ROBOCOP, RULE_PLAIN, RULE_SLYSPY, RULE_MIDRES,
};
struct Machine {
	const char* name;
	uint8_t kind, guard, rule;
	bool copy;                                             // of a board with other addresses here and there, no scrolling by lines, and a 6502
	uint8_t slices;                                        // how often in a line the 68000 and its guard take turns
};
static const struct Machine machines[] = {
	{ "hbarrel", PLAIN, GUARD_8751, RULE_HBARREL, false, 1 }, { "bandit", PLAIN, GUARD_8751, RULE_BANDIT, false, 1 },
	{ "baddudes", PLAIN, GUARD_8751, RULE_BADDUDES, false, 1 }, { "drgninjab", PLAIN, GUARD_TABLE, RULE_BADDUDES, false, 1 },
	{ "birdtry", PLAIN, GUARD_8751, RULE_BIRDTRY, false, 8 }, { "robocop", PLAIN, GUARD_ROBOCOP, RULE_ROBOCOP, false, 1 },
	{ "robocopb", PLAIN, GUARD_NONE, RULE_ROBOCOP, false, 1 }, { "hippodrm", PLAIN, GUARD_HIPPODRM, RULE_PLAIN, false, 1 },
	{ "ffantasybl", PLAIN, GUARD_NONE, RULE_PLAIN, true, 1 }, { "slyspy", SLYSPY, GUARD_NONE, RULE_SLYSPY, false, 1 },
	{ "midres", MIDRES, GUARD_NONE, RULE_MIDRES, false, 1 }, { "midresb", MIDRES, GUARD_NONE, RULE_MIDRES, true, 1 },
	{ "midresbj", MIDRES, GUARD_NONE, RULE_MIDRES, true, 1 },
};

static struct {
	struct Arc68k cpu;
	struct ArcClock clock, guardClock, helperClock;
	struct Arc8051 guard;
	struct Arc6280 helper;
	struct Bac06 map[MAPS];
	struct Upd4701 ball[2];
	uint16_t ram[RAM_SIZE / 2];
	uint16_t spare242[0xC00];            // robocop: 242800
	uint16_t spare24C[0x1C0];            // a copy: 24C880
	uint16_t sprites[SPRITE_WORDS], shown[SPRITE_WORDS];  // the list, and the copy that is drawn
	uint16_t colors[COLORS], blues[COLORS];
	uint8_t shared[SHARED];              // the RAM between the 68000 and the HuC6280
	uint8_t helperRam[0x2000];
	uint16_t priority;
	uint16_t command, answer;            // of the 8751
	uint8_t ports[4];                    // what it last put out
	uint8_t asks, late;
	uint8_t step, soundStep;             // slyspy: which of the four arrangements
	uint8_t frames;                      // counted, for the sprites that flicker
	uint8_t proof;                       // hippodrm: what its guard was last asked
	uint8_t spare[2];
	uint32_t near;                       // until when the 68000 and its guard take turns every NEAR ticks
} board;
static struct {
	const uint32_t* port[PORTS];
	const struct Machine* machine;
	struct ArcTiles tiles[4];            // text, the two maps, sprites
	struct Bac06Look look[MAPS];
} hw;
static struct Arc68kBus bus;
static struct Arc8051Bus guardBus;
static struct Arc6280Bus helperBus;

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arc68kNow());
}

// --- The 68000's interrupts ---

static void interrupts(void) {
	arc68kIrq(&board.cpu, board.asks & ASKS_BLANK ? 6 : board.asks & ASKS_GUARD ? 5 : board.asks & ASKS_HELPER ? 4 : 0);
}

static void ask(uint8_t who, bool on) {
	board.asks = (uint8_t) (on ? board.asks | who : board.asks & ~who);
	interrupts();
}

static void acknowledge(int level) {
	if (level == 5) {
		ask(ASKS_GUARD, false);
	} else if (level == 6 && hw.machine->kind != PLAIN) {
		ask(ASKS_BLANK, false);
	}
}

// --- The 8751 ---

static uint8_t guardIn(unsigned port) {
	uint8_t data = 0xFF;
	if (port == 0) {
		data &= board.ports[2] & 0x10 ? 0xFF : board.command >> 8;
		data &= board.ports[2] & 0x20 ? 0xFF : board.command & 0xFF;
	}
	return data;
}

static void guardOut(unsigned port, uint8_t data) {
	uint8_t const rises = data & ~board.ports[2], falls = board.ports[2] & ~data;
	if (port == 2) {
		if (falls & 0x04) {
			ask(ASKS_GUARD, true);
			board.near = 0;
		}
		if (!(data & 0x08)) {
			board.guard.int1 = 0;
		}
		board.answer = rises & 0x40 ? (uint16_t) ((board.answer & 0xFF00) | board.ports[0]) : board.answer;
		board.answer = rises & 0x80 ? (uint16_t) ((board.answer & 0x00FF) | board.ports[0] << 8) : board.answer;
	}
	board.ports[port & 3] = data;
}

// --- The HuC6280 beside the 68000 ---

static void helperTo(uint64_t ticks) {
	arc6280Run(&board.helper, &helperBus, arcCycles(&board.helperClock, ticks));
}

static void guardTo(uint64_t ticks) {
	if (hw.machine->guard == GUARD_8751) {
		arc8051Run(&board.guard, &guardBus, arcCycles(&board.guardClock, ticks));
	} else if (hw.machine->guard >= GUARD_ROBOCOP) {
		helperTo(ticks);
	}
}

// robocop: a dual-ported RAM whose last two bytes ask for the other side's interrupt when they are written, until that reads it
enum { TO_CPU = SHARED - 2, TO_HELPER = SHARED - 1 };

static uint8_t mixedRead(unsigned at) {  // the BAC06 on the HuC6280's bus as well
	if (at < 0x1000) {
		return 0;
	}
	return (uint8_t) (bac06Read(&board.map[SECOND], BAC06_MAP, (at & 0x7FF) >> 1) >> (at & 1 ? 8 : 0));
}

static void mixedWrite(unsigned at, uint8_t data) {
	uint16_t const both = (uint16_t) (data << 8 | data), mask = at & 1 ? 0xFF00 : 0x00FF;
	if (at < 8) {
		bac06Write(&board.map[SECOND], BAC06_CONTROL, at >> 1, both, mask);
	} else if (at >= 0x10 && at < 0x14) {
		bac06Write(&board.map[SECOND], BAC06_SCROLL, (at - 0x10) >> 1, both, mask);
	} else if (at >= 0x14 && at < 0x20) {
		bac06Write(&board.map[SECOND], BAC06_SCROLL, (at - 0x10) >> 1, data, 0x00FF);
	} else if (at >= 0x1000 && at < 0x1800) {
		bac06Write(&board.map[SECOND], BAC06_MAP, (at & 0x7FF) >> 1, both, mask);
	}
}

static uint8_t helperRead(uint32_t address) {
	if (hw.machine->guard == GUARD_ROBOCOP) {
		if (address >= 0x1F2000 && address < 0x1F2000 + SHARED) {
			if (address == 0x1F2000 + TO_HELPER) {
				arc6280Line(&board.helper, HUC6280_IRQ1, false);
			}
			return board.shared[address - 0x1F2000];
		}
	} else if (address >= 0x180000 && address < 0x180020) {
		return board.shared[address & 0x1F];
	} else if (address >> 13 == 0x1A0000 >> 13) {
		return mixedRead(address & 0x1FFF);
	} else if (address >= 0x1D0000 && address < 0x1D0100) {
		return board.proof == 0x45 ? 0x4E : board.proof == 0x92 ? 0x15 : 0;
	}
	return 0;
}

static void helperWrite(uint32_t address, uint8_t data) {
	if (hw.machine->guard == GUARD_ROBOCOP) {
		if (address >= 0x1F2000 && address < 0x1F2000 + SHARED) {
			board.shared[address - 0x1F2000] = data;
			if (address == 0x1F2000 + TO_CPU) {
				ask(ASKS_HELPER, true);
			}
		}
	} else if (address >= 0x180000 && address < 0x180020) {
		board.shared[address & 0x1F] = data;
	} else if (address >> 13 == 0x1A0000 >> 13) {
		mixedWrite(address & 0x1FFF, data);
	} else if (address == 0x1D0005) {
		board.proof = data;
	}
}

static uint8_t sharedRead(uint32_t at) {
	helperTo(nowTicks());
	if (hw.machine->guard == GUARD_ROBOCOP && at == TO_CPU) {
		ask(ASKS_HELPER, false);
	}
	return board.shared[at];
}

static void sharedWrite(uint32_t at, uint8_t data) {
	helperTo(nowTicks());
	board.shared[at] = data;
	if (hw.machine->guard == GUARD_ROBOCOP && at == TO_HELPER) {
		arc6280Line(&board.helper, HUC6280_IRQ1, true);
	}
}

// --- The 68000's bus: the chips' memories ---

struct Where {
	uint32_t from, to;
	uint8_t map, part;
};
static const struct Where plainPlaces[] = {
	{ 0x240000, 0x240007, TEXT, BAC06_CONTROL }, { 0x240010, 0x240017, TEXT, BAC06_SCROLL }, { 0x242000, 0x24207F, TEXT, BAC06_COLUMNS },
	{ 0x242400, 0x2427FF, TEXT, BAC06_ROWS }, { 0x244000, 0x245FFF, TEXT, BAC06_MAP },
	{ 0x246000, 0x246007, FIRST, BAC06_CONTROL }, { 0x246010, 0x246017, FIRST, BAC06_SCROLL }, { 0x248000, 0x24807F, FIRST, BAC06_COLUMNS },
	{ 0x248400, 0x2487FF, FIRST, BAC06_ROWS }, { 0x24A000, 0x24A7FF, FIRST, BAC06_MAP },
	{ 0x24C000, 0x24C007, SECOND, BAC06_CONTROL }, { 0x24C010, 0x24C017, SECOND, BAC06_SCROLL }, { 0x24C800, 0x24C87F, SECOND, BAC06_COLUMNS },
	{ 0x24CC00, 0x24CFFF, SECOND, BAC06_ROWS }, { 0x24D000, 0x24D7FF, SECOND, BAC06_MAP }, { 0 } };
static const struct Where midresPlaces[] = {
	{ 0x200000, 0x200007, FIRST, BAC06_CONTROL }, { 0x200010, 0x200017, FIRST, BAC06_SCROLL }, { 0x220000, 0x2207FF, FIRST, BAC06_MAP },
	{ 0x220800, 0x220FFF, FIRST, BAC06_MAP }, { 0x240000, 0x24007F, FIRST, BAC06_COLUMNS }, { 0x240400, 0x2407FF, FIRST, BAC06_ROWS },
	{ 0x280000, 0x280007, SECOND, BAC06_CONTROL }, { 0x280010, 0x280017, SECOND, BAC06_SCROLL }, { 0x2A0000, 0x2A07FF, SECOND, BAC06_MAP },
	{ 0x2C0000, 0x2C007F, SECOND, BAC06_COLUMNS }, { 0x2C0400, 0x2C07FF, SECOND, BAC06_ROWS },
	{ 0x300000, 0x300007, TEXT, BAC06_CONTROL }, { 0x300010, 0x300017, TEXT, BAC06_SCROLL }, { 0x320000, 0x321FFF, TEXT, BAC06_MAP },
	{ 0x340000, 0x34007F, TEXT, BAC06_COLUMNS }, { 0x340400, 0x3407FF, TEXT, BAC06_ROWS }, { 0 } };
static const struct Where slyspyPlaces[] = {
	{ 0x300000, 0x300007, SECOND, BAC06_CONTROL }, { 0x300010, 0x300017, SECOND, BAC06_SCROLL }, { 0x300800, 0x30087F, SECOND, BAC06_COLUMNS },
	{ 0x300C00, 0x300FFF, SECOND, BAC06_ROWS }, { 0x301000, 0x3017FF, SECOND, BAC06_MAP }, { 0 } };
// What can only be written there, in each of slyspy's four arrangements
static const struct Where slyspySteps[4][11] = {
	{ { 0x240000, 0x240007, FIRST, BAC06_CONTROL }, { 0x240010, 0x240017, FIRST, BAC06_SCROLL }, { 0x242000, 0x24207F, FIRST, BAC06_COLUMNS },
		{ 0x242400, 0x2427FF, FIRST, BAC06_ROWS }, { 0x246000, 0x247FFF, FIRST, BAC06_MAP },
		{ 0x248000, 0x248007, TEXT, BAC06_CONTROL }, { 0x248010, 0x248017, TEXT, BAC06_SCROLL }, { 0x24C000, 0x24C07F, TEXT, BAC06_COLUMNS },
		{ 0x24C400, 0x24C7FF, TEXT, BAC06_ROWS }, { 0x24E000, 0x24FFFF, TEXT, BAC06_MAP }, { 0 } },
	{ { 0x248000, 0x249FFF, TEXT, BAC06_MAP }, { 0x24C000, 0x24DFFF, FIRST, BAC06_MAP }, { 0 } },
	{ { 0x240000, 0x241FFF, FIRST, BAC06_MAP }, { 0x242000, 0x243FFF, TEXT, BAC06_MAP }, { 0x24E000, 0x24FFFF, TEXT, BAC06_MAP }, { 0 } },
	{ { 0x240000, 0x241FFF, TEXT, BAC06_MAP }, { 0x248000, 0x249FFF, FIRST, BAC06_MAP }, { 0 } },
};

static const struct Where* whereIs(const struct Where* list, uint32_t address) {
	for (; list->to; list++) {
		if (address >= list->from && address <= list->to) {
			return list;
		}
	}
	return NULL;
}

static uint16_t mapsRead(const struct Where* list, uint32_t address) {
	const struct Where* const w = whereIs(list, address);
	// (The registers can only be written.)
	return w && w->part != BAC06_CONTROL && w->part != BAC06_SCROLL ? bac06Read(&board.map[w->map], (enum Bac06Part) w->part, (address - w->from) >> 1) : 0;
}

static void mapsWrite(const struct Where* list, uint32_t address, uint16_t data, uint16_t mask) {
	const struct Where* const w = whereIs(list, address);
	if (w) {
		bac06Write(&board.map[w->map], (enum Bac06Part) w->part, (address - w->from) >> 1, data, mask);
	}
}

static void wordWrite(uint16_t* w, uint16_t data, uint16_t mask) {
	*w = (uint16_t) ((*w & ~mask) | (data & mask));
}

static bool isBlank(void) {
	return !isOver(&board.clock, readCycle68k(), TICKS_BLANK, DOTS_HERTZ) || isThere(&board.clock, readCycle68k(), TICKS_FRAME, DOTS_HERTZ);
}

static uint16_t systemRead(uint16_t blankBit) {
	bool const blank = isBlank();
	return (uint16_t) ((*hw.port[SYSTEM] & ~(uint32_t) blankBit) | (blank ? blankBit : 0));
}

// --- The plain boards ---

// The 8751 of a copy, which has a 68705 in its place that nobody has read: what it is seen to answer
static uint16_t tableAnswer(uint16_t command) {
	static const uint8_t asked[16] = { 0x14, 0x3B, 0x2C, 0x3F, 0x55, 0x22, 0x2B, 0x24, 0x28, 0x35, 0x1D, 0x21, 0x3E, 0x61, 0x53, 0x5B };
	for (unsigned i = 0; i < 16; i++) {
		if (command == (0x700 | asked[i])) {
			return (uint16_t) (0x700 | i);
		}
	}
	return 0;
}

static uint16_t controlsRead(uint32_t at) {
	switch (at) {
	case 0: return (uint16_t) *hw.port[INPUTS];
	case 2: return systemRead(hw.machine->guard == GUARD_NONE && hw.machine->copy && hw.machine->kind == PLAIN ? 0 : 0x80);
	case 4: return (uint16_t) *hw.port[SWITCHES];
	case 8:
		if (hw.machine->guard == GUARD_8751) {
			guardTo(nowTicks());
		}
		return hw.machine->guard == GUARD_8751 || hw.machine->guard == GUARD_TABLE ? board.answer : 0;
	default: return 0xFFFF;
	}
}

static uint16_t plainRead(uint32_t address, uint16_t mask) {
	(void) mask;
	uint32_t const at = address & 0xFFFFFE;
	if (at >= 0x240000 && at < 0x24E000) {
		if (at >= 0x242800 && at < 0x243000) {
			return board.spare242[(at - 0x242800) >> 1];
		}
		if (hw.machine->copy && at >= 0x24C880 && at < 0x24CC00) {
			return board.spare24C[(at - 0x24C880) >> 1];
		}
		return hw.machine->copy && at == 0x242024 ? 0xFFFF : mapsRead(plainPlaces, at);
	}
	if (at >= 0xFF8000 && at < 0xFF9000) {
		return at == 0xFF87EE ? (uint16_t) ((*hw.port[VBLANK] & ~1u) | isBlank()) : board.ram[(at & 0xFFF) >> 1];  // (the copy reads this one bit in its RAM)
	}
	if (at >= 0x30C000 && at < 0x30C00C) {
		return controlsRead(at - 0x30C000);
	}
	if (at >= 0x180000 && at < 0x181000 && hw.machine->guard >= GUARD_ROBOCOP) {
		return hw.machine->guard == GUARD_ROBOCOP ? sharedRead((at & 0xFFF) >> 1) : at < 0x180040 ? sharedRead((at & 0x3F) >> 1) : 0;
	}
	if (at == 0x300000 || at == 0x300008) {
		return (uint16_t) *hw.port[at == 0x300000 ? KNOB_1 : KNOB_2];
	}
	if (at >= 0x300010 && at < 0x300020 && (hw.machine->rule == RULE_BIRDTRY || hw.machine->rule == RULE_BANDIT)) {
		return upd4701Read(&board.ball[at >> 3 & 1], at >> 1 & 3, 0);
	}
	if (at >= 0x310000 && at < 0x310800) {
		return board.colors[(at & 0x7FF) >> 1];
	}
	if (at >= 0x314000 && at < 0x314800) {
		return board.blues[(at & 0x7FF) >> 1];
	}
	if ((at >= 0x31C000 && at < 0x31C800) || (at >= 0xFFC000 && at < 0xFFC800)) {
		return board.sprites[(at & 0x7FF) >> 1];
	}
	return 0;
}

static void plainControl(uint32_t at, uint16_t data, uint16_t mask) {
	switch (at) {
	case 0x0:
		wordWrite(&board.priority, data, mask);
		break;
	case 0x2:
		memcpy(board.shown, board.sprites, sizeof(board.shown));
		break;
	case 0x4:
		if (mask & 0xFF) {
			decoSoundLatch(nowTicks(), (uint8_t) data);
		}
		break;
	case 0x6:
		if (hw.machine->guard == GUARD_8751) {
			guardTo(nowTicks());
			board.command = data;
			board.near = (uint32_t) nowTicks() + BUSY;
			board.guard.int1 = board.ports[2] & 0x08 ? 1 : board.guard.int1;
		} else if (hw.machine->guard == GUARD_TABLE) {
			board.answer = tableAnswer(data);
			ask(ASKS_GUARD, true);
		}
		break;
	case 0x8:
		ask(ASKS_BLANK, false);
		break;
	case 0xE:
		if (hw.machine->guard == GUARD_8751 || hw.machine->guard == GUARD_TABLE) {
			guardTo(nowTicks());
			board.command = board.answer = 0;
		}
		break;
	default:
		break;
	}
}

static void plainWrite(uint32_t address, uint16_t data, uint16_t mask) {
	uint32_t const at = address & 0xFFFFFE;
	if (at >= 0x240000 && at < 0x24E000) {
		if (at >= 0x242800 && at < 0x243000) {
			wordWrite(&board.spare242[(at - 0x242800) >> 1], data, mask);
		} else if (hw.machine->copy && at >= 0x24C880 && at < 0x24CC00) {
			wordWrite(&board.spare24C[(at - 0x24C880) >> 1], data, mask);
		} else {
			mapsWrite(plainPlaces, at, data, mask);
		}
	} else if (at >= 0x30C010 && at < 0x30C020) {
		plainControl(at & 0xF, data, mask);
	} else if (at >= 0x180000 && at < 0x181000 && hw.machine->guard >= GUARD_ROBOCOP) {
		if (hw.machine->guard == GUARD_ROBOCOP ? (mask & 0xFF) != 0 : at < 0x180040) {
			sharedWrite((at & 0xFFF) >> 1, (uint8_t) data);
		}
	} else if (at >= 0x300000 && at < 0x300020 && !(at & 6) && mask & 0xFF) {
		upd4701Reset(&board.ball[at >> 4 & 1], at >> 3 & 1);
	} else if (at >= 0x310000 && at < 0x310800) {
		wordWrite(&board.colors[(at & 0x7FF) >> 1], data, mask);
	} else if (at >= 0x314000 && at < 0x314800) {
		wordWrite(&board.blues[(at & 0x7FF) >> 1], data, mask);
	} else if ((at >= 0x31C000 && at < 0x31C800) || (at >= 0xFFC000 && at < 0xFFC800) || (at >= 0xFFC800 && at < 0xFFD000 && hw.machine->guard == GUARD_HIPPODRM)) {
		wordWrite(&board.sprites[(at & 0x7FF) >> 1], data, mask);
	}
}

// --- slyspy's ---

static uint16_t slyspyRead(uint32_t address, uint16_t mask) {
	(void) mask;
	uint32_t const at = address & 0xFFFFFE;
	if (at == 0x244000) {
		board.step = (board.step + 1) & 3;
		return 0;
	}
	if (at >= 0x300000 && at < 0x302000) {
		return mapsRead(slyspyPlaces, at);
	}
	if (at >= 0x308000 && at < 0x308800) {
		return board.sprites[(at & 0x7FF) >> 1];
	}
	if (at >= 0x310000 && at < 0x310800) {
		return board.colors[(at & 0x7FF) >> 1];
	}
	switch (at) {
	case 0x314008: return (uint16_t) *hw.port[SWITCHES];
	case 0x31400A: return (uint16_t) *hw.port[INPUTS];
	case 0x31400C: return systemRead(0x08);
	case 0x31400E: return 0xFFFF;
	// (What it answers is what the games want to see, or a random number to one: MAME's guess is a counter of the picture's.)
	case 0x31C002: return 0x13;
	case 0x31C006: return 0x02;
	case 0x31C00C: return board.ram[0x2028 / 2] >> 8;
	default: return 0;
	}
}

static void slyspyWrite(uint32_t address, uint16_t data, uint16_t mask) {
	uint32_t const at = address & 0xFFFFFE;
	if (at == 0x24A000) {
		board.step = 0;
	} else if (at >= 0x240000 && at < 0x250000) {
		mapsWrite(slyspySteps[board.step], at, data, mask);
	} else if (at >= 0x300000 && at < 0x302000) {
		mapsWrite(slyspyPlaces, at, data, mask);
	} else if (at >= 0x308000 && at < 0x308800) {
		wordWrite(&board.sprites[(at & 0x7FF) >> 1], data, mask);
	} else if (at >= 0x310000 && at < 0x310800) {
		wordWrite(&board.colors[(at & 0x7FF) >> 1], data, mask);
	} else if (at == 0x314000 && mask & 0xFF) {
		decoSoundLatch(nowTicks(), (uint8_t) data);
	} else if (at == 0x314002) {
		wordWrite(&board.priority, data, mask);
	}
}

// --- midres's ---

static uint16_t midresRead(uint32_t address, uint16_t mask) {
	(void) mask;
	uint32_t const at = address & 0xFFFFFE;
	if (at >= 0x200000 && at < 0x341000) {
		return mapsRead(midresPlaces, at);
	}
	if (at >= 0x120000 && at < 0x120800) {
		return board.sprites[(at & 0x7FF) >> 1];
	}
	if (hw.machine->copy) {
		return at >= 0x180000 && at < 0x180010 ? controlsRead(at & 0xF) : at == 0x1A0000 || at == 0x1A0008 ? (uint16_t) *hw.port[at & 8 ? KNOB_2 : KNOB_1] : 0;
	}
	switch (at) {
	case 0x180000: return (uint16_t) *hw.port[INPUTS];
	case 0x180002: return (uint16_t) *hw.port[SWITCHES];
	case 0x180004: return (uint16_t) *hw.port[KNOB_1];
	case 0x180006: return (uint16_t) *hw.port[KNOB_2];
	case 0x180008: return systemRead(0x08);
	case 0x18000E: return 0xFFFF;
	default: return 0;
	}
}

static void midresWrite(uint32_t address, uint16_t data, uint16_t mask) {
	uint32_t const at = address & 0xFFFFFE;
	if (at >= 0x200000 && at < 0x341000) {
		mapsWrite(midresPlaces, at, data, mask);
	} else if (at >= 0x120000 && at < 0x120800) {
		wordWrite(&board.sprites[(at & 0x7FF) >> 1], data, mask);
	} else if (at >= 0x140000 && at < 0x140800) {
		wordWrite(&board.colors[(at & 0x7FF) >> 1], data, mask);
	} else if (at == 0x160000 || (at == 0x160010 && hw.machine->copy)) {
		wordWrite(&board.priority, data, mask);
	} else if (at == (hw.machine->copy ? 0x180014 : 0x1A0000) && mask & 0xFF) {
		decoSoundLatch(nowTicks(), (uint8_t) data);
	}
}

// --- The sound's own arrangements ---

static const struct DecoPlace plainSound[] = {
	{ 0x0800, 0x0801, DECO_OPN }, { 0x1000, 0x1001, DECO_OPL }, { 0x3000, 0x3000, DECO_LATCH }, { 0x3800, 0x3800, DECO_OKI } };
static const struct DecoPlace midresSound[] = {
	{ 0x108000, 0x108001, DECO_OPL }, { 0x118000, 0x118001, DECO_OPN }, { 0x130000, 0x130001, DECO_OKI }, { 0x138000, 0x138001, DECO_LATCH } };
enum { SLYSPY_PLACES = 6 };
static const struct DecoPlace slyspySound[4][SLYSPY_PLACES] = {
	{ { 0x0A0000, 0x0A0001, DECO_BOARD }, { 0x0D0000, 0x0D0001, DECO_BOARD },
		{ 0x090000, 0x090001, DECO_OPL }, { 0x0B0000, 0x0B0001, DECO_OPN }, { 0x0E0000, 0x0E0001, DECO_OKI }, { 0x0F0000, 0x0F0001, DECO_LATCH } },
	{ { 0x0A0000, 0x0A0001, DECO_BOARD }, { 0x0D0000, 0x0D0001, DECO_BOARD },
		{ 0x090000, 0x090001, DECO_OKI }, { 0x0C0000, 0x0C0001, DECO_LATCH }, { 0x0E0000, 0x0E0001, DECO_OPN }, { 0x0F0000, 0x0F0001, DECO_OPL } },
	{ { 0x0A0000, 0x0A0001, DECO_BOARD }, { 0x0D0000, 0x0D0001, DECO_BOARD },
		{ 0x090000, 0x090001, DECO_LATCH }, { 0x0B0000, 0x0B0001, DECO_OKI }, { 0x0C0000, 0x0C0001, DECO_OPN }, { 0x0F0000, 0x0F0001, DECO_OPL } },
	{ { 0x0A0000, 0x0A0001, DECO_BOARD }, { 0x0D0000, 0x0D0001, DECO_BOARD },
		{ 0x090000, 0x090001, DECO_OPL }, { 0x0C0000, 0x0C0001, DECO_OPN }, { 0x0E0000, 0x0E0001, DECO_LATCH }, { 0x0F0000, 0x0F0001, DECO_OKI } },
};

static void soundStepSet(uint8_t step) {
	board.soundStep = step;
	decoSoundPlaces(slyspySound[step], SLYSPY_PLACES);
}

static uint8_t soundStepRead(uint32_t address) {
	soundStepSet(address < 0x0D0000 ? (board.soundStep + 1) & 3 : 0);
	return 0xFF;
}

// --- The picture ---

static uint32_t four(unsigned x) {
	return (x & 15) * 0x11;
}

static void show(void) {
	if (arcPictureSkipped) {
		return;
	}
	static uint8_t sprites[HEIGHT][WIDTH];
	uint8_t lines[MAPS][WIDTH];
	uint32_t colors[COLORS];
	bool const flipped = bac06Flipped(&board.map[TEXT]);
	unsigned const p = board.priority;
	bool const early = hw.machine->kind == MIDRES;
	const uint32_t* const base[MAPS] = { colors + (early ? 256 : 0), colors + 512, colors + 768 };
	const uint32_t* const spriteColors = colors + (early ? 0 : 256);
	for (unsigned i = 0; i < COLORS; i++) {
		unsigned const c = board.colors[i];
		colors[i] = hw.machine->kind == PLAIN ? (c & 0xFF) << 16 | (c & 0xFF00) | (board.blues[i] & 0xFF) : four(c) << 16 | four(c >> 4) << 8 | four(c >> 8);
	}

	unsigned rear = SECOND, front = FIRST;
	bool rearAgain = false;             // the rear map's front dots are over the front map
	bool frontAgain = false;            // the front map's front dots are over the sprites
	uint8_t behind = 0, colorsBehind = 0;  // sprites with these bits in their color are behind the front map: mask and value
	bool textBelow = false;             // sprites are over the text
	switch (hw.machine->rule) {
	case RULE_HBARREL:
		behind = colorsBehind = 0x80;
		break;
	case RULE_BANDIT:
		rear = p == 7 ? FIRST : SECOND, front = p == 7 ? SECOND : FIRST;
		textBelow = p != 0 && p != 7;
		behind = 0, colorsBehind = p == 7 ? 0 : 1;  // (all of them or none)
		break;
	case RULE_BADDUDES:
		front = p & 1 ? FIRST : SECOND, rear = p & 1 ? SECOND : FIRST;
		rearAgain = p & 2, frontAgain = p & 4;
		break;
	case RULE_SLYSPY:
		frontAgain = p & 0x80;
		break;
	case RULE_BIRDTRY:
		rear = MAPS;
		colorsBehind = 1;
		break;
	default:
		front = p & 1 ? SECOND : FIRST, rear = p & 1 ? FIRST : SECOND;
		if (hw.machine->rule == RULE_PLAIN || !(p & 2)) {
			colorsBehind = 1;
		} else {
			behind = 0x80, colorsBehind = (hw.machine->rule == RULE_ROBOCOP) == ((p & 4) != 0) ? 0x80 : 0;
		}
		break;
	}
	if (hw.machine->rule == RULE_BADDUDES || hw.machine->rule == RULE_SLYSPY) {
		colorsBehind = 1;
	}

	const uint16_t* const list = hw.machine->kind == PLAIN ? board.shown : board.sprites;
	mxc06Draw(list, SPRITE_WORDS, &hw.tiles[3], flipped, board.frames & 1, TOP, TOP + HEIGHT, sprites);
	for (int y = 0; y < HEIGHT; y++) {
		uint32_t* const out = arcPicture + y * WIDTH;
		for (unsigned m = 0; m < MAPS; m++) {
			if (m == TEXT || m == front || m == rear) {
				bac06Line(&board.map[m], &hw.look[m], flipped, y + TOP, lines[m]);
			}
		}
		const uint8_t *const text = lines[TEXT], *const f = lines[front], *const r = rear < MAPS ? lines[rear] : NULL, *const s = sprites[y];
		for (unsigned x = 0; x < WIDTH; x++) {
			uint32_t c = r ? base[rear][r[x]] : colors[768];
			bool over = false;
			if (f[x] & 15) {
				c = base[front][f[x]];
			}
			if (rearAgain && (r[x] & 0x88) == 0x88) {
				c = base[rear][r[x]];
			}
			if (s[x] && ((s[x] & behind) != colorsBehind || !(f[x] & 15))) {
				c = spriteColors[s[x]];
				over = textBelow;
			}
			if (frontAgain && (f[x] & 0x88) == 0x88) {
				c = base[front][f[x]];
			}
			if (text[x] & 15 && !over) {
				c = base[TEXT][text[x]];
			}
			out[x] = c;
		}
	}
}

// --- Loading ---

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) CPU_HERTZ * arcCpuPercent / 100;
	board.guardClock.hertz = GUARD_HERTZ, board.guardClock.base = (uint64_t) BASE_HERTZ * ARC_8051_DIVIDER;
	board.helperClock.hertz = arcMameLike ? HELPER_MAME : HELPER_HERTZ;
	board.clock.base = board.helperClock.base = BASE_HERTZ;
}

static void stateLoaded(void) {
	arc68kLoaded(&board.cpu);
	arc8051Loaded(&board.guard);
	if (hw.machine->guard >= GUARD_ROBOCOP) {
		arc6280Loaded(&board.helper);
	}
	clocksSet();
	board.clock.rest %= board.clock.base, board.guardClock.rest %= board.guardClock.base, board.helperClock.rest %= board.helperClock.base;
	board.asks &= 7, board.late &= 1, board.step &= 3, board.soundStep &= 3, board.near = board.near > BUSY ? 0 : board.near;
	if (hw.machine->kind == SLYSPY) {
		soundStepSet(board.soundStep);
	}
}

static void unload(void) {
	for (unsigned i = 0; i < 4; i++) {
		arcTilesFree(&hw.tiles[i]);
	}
	memset(&hw, 0, sizeof(hw));
}

static bool tilesLoad(struct ArcTiles* t, const char* tag, bool small) {
	const struct ArcMemory* const from = arcMemory(tag);
	if (!from || !from->size) {
		*t = (struct ArcTiles) { NULL, 0, 0, 0 };
		return true;  // (birdtry has no second map)
	}
	uint32_t const quarter = (uint32_t) from->size / 4 * 8, bytes = small ? 8 : 32;
	struct ArcLayout l = { .width = small ? 8 : 16, .height = small ? 8 : 16, .planes = 4, .count = quarter / 8 / bytes, .step = bytes * 8 };
	static const uint8_t smallPlanes[4] = { 0, 2, 1, 3 }, largePlanes[4] = { 1, 3, 0, 2 };
	for (unsigned i = 0; i < 4; i++) {
		l.plane[i] = quarter * (small ? smallPlanes[i] : largePlanes[i]);
	}
	for (unsigned i = 0; i < 16; i++) {
		l.x[i] = small ? i : i < 8 ? 128 + i : i - 8;
		l.y[i] = i * 8;
	}
	return arcTilesLoad(t, from, &l);
}

static void unscramble(struct ArcMemory* m) {  // the HuC6280s' programs have two bits of each byte the other way round
	for (size_t i = 0; i < m->size; i++) {
		uint8_t const d = m->data[i];
		m->data[i] = (uint8_t) ((d & 0x7E) | (d & 1) << 7 | d >> 7);
	}
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "INPUTS", "SYSTEM", "DSW", "AN0", "AN1", "track_0", "track_1", "track_2", "track_3", "VBLANK" };
	memset(&hw, 0, sizeof(hw));
	for (unsigned i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		hw.machine = !strcmp(arcGame.set->machine, machines[i].name) ? &machines[i] : hw.machine;
	}
	struct ArcMemory *const program = arcMemory("maincpu"), *const sound = arcMemory("audiocpu"), *const helper = arcMemory("sub"), *const guard = arcMemory("mcu");
	const struct ArcMemory* const samples = arcMemory("oki");
	uint32_t const programSize = hw.machine && hw.machine->kind == MIDRES ? 0x80000 : 0x60000;
	bool const good = hw.machine && program && program->size >= programSize && sound && sound->size >= 0x10000 && samples && arcMemory("sprites")
		&& (hw.machine->guard != GUARD_8751 || (guard && guard->size >= 0x1000)) && (hw.machine->guard < GUARD_ROBOCOP || (helper && helper->size >= 0x10000))
		&& tilesLoad(&hw.tiles[0], "char", true) && tilesLoad(&hw.tiles[1], "tiles1", false) && tilesLoad(&hw.tiles[2], "tiles2", false)
		&& tilesLoad(&hw.tiles[3], "sprites", false);
	if (!good) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	enum Kind const kind = (enum Kind) hw.machine->kind;
	bool const plainCopy = hw.machine->copy && kind == MIDRES;
	hw.look[TEXT] = (struct Bac06Look) { .small = &hw.tiles[0], .large = &hw.tiles[0] };
	hw.look[FIRST] = (struct Bac06Look) { .small = &hw.tiles[1], .large = &hw.tiles[1], .plain = plainCopy };
	hw.look[SECOND] = (struct Bac06Look) { .small = &hw.tiles[2], .large = &hw.tiles[2], .plain = plainCopy };
	hw.look[TEXT].large = NULL, hw.look[FIRST].small = hw.look[SECOND].small = NULL;

	arcWordsToHost(program->data, program->size);
	memset(&bus, 0, sizeof(bus));
	bus.acknowledge = acknowledge;
	arc68kMap(&bus, 0x000000, programSize - 1, program->data, NULL);
	uint32_t ramAt = 0xFF8000;
	if (kind == PLAIN) {
		bus.readOther = plainRead, bus.writeOther = plainWrite;
		arc68kMap(&bus, 0x243000, 0x243FFF, board.spare242 + 0x400, board.spare242 + 0x400);
		arc68kMap(&bus, 0x244000, 0x245FFF, board.map[TEXT].map[0], board.map[TEXT].map[0]);
		arc68kMap(&bus, 0x318000, 0x31BFFF, board.ram, board.ram);
		arc68kMap(&bus, 0xFF8000, 0xFFBFFF, board.ram, board.ram);
		if (hw.machine->copy) {
			arc68kMap(&bus, 0xFF8000, 0xFF8FFF, NULL, board.ram);
		}
	} else if (kind == SLYSPY) {
		bus.readOther = slyspyRead, bus.writeOther = slyspyWrite;
		arc68kMap(&bus, ramAt = 0x304000, 0x307FFF, board.ram, board.ram);
	} else {
		bus.readOther = midresRead, bus.writeOther = midresWrite;
		arc68kMap(&bus, ramAt = 0x100000, 0x103FFF, board.ram, board.ram);
		arc68kMap(&bus, 0x320000, 0x321FFF, board.map[TEXT].map[0], board.map[TEXT].map[0]);
	}
	if (hw.machine->guard == GUARD_8751) {
		guardBus = (struct Arc8051Bus) { .rom = guard->data, .mask = 0xFFF, .in = guardIn, .out = guardOut };
	}
	if (hw.machine->guard >= GUARD_ROBOCOP) {
		memset(&helperBus, 0, sizeof(helperBus));
		helperBus.readOther = helperRead, helperBus.writeOther = helperWrite;
		arc6280Map(&helperBus, 0x000000, 0x00FFFF, helper->data, NULL);
		arc6280Map(&helperBus, 0x1F0000, 0x1F1FFF, board.helperRam, board.helperRam);
	}
	if (hw.machine->guard == GUARD_HIPPODRM) {
		unscramble(helper);
		// (Four calls that would look at more of the guard, which nobody has worked out, return at once.)
		static const uint16_t calls[4] = { 0x189, 0x1AF, 0x1DB, 0x21A };
		for (unsigned i = 0; i < 4; i++) {
			helper->data[calls[i]] = 0x60;
		}
	}

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) BASE_HERTZ / TICKS_FRAME;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { ARC_BIG(board.ram), sizeof(board.ram), ramAt };
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.sprites, sizeof(board.sprites), 0 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) board.map[TEXT].map[0], 0x2000, 0 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) board.map[FIRST].map[0], 0x800, 0 };
	arcWatched[4] = (struct ArcWork) { (uint8_t*) board.map[SECOND].map[0], 0x800, 0 };
	arcWatched[5] = (struct ArcWork) { (uint8_t*) board.colors, sizeof(board.colors), 0 };
	arcWatched[6] = (struct ArcWork) { (uint8_t*) board.blues, sizeof(board.blues), 0 };
	arcWatched[7] = (struct ArcWork) { (uint8_t*) board.map[FIRST].rows, sizeof(board.map[0].rows), 0 };
	arcStatePart(&board, sizeof(board), stateLoaded);

	bool const huc = kind != PLAIN && !hw.machine->copy;
	struct DecoSound parts = {
		.cpu = huc ? DECO_6280 : DECO_6502, .kind = ARC_65C02, .hertz = 1500000, .program = sound->data, .programFrom = huc ? 0 : 0x8000,
		.ramFrom = huc ? 0x1F0000 : 0, .ramSize = huc ? 0x2000 : 0x800, .places = plainSound, .count = 4,
		.opn = 1500000, .opl = 3000000, .opl2 = true, .oki = { 1000000 }, .samples = { samples },
		.fmGain = 0.32, .psgGain = 0.81, .oplGain = 0.32, .okiGain = { 0.66 }, .opnAsks = !huc && kind == PLAIN, .oplAsks = true, .latchNmi = true };
	if (kind != PLAIN) {
		parts.fmGain = parts.oplGain = 0.35, parts.psgGain = 0.90, parts.okiGain[0] = 0.80;
	}
	if (kind == SLYSPY) {
		unscramble(sound);
		// (Its crystal's 6 MHz by 3, as everywhere? Its music then has notes that hang, says MAME, so the chip may divide by 2 here: a pin chooses.)
		parts.hertz = 3000000, parts.read = soundStepRead, parts.places = slyspySound[0], parts.count = SLYSPY_PLACES;
	} else if (huc) {
		parts.hertz = 2000000, parts.places = midresSound;
	}
	parts.oki[0] = kind == MIDRES ? 1056000 : 1000000;
	decoSoundLoad(&parts, BASE_HERTZ);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	memset(board.ports, 0xFF, sizeof(board.ports));
	arc8051Reset(&board.guard);
	arc68kPower(&board.cpu, &bus);
	if (hw.machine->guard >= GUARD_ROBOCOP) {
		arc6280Power(&board.helper, &helperBus);
	}
	decoSoundPower();
	if (hw.machine->kind == SLYSPY) {
		soundStepSet(0);
	}
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

// From one blank's start to the next
static void frame(void) {
	clocksSet();
	for (unsigned i = 0; i < 2; i++) {
		upd4701Move(&board.ball[i], 0, *hw.port[TRACK_0 + 2 * i]);
		upd4701Move(&board.ball[i], 1, *hw.port[TRACK_1 + 2 * i]);
	}
	if (!board.late) {
		ask(ASKS_BLANK, true);
		if (hw.machine->guard == GUARD_HIPPODRM) {
			arc6280Line(&board.helper, HUC6280_IRQ2, true);
		}
	}
	board.late = 0;
	uint64_t const step = hw.machine->guard == GUARD_NONE || hw.machine->guard == GUARD_TABLE ? TICKS_FRAME : TICKS_LINE / hw.machine->slices;
	for (uint64_t t = 0; t < TICKS_FRAME;) {
		uint64_t const next = t < board.near ? t + NEAR : t - t % step + step;
		t = next < TICKS_FRAME ? next : TICKS_FRAME;
		arc68kRun(&board.cpu, &bus, cyclesBefore(&board.clock, t, DOTS_HERTZ));
		guardTo(t);
		if (t == TICKS_BLANK && hw.machine->guard == GUARD_HIPPODRM) {
			arc6280Line(&board.helper, HUC6280_IRQ2, false);
		}
	}
	board.near = board.near > TICKS_FRAME ? board.near - TICKS_FRAME : 0;
	show();
	board.frames++;

	static int32_t sums[2 * ARC_SOUND_MAX];
	arcSoundFinish(sums, decoSoundFrame(TICKS_FRAME, sums));
	arc68kFrame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
	if (hw.machine->guard == GUARD_8751) {
		board.guard.clock -= arcClockFrame(&board.guardClock, TICKS_FRAME);
	} else if (hw.machine->guard >= GUARD_ROBOCOP) {
		arc6280Frame(&board.helper, arcClockFrame(&board.helperClock, TICKS_FRAME));
	}
}

static void mode(void) {
}

const struct ArcBoard dec0Board = { "Data East's boards of 1987 to 1990 with a 68000", load, unload, power, frame, mode };
