/* Copyright (c) Bryan McPhail, Stephane Humbert
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's dataeast/dec8.cpp, dataeast/dec8_v.cpp and dataeast/decrmc3.cpp (BSD-3-Clause). */

// Data East's 8-bit boards of 1986 to 1988: one or two 6809s (or its faster CMOS copy, the 63C09, whose own instructions no program uses), an 8751
// that has the coins and answers the program's questions, and a 6502 with a YM2203 and a YM3526 or YM3812. The picture is one map of large
// tiles or two, sprites, and letters over all; what is over what differs from board to board.

#include "dec8.h"

#include <stdio.h>
#include <string.h>

#include "../cpu6809.h"
#include "../cpu8051.h"
#include "../tiles.h"
#include "bac06.h"
#include "deckarn.h"
#include "decosound.h"
#include "../slices.h"

enum {
	BASE_HERTZ = 12000000, DOTS_HERTZ = BASE_HERTZ / 2, TICKS_LINE = 2 * 384, LINES = 272, TICKS_FRAME = TICKS_LINE * LINES,
	WIDTH = 256, TOP = 8, HEIGHT = 240, BOTTOM = TOP + HEIGHT, TICKS_BLANK = TICKS_LINE * (LINES - HEIGHT),
	GUARD_HERTZ = 8000000, SLICE = 64,       // (the processors take turns twelve times a line: they wait for each other)
	MEMORY = 0x4000, BANK = 0x4000, COLORS = 0x400, SPRITE_WORDS = 0x400, NOWHERE = 0xFFFF,
};
enum Kind { LASTMISN, SHACKLED, CSILVER, GHOSTB, GONDO, GARYORET, OSCAR, SRDARWIN, COBRACOM };
enum Port { IN0, IN1, IN2, IN3, COIN, DSW0, DSW1, AN0, AN1, PORTS };
enum { LETTERS, SPRITES, MAP, SECOND_MAP, TILE_SETS = MAP + 4 };
enum Letters { PLANES_2, PLANES_2_PACKED, PLANES_3, PLANES_3_CLOSE };
enum Tiles { TILES, TILES_TURNED, TILES_3, TILES_PACKED };

struct Range {
	uint16_t from, to;
};
struct Machine {
	const char* name;
	uint8_t kind;
	uint32_t hertz;                 // of its 6809s
	const struct Range *ram, *ramSub;  // what of the first 16 KB is plain memory
	uint16_t text, sprites, map;    // where in the main processor's memory these are; the map isn't there with a BAC06
	uint16_t palette, upper;        // the colors, and where their upper bytes are apart from the lower ones; with neither they are in PROMs
	uint8_t letters;                // enum Letters
	uint16_t textMask;              // a letter's number
	uint8_t textShift, textColors;
	uint16_t textBase, mapBase, spriteBase;  // where the colors of each begin
	uint8_t blankPort, blankBit;    // where the program sees the blank
	bool blankLow;
	const struct DecoSound* sound;
};

static struct {
	struct Arc6809 main, sub;
	struct Arc8051 guard;
	struct ArcClock clock, guardClock;
	uint8_t memory[MEMORY], own[0x100];
	uint16_t shown[SPRITE_WORDS];   // the sprites as they were last taken
	struct Bac06 chip[2];
	int64_t int1Until;              // the guard's second interrupt goes by itself
	uint16_t asked, answer;         // what the main processor wrote for the guard, and the other way
	uint8_t lines[2], guardPins;    // the guard's ports
	uint8_t scroll[4];              // across, the upper byte first, and down
	uint8_t bank, soundBank, flip;
	uint8_t enabled, gate, gateAsks, nmiWas, control, taken;  // ghostb and gondo: the interrupts' gates, the bank's register, the sprites' strobe
	uint8_t coins, late, frames;
	uint8_t spare[6];
} board;
static struct {
	const uint32_t* port[PORTS];
	const struct Machine* machine;
	const uint8_t *banks, *sound;
	unsigned bankCount;
	struct ArcTiles tiles[TILE_SETS];
	struct Bac06Look look[2];
	uint8_t front[0x100];           // which of the map's dots may be over sprites
	uint32_t proms[COLORS];         // the colors that are in PROMs
	bool guarded, twin;
} hw;
static struct Arc6809Bus busMain, busSub;
static struct Arc8051Bus busGuard;
static const struct Arc6809* running;

static bool gondoLike(void) {
	return hw.machine->kind == GHOSTB || hw.machine->kind == GONDO || hw.machine->kind == GARYORET;
}

// --- The time and the inputs ---

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, running->clock);
}

static uint8_t port(enum Port n) {
	const struct Machine* const m = hw.machine;
	uint8_t const data = (uint8_t) *hw.port[n];
	if (n != m->blankPort) {
		return data;
	}
	// It is read in the fifth cycle of an LDA. (ghostb waits for the blank while the blank interrupts it, and gets on only when the blank
	// starts within the LDA, before that cycle.)
	int64_t const cycle = running->clock + 4;
	bool const blank = !isOver(&board.clock, cycle + 1, TICKS_BLANK, DOTS_HERTZ) || isThere(&board.clock, cycle, TICKS_FRAME, DOTS_HERTZ);
	return (uint8_t) ((data & ~m->blankBit) | (blank != m->blankLow ? m->blankBit : 0));
}

// A knob of twelve positions, each a line of its own
static uint8_t knobRead(unsigned player, bool upper) {
	unsigned const position = 1u << (*hw.port[AN0 + player] & 15);
	return (uint8_t) (upper ? (~position >> 4 & 0xF0) | (*hw.port[IN0 + player] & 15) : ~position);
}

// --- What writes set off ---

static void bankSet(uint8_t bank) {
	board.bank = bank;
	arc6809Map(&busMain, 0x4000, 0x7FFF, hw.banks + (size_t) (bank % hw.bankCount) * BANK, NULL);
}

static void spritesTake(void) {
	const uint8_t* const from = board.memory + hw.machine->sprites;
	for (unsigned i = 0; i < SPRITE_WORDS; i++) {
		board.shown[i] = (uint16_t) (from[2 * i] << 8 | from[2 * i + 1]);
	}
}

static void nmiLook(uint64_t ticks) {
	bool const now = board.gate && ticks < TICKS_BLANK;
	if (now && !board.nmiWas) {
		arc6809Nmi(&board.main);
	}
	board.nmiWas = now;
}

static void gondoControl(uint8_t data) {
	bankSet(data >> 4);
	board.enabled = data & 1;
	if (!board.enabled) {
		board.main.irq = 0;
	}
	if ((board.control ^ data) & 2) {
		board.gateAsks = data & 2 ? 2 : 1;  // (the programs count on one more instruction before an NMI)
	}
	board.flip = data >> 3 & 1;
	board.control = data;
}

static void spritesStrobe(bool now) {
	if (now && !board.taken) {
		spritesTake();
	}
	board.taken = now;
}

static void askLower(uint8_t data) {
	board.asked = (uint16_t) ((board.asked & 0xFF00) | data);
}

static void askUpper(uint8_t data) {
	enum { LONG = 64, SHORT = 4, CLOCK = 1500000 };  // how long the guard's line is held, in the sound's clocks
	board.asked = (uint16_t) ((board.asked & 0xFF) | data << 8);
	if (gondoLike()) {
		unsigned const clocks = hw.machine->kind == GHOSTB ? LONG : SHORT;
		int64_t const now = arcCycles(&board.guardClock, nowTicks()), from = now > board.guard.clock ? now : board.guard.clock;
		board.guard.int1 = 1, board.int1Until = from + 1 + clocks * (GUARD_HERTZ / ARC_8051_DIVIDER) / CLOCK;
	} else if (board.guardPins & 2) {
		board.guard.int1 = 1;
	}
}

// --- The guard ---

static uint8_t guardIn(unsigned n) {
	return n < 2 ? n && hw.machine->kind == SRDARWIN ? 0xFF : board.lines[n] : n == 3 ? (uint8_t) *hw.port[COIN] : 0xFF;
}

static void guardOut(unsigned n, uint8_t data) {
	if (n != 2) {
		if (n < 2) {
			board.lines[n] = data;
		}
		if (!n && hw.machine->kind <= SHACKLED) {
			board.guard.sfr[0] = 0xFF;  // (the program reads the port with its own latch at 0: what drives it from outside is stronger)
		}
		return;
	}
	uint8_t const fell = (uint8_t) (~data & board.guardPins), rose = (uint8_t) (data & ~board.guardPins);
	uint8_t* const lower = &board.lines[hw.machine->kind != SRDARWIN];  // (one port for both bytes there)
	board.guardPins = data;
	if (fell & 0x10) {
		board.lines[0] = (uint8_t) (board.asked >> 8);
	}
	if (fell & 0x20) {
		*lower = (uint8_t) board.asked;
	}
	if (fell & 0x40) {
		board.answer = (uint16_t) ((board.answer & 0xFF) | board.lines[0] << 8);
	}
	if (fell & 0x80) {
		board.answer = (uint16_t) ((board.answer & 0xFF00) | *lower);
	}
	if (gondoLike()) {
		board.main.irq |= rose & 4 && board.enabled;
		return;
	}
	if (rose & 4 && hw.twin) {
		board.main.firq = board.sub.firq = 1;
	}
	if (!(data & 1) && hw.machine->kind != CSILVER && hw.machine->kind != SRDARWIN) {
		board.guard.int0 = 0;
	}
	if (!(data & 2)) {
		board.guard.int1 = 0;
	}
}

// --- The 6809s' memory ---

static uint8_t chipRead(unsigned chip, enum Bac06Part part, unsigned address) {
	uint16_t const word = bac06Read(&board.chip[chip], part, address >> 1);
	return (uint8_t) (address & 1 ? word : word >> 8);
}

static void chipWrite(unsigned chip, enum Bac06Part part, unsigned address, uint8_t data) {
	bool const upper = part == BAC06_CONTROL || (part == BAC06_SCROLL && address >= 4) ? false : !(address & 1);
	bac06Write(&board.chip[chip], part, address >> 1, (uint16_t) (upper ? data << 8 : data), upper ? 0xFF00 : 0xFF);
}

static uint8_t twinRead(unsigned a, bool sub) {  // lastmisn, shackled and csilver
	if (hw.machine->kind == CSILVER) {
		switch (a) {
		case 0x1800: return sub ? 0 : port(IN1);
		case 0x1801: return sub ? 0 : port(IN0);
		case 0x1803: return port(IN2);
		case 0x1804: return port(DSW1);
		case 0x1805: return port(DSW0);
		case 0x1C00: return (uint8_t) (board.answer >> 8);
		case 0x1E00: return (uint8_t) board.answer;
		default: return 0;
		}
	}
	switch (a) {
	case 0x1800: case 0x1801: case 0x1802: return port((enum Port) (IN0 + (a & 3)));
	case 0x1803: return port(DSW0);
	case 0x1804: return port(DSW1);
	case 0x1806: return (uint8_t) (board.answer >> 8);
	case 0x1807: return (uint8_t) board.answer;
	default: return 0;
	}
}

static void twinWrite(unsigned a, uint8_t data) {
	switch (a) {
	case 0x1800: board.sub.irq = 0; break;
	case 0x1801: board.main.irq = 0; break;
	case 0x1802: board.main.firq = board.sub.firq = 0; break;
	case 0x1803: board.main.irq = 1; break;
	case 0x1804: board.sub.irq = 1; break;
	case 0x1805: spritesTake(); break;
	case 0x1807: board.flip = data != 0; break;
	case 0x1808: case 0x180A:
		if (hw.machine->kind == CSILVER) {
			board.scroll[a & 3] = data;
		}
		break;
	case 0x1809: case 0x180B: board.scroll[a & 3] = data; break;
	case 0x180C: decoSoundLatch(nowTicks(), data); break;
	case 0x180D:
		bankSet(data & 15);
		if (hw.machine->kind != CSILVER) {
			board.scroll[0] = data >> 5 & 1, board.scroll[2] = data >> 6 & 1;
		}
		if (hw.machine->kind == LASTMISN) {
			if (board.sub.held && data & 0x80) {
				arc6809Reset(&board.sub, &busSub);
			}
			board.sub.held = !(data & 0x80);
		}
		break;
	case 0x180E: askUpper(data); break;
	case 0x180F: askLower(data); break;
	default: break;
	}
}

static uint8_t ghostbRead(unsigned a) {
	if (a < 0x2800) {
		return chipRead(0, BAC06_MAP, a - 0x2000);
	} else if (a < 0x3000) {
		return chipRead(0, BAC06_ROWS, a - 0x2C00);
	}
	switch (a) {
	case 0x3800: case 0x3801: case 0x3802: return port((enum Port) (IN0 + (a & 3)));
	case 0x3803: return port(DSW0);
	case 0x3820: return port(DSW1);
	case 0x3840: return (uint8_t) (board.answer >> 8);
	case 0x3860: return (uint8_t) board.answer;
	default: return a >= 0x3830 && a < 0x3840 ? chipRead(0, BAC06_SCROLL, a & 15) : 0;
	}
}

static void ghostbWrite(unsigned a, uint8_t data) {
	if (a < 0x2800) {
		chipWrite(0, BAC06_MAP, a - 0x2000, data);
		return;
	} else if (a < 0x3000) {
		chipWrite(0, BAC06_ROWS, a - 0x2C00, data);
		return;
	}
	switch (a) {
	case 0x3800: decoSoundLatch(nowTicks(), data); break;
	case 0x3840:
		gondoControl(data);
		spritesStrobe(data & 4);
		break;
	case 0x3860: askUpper(data); break;
	case 0x3861: askLower(data); break;
	default:
		if (a >= 0x3820 && a < 0x3828) {
			chipWrite(0, BAC06_CONTROL, a & 7, data);
		} else if (a >= 0x3830 && a < 0x3840) {
			chipWrite(0, BAC06_SCROLL, a & 15, data);
		}
		break;
	}
}

static uint8_t gondoRead(unsigned a) {
	if (hw.machine->kind == GONDO) {
		switch (a) {
		case 0x380A: case 0x380B: return knobRead(0, a & 1);
		case 0x380C: case 0x380D: return knobRead(1, a & 1);
		case 0x380E: return port(IN3);
		case 0x380F: return port(IN2);
		case 0x3838: return (uint8_t) (board.answer >> 8);
		case 0x3839: return (uint8_t) board.answer;
		default: break;
		}
	} else {
		switch (a) {
		case 0x380A: return port(IN1);
		case 0x380B: return port(IN0);
		case 0x383A: return (uint8_t) (board.answer >> 8);
		case 0x383B: return (uint8_t) board.answer;
		default: break;
		}
	}
	return a == 0x3800 ? port(DSW0) : a == 0x3801 ? port(DSW1) : 0;
}

static void gondoWrite(unsigned a, uint8_t data) {
	unsigned const guard = hw.machine->kind == GONDO ? 0x383A : 0x3838;
	switch (a) {
	case 0x3810: decoSoundLatch(nowTicks(), data); break;
	case 0x3818: board.scroll[1] = data; break;
	case 0x3820: board.scroll[3] = data; break;
	case 0x3828:
		board.scroll[0] = data & 1, board.scroll[2] = data >> 1 & 1;
		spritesStrobe(data & 4);
		break;
	case 0x3830: gondoControl(data); break;
	default:
		if (a == guard) {
			askUpper(data);
		} else if (a == guard + 1) {
			askLower(data);
		}
		break;
	}
}

static uint8_t oscarRead(unsigned a, bool sub) {
	if (sub) {
		return 0;
	} else if (a < 0x3000) {
		return chipRead(0, BAC06_MAP, a - 0x2800);
	}
	return a <= 0x3C02 ? port((enum Port) (IN0 + (a & 3))) : a == 0x3C03 ? port(DSW0) : a == 0x3C04 ? port(DSW1) : 0;
}

static void oscarWrite(unsigned a, uint8_t data, bool sub) {
	switch (a) {
	case 0x3E80: board.sub.irq = 1; return;
	case 0x3E81: board.main.irq = 0; return;
	case 0x3E82: board.main.irq = 1; return;
	case 0x3E83: board.sub.irq = 0; return;
	default: break;
	}
	if (sub) {
		return;
	}
	switch (a) {
	case 0x3C80: spritesTake(); break;
	case 0x3D00: bankSet(data & 15); break;
	case 0x3D80: decoSoundLatch(nowTicks(), data); break;
	default:
		if (a < 0x3000) {
			chipWrite(0, BAC06_MAP, a - 0x2800, data);
		} else if (a >= 0x3C00 && a < 0x3C08) {
			chipWrite(0, BAC06_CONTROL, a & 7, data);
		} else if (a >= 0x3C10 && a < 0x3C20) {
			chipWrite(0, BAC06_SCROLL, a & 15, data);
		}
		break;
	}
}

static uint8_t srdarwinRead(unsigned a) {
	switch (a) {
	case 0x2000: return (uint8_t) (hw.guarded ? board.answer >> 8 : 0);
	case 0x2001: return (uint8_t) (hw.guarded ? board.answer : *hw.port[COIN]);
	case 0x3800: return port(DSW0);
	case 0x3801: return port(IN0);
	case 0x3802: return port(IN1);
	case 0x3803: return port(DSW1);
	default: return 0;
	}
}

static void srdarwinWrite(unsigned a, uint8_t data) {
	switch (a) {
	case 0x1800: askUpper(data); break;
	case 0x1801: askLower(data); break;
	case 0x1804: spritesTake(); break;
	case 0x1805:
		bankSet(data >> 5);
		board.scroll[0] = data & 15;
		break;
	case 0x1806: board.scroll[1] = data; break;
	case 0x2000: decoSoundLatch(nowTicks(), data); break;
	case 0x2001: board.flip = data != 0; break;
	default: break;
	}
}

static uint8_t cobracomRead(unsigned a) {
	if (a < 0x1800) {
		return chipRead(a >> 12 & 1, BAC06_MAP, a & 0x7FF);
	}
	switch (a) {
	case 0x3800: return port(IN0);
	case 0x3801: return port(IN1);
	case 0x3802: return port(DSW0);
	case 0x3803: return port(DSW1);
	case 0x3A00: return port(IN2);
	default: return 0;
	}
}

static void cobracomWrite(unsigned a, uint8_t data) {
	if (a < 0x1800) {
		chipWrite(a >> 12 & 1, BAC06_MAP, a & 0x7FF, data);
		return;
	}
	unsigned const chip = a >> 9 & 1, place = a & 0x1FF;
	switch (a) {
	case 0x3C00: bankSet(data & 15); break;
	case 0x3C02: spritesTake(); break;
	case 0x3E00: decoSoundLatch(nowTicks(), data); break;
	default:
		if (a >= 0x3800 && a < 0x3C00 && place < 8) {
			chipWrite(chip, BAC06_CONTROL, place, data);
		} else if (a >= 0x3800 && a < 0x3C00 && place >= 0x10 && place < 0x20) {
			chipWrite(chip, BAC06_SCROLL, place & 15, data);
		}
		break;
	}
}

static uint8_t anyRead(uint16_t a, bool sub) {
	switch (hw.machine->kind) {
	case GHOSTB: return ghostbRead(a);
	case GONDO: case GARYORET: return gondoRead(a);
	case OSCAR: return oscarRead(a, sub);
	case SRDARWIN: return srdarwinRead(a);
	case COBRACOM: return cobracomRead(a);
	default: return twinRead(a, sub);
	}
}

static void anyWrite(uint16_t a, uint8_t data, bool sub) {
	if (a >= 0x4000) {
		return;
	}
	switch (hw.machine->kind) {
	case GHOSTB: ghostbWrite(a, data); break;
	case GONDO: case GARYORET: gondoWrite(a, data); break;
	case OSCAR: oscarWrite(a, data, sub); break;
	case SRDARWIN: srdarwinWrite(a, data); break;
	case COBRACOM: cobracomWrite(a, data); break;
	default: twinWrite(a, data); break;
	}
}

static uint8_t mainRead(uint16_t a) {
	return anyRead(a, false);
}

static void mainWrite(uint16_t a, uint8_t data) {
	anyWrite(a, data, false);
}

static uint8_t subRead(uint16_t a) {
	return anyRead(a, true);
}

static void subWrite(uint16_t a, uint8_t data) {
	anyWrite(a, data, true);
}

// --- The picture ---

static uint32_t hues[COLORS];
static uint8_t spriteLines[HEIGHT][WIDTH];

// Four bits a color, over the resistors of a pack marked RM-C3
static uint32_t hueOf(unsigned word) {
	uint32_t hue = 0;
	for (unsigned part = 0; part < 3; part++, word >>= 4) {
		uint32_t const level = 0x0E * (word & 1) + 0x1F * (word >> 1 & 1) + 0x43 * (word >> 2 & 1) + 0x8F * (word >> 3 & 1);
		hue |= level << (16 - 8 * part);
	}
	return hue;
}

static void huesMake(void) {
	const struct Machine* const m = hw.machine;
	const uint8_t* const from = board.memory + (m->palette == NOWHERE ? 0 : m->palette);
	if (m->palette == NOWHERE) {
		memcpy(hues, hw.proms, sizeof(hues));
	} else if (m->upper != NOWHERE) {
		const uint8_t* const upper = board.memory + m->upper;
		for (unsigned i = 0; i < (m->kind == SRDARWIN ? 0x90 : COLORS); i++) {
			hues[i] = hueOf(from[i] | (unsigned) upper[i] << 8);
		}
	} else {
		for (unsigned i = 0; i < (m->kind == COBRACOM ? 0x100 : COLORS / 2); i++) {
			hues[i] = hueOf((unsigned) from[2 * i] << 8 | from[2 * i + 1]);
		}
	}
}

static void mapLine(int y, bool flipped, uint8_t* dots) {
	const struct Machine* const m = hw.machine;
	bool const darwin = m->kind == SRDARWIN, squares = m->kind <= CSILVER;  // (the map's quarters follow each other, or its rows do)
	const uint8_t* const map = board.memory + m->map;
	unsigned const across = (unsigned) board.scroll[0] << 8 | board.scroll[1], down = darwin ? 0 : (unsigned) board.scroll[2] << 8 | board.scroll[3];
	unsigned const line = ((unsigned) (flipped ? 255 - y : y) + down) & (darwin ? 0xFF : 0x1FF), row = line >> 4;
	for (unsigned x = 0; x < WIDTH;) {
		unsigned const at = (across + x) & 0x1FF, column = at >> 4;
		unsigned const tile = squares ? (column & 15) | (row & 15) << 4 | (column & 16) << 4 | (row & 16) << 5 : row * 32 + column;
		unsigned const word = (unsigned) map[2 * tile] << 8 | map[2 * tile + 1];
		const struct ArcTiles* const tiles = &hw.tiles[MAP + (darwin ? word >> 8 & 3 : 0)];
		uint8_t const color = (uint8_t) ((darwin ? word >> 12 & 3 : word >> 12) << 4);
		const uint8_t* const its = tiles->dots + (size_t) ((darwin ? word & 0xFF : word & 0xFFF) % tiles->count) * 256 + (line & 15) * 16;
		for (unsigned i = at & 15; i < 16 && x < WIDTH; i++, x++) {
			dots[flipped ? WIDTH - 1 - x : x] = color | its[i];
		}
	}
}

static void textLine(int y, bool flipped, uint32_t* out) {
	const struct Machine* const m = hw.machine;
	const struct ArcTiles* const tiles = &hw.tiles[LETTERS];
	unsigned const line = (unsigned) (flipped ? 255 - y : y), pens = m->letters < PLANES_3 ? 4 : 8;
	const uint8_t* const row = board.memory + m->text + (line >> 3) * (m->kind == SRDARWIN ? 32 : 64);
	for (unsigned column = 0; column < WIDTH / 8; column++) {
		unsigned const word = m->kind == SRDARWIN ? row[column] : (unsigned) row[2 * column] << 8 | row[2 * column + 1];
		const uint8_t* const its = tiles->dots + (size_t) ((word & m->textMask) % tiles->count) * 64 + (line & 7) * 8;
		const uint32_t* const colors = hues + m->textBase + (word >> m->textShift & m->textColors) * pens;
		for (unsigned i = 0; i < 8; i++) {
			if (its[i]) {
				unsigned const x = column * 8 + i;
				out[flipped ? WIDTH - 1 - x : x] = colors[its[i]];
			}
		}
	}
}

static void srdarwinSprites(bool flipped) {
	enum { WORDS = 0x100, GONE = 0xF8 };
	memset(spriteLines, 0, sizeof(spriteLines));
	for (unsigned at = 0; at < WORDS; at += 2) {
		unsigned const y = board.shown[at] >> 8, how = board.shown[at] & 0xFF, code = (board.shown[at + 1] & 0xFFu) | (how & 0xE0) << 3;
		if (!code || y == GONE) {
			continue;
		}
		uint8_t const color = (uint8_t) (((how & 3) | (how & 8) >> 1) << 4);
		bool const flipX = !(how & 4) == flipped;
		int const x = 241 - (board.shown[at + 1] >> 8), toX = flipped ? 240 - x : x, toY = flipped ? 240 - (int) y : (int) y;
		deckarnTile(&hw.tiles[SPRITES], code, color, flipX, flipped, toX, toY, TOP, BOTTOM, spriteLines);
		if (how & 0x10) {
			deckarnTile(&hw.tiles[SPRITES], code + 1, color, flipX, flipped, toX, toY + (flipped ? -16 : 16), TOP, BOTTOM, spriteLines);
		}
	}
}

static void draw(void) {
	if (arcPictureSkipped) {
		return;
	}
	const struct Machine* const m = hw.machine;
	bool const cobra = m->kind == COBRACOM, chips = m->map == NOWHERE;
	bool const flipped = m->kind == OSCAR || cobra ? bac06Flipped(&board.chip[0]) : board.flip;
	huesMake();
	if (m->kind == SRDARWIN) {
		srdarwinSprites(flipped);
	} else if (m->kind == OSCAR || cobra) {
		mxc06Draw(board.shown, SPRITE_WORDS, &hw.tiles[SPRITES], flipped, board.frames & 1, TOP, BOTTOM, spriteLines);
	} else {
		deckarnDraw(board.shown, SPRITE_WORDS, &hw.tiles[SPRITES], flipped, TOP, BOTTOM, spriteLines);
	}

	unsigned const mapColors = m->kind == OSCAR ? 0x7F : cobra ? 0x3F : 0xFF, pens = m->kind == SRDARWIN ? 8 : 16;
	for (int y = TOP; y < BOTTOM; y++) {
		uint8_t map[WIDTH], second[WIDTH];
		uint32_t* const out = arcPicture + (size_t) (y - TOP) * WIDTH;
		const uint8_t* const sprites = spriteLines[y - TOP];
		if (chips) {
			bac06Line(&board.chip[0], &hw.look[0], flipped, y, map);
		} else {
			mapLine(y, flipped, map);
		}
		if (cobra) {
			bac06Line(&board.chip[1], &hw.look[1], flipped, y, second);
		}
		for (unsigned x = 0; x < WIDTH; x++) {
			unsigned const color = sprites[x] >> 4;
			bool front = hw.front[map[x]];
			uint32_t hue = hues[m->mapBase + (map[x] & mapColors)];
			if (cobra && second[x] & 15) {
				front = true, hue = hues[0xC0 + (second[x] & mapColors)];
			}
			if (sprites[x]) {
				bool const low = m->kind == GONDO ? color & 8 : m->kind == SRDARWIN ? !color : cobra ? !(color & 4) : true;
				if (!front || !low) {
					hue = hues[m->spriteBase + (cobra ? color & 3 : color) * pens + (sprites[x] & 15)];
				}
			}
			out[x] = hue;
		}
		textLine(y, flipped, out);
	}
}

// --- The boards ---

#define THE_END { 0, 0 }
static const struct Range twinRam[] = { { 0x0000, 0x17FF }, { 0x2000, 0x3FFF }, THE_END };
static const struct Range ghostbRam[] = { { 0x0000, 0x1FFF }, { 0x2800, 0x2BFF }, { 0x3000, 0x37FF }, THE_END };
static const struct Range gondoRam[] = { { 0x0000, 0x37FF }, THE_END };
static const struct Range oscarRam[] = { { 0x0000, 0x27FF }, { 0x3000, 0x3BFF }, THE_END };
static const struct Range oscarRamSub[] = { { 0x0000, 0x0EFF }, { 0x1000, 0x1FFF }, THE_END };
static const struct Range srdarwinRam[] = { { 0x0000, 0x17FF }, { 0x2800, 0x28FF }, { 0x3000, 0x30FF }, THE_END };
static const struct Range cobracomRam[] = { { 0x0000, 0x07FF }, { 0x1800, 0x31FF }, THE_END };

static const struct DecoPlace latePlaces[] = { { 0x2000, 0x2001, DECO_OPN }, { 0x4000, 0x4001, DECO_OPL }, { 0x6000, 0x6000, DECO_LATCH } };
static const struct DecoPlace earlyPlaces[] = { { 0x0800, 0x0801, DECO_OPN }, { 0x1000, 0x1001, DECO_OPL }, { 0x3000, 0x3000, DECO_LATCH },
	{ 0x1800, 0x1800, DECO_VOICE }, { 0x2000, 0x2000, DECO_BOARD } };

static void soundBank(uint32_t address, uint8_t data) {
	(void) address;
	board.soundBank = data >> 3 & 1;
	decoSoundMap(0x4000, 0x7FFF, hw.sound + board.soundBank * BANK);
}

#define SOUND(of) .cpu = DECO_6502, .kind = of, .hertz = 1500000, .programFrom = 0x8000, .opn = 1500000, .opl = 3000000, .latchNmi = true
#define LOUD .fmGain = 0.40, .psgGain = 0.20, .oplGain = 0.80, .opnAsks = true, .oplAsks = true, .ramSize = 0x600, .count = 3
static const struct DecoSound lastmisnSound = { SOUND(ARC_65C02), LOUD, .places = earlyPlaces };
static const struct DecoSound csilverSound = { SOUND(ARC_65C02), .places = earlyPlaces, .count = 5, .ramSize = 0x800, .fmGain = 0.20, .psgGain = 0.10,
	.oplGain = 0.40, .voice = 384000, .voiceGain = 0.80, .voiceKind = DECO_VOICE_WRITE, .write = soundBank };
static const struct DecoSound gondoSound = { SOUND(ARC_65C02), .fmGain = 0.40, .psgGain = 0.20, .oplGain = 0.50, .opnAsks = true, .oplAsks = true,
	.ramSize = 0x600, .count = 3, .places = latePlaces, .latchEach = true };
static const struct DecoSound garyoretSound = { SOUND(ARC_65C02), LOUD, .places = latePlaces, .latchEach = true };
static const struct DecoSound ghostbSound = { SOUND(ARC_DECO_222), LOUD, .places = latePlaces, .opl2 = true, .latchEach = true };
static const struct DecoSound meikyuhSound = { SOUND(ARC_65C02), LOUD, .places = latePlaces, .opl2 = true, .latchEach = true };
static const struct DecoSound oscarSound = { SOUND(ARC_DECO_222), LOUD, .places = latePlaces };
static const struct DecoSound srdarwinSound = { SOUND(ARC_DECO_222), LOUD, .places = latePlaces, .opl2 = true };
static const struct DecoSound cobracomSound = { SOUND(ARC_65C02), LOUD, .places = latePlaces, .opl2 = true };

#define TWIN .hertz = 1500000, .ram = twinRam, .ramSub = twinRam, .text = 0x2000, .sprites = 0x2800, .map = 0x3800, .palette = 0x1000, .upper = 0x1400, \
	.letters = PLANES_3, .textMask = 0xFFF, .textShift = 14, .textColors = 3, .mapBase = 768, .spriteBase = 256, .blankPort = IN2, .blankBit = 0x80
#define GONDO_LIKE .hertz = 3000000, .ram = gondoRam, .text = 0x1800, .sprites = 0x3000, .map = 0x2000, .palette = 0x2800, .upper = 0x2C00, \
	.letters = PLANES_3, .textMask = 0xFFF, .textShift = 12, .textColors = 7, .mapBase = 768, .spriteBase = 256
#define GHOSTB_LIKE .kind = GHOSTB, .hertz = 3000000, .ram = ghostbRam, .text = 0x1800, .sprites = 0x3000, .map = NOWHERE, .palette = NOWHERE, \
	.upper = NOWHERE, .letters = PLANES_3, .textMask = 0x3FF, .textShift = 10, .textColors = 3, .mapBase = 512, .spriteBase = 256, .blankPort = DSW0, \
	.blankBit = 8, .blankLow = true
#define OSCAR_LIKE .kind = OSCAR, .hertz = 1500000, .ram = oscarRam, .ramSub = oscarRamSub, .text = 0x2000, .sprites = 0x3000, .map = NOWHERE, \
	.palette = 0x3800, .upper = NOWHERE, .letters = PLANES_3_CLOSE, .textMask = 0xFFF, .textShift = 14, .textColors = 3, .textBase = 256, .mapBase = 384, \
	.blankPort = IN2, .blankBit = 0x80, .sound = &oscarSound
#define SRDARWIN_LIKE .kind = SRDARWIN, .hertz = 1500000, .ram = srdarwinRam, .text = 0x0800, .sprites = 0x0600, .map = 0x1400, .palette = 0x2800, \
	.upper = 0x3000, .letters = PLANES_2_PACKED, .textMask = 0xFF, .textBase = 128, .spriteBase = 64, .blankPort = IN1, .blankBit = 0x40, \
	.sound = &srdarwinSound
static const struct Machine machines[] = {
	{ .name = "lastmisn", .kind = LASTMISN, TWIN, .sound = &lastmisnSound },
	{ .name = "shackled", .kind = SHACKLED, TWIN, .sound = &lastmisnSound },
	{ .name = "csilver", .kind = CSILVER, TWIN, .sound = &csilverSound },
	{ .name = "gondo", .kind = GONDO, GONDO_LIKE, .blankPort = IN3, .blankBit = 8, .blankLow = true, .sound = &gondoSound },
	{ .name = "garyoret", .kind = GARYORET, GONDO_LIKE, .blankPort = IN1, .blankBit = 0x80, .sound = &garyoretSound },
	{ .name = "ghostb", GHOSTB_LIKE, .sound = &ghostbSound },
	{ .name = "meikyuh", GHOSTB_LIKE, .sound = &meikyuhSound },
	{ .name = "oscar", OSCAR_LIKE },
	{ .name = "oscarbl", OSCAR_LIKE },  // (its sound program is there twice, the second time as the 222 would decrypt it)
	{ .name = "srdarwin", SRDARWIN_LIKE },
	{ .name = "srdarwinb", SRDARWIN_LIKE },
	{ .name = "cobracom", .kind = COBRACOM, .hertz = 1500000, .ram = cobracomRam, .text = 0x2000, .sprites = 0x2800, .map = NOWHERE, .palette = 0x3000,
		.upper = NOWHERE, .letters = PLANES_2, .textMask = 0xFFF, .textShift = 13, .textColors = 7, .mapBase = 128, .spriteBase = 64, .blankPort = IN2,
		.blankBit = 0x80, .blankLow = true, .sound = &cobracomSound },
};

// --- Loading ---

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) hw.machine->hertz * arcCpuPercent / 100, board.clock.base = BASE_HERTZ;
	board.guardClock.hertz = GUARD_HERTZ, board.guardClock.base = (uint64_t) BASE_HERTZ * ARC_8051_DIVIDER;
}

static void stateLoaded(void) {
	arc6809Loaded(&board.main);
	arc6809Loaded(&board.sub);
	arc8051Loaded(&board.guard);
	clocksSet();
	board.clock.rest %= board.clock.base, board.guardClock.rest %= board.guardClock.base;
	board.gate &= 1, board.nmiWas &= 1, board.late &= 1, board.soundBank &= 1, board.flip &= 1;
	bankSet(board.bank);
	if (hw.machine->kind == CSILVER) {
		decoSoundMap(0x4000, 0x7FFF, hw.sound + board.soundBank * BANK);
	}
}

static void unload(void) {
	for (unsigned i = 0; i < TILE_SETS; i++) {
		arcTilesFree(&hw.tiles[i]);
	}
	memset(&hw, 0, sizeof(hw));
}

static bool lettersLoad(void) {
	const struct ArcMemory* const from = arcMemory("char");
	static const struct {
		uint8_t planes;
		uint16_t plane[3];
	} kinds[] = { [PLANES_2] = { 2, { 0x4000, 0 } }, [PLANES_2_PACKED] = { 2, { 0, 0 } }, [PLANES_3] = { 3, { 0x6000, 0x4000, 0x2000 } },
		[PLANES_3_CLOSE] = { 3, { 0x3000, 0x2000, 0x1000 } } };
	bool const packed = hw.machine->letters == PLANES_2_PACKED;
	struct ArcLayout l = { .width = 8, .height = 8, .planes = kinds[hw.machine->letters].planes, .count = 1024, .step = 64 };
	for (unsigned i = 0; i < l.planes; i++) {
		l.plane[i] = packed ? i * 4 : kinds[hw.machine->letters].plane[i] * 8u;
	}
	for (unsigned i = 0; i < 8; i++) {
		l.x[i] = !packed ? i : i < 4 ? 0x2000 * 8 + i : i - 4, l.y[i] = i * 8;
	}
	return from && arcTilesLoad(&hw.tiles[LETTERS], from, &l);
}

static bool tilesLoad(unsigned set, const char* tag, enum Tiles kind, uint32_t at) {
	const struct ArcMemory* const from = arcMemory(tag);
	struct ArcLayout l = { .width = 16, .height = 16, .planes = kind == TILES_3 ? 3 : 4, .step = 256 };
	static const uint32_t planes[][4] = { [TILES] = { 0x60000, 0x40000, 0x20000, 0 }, [TILES_TURNED] = { 0x20000, 0, 0x30000, 0x10000 },
		[TILES_3] = { 0x10000, 0x20000, 0, 0 }, [TILES_PACKED] = { 0x8000, 0x8000, 0, 0 } };
	l.count = kind == TILES ? 4096 : kind == TILES_PACKED ? 256 : 2048;
	for (unsigned i = 0; i < l.planes; i++) {
		l.plane[i] = (at + planes[kind][i]) * 8 + (kind == TILES_PACKED && i & 1 ? 4 : 0);
	}
	for (unsigned i = 0; i < 16; i++) {
		l.x[i] = kind == TILES_TURNED ? (i < 8 ? 7 - i : 128 + 15 - i) : kind == TILES_PACKED ? (i & 8) * 16 + (i & 4) * 0x4000 + (i & 3) :
			i < 8 ? 128 + i : i - 8;
		l.y[i] = i * 8;
	}
	return from && arcTilesLoad(&hw.tiles[set], from, &l);
}

static bool pictureLoad(void) {
	const struct Machine* const m = hw.machine;
	bool good = lettersLoad() && tilesLoad(SPRITES, "sprites", m->kind == SRDARWIN ? TILES_3 : TILES, 0);
	switch (m->kind) {
	case SRDARWIN:
		for (unsigned i = 0; i < 4; i++) {
			good = good && tilesLoad(MAP + i, "tiles1", TILES_PACKED, i * 0x10000);
		}
		break;
	case COBRACOM: good = good && tilesLoad(MAP, "tiles2", TILES, 0) && tilesLoad(SECOND_MAP, "tiles1", TILES, 0); break;
	default: good = good && tilesLoad(MAP, "tiles1", m->kind == GHOSTB ? TILES_TURNED : TILES, 0); break;
	}
	hw.look[0].large = &hw.tiles[MAP], hw.look[1].large = &hw.tiles[SECOND_MAP];
	for (unsigned dot = 0; dot < 0x100; dot++) {
		unsigned const color = dot >> 4, pen = dot & 15;
		switch (m->kind) {
		case SHACKLED: hw.front[dot] = color & 8 && pen >= 4; break;
		case GARYORET: hw.front[dot] = color >> 3; break;
		case GONDO: hw.front[dot] = pen >= 8; break;
		case OSCAR: hw.front[dot] = color & 8 && pen >= 8; break;
		case SRDARWIN: hw.front[dot] = color == 3 || (color && pen >= 8); break;
		default: break;
		}
	}
	if (m->palette == NOWHERE) {
		const struct ArcMemory* const proms = arcMemory("proms");
		good = good && proms && proms->size >= 2 * COLORS;
		for (unsigned i = 0; good && i < COLORS; i++) {
			unsigned low = proms->data[i];
			if (!strcmp(arcGame.wiredAs->name, "meikyuhbl")) {  // its first PROM has the upper four bits the other way round
				low = (low & 15) | (low & 0x10) << 3 | (low & 0x20) << 1 | (low & 0x40) >> 1 | (low & 0x80) >> 3;
			}
			hw.proms[i] = hueOf(low | (unsigned) proms->data[COLORS + i] << 8);
		}
	}
	return good;
}

static void rangesMap(struct Arc6809Bus* bus, const struct Range* ranges) {
	for (; ranges->to; ranges++) {
		arc6809Map(bus, ranges->from, ranges->to, board.memory + ranges->from, board.memory + ranges->from);
	}
}

static bool load(char* problem, size_t size) {
	memset(&hw, 0, sizeof(hw));
	for (unsigned i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		hw.machine = !strcmp(arcGame.set->machine, machines[i].name) ? &machines[i] : hw.machine;
	}
	const struct Machine* const m = hw.machine;
	const struct ArcMemory *const program = arcMemory("maincpu"), *const banks = arcMemory("mainbank"), *const sub = arcMemory("sub");
	const struct ArcMemory *const audio = arcMemory("audiocpu"), *const guard = arcMemory("mcu");
	if (!m) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	if (!strcmp(m->name, "srdarwinb")) {  // its sprites have two of each four bytes in the other's place
		struct ArcMemory* const sprites = arcMemory("sprites");
		for (size_t i = 0; sprites && i + 3 < sprites->size && i < 0x30000; i += 4) {
			uint8_t const other = sprites->data[i + 1];
			sprites->data[i + 1] = sprites->data[i + 2], sprites->data[i + 2] = other;
		}
	}
	bool good = program && program->size >= 0x10000 && banks && banks->size >= BANK && audio && audio->size >= 0x10000;
	good = good && (!m->ramSub || (sub && sub->size >= 0x10000)) && pictureLoad();
	if (!good) {
		unload();
		snprintf(problem, size, "a memory is missing or too small");
		return false;
	}
	static const char* const tags[PORTS] = { "IN0", "IN1", "IN2", "IN3", "COIN", "DSW0", "DSW1", "AN0", "AN1" };
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	hw.banks = banks->data, hw.bankCount = (unsigned) (banks->size / BANK), hw.sound = audio->data;
	hw.twin = m->ramSub != NULL, hw.guarded = guard && guard->size >= 0x1000 && strcmp(m->name, "srdarwinb") != 0;

	memset(&busMain, 0, sizeof(busMain));
	busMain.readOther = mainRead, busMain.writeOther = mainWrite;
	rangesMap(&busMain, m->ram);
	arc6809Map(&busMain, 0x8000, 0xFFFF, program->data + 0x8000, NULL);
	memset(&busSub, 0, sizeof(busSub));
	if (hw.twin) {
		busSub.readOther = subRead, busSub.writeOther = subWrite;
		rangesMap(&busSub, m->ramSub);
		arc6809Map(&busSub, 0x4000, 0xFFFF, sub->data + 0x4000, NULL);
	}
	if (m->kind == OSCAR) {
		arc6809Map(&busSub, 0x0F00, 0x0FFF, board.own, board.own);
	}
	if (hw.guarded) {
		busGuard = (struct Arc8051Bus) { .rom = guard->data, .mask = 0xFFF, .in = guardIn, .out = guardOut };
	}

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) BASE_HERTZ / TICKS_FRAME;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { board.memory, 0x1000, 0 };
	arcWatched[1] = (struct ArcWork) { board.memory + m->text, 0x800, 0 };
	arcWatched[2] = (struct ArcWork) { board.memory + m->sprites, 0x800, 0 };
	arcWatched[3] = (struct ArcWork) { m->map == NOWHERE ? (uint8_t*) board.chip[0].map[0] : board.memory + m->map, 0x800, 0 };
	arcWatched[4] = (struct ArcWork) { board.memory + (m->palette == NOWHERE ? 0x1000 : m->palette), 0x800, 0 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	struct DecoSound sound = *m->sound;
	sound.program = audio->data;
	decoSoundLoad(&sound, BASE_HERTZ);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	board.guardPins = 0xFF;
	bankSet(0);
	running = &board.main;
	arc6809Power(&board.main, &busMain);
	if (hw.twin) {
		arc6809Power(&board.sub, &busSub);
	}
	arc8051Reset(&board.guard);
	decoSoundPower();
	if (hw.machine->kind == CSILVER) {
		decoSoundMap(0x4000, 0x7FFF, hw.sound);
	}
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

static void coinsLook(void) {
	uint8_t const kind = hw.machine->kind;
	bool const now = kind == OSCAR ? ~*hw.port[IN2] & 7 : ~*hw.port[COIN] & 0xE0;
	if (now && !board.coins) {
		if (kind == OSCAR) {
			arc6809Nmi(&board.main);
		} else if (kind == LASTMISN || kind == SHACKLED) {
			board.guard.int0 = 1;
		}
	}
	board.coins = now;
}

static void slice(uint64_t ticks) {
	int64_t const until = cyclesBefore(&board.clock, ticks, DOTS_HERTZ);
	running = &board.main;
	arc6809Run(&board.main, &busMain, until);
	if (board.gateAsks) {
		arc6809Run(&board.main, &busMain, board.main.clock + 1);
		board.gate = board.gateAsks == 2, board.gateAsks = 0;
		nmiLook(ticks);
	}
	if (hw.twin) {
		running = &board.sub;
		arc6809Run(&board.sub, &busSub, until);
		running = &board.main;
	}
	if (hw.guarded) {
		arc8051Run(&board.guard, &busGuard, arcCycles(&board.guardClock, ticks));
		if (board.guard.int1 && gondoLike() && board.guard.clock >= board.int1Until) {
			board.guard.int1 = 0;
		}
	}
}

// From one blank's start to the next
static void frame(void) {
	const struct Machine* const m = hw.machine;
	clocksSet();
	coinsLook();
	if (!board.late) {
		if (m->kind == SRDARWIN || m->kind == COBRACOM) {
			arc6809Nmi(&board.main);
		} else if (m->kind == CSILVER) {
			arc6809Nmi(&board.sub);
		} else if (gondoLike()) {
			board.guard.int0 = 1;
		}
		nmiLook(0);
	}
	board.late = 0;
	unsigned const step = hw.guarded || hw.twin ? SLICE : TICKS_LINE;
	for (unsigned ticks = step; ticks <= TICKS_FRAME; ticks += step) {
		slice(ticks);
		if (ticks == TICKS_BLANK && gondoLike()) {
			board.guard.int0 = 0;
			nmiLook(ticks);
		}
	}
	draw();
	board.frames++;

	static int32_t sums[2 * ARC_SOUND_MAX];
	arcSoundFinish(sums, decoSoundFrame(TICKS_FRAME, sums));
	int64_t const cycles = arcClockFrame(&board.clock, TICKS_FRAME), guardCycles = arcClockFrame(&board.guardClock, TICKS_FRAME);
	board.main.clock -= cycles;
	board.sub.clock -= hw.twin ? cycles : 0;
	board.guard.clock -= hw.guarded ? guardCycles : 0;
	board.int1Until -= board.guard.int1 ? guardCycles : 0;
}

static void mode(void) {
}

const struct ArcBoard dec8Board = { "Data East's boards of 1986 to 1988 with 6809s", load, unload, power, frame, mode };
