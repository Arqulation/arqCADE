/* Copyright (c) Pierpaolo Prazzoli, Bryan McPhail, Stephane Humbert, Angelo Salese
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's alpha/alpha68k.cpp and alpha68k_v.cpp (BSD-3-Clause). */

// Alpha Denshi's 68000 boards of 1987 to 1989: a 68000, a microcontroller that counts the coins, columns of sprites under a map of letters, and a Z80 with
// a YM2203, a YM2413 and a DAC. The microcontroller's program isn't known. Each time the main one reads a word in its window it leaves an answer in
// the same word of the memory they share.

#include "alpha68k.h"

#include <stdio.h>
#include <string.h>

#include "../dac.h"
#include "../tiles.h"
#include "../ym2203.h"
#include "../ym2413.h"
#include "alphaspr.h"

enum {
	BASE = 72000000, TICKS_LINE = ALPHA_LINE_DOTS * 12, TICKS = TICKS_LINE * ALPHA_LINES, CLOCKS_LINE = TICKS_LINE / 12,
	SOUND_HERTZ = 6000000, OPN_HERTZ = SOUND_HERTZ / 2, OPLL_HERTZ = 3579545, DAC_STEPS = 2 * YM2203_PSG,
	PENS = 16, HUES = 4096, LETTERS = 0x800, OBJECTS = 0x4000, SHARED = 0x2000, SOUND_RAM = 0x800, BANK = 0x4000, BANKS = 32,
};
enum Kind { SECOND, THIRD, FIFTH };  // the maker's numbers
enum Port { IN0, IN1, IN2, IN3, IN4, IN5, IN6, PORTS };

struct Machine {
	const char *name, *init;             // the second one where two boards have the first in common, or NULL
	enum Kind kind;
	uint8_t level;                       // of the interrupt that comes with each blank
	uint16_t asks;                       // how often the microcontroller asks for one of level 2 in a second
	uint16_t acrossBit, downBit, tileMask;
};
static const struct Machine machines[] = {
	{ "alpha68k_II", NULL, SECOND, 3, 0, 0x4000, 0x8000, 0x3FFF },
	{ "btlfieldb", NULL, SECOND, 1, 240, 0x4000, 0x8000, 0x3FFF },
	{ "goldmedal", "goldmedl", SECOND, 1, 100, 0x4000, 0x8000, 0x3FFF },
	{ "goldmedal", "goldmedla", THIRD, 1, 100, 0x4000, 0x8000, 0x3FFF },
	{ "alpha68k_V", NULL, FIFTH, 3, 0, 0x4000, 0x8000, 0x3FFF },
	{ "skyadventure", NULL, FIFTH, 3, 0, 0, 0x8000, 0x7FFF },
	{ "gangwars", NULL, FIFTH, 3, 0, 0x8000, 0, 0x7FFF },
};
// What the microcontroller answers in each game
struct Answers {
	const char* init;
	bool inverted;                       // the players' controls are
	uint16_t number;                     // of the microcontroller, that the program asks for; the second kind of board has the same for all
	uint8_t coins[2];                    // for a coin in each slot; COUNTS: it counts them by itself, by the switches
	bool upright;                        // the switches for that aren't inverted
	uint8_t idle;                        // when there is none
};
enum { COUNTS = 0x22 };
static const struct Answers answers[] = {
	{ "timesold", false, 0x8713, { COUNTS, COUNTS }, false, 0 }, { "timesold1", true, 0x8713, { COUNTS, COUNTS }, false, 0 },
	{ "btlfield", true, 0x8713, { COUNTS, COUNTS }, false, 0 }, { "btlfieldb", true, 0x8713, { COUNTS, COUNTS }, true, 0 },
	{ "skysoldr", false, 0x8713, { COUNTS, COUNTS }, false, 0 }, { "goldmedl", false, 0x8713, { 0x23, 0x24 }, false, 0x21 },
	{ "goldmedla", false, 0x8713, { 0x23, 0x24 }, false, 0x21 }, { "skyadvnt", false, 0x8814, { COUNTS, COUNTS }, false, 0 },
	{ "skyadvntu", false, 0x8814, { 0x23, 0x24 }, false, 0 }, { "gangwarsu", false, 0x8512, { 0x23, 0x24 }, false, 0 },
	{ "gangwars", false, 0x8512, { 0x23, 0x24 }, false, 0 }, { "sbasebal", false, 0x8512, { 0x23, 0x24 }, false, 0 },
	{ "sbasebalj", false, 0x8512, { 0x23, 0x24 }, false, 0 },
};

static struct {
	struct Arc68k cpu;
	struct ArcZ80 sound;
	struct ArcClock clock, soundClock, opllClock, askClock, wakeClock;
	struct Ym2203 opn;
	struct Ym2413 opll;
	struct ArcDac dac;
	int64_t asked, woken;                // how many of the microcontroller's interrupts and of the sound Z80's NMIs this frame has had
	uint16_t shared[SHARED], letters[LETTERS], objects[OBJECTS], hues[HUES];
	uint8_t soundRam[SOUND_RAM];
	uint8_t dim[HUES / 8];
	uint8_t flip, bank, outputs, latch;
	uint8_t blankAsks, cpuAsks;          // the interrupts wanted of the main processor
	uint8_t coinSeen, credits, paid[2];
	uint8_t soundBank, wakes, portA, late, spare[2];
} board;
static struct {
	const struct Machine* machine;
	const struct Answers* answers;
	const uint32_t* port[PORTS];
	const uint8_t* sound;
	struct ArcTiles text, sprites;
	unsigned hues;
} hw;
static struct Arc68kBus bus;
static struct ArcZ80Bus soundBus;
static uint16_t textPens[PENS][PENS], solidPens[PENS][PENS], objectPens[256][PENS];
static struct ArcStream fm, psg, notes, spoken;

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arc68kNow());
}

// --- The sound ---

static void opllTo(uint64_t ticks) {
	ym2413To(&board.opll, arcCycles(&board.opllClock, ticks), &notes);
}
static void opnTo(int64_t cycle) {
	ym2203To(&board.opn, cycle / 2, &fm, &psg);
}

static void wakeSet(void) {
	board.sound.event = arcCycles(&board.soundClock, arcTicks(&board.wakeClock, board.woken + 1)) + 1;
}

static void soundEvent(int64_t now) {
	(void) now;
	board.woken++;
	board.sound.nmi |= board.wakes;
	wakeSet();
}

// The YM2203's port A says whether the Z80 is to be woken.
static void portWrite(void) {
	enum { MODES = 7, PORT_A = 14, IS_OUTPUT = 0x40, NONE = 0xFF };
	uint8_t const pins = board.opn.psg.regs[MODES] & IS_OUTPUT ? board.opn.psg.regs[PORT_A] : NONE;
	if (pins != NONE) {
		board.wakes = !pins && board.portA ? 1 : pins && !board.portA ? 0 : board.wakes;
		board.portA = pins & 1;
	}
}

static uint8_t soundIn(uint16_t port) {
	(void) port;
	return board.latch;
}

static void bankSet(void) {
	arcZ80Map(&soundBus, 0xC000, 0xFFFF, hw.sound + board.soundBank * BANK, NULL);
}

static void soundOut(uint16_t port, uint8_t data) {
	int64_t const now = arcZ80Now();
	switch (port & 15) {
	case 0x0: case 0x1: board.latch = 0; break;
	case 0x8: case 0x9:
		arcDacTo(&board.dac, DAC_STEPS, now, &spoken);
		arcDacWrite(&board.dac, data);
		break;
	case 0xA: case 0xB:
		opllTo(arcTicks(&board.soundClock, now));
		ym2413Write(&board.opll, port & 1, data);
		break;
	case 0xC: case 0xD:
		opnTo(now);
		ym2203Write(&board.opn, port & 1, data, now / 2);
		if (port & 1 && (board.opn.address == 7 || board.opn.address == 14)) {
			portWrite();
		}
		break;
	case 0xE: case 0xF:
		board.soundBank = data & (BANKS - 1);
		bankSet();
		break;
	default: break;
	}
}

static void soundTo(uint64_t ticks) {
	arcZ80Run(&board.sound, &soundBus, arcCycles(&board.soundClock, ticks));
}

// --- The picture ---

static struct ArcCell letterCell(unsigned column, unsigned row) {
	enum { SOLID = 0x10 };
	const uint16_t* const word = &board.letters[2 * (column * 32 + row)];
	return (struct ArcCell) { .tile = (uint32_t) board.bank << 8 | word[0], .pens = (word[1] & SOLID ? solidPens : textPens)[word[1] & 15] };
}

static struct AlphaPicture pictureNow(void) {
	const struct Machine* const m = hw.machine;
	return (struct AlphaPicture) {
		.sprites = { .tiles = &hw.sprites, .ram = board.objects, .pens = objectPens, .groupMask = (uint16_t) (hw.hues / PENS - 1), .tileMask = m->tileMask,
			.acrossBit = m->acrossBit, .downBit = m->downBit, .fine = 1, .late = true, .turned = board.flip },
		.hues = { board.hues, board.dim, hw.hues }, .text = &hw.text, .letter = letterCell,
	};
}

// --- The microcontroller ---

static uint8_t portByte(enum Port n) {
	return (uint8_t) *hw.port[n];
}

static void answer(unsigned at, uint8_t data) {
	board.shared[at] = (uint16_t) ((board.shared[at] & 0xFF00) | data);
}

// The program asks whether a coin has come in. Of some games it counts them itself, with a table for each slot: so many coins, so many credits.
static void coinAsk(unsigned from) {
	enum { COIN = 0x29, CREDITS = 0x22 };
	static const uint8_t second[2][8][2] = {
		{ { 1, 1 }, { 1, 2 }, { 1, 3 }, { 1, 4 }, { 1, 5 }, { 1, 6 }, { 2, 3 }, { 3, 2 } }, { { 1, 1 }, { 2, 1 }, { 3, 1 }, { 4, 1 }, { 5, 1 }, { 6, 1 }, { 7, 1 }, { 8, 1 } },
	}, fifth[2][8][2] = {
		{ { 1, 1 }, { 1, 5 }, { 1, 3 }, { 2, 3 }, { 1, 2 }, { 1, 6 }, { 1, 4 }, { 3, 2 } }, { { 1, 1 }, { 5, 1 }, { 3, 1 }, { 7, 1 }, { 2, 1 }, { 6, 1 }, { 4, 1 }, { 8, 1 } },
	};
	bool const isFifth = hw.machine->kind == FIFTH;
	unsigned const slots = portByte(IN2) & 3;
	if (slots == 3) {
		board.coinSeen = false;
	}
	if (slots == 3 || board.coinSeen) {
		answer(from + COIN, hw.answers->idle);
		return;
	}
	unsigned const slot = slots & 1 ? 1 : 0, switches = portByte(IN4) ^ (hw.answers->upright ? 0 : 0xFF);
	answer(from + COIN, hw.answers->coins[slot]);
	answer(from + CREDITS, 0);
	board.coinSeen = true;
	if (hw.answers->coins[slot] == COUNTS) {
		const uint8_t* const price = (isFifth ? fifth : second)[slot][switches >> (isFifth ? 1 : 0) & 7];
		bool const enough = ++board.paid[slot] == price[0];
		board.credits = enough ? price[1] : 0;
		board.paid[slot] = enough ? 0 : board.paid[slot];
	}
}

static void windowRead(unsigned at) {
	enum { SWITCHES = 0x00, CREDITS = 0x22, COIN = 0x29, NUMBER = 0xFE, AGAIN = 0x1F00, FIRST_SWITCHES = 0x163 };
	unsigned const from = hw.machine->kind == FIFTH ? at & AGAIN : 0, what = at - from;
	if (from && from != AGAIN) {
		return;
	}
	if (what == SWITCHES) {
		answer(at, portByte(IN4));
	} else if (what == CREDITS && !from) {
		answer(at, board.credits);
	} else if (what == COIN) {
		coinAsk(from);
		if (from) {
			board.shared[FIRST_SWITCHES] = (uint16_t) ((board.shared[FIRST_SWITCHES] & 0xFF) | portByte(IN4) << 8);
		}
	} else if (what == NUMBER || what == NUMBER + 1) {
		answer(at, (uint8_t) (hw.answers->number >> (what & 1 ? 0 : 8)));
	}
}

// --- The main processor ---

static void irqSet(void) {
	enum { ASK_LEVEL = 2 };
	arc68kIrq(&board.cpu, board.blankAsks && hw.machine->level > ASK_LEVEL ? hw.machine->level : board.cpuAsks ? ASK_LEVEL : board.blankAsks ? hw.machine->level : 0);
}

static void taken(int level) {
	board.blankAsks = level == hw.machine->level ? 0 : board.blankAsks;
	board.cpuAsks = level == 2 ? 0 : board.cpuAsks;
	irqSet();
}

static uint16_t dialBits(enum Port n) {
	return (uint16_t) ~(1u << (*hw.port[n] & 15));
}

static uint16_t mainRead(uint32_t address, uint16_t mask) {
	enum { WINDOW = 0x300000 };
	(void) mask;
	bool const second = hw.machine->kind == SECOND;
	uint32_t const at = address & ~1u;
	uint16_t data = 0;
	if (at >= WINDOW && at < WINDOW + (hw.machine->kind == FIFTH ? 0x4000 : 0x200)) {
		windowRead((at - WINDOW) >> 1);
		return 0;
	}
	switch (at) {
	case 0x080000: data = (uint16_t) (portByte(IN0) | portByte(IN1) << 8); break;
	case 0x0C0000:
		if (!second) {
			return (uint16_t) *hw.port[IN3];
		}
		data = (uint16_t) (portByte(IN3) | dialBits(IN5) << 8);
		break;
	case 0x0C8000: data = second ? (uint16_t) (dialBits(IN6) << 8) : 0; break;
	case 0x0D0000: data = second ? (uint16_t) ((dialBits(IN6) << 4 & 0xF000) | (dialBits(IN5) & 0x0F00)) : 0; break;
	default: return 0;
	}
	return hw.answers->inverted && (second || at == 0x080000) ? (uint16_t) ~data : data;
}

static void mainWrite(uint32_t address, uint16_t data, uint16_t mask) {
	enum { TEXT_AT = 0x100000, OBJECTS_AT = 0x200000, WINDOW = 0x300000, HUES_AT = 0x400000, OUTPUTS = 0x0C0000, FLIP = 0x2D };
	uint32_t const at = address & ~1u;
	bool const second = hw.machine->kind == SECOND;
	if (at >= TEXT_AT && at < TEXT_AT + 2 * LETTERS) {  // (8 bits wide)
		board.letters[(at - TEXT_AT) >> 1] = data & 0xFF;
	} else if (at >= OBJECTS_AT && at < OBJECTS_AT + 2 * OBJECTS) {
		struct AlphaPicture const picture = pictureNow();
		alphaPictureWrite(&picture, board.objects, (at - OBJECTS_AT) >> 1, data, mask, (unsigned) (nowTicks() / TICKS_LINE));
	} else if (at >= HUES_AT && at < HUES_AT + 2 * hw.hues) {
		struct AlphaHues const hues = { board.hues, board.dim, hw.hues };
		alphaHueWrite(&hues, (at - HUES_AT) >> 1, data, mask);
	} else if (at == WINDOW + 2 * FLIP || (hw.machine->kind == FIFTH && at == WINDOW + 0x3E00 + 2 * FLIP)) {
		board.flip = mask & 0xFF ? data & 1 : board.flip;
	} else if (at == 0x080000) {
		if (!second && mask & 0xFF00) {
			board.bank = data >> 8 & 15;
		}
		if (mask & 0xFF) {
			soundTo(nowTicks());
			board.latch = (uint8_t) data;
		}
	} else if (at >= OUTPUTS && at < OUTPUTS + 0x80 && !(at & 6) && mask & 0xFF) {  // eight outputs, by the address alone
		uint8_t const bit = (uint8_t) (1 << (at >> 3 & 7));
		board.outputs = at & 0x40 ? board.outputs | bit : board.outputs & (uint8_t) ~bit;
		board.bank = second ? board.outputs >> 4 & 7 : board.bank;
	}
}

// --- Loading ---

static bool tilesLoad(void) {
	const struct ArcMemory *const text = arcMemory("tiles"), *const sprites = arcMemory("sprites");
	if (!text || !sprites) {
		return false;
	}
	bool const second = hw.machine->kind == SECOND;
	static const uint8_t across[8] = { 132, 128, 196, 192, 4, 0, 68, 64 };
	struct ArcLayout l = { .width = 8, .height = 8, .planes = 4, .count = (uint32_t) (text->size / 32), .step = 256, .plane = { 0, second ? 4 : 1, second ? 8 : 2, second ? 12 : 3 } };
	struct ArcLayout large = { .width = 16, .height = 16, .planes = 4, .count = (uint32_t) (sprites->size / 128), .step = 1024, .plane = { 0, 8, 16, 24 } };
	for (unsigned i = 0; i < 16; i++) {
		large.x[i] = i < 8 ? 512 + 7 - i : 15 - i, large.y[i] = i * 32;
		if (i < 8) {
			l.x[i] = second ? i < 4 ? 128 + 3 - i : 7 - i : across[i], l.y[i] = i * (second ? 16 : 8);
		}
	}
	return arcTilesLoad(&hw.text, text, &l) && arcTilesLoad(&hw.sprites, sprites, &large);
}

static void clocksSet(void) {
	board.clock.hertz = (hw.machine->kind == SECOND ? 8000000ull : 10000000ull) * arcCpuPercent / 100;
	board.soundClock.hertz = SOUND_HERTZ, board.opllClock.hertz = OPLL_HERTZ, board.askClock.hertz = hw.machine->asks;
	board.wakeClock.hertz = hw.machine->kind == SECOND ? 2 * 7614 : 15625;  // (halves: the other one's come with every second line)
	board.clock.base = board.soundClock.base = board.opllClock.base = board.askClock.base = BASE;
	board.wakeClock.base = 2ull * BASE;
}

static void stateLoaded(void) {
	clocksSet();
	struct ArcClock* const all[] = { &board.clock, &board.soundClock, &board.opllClock, &board.askClock, &board.wakeClock };
	for (unsigned i = 0; i < sizeof(all) / sizeof(all[0]); i++) {
		all[i]->rest %= all[i]->base;
	}
	arc68kLoaded(&board.cpu);
	arcZ80Loaded(&board.sound);
	ym2203Loaded(&board.opn);
	ym2413Loaded(&board.opll);
	arcDacLoaded(&board.dac, DAC_STEPS);
	arcStreamLoaded(&fm);
	arcStreamLoaded(&psg);
	arcStreamLoaded(&notes);
	arcStreamLoaded(&spoken);
	board.soundBank &= BANKS - 1, board.bank &= 15;
	board.flip = board.flip != 0;
	bankSet();
}

static void unload(void) {
	arcTilesFree(&hw.text);
	arcTilesFree(&hw.sprites);
	memset(&hw, 0, sizeof(hw));
}

static void busMake(const struct ArcMemory* program) {
	const uint16_t* const rom = (const uint16_t*) (const void*) program->data;
	uint32_t const shared = hw.machine->kind == SECOND ? 0x1000 : 0x4000;
	memset(&bus, 0, sizeof(bus));
	arc68kMap(&bus, 0x000000, 0x03FFFF, rom, NULL);
	arc68kMap(&bus, 0x040000, 0x040000 + shared - 1, board.shared, board.shared);
	arc68kMap(&bus, 0x100000, 0x100FFF, board.letters, NULL);
	arc68kMap(&bus, 0x200000, 0x207FFF, board.objects, NULL);
	arc68kMap(&bus, 0x400000, 0x400000 + 2 * hw.hues - 1, board.hues, NULL);
	if (program->size >= 0x80000) {
		arc68kMap(&bus, 0x800000, 0x83FFFF, rom + 0x20000, NULL);
	}
	bus.readOther = mainRead, bus.writeOther = mainWrite, bus.acknowledge = taken;
	memset(&soundBus, 0, sizeof(soundBus));
	arcZ80Map(&soundBus, 0x0000, 0x7FFF, hw.sound, NULL);
	arcZ80Map(&soundBus, 0x8000, 0x87FF, board.soundRam, board.soundRam);
	soundBus.in = soundIn, soundBus.out = soundOut, soundBus.event = soundEvent;
	bankSet();
	arcWatched[0] = (struct ArcWork) { (uint8_t*) board.shared, sizeof(board.shared), 0x040000 };
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.letters, sizeof(board.letters), 0x100000 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) board.objects, sizeof(board.objects), 0x200000 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) board.hues, sizeof(board.hues), 0x400000 };
	arcWatched[4] = (struct ArcWork) { board.soundRam, sizeof(board.soundRam), 0 };
	arcWork = arcWatched[0];
}

// This set's program finds that its microcontroller isn't the right one and stops: MAME leaves out the jump and the test of the program's sum.
static void checksLeaveOut(uint16_t* rom) {
	enum { NOTHING = 0x4E71 };
	static const uint16_t places[] = { 0xB672, 0x44E, 0x450, 0x458, 0x45A };
	for (unsigned i = 0; i < sizeof(places) / sizeof(places[0]); i++) {
		rom[places[i] / 2] = NOTHING;
	}
}

static bool load(char* problem, size_t size) {
	static const char* const ports[PORTS] = { "IN0", "IN1", "IN2", "IN3", "IN4", "IN5", "IN6" };
	memset(&hw, 0, sizeof(hw));
	for (unsigned i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		bool const same = !strcmp(machines[i].name, arcGame.set->machine) && (!machines[i].init || !strcmp(machines[i].init, arcGame.set->init));
		hw.machine = same ? &machines[i] : hw.machine;
	}
	for (unsigned i = 0; i < sizeof(answers) / sizeof(answers[0]); i++) {
		hw.answers = strcmp(answers[i].init, arcGame.set->init) ? hw.answers : &answers[i];
	}
	struct ArcMemory* const program = arcMemory("maincpu");
	const struct ArcMemory* const player = arcMemory("audiocpu");
	if (!hw.machine || !hw.answers || !program || program->size < 0x40000 || !player || player->size < BANK * BANKS || !tilesLoad()) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	hw.sound = player->data, hw.hues = hw.machine->kind == SECOND ? HUES / 2 : HUES;
	arcWordsToHost(program->data, program->size);
	if (!strcmp(arcGame.set->init, "sbasebal")) {
		checksLeaveOut((uint16_t*) (void*) program->data);
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(ports[i]);
	}
	for (unsigned i = 0; i < 256 * PENS; i++) {
		objectPens[i / PENS][i % PENS] = i % PENS ? (uint16_t) i : ARC_CLEAR;
		if (i < PENS * PENS) {
			textPens[i / PENS][i % PENS] = objectPens[i / PENS][i % PENS], solidPens[i / PENS][i % PENS] = (uint16_t) i;
		}
	}
	busMake(program);
	arcOutput.width = ALPHA_SIDE, arcOutput.height = ALPHA_HEIGHT, arcOutput.aspect = 4.0 / 3.0;
	arcOutput.frameRate = (double) BASE / TICKS;
	arcOutput.soundRate = (double) OPN_HERTZ / YM2203_PSG;
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&fm);
	arcStreamPart(&psg);
	arcStreamPart(&notes);
	arcStreamPart(&spoken);
	return true;
}

// --- Running ---

static void power(void) {
	double const rate = arcOutput.soundRate;
	memset(&board, 0, sizeof(board));
	clocksSet();
	for (unsigned i = 0; i < OBJECTS; i += 2) {  // the bytes that aren't there
		board.objects[i] = 0xFF00;
	}
	alphaPictureStart();
	arc68kPower(&board.cpu, &bus);
	arcZ80Power(&board.sound);
	ym2203Power(&board.opn);
	ym2413Power(&board.opll);
	arcDacPower(&board.dac);
	arcStreamSet(&fm, (double) OPN_HERTZ / YM2203_FM, rate, 0.65);
	arcStreamSet(&psg, rate, rate, 0.65);
	arcStreamSet(&notes, (double) OPLL_HERTZ / YM2413_SAMPLE, rate, YM2413_LEVEL);
	arcStreamSet(&spoken, rate, rate, 0.75);
	bankSet();
	wakeSet();
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

static void soundFinish(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	soundTo(TICKS);
	int64_t const end = arcCycles(&board.soundClock, TICKS);
	opnTo(end);
	opllTo(TICKS);
	arcDacTo(&board.dac, DAC_STEPS, end, &spoken);
	unsigned const n = (psg.count < spoken.count ? psg.count : spoken.count) - 1;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&fm, sums, n);
	arcStreamMix(&psg, sums, n);
	arcStreamMix(&notes, sums, n);
	arcStreamMix(&spoken, sums, n);
	arcSoundFinish(sums, n);
	int64_t const passed = arcClockFrame(&board.soundClock, TICKS);
	arcZ80Frame(&board.sound, passed);
	ym2203Frame(&board.opn, passed / 2);
	arcDacFrame(&board.dac, passed);
	ym2413Frame(&board.opll, arcClockFrame(&board.opllClock, TICKS));
	board.woken -= arcClockFrame(&board.wakeClock, TICKS);
	wakeSet();
}

// From one blank's start to the next
static void frame(void) {
	clocksSet();
	board.blankAsks |= !board.late;
	board.late = 0;
	irqSet();
	int64_t const end = arcCycles(&board.clock, TICKS);
	while (board.cpu.clock < end) {
		int64_t const due = hw.machine->asks ? arcCycles(&board.clock, arcTicks(&board.askClock, board.asked + 1)) + 1 : INT64_MAX;
		arc68kRun(&board.cpu, &bus, due < end ? due : end);
		if (board.cpu.clock >= due) {
			board.asked++, board.cpuAsks = 1;
			irqSet();
		}
	}
	struct AlphaPicture const picture = pictureNow();
	alphaPictureShow(&picture);
	soundFinish();
	arc68kFrame(&board.cpu, arcClockFrame(&board.clock, TICKS));
	board.asked -= hw.machine->asks ? arcClockFrame(&board.askClock, TICKS) : 0;
}

static void mode(void) {
}

const struct ArcBoard alpha68kBoard = { "Alpha Denshi's 68000 boards of 1987 to 1989", load, unload, power, frame, mode };
