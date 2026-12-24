/* Copyright (c) Pierpaolo Prazzoli, Bryan McPhail, Stephane Humbert, Angelo Salese
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's alpha/alpha68k_i.cpp and alpha/alpha68k_n.cpp (BSD-3-Clause). */

// Alpha Denshi's 68000 boards whose colors are in PROMs: everything in the picture is a column of 32 tiles. The first ones, of 1986, have a Z80 with a
// YM2203, two AY-3-8910 and a DAC, and a microcontroller that counts the coins: an 8748 whose program is known, or one whose answers are MAME's. One of
// 1987 has dials and only one AY-3-8910, the later two a Z80 with a YM3812 and no microcontroller.

#include "alpha68n.h"

#include <stdio.h>
#include <string.h>

#include "../cpu8048.h"
#include "../dac.h"
#include "../psg.h"
#include "../tiles.h"
#include "../ym2203.h"
#include "../slices.h"
#include "snksound.h"

enum {
	TICKS = 6000000, DOTS = 384, LINES = 264, TICKS_FRAME = DOTS * LINES,  // a tick is a dot
	SIDE = 256, TOP = 16, HEIGHT = 224, COLUMN = 32, HUES = 256, BLACK = HUES, BANKS = 8, WINDOW = 0x100,
	MCU_HERTZ = 9263750, CHIPS_HERTZ = 2000000, RATE = 50000, CHIPS_SAMPLE = CHIPS_HERTZ / RATE, PSG_STEPS = CHIPS_SAMPLE / PSG_CLOCKS, NOTES = 2,
};
enum Kind { PADDLES, SPACE, STING, KYROS, DIALS };
enum Port { IN0, IN1, IN2, IN3, IN4, PORTS };
struct Machine {
	const char* name;
	enum Kind kind;
	uint32_t hertz, soundHertz;
	uint32_t ram, objects;               // where the main processor has them
	uint16_t none;                       // a tile that looks so isn't drawn
	uint8_t down;                        // the sprites lie so many lines lower
	uint16_t strikes, beats;             // how often a second the microcontroller calls the 68000, and a clock the Z80
	double first, second;                // how loud the AY-3-8910s are
	const char* ports[PORTS];
};
#define NUMBERED { "IN0", "IN1", "IN2", "IN3", "IN4" }
static const struct Machine machines[] = {
	{ .name = "paddlema", .kind = PADDLES, .hertz = 6000000, .ram = 0x080000, .objects = 0x100000, .ports = NUMBERED },
	{ .name = "tnextspc", .kind = SPACE, .hertz = 9000000, .ram = 0x070000, .objects = 0x0A0000, .down = 1, .ports = { "P1", "P2", "SYSTEM", "DSW1", "DSW2" } },
	{ .name = "sstingry", .kind = STING, .hertz = 6000000, .soundHertz = 3579545, .ram = 0x020000, .objects = 0x040000, .none = 0x40, .beats = 4000, .first = 0.3, .second = 0.45,
		.ports = NUMBERED },
	{ .name = "kyros", .kind = KYROS, .hertz = 6000000, .soundHertz = 4000000, .ram = 0x020000, .objects = 0x040000, .none = 0x20, .strikes = 60, .beats = 4000, .first = 0.3,
		.second = 0.6, .ports = NUMBERED },
	{ .name = "jongbou", .kind = DIALS, .hertz = 8000000, .soundHertz = 4000000, .ram = 0x020000, .objects = 0x040000, .none = 0x20, .strikes = 960, .beats = 9600,
		.first = 0.65, .ports = NUMBERED },
};

static struct {
	struct Arc68k cpu;
	struct ArcClock clock, soundClock, chipsClock, psgClock, beatClock, askClock, mcuClock;
	struct ArcZ80 sound;
	struct Arc8048 mcu;
	struct Ym2203 opn;
	struct Psg psg[NOTES];
	struct ArcDac dac;
	int64_t beats, asked;                // how often the clocks for the Z80 and for the 68000's second interrupt have struck
	uint16_t ram[0x2000], objects[0x2000];
	uint8_t soundRam[0x800];
	uint16_t backdrop;
	uint8_t asks, latch, turned, late;   // asks: the 68000's interrupts 1 and 2, a bit each
	// between the 68000 and the 8748: a byte, its address, whether the 68000 reads, what the 8748 says, and whether the 68000 has to wait
	uint8_t data, address, reads, control, waits;
	uint8_t queries, coins[2], credits, seen;  // of the one that isn't known: what it has been asked since its timer, and the coins
	uint8_t spare[6];
} board;
static struct {
	const struct Machine* machine;
	const uint32_t* port[PORTS];
	const uint8_t* looks;                // each tile's colors, two bytes for each, or by its number
	bool another;                        // the microcontroller of the first of two sets says another number
	struct ArcTiles tiles[BANKS];
	uint32_t hues[HUES + 1];
} hw;
static struct Arc68kBus bus;
static struct ArcZ80Bus soundBus;
static struct Arc8048Bus mcuBus;
static struct ArcStream fm, ssg, notes[NOTES], spoken;
static uint16_t dots[SIDE * SIDE];
static struct ArcCanvas canvas = { .dots = dots, .width = SIDE, .height = SIDE };
static uint16_t pens[64][16];

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arc68kNow());
}

static uint16_t port(enum Port n) {
	return (uint16_t) *hw.port[n];
}

// --- The sound of the first boards ---

static uint8_t latchRead(unsigned side) {
	return side ? 0xFF : board.latch;
}
static const struct PsgWiring wiring = { .steps = PSG_STEPS, .in = latchRead };

static bool isDials(void) {
	return hw.machine->kind == DIALS;
}

static void chipsTo(uint64_t ticks) {
	int64_t const clocks = arcCycles(&board.chipsClock, ticks), steps = arcCycles(&board.psgClock, ticks);
	if (isDials()) {
		psgTo(&board.psg[0], &wiring, steps, &notes[0]);
		return;
	}
	ym2203To(&board.opn, clocks, &fm, &ssg);
	for (unsigned i = 0; i < NOTES; i++) {
		psgTo(&board.psg[i], &wiring, steps, &notes[i]);
	}
	arcDacTo(&board.dac, CHIPS_SAMPLE, clocks, &spoken);
}

static uint64_t soundTicks(void) {
	return arcTicks(&board.soundClock, arcZ80Now());
}

// Where the Z80 has its latch and the DAC. (The board with dials has the first among its ports, and no DAC.)
static unsigned latchAt(void) {
	return hw.machine->kind == STING ? 0xC100 : isDials() ? 0x10000 : 0xE000;
}

static uint8_t soundRead(uint16_t a) {
	return a == latchAt() ? board.latch : 0;
}

static void soundWrite(uint16_t a, uint8_t data) {
	enum { CLEAR = 2, DAC = 4 };
	unsigned const at = a - latchAt();
	if (at == CLEAR) {
		board.latch = 0;
	} else if (at == DAC) {
		chipsTo(soundTicks());
		arcDacWrite(&board.dac, data);
	}
}

static uint8_t soundIn(uint16_t at) {
	return isDials() && (at & 0xFF) == 1 ? psgRead(&board.psg[0], &wiring) : 0;
}

static void soundOut(uint16_t at, uint8_t data) {
	uint64_t const ticks = soundTicks();
	unsigned const to = at & 0xFF;
	if (isDials()) {
		if (to == 0) {
			psgAddress(&board.psg[0], data);
		} else if (to == 1) {
			chipsTo(ticks);
			psgWrite(&board.psg[0], &wiring, data);
		} else if (to == 2) {
			board.latch = 0;
		}
	} else if (to >> 1 == 0x10 >> 1) {
		chipsTo(ticks);
		ym2203Write(&board.opn, to & 1, data, arcCycles(&board.chipsClock, ticks));
	} else if ((to & 0xEE) == 0x80) {
		struct Psg* const psg = &board.psg[to >> 4 & 1];
		if (to & 1) {
			psgAddress(psg, data);
		} else {
			chipsTo(ticks);
			psgWrite(psg, &wiring, data);
		}
	}
}

static void beatSet(void) {
	board.sound.event = cyclesBefore(&board.soundClock, arcTicks(&board.beatClock, board.beats + 1), hw.machine->beats);
}

static void beatEvent(int64_t now) {     // the Z80's NMI, or its only interrupt on the board with dials
	(void) now;
	board.beats++;
	if (isDials()) {
		board.sound.irq = 1;
	} else {
		board.sound.nmi = 1;
	}
	beatSet();
}

static void soundTaken(void) {
	board.sound.irq = 0;
}

static bool isFirst(void) {              // one of the boards of 1986
	return hw.machine->kind >= STING;
}

static void latchWrite(uint8_t data) {
	uint64_t const ticks = nowTicks();
	if (isFirst()) {
		arcZ80Run(&board.sound, &soundBus, arcCycles(&board.soundClock, ticks));
		board.latch = data;
	} else {
		snkSoundLatch(ticks, data);
	}
}

// --- The 68000's interrupts ---

static void askSet(void) {
	arc68kIrq(&board.cpu, board.asks & 2 ? 2 : board.asks & 1);
}

static void taken(int level) {
	board.asks &= (uint8_t) ~level;
	askSet();
}

// --- The 8748 ---

static uint8_t mcuIn(unsigned n) {
	enum { NO_READ = 0x08 };
	return n == 0 ? board.data : n == 1 ? board.address : (uint8_t) (0xFF ^ (board.reads ? 0 : NO_READ));
}

static void mcuOut(unsigned n, uint8_t data) {
	enum { WAIT = 0x10, ASK = 0x20, NO_WRITE = 0x40, NOT_TURNED = 0x80 };
	if (n == 0) {
		board.data = data;
	} else if (n == 2) {
		if (!(data & WAIT)) {
			board.mcu.irq = 0, board.waits = 0;
		}
		if (data & ASK) {
			board.asks |= 2;
			askSet();
		}
		if (!(data & NO_WRITE)) {
			uint16_t* const word = &board.ram[board.address];
			*word = (uint16_t) ((*word & 0xFF00) | board.data);
		}
		board.turned = !(data & NOT_TURNED);
		board.control = data;
	}
}

static bool mcuTest(unsigned n) {
	return port(IN2) >> n & 1;
}

static void mcuTo(uint64_t ticks) {
	if (hw.machine->kind == STING) {
		arc8048Run(&board.mcu, &mcuBus, arcCycles(&board.mcuClock, ticks));
	}
}

// The 68000 reads or writes a byte of the window: it stands still until the 8748 has dealt with that.
static void command(uint8_t at, uint8_t data, bool reads) {
	enum { LISTENS = 0x10, LONGEST = 20000 };  // the latter in the 8748's cycles, for one that never answers
	uint64_t const now = nowTicks();
	mcuTo(now);
	board.address = at, board.data = data, board.reads = reads;
	if (!(board.control & LISTENS)) {
		return;
	}
	board.mcu.irq = 1, board.waits = 1;
	int64_t const began = board.mcu.clock;
	while (board.waits && board.mcu.clock - began < LONGEST) {
		arc8048Run(&board.mcu, &mcuBus, board.mcu.clock + 1);
	}
	int64_t const wait = arcCycles(&board.clock, arcTicks(&board.mcuClock, board.mcu.clock)) - arc68kNow();
	if (wait > 0) {
		arc68kWait(wait);
	}
}

// --- The one that isn't known ---

// The program asks whether a coin has come in: so many coins of a slot are so many credits.
static uint8_t coinAnswer(void) {
	static const uint8_t few[2][8][2] = {  // for each slot and switch: coins, credits
		{ { 1, 1 }, { 1, 5 }, { 1, 3 }, { 2, 3 }, { 1, 2 }, { 1, 6 }, { 1, 4 }, { 3, 2 } },
		{ { 1, 1 }, { 5, 1 }, { 3, 1 }, { 7, 1 }, { 2, 1 }, { 6, 1 }, { 4, 1 }, { 8, 1 } },
	}, dialFew[2][2][2] = { { { 1, 1 }, { 1, 2 } }, { { 1, 5 }, { 1, 3 } } };  // (the board with dials has one switch for them; MAME takes three as the other's)
	enum { A_COIN = 0x22, NOTHING_YET = 0x21 };
	uint8_t const slots = ~port(IN2) & 3;
	board.seen = slots ? board.seen : 0;
	if (!slots || board.seen) {
		return isDials() ? NOTHING_YET : 0;
	}
	unsigned const slot = slots & 1 ? 0 : 1;
	const uint8_t* const price = isDials() && !arcMameLike ? dialFew[slot][port(IN1) >> 1 & 1] : few[slot][~port(IN1) >> 1 & 7];
	board.seen = 1;
	board.ram[A_COIN] &= 0xFF00;
	bool const enough = ++board.coins[slot] == price[0];
	board.credits = enough ? price[1] : 0;
	board.coins[slot] = enough ? 0 : board.coins[slot];
	return (uint8_t) (isDials() ? A_COIN + 1 + slot : A_COIN);
}

static void windowRead(unsigned at) {
	enum { CREDITS = 0x22, COIN = 0x29, WHO = 0xFF, THIS_ONE = 0x12, ANOTHER = 0xFF };
	uint16_t* const word = &board.ram[at];
	if (at == CREDITS || at == COIN || at == WHO) {
		*word = (uint16_t) ((*word & 0xFF00) | (at == CREDITS ? board.credits : at == COIN ? coinAnswer() : hw.another ? ANOTHER : THIS_ONE));
	}
}

// Both dials, 16 places to a turn, their wires the wrong way round
static uint16_t dials(void) {
	static const uint8_t crossed[16] = { 0, 8, 4, 12, 2, 10, 6, 14, 1, 9, 5, 13, 3, 11, 7, 15 };
	return (uint16_t) (crossed[port(IN3) & 15] | crossed[port(IN4) & 15] << 4);
}

// --- The 68000's bus ---

static uint16_t readFirst(uint32_t a, uint16_t mask) {
	uint16_t data = 0;
	if (a >> 9 == 0x080000 >> 9) {
		unsigned const at = a >> 1 & (WINDOW - 1);
		if (hw.machine->kind != STING) {
			windowRead(at);
		} else if (mask & 0xFF) {
			command((uint8_t) at, 0xFF, true);
		}
	} else if (a >> 1 == 0x060000 >> 1) {
		data = board.backdrop;
	} else if (a >> 1 == 0x0C0000 >> 1) {
		data = (uint16_t) (port(IN0) | (isDials() ? dials() : 0));
	} else if (a >> 1 == 0x0E0000 >> 1) {
		data = (uint16_t) (port(IN1) << 8);
	}
	return data;
}

static void writeFirst(uint32_t a, uint16_t data, uint16_t mask) {
	enum { TURN = 0x2D };
	if (a >> 9 == 0x080000 >> 9 && mask & 0xFF) {
		unsigned const at = a >> 1 & (WINDOW - 1);
		if (hw.machine->kind == STING) {
			command((uint8_t) at, (uint8_t) data, false);
		} else if (at == TURN) {
			board.turned = data & 1;
		}
	} else if (a >> 1 == 0x060000 >> 1) {
		board.backdrop = (uint16_t) ((board.backdrop & ~mask) | (data & mask));
	} else if (a >> 1 == 0x0E0000 >> 1 && mask & 0xFF00) {
		latchWrite((uint8_t) (data >> 8));
	}
}

static uint16_t readLater(uint32_t a, uint16_t mask) {
	(void) mask;
	bool const space = hw.machine->kind == SPACE;
	switch (a & ~1u) {
	case 0x300000: return space ? 0 : port(IN0);
	case 0x340000: return space ? 0 : port(IN1);
	case 0x380000: return space ? 0 : port(IN2);
	case 0x180000: return space ? 0 : port(IN3);
	case 0x180008: return space ? 0 : port(IN4);
	case 0x0E0000: return space ? port(IN0) : 0;
	case 0x0E0002: return space ? port(IN1) : 0;
	case 0x0E0004: return space ? port(IN2) : 0;
	case 0x0E0008: return space ? port(IN3) : 0;
	case 0x0E000A: return space ? port(IN4) : 0;
	case 0x0E0018: return space;         // (the sound's processor is ready)
	default: return 0;
	}
}

static void writeLater(uint32_t a, uint16_t data, uint16_t mask) {
	if ((a & ~1u) == (hw.machine->kind == SPACE ? 0x0F0008 : 0x380000) && mask & 0xFF) {
		latchWrite((uint8_t) data);
	}
}

// --- The picture ---

// What a tile's look means: its number, its bank and its colors
static void tileDraw(uint16_t look, int x, int y) {
	enum { FLIP_LATER = 0x4000, FLIP_FIRST = 0x1000 };
	if (!isFirst()) {
		unsigned const tile = look & 0x3FFF;
		arcDraw(&canvas, &hw.tiles[0], tile, pens[hw.looks[tile << 1 | look >> 15] & 63], false, look & FLIP_LATER, x, y);
	} else if (look != hw.machine->none) {
		bool const known = hw.machine->kind == STING, turned = board.turned, down = (look & FLIP_FIRST ? 1 : 0) != board.turned;
		unsigned const bank = (look >> 10 & 3) + (known ? 0 : isDials() ? look >> 11 & 4 : look >> 13 & 4);
		unsigned const tile = (look & 0x3FF) + (hw.machine->kind == KYROS ? look >> 3 & 0x400 : 0);
		unsigned const color = !known ? hw.looks[(look >> 1 & 0x1000) | (look & 0xFFC) | look >> 14] : (look >> 7 & 0x18) | look >> 13;
		arcDraw(&canvas, &hw.tiles[bank], tile, pens[color & 31], turned, down, x, y);
	}
}

// One of the three layers of 32 columns
static void columnsDraw(unsigned place, unsigned tiles) {
	enum { LEFT_OF = 0xF8, TURNED_FROM = 249 };
	bool const turned = board.turned && isFirst();
	for (unsigned at = 0; at < COLUMN * COLUMN; at += COLUMN) {
		uint16_t const where = board.objects[at + place];
		int const across = where & 0xFF, x = hw.machine->kind == STING && across > LEFT_OF ? across - SIDE : across;
		unsigned const down = (hw.machine->down - (where >> 8)) & 0xFF;
		int y = (int) (turned ? TURNED_FROM - down : down);
		for (unsigned i = 0; i < COLUMN; i++) {
			tileDraw(board.objects[at + tiles + i], x, y);
			y = (turned ? y - 8 : y + 8) & 0xFF;
		}
	}
}

static void show(void) {
	arcCanvasStart(&canvas, isFirst() ? board.backdrop & 0xFF : BLACK);
	columnsDraw(2, 0x800);
	columnsDraw(3, 0xC00);
	columnsDraw(1, 0x400);
	arcCanvasShow(&canvas, 0, TOP, hw.hues);
}

// --- Loading ---

static bool tilesLoad(void) {
	const struct ArcMemory* const from = arcMemory("sprites");
	if (!from) {
		return false;
	}
	if (!isFirst()) {
		struct ArcLayout const later = { .width = 8, .height = 8, .planes = 4, .count = (uint32_t) from->size / 32, .step = 32 * 8, .plane = { 0, 4, 8, 12 },
			.x = { 131, 130, 129, 128, 3, 2, 1, 0 }, .y = { 0, 16, 32, 48, 64, 80, 96, 112 } };
		return from->size >= 0x80000 && arcTilesLoad(&hw.tiles[0], from, &later);
	}
	static const struct { uint32_t one, others; } sting[4] = { { 0x00000, 0x08000 }, { 0x00000, 0x28000 }, { 0x10000, 0x18000 }, { 0x10000, 0x20000 } };
	bool const kyros = hw.machine->kind == KYROS;
	if (from->size < (isDials() ? 0x30000 : 0x60000)) {
		return false;
	}
	for (unsigned i = 0; i < (hw.machine->kind == STING ? 4 : 8); i++) {
		// Two banks share a ROM for one of their three bits: the lower half of each byte, then the upper one.
		uint32_t const one = kyros ? i / 2 * 0x18000 : isDials() ? (i >> 1 & 1) * 0x18000 + (i >> 2) * 0x4000 : sting[i].one;
		uint32_t const others = hw.machine->kind == STING ? sting[i].others : one + 0x8000 + (i & 1) * 0x8000;
		struct ArcLayout const l = { .width = 8, .height = 8, .planes = 3, .count = kyros ? 0x800 : 0x400, .step = 16 * 8,
			.plane = { one * 8 + (i & 1 ? 0 : 4), others * 8, others * 8 + 4 }, .x = { 67, 66, 65, 64, 3, 2, 1, 0 }, .y = { 0, 8, 16, 24, 32, 40, 48, 56 } };
		if (!arcTilesLoad(&hw.tiles[i], from, &l)) {
			return false;
		}
	}
	return true;
}

static bool colorsLoad(void) {
	const struct ArcMemory *const hues = arcMemory("proms"), *const looks = arcMemory("clut_proms"), *const tiles = arcMemory("color_proms");
	unsigned const each = isFirst() ? 8 : 16, count = isFirst() ? 32 : 64;
	if (!hues || hues->size < 3 * HUES || !looks || looks->size < 2 * each * count || (hw.machine->kind != STING && (!tiles || tiles->size < (isFirst() ? 0x2000 : 0x8000)))) {
		return false;
	}
	for (unsigned i = 0; i < HUES; i++) {
		hw.hues[i] = (hues->data[i] & 15) * 0x110000u | (hues->data[i + HUES] & 15) * 0x1100u | (hues->data[i + 2 * HUES] & 15) * 0x11u;
	}
	size_t const half = looks->size / 2;
	for (unsigned i = 0; i < each * count; i++) {
		pens[i / each][i % each] = i % each ? (uint16_t) ((looks->data[half + i] & 15) << 4 | (looks->data[i] & 15)) : ARC_CLEAR;
	}
	hw.looks = tiles ? tiles->data : NULL;
	return true;
}

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) hw.machine->hertz * arcCpuPercent / 100;
	board.soundClock.hertz = hw.machine->soundHertz, board.chipsClock.hertz = board.psgClock.hertz = CHIPS_HERTZ, board.beatClock.hertz = hw.machine->beats;
	board.askClock.hertz = hw.machine->strikes, board.mcuClock.hertz = MCU_HERTZ;
	board.clock.base = board.soundClock.base = board.chipsClock.base = board.beatClock.base = board.askClock.base = TICKS;
	board.psgClock.base = (uint64_t) TICKS * PSG_CLOCKS, board.mcuClock.base = (uint64_t) TICKS * 15;
}

static void stateLoaded(void) {
	struct ArcClock* const clocks[] = { &board.clock, &board.soundClock, &board.chipsClock, &board.psgClock, &board.beatClock, &board.askClock, &board.mcuClock };
	clocksSet();
	for (unsigned i = 0; i < sizeof(clocks) / sizeof(clocks[0]); i++) {
		clocks[i]->rest %= clocks[i]->base;
	}
	arc68kLoaded(&board.cpu);
	board.turned &= 1, board.late &= 1, board.asks &= 3, board.reads &= 1, board.waits &= 1;
	if (isDials()) {
		arcZ80Loaded(&board.sound);
		psgLoaded(&board.psg[0]);
		arcStreamLoaded(&notes[0]);
	} else if (isFirst()) {
		arcZ80Loaded(&board.sound);
		ym2203Loaded(&board.opn);
		arcDacLoaded(&board.dac, CHIPS_SAMPLE);
		for (unsigned i = 0; i < NOTES; i++) {
			psgLoaded(&board.psg[i]);
			arcStreamLoaded(&notes[i]);
		}
		arcStreamLoaded(&fm);
		arcStreamLoaded(&ssg);
		arcStreamLoaded(&spoken);
	}
	if (hw.machine->kind == STING) {
		arc8048Loaded(&board.mcu);
	}
}

static void unload(void) {
	for (unsigned i = 0; i < BANKS; i++) {
		arcTilesFree(&hw.tiles[i]);
	}
	memset(&hw, 0, sizeof(hw));
}

static bool soundLoad(void) {
	const struct ArcMemory* const program = arcMemory("audiocpu");
	bool const sting = hw.machine->kind == STING;
	if (!program || program->size < 0x10000) {
		return false;
	}
	if (!isFirst()) {
		snkSoundLoad(&(struct SnkSound) { .program = program->data, .chip = SNK_YM3812, .wiring = hw.machine->kind == SPACE ? SNK_CLEARS : SNK_IN_MEMORY, .fm = 1.0 }, TICKS);
		return true;
	}
	memset(&soundBus, 0, sizeof(soundBus));
	uint16_t const ram = sting || isDials() ? 0x8000 : 0xC000;
	arcZ80Map(&soundBus, 0, ram - 1, program->data, NULL);
	arcZ80Map(&soundBus, ram, (uint16_t) (ram + (isDials() ? 0x400 : sizeof(board.soundRam)) - 1), board.soundRam, board.soundRam);
	soundBus.readOther = soundRead, soundBus.writeOther = soundWrite;
	soundBus.in = soundIn, soundBus.out = soundOut, soundBus.event = beatEvent, soundBus.acknowledge = soundTaken;
	arcOutput.soundRate = RATE;
	arcStreamPart(&notes[0]);
	if (!isDials()) {
		arcStreamPart(&fm);
		arcStreamPart(&ssg);
		arcStreamPart(&notes[1]);
		arcStreamPart(&spoken);
	}
	return true;
}

static bool memoriesLoad(void) {
	const struct Machine* const m = hw.machine;
	struct ArcMemory* const program = arcMemory("maincpu");
	const struct ArcMemory* const mcu = arcMemory("alpha8511");
	uint32_t const size = isFirst() ? 0x20000 : 0x40000, ram = isFirst() ? 0x1000 : 0x4000, objects = isFirst() ? 0x2000 : 0x4000;
	if (!program || program->size < size || (m->kind == STING && (!mcu || mcu->size < 0x400)) || !tilesLoad() || !colorsLoad() || !soundLoad()) {
		return false;
	}
	arcWordsToHost(program->data, program->size);
	bus = (struct Arc68kBus) { .readOther = isFirst() ? readFirst : readLater, .writeOther = isFirst() ? writeFirst : writeLater, .acknowledge = taken };
	arc68kMap(&bus, 0, size - 1, program->data, NULL);
	arc68kMap(&bus, m->ram, m->ram + ram - 1, board.ram, board.ram);
	arc68kMap(&bus, m->objects, m->objects + objects - 1, board.objects, board.objects);
	mcuBus = (struct Arc8048Bus) { .program = mcu ? mcu->data : NULL, .lines = 0x3FF, .ram = 0x3F, .in = mcuIn, .out = mcuOut, .test = mcuTest };
	arcWork = arcWatched[0] = (struct ArcWork) { (uint8_t*) board.ram, sizeof(board.ram), m->ram };
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.objects, sizeof(board.objects), m->objects };
	return true;
}

static bool load(char* problem, size_t size) {
	memset(&hw, 0, sizeof(hw));
	for (unsigned i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		hw.machine = !strcmp(machines[i].name, arcGame.set->machine) ? &machines[i] : hw.machine;
	}
	if (hw.machine) {
		arcStatePart(&board, sizeof(board), stateLoaded);
	}
	if (!hw.machine || !memoriesLoad()) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(hw.machine->ports[i]);
	}
	hw.another = isDials() && strcmp(arcGame.set->init, "jongbou2");
	arcOutput.width = SIDE, arcOutput.height = HEIGHT, arcOutput.aspect = 4.0 / 3.0;
	arcOutput.frameRate = (double) TICKS / TICKS_FRAME;
	return true;
}

// --- Running ---

static void power(void) {
	double const psgGain = 0.30, dacGain = 0.50;
	memset(&board, 0, sizeof(board));
	clocksSet();
	if (isDials()) {
		arcZ80Power(&board.sound);
		psgPower(&board.psg[0]);
		arcStreamSet(&notes[0], RATE, RATE, hw.machine->first / 2);
		beatSet();
	} else if (isFirst()) {
		arcZ80Power(&board.sound);
		ym2203Power(&board.opn);
		arcDacPower(&board.dac);
		arcStreamSet(&fm, (double) CHIPS_HERTZ / YM2203_FM, RATE, psgGain);
		arcStreamSet(&ssg, (double) CHIPS_HERTZ / YM2203_PSG, RATE, psgGain);
		arcStreamSet(&spoken, RATE, RATE, dacGain / 2);
		for (unsigned i = 0; i < NOTES; i++) {
			psgPower(&board.psg[i]);
			arcStreamSet(&notes[i], RATE, RATE, (i ? hw.machine->second : hw.machine->first) / 2);
		}
		beatSet();
	} else {
		snkSoundPower();
	}
	if (hw.machine->kind == STING) {
		arc8048Power(&board.mcu);
	}
	arc68kPower(&board.cpu, &bus);
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

static unsigned soundFrame(int32_t* sums) {
	if (!isFirst()) {
		return snkSoundFrame(TICKS_FRAME, sums);
	}
	int64_t const cycles = arcCycles(&board.soundClock, TICKS_FRAME);
	arcZ80Run(&board.sound, &soundBus, cycles);
	chipsTo(TICKS_FRAME);
	unsigned const n = notes[0].count - 1;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&notes[0], sums, n);
	int64_t const clocks = arcClockFrame(&board.chipsClock, TICKS_FRAME), steps = arcClockFrame(&board.psgClock, TICKS_FRAME);
	psgFrame(&board.psg[0], steps);
	if (!isDials()) {
		arcStreamMix(&fm, sums, n);
		arcStreamMix(&ssg, sums, n);
		arcStreamMix(&notes[1], sums, n);
		arcStreamMix(&spoken, sums, n);
		ym2203Frame(&board.opn, clocks);
		arcDacFrame(&board.dac, clocks);
		psgFrame(&board.psg[1], steps);
	}
	board.beats -= arcClockFrame(&board.beatClock, TICKS_FRAME);
	arcZ80Frame(&board.sound, arcClockFrame(&board.soundClock, TICKS_FRAME));
	return n;
}

// From one blank's start to the next
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	clocksSet();
	if (!board.late) {
		board.asks |= 1;
		askSet();
		board.sound.irq = isFirst() && !isDials() ? 1 : board.sound.irq;
	}
	board.late = 0;
	for (uint64_t now = 0; now < TICKS_FRAME;) {
		uint64_t const strikes = hw.machine->strikes ? arcTicks(&board.askClock, board.asked + 1) : UINT64_MAX, line = now - now % DOTS + DOTS;
		now = strikes < line ? strikes : line;
		mcuTo(now);
		arc68kRun(&board.cpu, &bus, cyclesBefore(&board.clock, now, now == strikes ? hw.machine->strikes : TICKS));
		if (now == strikes) {
			board.asked++, board.asks |= 2;
			askSet();
		}
	}
	show();
	arcSoundFinish(sums, soundFrame(sums));
	arc68kFrame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
	board.asked -= arcClockFrame(&board.askClock, TICKS_FRAME);
	if (hw.machine->kind == STING) {
		arc8048Frame(&board.mcu, arcClockFrame(&board.mcuClock, TICKS_FRAME));
	}
}

static void mode(void) {
}

const struct ArcBoard alpha68nBoard = { "Alpha Denshi's 68000 boards with PROM colors", load, unload, power, frame, mode };
