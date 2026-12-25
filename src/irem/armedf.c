/* Copyright (c) David Haywood, Phil Stroffolino, Carlos A. Lozano
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's nichibutsu/armedf.cpp and armedf_v.cpp (BSD-3-Clause). */

// Nichibutsu's boards of 1987 to 1989: a 68000, two maps of 1,024 by 512 dots that move, one of letters that doesn't, 192 sprites whose colors go through
// a table in RAM, which is how they flicker and glow, and the sound that all of its boards of the time have (ncbsound.h). On most of them a 1414M4 writes
// the texts and places the front map (nb1414.h). A copy has a Z80 of its own for that, others leave it to the program, and bigfghtr's has an 8751 that
// does sums for it.

#include "armedf.h"
#include "../cpu8051.h"
#include "../tiles.h"
#include "nb1414.h"
#include "ncbsound.h"

#include <stdio.h>
#include <string.h>

enum {
	HERTZ = 8000000, DOTS = 531, LINES = 255, TICKS_FRAME = DOTS * LINES,  // a tick is a dot's time and one of the 68000's clocks
	EXTRA_HERTZ = 4000000, MCU_HERTZ = 8000000 / ARC_8051_DIVIDER, SLICES = 16,
	WIDTH_MOST = 320, HEIGHT_MOST = 240, SCREEN = 512, SCREEN_LINES = 256,
	RAM = 0x6000, LETTERS = 0x1000, LETTERS_AT = 0x8000, MORE_AT = 0xA000, LIST = 0x300, COLORS = 0x800, CLEAR = 15, SHARED = 0x600, TCON = 0x88,
	HOLDS = 0xD0, IN_IT = 8, MCU_LONGEST = 4000,     // port 1's bits; clocks; cycles
	MAP_COLUMNS = 64, MAP_ROWS = 32, ASK_AT = 0x400000,
};
enum Port { PLAYER_1, PLAYER_2, SWITCHES_1, SWITCHES_2, PORTS };
enum Register { CONTROL, REAR_X, REAR_Y, FRONT_X, FRONT_Y, SOUND, WATCHDOG, HEARD, REGISTERS };
enum Control { LETTERS_ON = 0x100, BODIES_ON = 0x200, FRONT_ON = 0x400, REAR_ON = 0x800, TURNED = 0x1000, ASKS = 0x4000 };
enum Order { BY_COLUMNS, BY_ROWS, BY_HALVES };       // of the letters: in columns, in rows from the bottom up, in columns with each half apart
enum Writer { NOBODY, CHIP, EXTRA, MCU };            // who writes the texts, or what else stands beside the 68000
static const struct Places { uint16_t ram; uint32_t colors, hues, front, rear, ports, registers; } apart = {
	0x4000, 0x4000, 0xC000, 0x10000, 0x14000, 0x18000, 0x1C000,
}, together = { 0x6000, 0xA000, 0xB000, 0x7000, 0x6000, 0xC000, 0xD000 };
static const struct Machine {
	char name[12];
	uint32_t at, program;                            // where the memories begin, and how long the program is
	const struct Places* places;
	uint8_t level;                                   // the blank's interrupt
	enum Order order;
	enum Writer writer;
	uint32_t mover;                                  // where a copy's program places the front map; or 0
	uint16_t left, top, width, height;
	struct NcbSoundWires sound;
} machines[] = {
#define NCB_SOUND(fmChip, from) { .chip = (fmChip), .small = true, .fm = 0.2, .dac = { 0.4, 0.4 }, .ram = (from), .ramEnd = 0xFFFF }
	{ "terraf", 0x60000, 0x60000, &apart, 1, BY_ROWS, CHIP, 0, 96, 8, 320, 240, NCB_SOUND(NCB_YM3812, 0xF800) },
	{ "terrafb", 0x60000, 0x60000, &apart, 1, BY_ROWS, NOBODY, 0x7C006, 96, 8, 320, 240, NCB_SOUND(NCB_YM3812, 0xF800) },
	{ "terrafjb", 0x60000, 0x60000, &apart, 1, BY_ROWS, EXTRA, 0, 96, 8, 320, 240, NCB_SOUND(NCB_YM3812, 0xF800) },
	{ "kozure", 0x60000, 0x60000, &apart, 1, BY_ROWS, CHIP, 0, 96, 8, 320, 240, NCB_SOUND(NCB_YM3812, 0xF800) },
	{ "cclimbr2", 0x60000, 0x60000, &apart, 2, BY_ROWS, CHIP, 0, 112, 16, 288, 224, NCB_SOUND(NCB_YM3526, 0xC000) },
	{ "legion", 0x60000, 0x40000, &apart, 2, BY_HALVES, CHIP, 0, 112, 16, 288, 224, NCB_SOUND(NCB_YM3526, 0xC000) },
	{ "legionjb", 0x60000, 0x40000, &apart, 2, BY_HALVES, NOBODY, 0x40000, 112, 16, 288, 224, NCB_SOUND(NCB_YM3812, 0xC000) },
	{ "legionjb2", 0x60000, 0x40000, &apart, 2, BY_HALVES, NOBODY, 0x00000, 112, 16, 288, 224, NCB_SOUND(NCB_YM3812, 0xC000) },
	{ "armedf", 0x60000, 0x60000, &together, 1, BY_COLUMNS, NOBODY, 0, 96, 8, 320, 240, NCB_SOUND(NCB_YM3812, 0xF800) },
	{ "bigfghtr", 0x80000, 0x80000, &together, 1, BY_COLUMNS, MCU, 0, 96, 8, 320, 240, NCB_SOUND(NCB_YM3812, 0xF800) },
};

static struct {
	struct Arc68k cpu;
	struct ArcClock clock, extraClock, mcuClock;
	struct Nb1414 writer;
	struct ArcZ80 extra;
	struct Arc8051 mcu;
	uint32_t frames;                                 // pictures shown
	uint16_t ram[RAM / 2], more[0x800], colors[COLORS], hues[0x800], front[0x800], rear[0x800];  // hues: 128 lists of 16 for the sprites
	uint16_t list[LIST];                             // the sprites, as they were at the last blank
	uint16_t control, rearX, rearY, frontX, frontY;
	uint8_t moves[4];                                // legionjb's
	uint8_t letters[LETTERS];                        // and their looks
	uint8_t extraRam[0x1800];
	uint8_t split, late;                             // split: terrafb's next byte has the upper bits of both places
	uint8_t holds;                                   // the 8751 has the bus, or has asked for it: from stopAt on
	uint8_t spare[3];
	int64_t stopAt;
} board;
static struct {
	const struct Machine* machine;
	const uint32_t* port[PORTS];
	uint16_t* program;
	const uint8_t* texts;                            // the 1414M4's ROM
	struct ArcTiles letters, front, rear, bodies;
	uint16_t pens[COLORS], clear[16];
} hw;
static struct Arc68kBus bus;
static struct ArcZ80Bus extraBus;
static struct Arc8051Bus mcuBus;

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arc68kNow());
}

// --- The picture ---

enum { MAP_DOTS = WIDTH_MOST * HEIGHT_MOST };
enum Mark { REAR_MARK = 1, FRONT_MARK = 2, LETTERS_MARK = 4, TAKEN = 0x80 };
static uint16_t dots[MAP_DOTS], layer[MAP_DOTS];
static uint8_t there[MAP_DOTS];                      // which maps have a dot there, and whether a sprite has been there
static unsigned above;                               // which letters are drawn: those above everything, or those behind it

static struct ArcCell letterCell(unsigned column, unsigned row) {
	enum Order const order = hw.machine->order;
	unsigned at = column * 32 + row, looks = at + 0x800;
	if (order != BY_COLUMNS) {
		at = (order == BY_ROWS ? 32 * (31 - row) + (column & 31) : 32 * (column & 31) + row) + column / 32 * 0x800;
		looks = at + NB1414_LETTERS;
		if (at < NB1414_ASKS) {                      // (what the program says to the 1414M4 isn't seen: by MAME; nobody knows how the board does it)
			return (struct ArcCell) { 0, above ? hw.pens : hw.clear, false, false };
		}
	}
	unsigned const look = board.letters[looks];
	return (struct ArcCell) { board.letters[at] | (look & 3) << 8, (look & 8 ? 0u : 1u) == above ? hw.pens + (look >> 4) * 16 : hw.clear, false, false };
}

static struct ArcCell frontCell(unsigned column, unsigned row) {
	unsigned const t = board.front[column * MAP_ROWS + row];
	return (struct ArcCell) { t & 0x7FF, hw.pens + 0x400 + (t >> 11) * 16, false, false };
}

static struct ArcCell rearCell(unsigned column, unsigned row) {
	unsigned const t = board.rear[column * MAP_ROWS + row];
	return (struct ArcCell) { t & 0x3FF, hw.pens + 0x600 + (t >> 11) * 16, false, false };
}

static void mapDraw(const struct ArcTiles* tiles, unsigned x, unsigned y, struct ArcCell (*cell)(unsigned, unsigned), uint8_t mark) {
	const struct Machine* const m = hw.machine;
	bool const turned = board.control & TURNED;
	struct ArcCanvas c = { .dots = layer, .width = m->width, .height = m->height };
	arcCanvasStart(&c, ARC_CLEAR);
	arcMap(&c, tiles, MAP_COLUMNS, MAP_ROWS, x + m->left, y + m->top, turned, turned, cell);
	for (unsigned i = 0; i < (unsigned) m->width * m->height; i++) {
		if (layer[i] != ARC_CLEAR) {
			dots[i] = layer[i], there[i] |= mark;
		}
	}
}

static void bodyDraw(const uint16_t* s) {
	const struct Machine* const m = hw.machine;
	unsigned const level = s[0] >> 12 & 3;
	uint8_t const under = level == 2 ? FRONT_MARK | LETTERS_MARK : level ? LETTERS_MARK : 0;
	const uint16_t* const hues = &board.hues[(s[2] & 0x7F) * 16];
	const uint8_t* const from = hw.bodies.dots + (size_t) ((s[1] & 0xFFF) % hw.bodies.count) * 256;
	bool flipX = s[1] & 0x2000, flipY = s[1] & 0x1000;
	int x = s[3], y = (m->level == 2 ? 240 : 368) - (s[0] & 0x1FF);
	if (level == 3) {
		return;
	}
	if (board.control & TURNED) {                    // (a line lower than the maps: so MAME has it, by eye)
		x = SCREEN - 16 - x, y = SCREEN_LINES - 15 - y, flipX = !flipX, flipY = !flipY;
	}
	x -= m->left, y -= m->top;
	for (int row = y < 0 ? -y : 0; row < 16 && y + row < m->height; row++) {
		for (int column = x < 0 ? -x : 0; column < 16 && x + column < m->width; column++) {
			unsigned const hue = hues[from[(flipY ? 15 - row : row) * 16 + (flipX ? 15 - column : column)]] & 15;
			int const at = (y + row) * m->width + x + column;
			if (hue != CLEAR && !(there[at] & TAKEN)) {  // (the first one stays, even where a map hides it)
				dots[at] = there[at] & under ? dots[at] : (uint16_t) (0x200 + (s[2] >> 8 & 31) * 16 + hue);
				there[at] |= TAKEN;
			}
		}
	}
}

static void draw(void) {
	if (arcPictureSkipped) {
		return;
	}
	const struct Machine* const m = hw.machine;
	unsigned const count = (unsigned) m->width * m->height, across = m->order == BY_COLUMNS ? 0 : SCREEN - 128;
	static uint32_t colors[COLORS];
	for (unsigned i = 0; i < COLORS; i++) {
		unsigned const c = board.colors[i];
		colors[i] = (c >> 8 & 15) * 0x11u << 16 | (c >> 4 & 15) * 0x11u << 8 | (c & 15) * 0x11u;
	}
	for (unsigned i = 0; i < count; i++) {
		dots[i] = 0xFF;
	}
	memset(there, 0, sizeof(there));
	if (board.control & LETTERS_ON) {
		above = 0;
		mapDraw(&hw.letters, across, 0, letterCell, REAR_MARK);
	}
	if (board.control & REAR_ON) {
		mapDraw(&hw.rear, board.rearX, board.rearY, rearCell, REAR_MARK);
	}
	if (board.control & FRONT_ON) {
		mapDraw(&hw.front, board.frontX, board.frontY, frontCell, FRONT_MARK);
	}
	if (board.control & LETTERS_ON) {
		above = 1;
		mapDraw(&hw.letters, across, 0, letterCell, LETTERS_MARK);
	}
	for (unsigned i = LIST; i > 0 && board.control & BODIES_ON; i -= 4) {  // the last one lies on top
		bodyDraw(&board.list[i - 4]);
	}
	for (unsigned i = 0; i < count; i++) {
		arcPicture[i] = colors[dots[i]];
	}
}

// --- The other processors ---

static void extraTo(uint64_t ticks) {
	arcZ80Run(&board.extra, &extraBus, arcCycles(&board.extraClock, ticks));
}

static uint8_t nothing(uint16_t at) {
	(void) at;
	return 0;
}

static void nowhere(uint16_t at, uint8_t data) {
	(void) at, (void) data;
}

static void extraOut(uint16_t port, uint8_t data) {
	switch (port & 0xFF) {
	case 0: board.frontX = (uint16_t) (data | (board.frontX & 0x300)); break;
	case 1: board.frontY = (uint16_t) (data | (board.frontY & 0x300)); break;
	case 2: board.frontY = (uint16_t) ((data & 3) << 8 | (board.frontY & 0xFF)), board.frontX = (uint16_t) ((data & 12) << 6 | (board.frontX & 0xFF)); break;
	default: break;
	}
}

static void extraTaken(void) {
	board.extra.irq = 0;
}

// The 8751 holds the 68000's bus while it works: it asks for it with bit 4 of its port 1, sees at bit 5 that it has it, and gives it back with bits 6 and 7.
// So the two never meet in the RAM that both see. The program asks again and again until it finds its answer, and what counts for it is where in
// that loop it is stopped: asked a second time for the same, the 8751 would forget the coins that it has just seen.
static void mcuOut(unsigned port, uint8_t data) {
	if (port == 1) {
		board.holds = (data & HOLDS) != HOLDS;
	}
}

// Up to where it takes the bus, or finds that there is nothing to do
static void mcuAhead(void) {
	int64_t const end = board.mcu.clock + MCU_LONGEST;
	do {
		arc8051Run(&board.mcu, &mcuBus, board.mcu.clock + 1);
	} while (!board.holds && board.mcu.clock < end && (board.mcu.serving || board.mcu.sfr[TCON - 0x80] & 2));
	board.stopAt = board.holds ? (int64_t) arcTicks(&board.mcuClock, board.mcu.clock) : INT64_MAX;
}

static void mcuAsked(void) {
	if (board.stopAt == INT64_MAX) {
		arc8051Run(&board.mcu, &mcuBus, arcCycles(&board.mcuClock, nowTicks()) + 1);  // (it looks at its pins a cycle before it goes by them)
		board.mcu.int0 = 1, board.mcu.was0 = 0;
		mcuAhead();
		arc68kStop();
	} else {
		board.mcu.int0 = 1, board.mcu.was0 = 0;
	}
}

// The two up to a time. A real 68000 stops in the midst of an instruction, before the access that comes last: hence IN_IT.
static void bothTo(uint64_t to) {
	int64_t const end = arcCycles(&board.clock, to);
	while (board.cpu.clock < end) {
		int64_t const stop = board.stopAt == INT64_MAX ? INT64_MAX : arcCycles(&board.clock, (uint64_t) (board.stopAt > IN_IT ? board.stopAt - IN_IT : 0));
		if (board.cpu.clock < stop) {
			arc68kRun(&board.cpu, &bus, stop < end ? stop : end);
			continue;
		}
		int64_t const longest = board.mcu.clock + MCU_LONGEST;
		while (board.holds && board.mcu.clock < longest) {
			arc8051Run(&board.mcu, &mcuBus, board.mcu.clock + 1);
		}
		board.holds = 0;
		int64_t const back = arcCycles(&board.clock, arcTicks(&board.mcuClock, board.mcu.clock));
		board.cpu.clock = back > board.cpu.clock ? back : board.cpu.clock;
		mcuAhead();
	}
}

static uint8_t mcuRead(uint16_t at) {
	return at - SHARED < 0x4000 - SHARED ? ((const uint8_t*) board.ram)[at ^ 1] : 0;
}

static void mcuWrite(uint16_t at, uint8_t data) {
	if (at - SHARED < 0x4000 - SHARED) {
		((uint8_t*) board.ram)[at ^ 1] = data;
	}
}

static uint8_t mcuIn(unsigned port) {                // (port 1, bit 5: it has the 68000's bus)
	return port == 1 ? 0xDF : 0xFF;
}

// --- The 68000's bus ---

static void put(uint16_t* to, uint16_t data, uint16_t mask) {
	*to = (uint16_t) ((*to & ~mask) | (data & mask));
}

static uint16_t readOther(uint32_t address, uint16_t mask) {
	uint32_t const at = address - hw.machine->at;
	(void) mask;
	if (at - LETTERS_AT < 2 * LETTERS) {
		return board.letters[(at - LETTERS_AT) / 2];
	}
	if (at - hw.machine->places->ports < 2 * PORTS) {
		return (uint16_t) *hw.port[(at - hw.machine->places->ports) / 2];
	}
	if (hw.machine->writer == MCU) {
		if (address == ASK_AT) {
			mcuAsked();
		}
	}
	return 0;
}

static void controlWrite(uint16_t data, uint16_t mask) {
	if (data & ASKS && !(board.control & ASKS)) {
		if (hw.machine->writer == CHIP) {
			int64_t const lines = LINES - hw.machine->height;  // the blank's end is when MAME counts a picture
			nb1414Run(&board.writer, board.letters, LETTERS, hw.texts, board.frames + (nowTicks() >= (uint64_t) lines * DOTS));
			board.frontX = board.writer.x & 0x3FF, board.frontY = board.writer.y & 0x3FF;
		} else if (hw.machine->writer == EXTRA) {
			extraTo(nowTicks());
			board.extra.irq = 1;
		}
	}
	put(&board.control, data, mask);
}

static void registerWrite(unsigned at, uint16_t data, uint16_t mask) {
	switch (at) {
	case CONTROL: controlWrite(data, mask); break;
	case REAR_X: put(&board.rearX, data, mask); break;
	case REAR_Y: put(&board.rearY, data, mask); break;
	case FRONT_X:
		if (hw.machine->places == &together) {
			put(&board.frontX, data, mask);
		}
		break;
	case FRONT_Y:
		if (hw.machine->places == &together) {
			put(&board.frontY, data, mask);
		}
		break;
	case SOUND:
		if (mask & 0xFF) {
			ncbSoundSend(nowTicks(), (uint8_t) data);
		}
		break;
	case HEARD: arc68kIrq(&board.cpu, 0); break;
	default: break;
	}
}

// The copies whose program places the front map: terrafb's with a byte for each way and one for the upper bits of both, legionjb's with four bytes
static bool moverWrite(uint32_t address, uint16_t data, uint16_t mask) {
	uint32_t const at = address - hw.machine->mover;
	uint8_t const high = (uint8_t) (data >> 8);
	if (hw.machine->order == BY_HALVES) {
		unsigned const place = at / 2;
		if (at >= 0x40 || place < 0xB || !(mask & 0xFF)) {
			return at < 0x40;
		}
		if (place < 0xF) {
			board.moves[place - 0xB] = (uint8_t) data;
		}
		board.frontX = (uint16_t) (board.moves[2] | (board.moves[3] & 3) << 8), board.frontY = (uint16_t) (board.moves[0] | (board.moves[1] & 3) << 8);
		return true;
	}
	if (!(mask & 0xFF00) || (address != 0xC0000 && at != 0 && at != 2)) {
		return false;
	}
	if (address == 0xC0000) {
		board.split = 0;
	} else if (!at) {
		board.frontY = (uint16_t) (high | (board.frontY & 0x300)), board.split = 1;
	} else if (board.split) {
		board.frontX = (uint16_t) ((board.frontX & 0xFF) | (high & 0x30) << 4), board.frontY = (uint16_t) ((board.frontY & 0xFF) | (high & 3) << 8);
	} else {
		board.frontX = (uint16_t) (high | (board.frontX & 0x300));
	}
	return true;
}

static void writeOther(uint32_t address, uint16_t data, uint16_t mask) {
	const struct Machine* const m = hw.machine;
	uint32_t const at = address - m->at;
	if (at - LETTERS_AT < 2 * LETTERS) {
		if (m->writer == EXTRA) {
			extraTo(nowTicks());
		}
		if (mask & 0xFF) {
			board.letters[(at - LETTERS_AT) / 2] = (uint8_t) data;
		}
	} else if (m->writer == NOBODY && m->places == &apart && moverWrite(address, data, mask)) {
		return;
	} else if (at - m->places->registers < 2 * REGISTERS) {
		registerWrite((at - m->places->registers) / 2, data, mask);
	}
}

// --- The board's side ---

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) HERTZ * arcCpuPercent / 100, board.clock.base = HERTZ;
	board.extraClock.hertz = EXTRA_HERTZ, board.extraClock.base = HERTZ;
	board.mcuClock.hertz = MCU_HERTZ, board.mcuClock.base = HERTZ;
}

static void stateLoaded(void) {
	clocksSet();
	board.clock.rest %= HERTZ, board.extraClock.rest %= HERTZ, board.mcuClock.rest %= HERTZ;
	board.split &= 1, board.late &= 1;
	arc68kLoaded(&board.cpu);
	arcZ80Loaded(&board.extra);
	arc8051Loaded(&board.mcu);
	nb1414Loaded(&board.writer);
	board.holds &= 1;
	board.stopAt = board.stopAt < -TICKS_FRAME || !board.holds ? INT64_MAX : board.stopAt;
}

static void unload(void) {
	arcTilesFree(&hw.letters), arcTilesFree(&hw.front), arcTilesFree(&hw.rear), arcTilesFree(&hw.bodies);
	memset(&hw, 0, sizeof(hw));
}

static bool tilesLoad(struct ArcTiles* to, const char* tag, unsigned side) {  // four bits a dot, the lower ones first
	const struct ArcMemory* const m = arcMemory(tag);
	struct ArcLayout l = { .width = (uint8_t) side, .height = (uint8_t) side, .planes = 4, .plane = { 0, 1, 2, 3 }, .step = side * side * 4 };
	for (unsigned i = 0; i < side; i++) {
		l.x[i] = (i ^ 1) * 4, l.y[i] = i * side * 4;
	}
	l.count = m ? (uint32_t) (m->size * 8 / l.step) : 0;
	return l.count && arcTilesLoad(to, m, &l);
}

static bool helpersLoad(void) {
	const struct ArcMemory *const texts = arcMemory("nb1414m4"), *const extra = arcMemory("extra"), *const mcu = arcMemory("mcu");
	switch (hw.machine->writer) {
	case CHIP:
		hw.texts = texts ? texts->data : NULL;
		return texts && texts->size >= 0x4000;
	case EXTRA:
		memset(&extraBus, 0, sizeof(extraBus));
		extraBus.readOther = nothing, extraBus.writeOther = nowhere, extraBus.in = nothing, extraBus.out = extraOut, extraBus.acknowledge = extraTaken;
		if (!extra || extra->size < 0x4000) {
			return false;
		}
		arcZ80Map(&extraBus, 0x0000, 0x3FFF, extra->data, NULL);
		arcZ80Map(&extraBus, 0x4000, 0x4FFF, board.letters, board.letters);
		arcZ80Map(&extraBus, 0x5000, 0x5FFF, board.extraRam, board.extraRam);
		arcZ80Map(&extraBus, 0x8000, 0x87FF, board.extraRam + 0x1000, board.extraRam + 0x1000);
		return true;
	case MCU:
		mcuBus = (struct Arc8051Bus) { .rom = mcu ? mcu->data : NULL, .mask = 0xFFF, .read = mcuRead, .write = mcuWrite, .in = mcuIn, .out = mcuOut };
		return mcu && mcu->size >= 0x1000;
	default: return true;
	}
}

static void busSet(void) {
	const struct Machine* const m = hw.machine;
	const struct Places* const p = m->places;
	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther;
	arc68kMap(&bus, 0, m->program - 1, hw.program, NULL);
	arc68kMap(&bus, m->at, m->at + p->ram - 1, board.ram, board.ram);
	arc68kMap(&bus, m->at + p->colors, m->at + p->colors + 0xFFF, board.colors, board.colors);
	arc68kMap(&bus, m->at + p->hues, m->at + p->hues + 0xFFF, board.hues, board.hues);
	arc68kMap(&bus, m->at + p->front, m->at + p->front + 0xFFF, board.front, board.front);
	arc68kMap(&bus, m->at + p->rear, m->at + p->rear + 0xFFF, board.rear, board.rear);
	if (p == &apart) {
		arc68kMap(&bus, m->at + MORE_AT, m->at + MORE_AT + 0xFFF, board.more, board.more);
	}
}

static bool load(char* problem, size_t size) {
	const char* const name = arcGame.set->machine;
	memset(&hw, 0, sizeof(hw));
	for (unsigned i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		hw.machine = !strcmp(name, machines[i].name) ? &machines[i] : hw.machine;
	}
	if (!hw.machine) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", name);
		return false;
	}
	const struct Machine* const m = hw.machine;
	struct ArcMemory* const program = (struct ArcMemory*) arcMemory("maincpu");
	if (!program || program->size < m->program || !tilesLoad(&hw.letters, "text", 8) || !tilesLoad(&hw.front, "foreground", 16)
			|| !tilesLoad(&hw.rear, "background", 16) || !tilesLoad(&hw.bodies, "sprite", 16) || !helpersLoad() || !ncbSoundLoad(&m->sound, HERTZ)) {
		unload();
		snprintf(problem, size, "ROMs are missing");
		return false;
	}
	arcWordsToHost(program->data, program->size);
	hw.program = (uint16_t*) (void*) program->data;
	if (arcMameLike && !strcmp(m->name, "kozure")) {
		hw.program[0x1016C / 2] = hw.program[0x04FC6 / 2] = 0x4E71;  // (MAME changes the program so that a player's time can run out, and its sum's test)
	}
	for (unsigned i = 0; i < COLORS; i++) {
		hw.pens[i] = i % 16 == CLEAR ? ARC_CLEAR : (uint16_t) i;
	}
	for (unsigned i = 0; i < 16; i++) {
		hw.clear[i] = ARC_CLEAR;
	}
	bool const mcu = m->writer == MCU;
	hw.port[PLAYER_1] = arcPort("P1"), hw.port[PLAYER_2] = arcPort("P2");
	hw.port[SWITCHES_1] = arcPort(mcu ? "DSW0" : "DSW1"), hw.port[SWITCHES_2] = arcPort(mcu ? "DSW1" : "DSW2");
	busSet();

	arcOutput.width = m->width, arcOutput.height = m->height;
	arcOutput.aspect = 4.0 / 3.0, arcOutput.frameRate = (double) HERTZ / TICKS_FRAME;
	arcWork = arcWatched[0] = (struct ArcWork) { ARC_BIG(board.ram), 0x4000, m->at };
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.front, sizeof(board.front), m->at + m->places->front };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) board.rear, sizeof(board.rear), m->at + m->places->rear };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) board.colors, sizeof(board.colors), m->at + m->places->colors };
	arcWatched[4] = (struct ArcWork) { (uint8_t*) board.hues, sizeof(board.hues), m->at + m->places->hues };
	arcStatePart(&board, sizeof(board), stateLoaded);
	return true;
}

static void power(void) {
	memset(&board, 0, sizeof(board));
	board.late = arcMameLike;                        // (MAME's screens start at a blank that nobody is told of)
	clocksSet();
	nb1414Power(&board.writer);
	arcZ80Power(&board.extra);
	board.extra.vector = 0xFF, board.extra.event = INT64_MAX;
	arc8051Reset(&board.mcu);
	board.stopAt = INT64_MAX;
	ncbSoundPower();
	arc68kPower(&board.cpu, &bus);
}

// From one blank's start to the next
static void frame(void) {
	enum Writer const writer = hw.machine->writer;
	clocksSet();
	memcpy(board.list, board.ram, sizeof(board.list));
	if (!board.late) {
		arc68kIrq(&board.cpu, hw.machine->level);    // (until the program says that it has seen it)
	}
	board.late = 0;
	for (unsigned i = 1; i <= SLICES; i++) {
		uint64_t const to = (uint64_t) TICKS_FRAME * i / SLICES;
		if (writer == MCU) {
			bothTo(to);
			continue;
		}
		arc68kRun(&board.cpu, &bus, arcCycles(&board.clock, to));
		if (writer == EXTRA) {
			extraTo(to);
		}
	}
	draw();
	board.frames++;
	arc68kFrame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
	if (writer == EXTRA) {
		arcZ80Frame(&board.extra, arcClockFrame(&board.extraClock, TICKS_FRAME));
	} else if (writer == MCU) {
		if (!board.holds) {
			arc8051Run(&board.mcu, &mcuBus, arcCycles(&board.mcuClock, TICKS_FRAME));
		}
		board.mcu.clock -= arcClockFrame(&board.mcuClock, TICKS_FRAME);
		board.stopAt -= board.stopAt == INT64_MAX ? 0 : TICKS_FRAME;
	}
	ncbSoundFrame(TICKS_FRAME);
}

static void mode(void) {
}

const struct ArcBoard armedfBoard = { "Nichibutsu's boards of 1987 to 1989", load, unload, power, frame, mode };
