/* Copyright (c) David Haywood, Mike Coates
 * Copyright (c) David Haywood, Luca Elia
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's kaneko/snowbros.cpp and snowbros_v.cpp (BSD-3-Clause). */

// Toaplan's MIN16-02 of 1990: a 68000, a picture of nothing but the sprites of Kaneko's Pandora, and a Z80 with a YM3812. SemiCom and others went
// on building boards after it, with a YM2151 and an MSM6295, sprite chips of their own, and an 8052 that writes a part of the program into the RAM.

#include "snowbros.h"
#include "blank.h"
#include "dog.h"
#include "pandora.h"
#include "side.h"
#include "../cpu8051.h"

#include <stdio.h>
#include <string.h>

enum {
	WIDTH = 256, HEIGHT = 224, TOP = 16, BLANK = 240,                    // the blank's first line
	HERTZ = 6000000, DOTS = 384, LINES = 272,                            // the dots', and those of a frame: 57.44 Hz, as measured
	MAME_LINES = 262, MAME_DOTS = 1000,                                  // MAME has 57.5 Hz and so many lines
	RAM = 0x10000, LIST = 0x2200, COLORS = 0x400, ANSWERS = 0x200,
};
enum Kind { PLAIN_RAM, LATCH, TURN, PORTS, PALETTE, SPRITES, DONE_4, DONE_3, DONE_2, GUARD, VOICES, DOG };
enum Look { PANDORA, WINTBOB, HONEYDOL, TWINADV, SNOWBRO3 };             // the sprite chip
enum Way { ROW_HIGH, ROW_WORDS, HYPERPAC };                              // how the sprites lie in their ROMs
struct Place {
	uint32_t first, last;
	enum Kind kind;
};
static const struct Place original[] = { { 0x100000, 0x103FFF, PLAIN_RAM }, { 0x200000, 0x200001, DOG }, { 0x300000, 0x300001, LATCH },
	{ 0x400000, 0x400001, TURN }, { 0x500000, 0x500007, PORTS }, { 0x600000, 0x6003FF, PALETTE }, { 0x700000, 0x7021FF, SPRITES }, { 0x800000, 0x800001, DONE_4 },
	{ 0x900000, 0x900001, DONE_3 }, { 0xA00000, 0xA00001, DONE_2 }, { 0, 0, PLAIN_RAM } };
static const struct Place later[] = { { 0x100000, 0x10FFFF, PLAIN_RAM }, { 0x200000, 0x200001, GUARD }, { 0x300000, 0x300001, LATCH }, { 0x500000, 0x500007, PORTS },
	{ 0x600000, 0x6001FF, PALETTE }, { 0x700000, 0x701FFF, SPRITES }, { 0x800000, 0x800001, DONE_4 }, { 0x900000, 0x900001, DONE_3 },
	{ 0xA00000, 0xA00001, DONE_2 }, { 0, 0, PLAIN_RAM } };
static const struct Place honeydol[] = { { 0x100000, 0x10FFFF, PLAIN_RAM }, { 0x300000, 0x300001, LATCH }, { 0x400000, 0x400001, DONE_4 },
	{ 0x500000, 0x500001, DONE_3 }, { 0x600000, 0x600001, DONE_2 }, { 0x900000, 0x900007, PORTS }, { 0xA00000, 0xA007FF, PALETTE },
	{ 0xB00000, 0xB01FFF, SPRITES }, { 0, 0, PLAIN_RAM } };
static const struct Place twinadv[] = { { 0x100000, 0x10FFFF, PLAIN_RAM }, { 0x200000, 0x200001, DOG }, { 0x300000, 0x300001, LATCH }, { 0x400000, 0x400001, TURN },
	{ 0x500000, 0x500007, PORTS }, { 0x600000, 0x6001FF, PALETTE }, { 0x700000, 0x701FFF, SPRITES }, { 0x800000, 0x800001, DONE_4 }, { 0x900000, 0x900001, DONE_3 },
	{ 0xA00000, 0xA00001, DONE_2 }, { 0, 0, PLAIN_RAM } };
static const struct Place snowbro3[] = { { 0x100000, 0x103FFF, PLAIN_RAM }, { 0x200000, 0x200001, DOG }, { 0x300000, 0x300001, VOICES },
	{ 0x400000, 0x400001, TURN }, { 0x500000, 0x500007, PORTS }, { 0x600000, 0x6003FF, PALETTE }, { 0x700000, 0x7021FF, SPRITES }, { 0x800000, 0x800001, DONE_4 },
	{ 0x900000, 0x900001, DONE_3 }, { 0xA00000, 0xA00001, DONE_2 }, { 0, 0, PLAIN_RAM } };
static const struct Place yutnori[] = { { 0x700000, 0x70FFFF, PLAIN_RAM }, { 0x200000, 0x200001, GUARD }, { 0x300000, 0x300007, PORTS },
	{ 0x500000, 0x5001FF, PALETTE }, { 0x600000, 0x601FFF, SPRITES }, { 0x800000, 0x800001, DONE_4 }, { 0x900000, 0x900001, DONE_3 },
	{ 0xA00000, 0xA00001, DONE_2 }, { 0, 0, PLAIN_RAM } };

#define PANDORA_SOUND { .hertz = 6000000, .latch = SIDE_NMI, .chip = SIDE_3812, .chips = 1, .asks = true, .chipHertz = 3000000, .gain = 1.0 }
#define SEMICOM_SOUND { .hertz = 4000000, .chip = SIDE_2151, .chips = 1, .asks = true, .chipHertz = 4000000, .gain = 0.10, .oki = { { "oki1", 1000000, true, 1.0 } } }
static const struct Machine {
	const char* name;
	uint32_t hertz;                    // the 68000's
	const struct Place* places;
	enum Look look;
	enum Way way;
	uint16_t answers;                  // where in the RAM the 8052 writes, if MAME has what it does there from a RAM's dump
	bool guard;                        // its program is dumped
	struct Side sound;
} machines[] = {
	{ "snowbros", 8000000, original, PANDORA, ROW_HIGH, 0, false, PANDORA_SOUND },
	{ "wintbob", 10000000, original, WINTBOB, ROW_WORDS, 0, false, PANDORA_SOUND },
	{ "semicom", 12000000, later, PANDORA, HYPERPAC, 0, false, SEMICOM_SOUND },
	{ "semicom_mcu", 12000000, later, PANDORA, HYPERPAC, 0, true, SEMICOM_SOUND },
	{ "semiprot", 12000000, later, PANDORA, HYPERPAC, 0xF000, false, SEMICOM_SOUND },
	{ "finalttr", 12000000, later, PANDORA, HYPERPAC, 0x2000, false, { .hertz = 3579545, .chip = SIDE_2151, .chips = 1, .asks = true, .chipHertz = 3579545,
		.gain = 0.08, .oki = { { "oki1", 999900, true, 0.4 } } } },
	{ "_4in1", 12000000, later, PANDORA, ROW_HIGH, 0, false, SEMICOM_SOUND },
	{ "honeydol", 12000000, honeydol, HONEYDOL, ROW_HIGH, 0, false, { .hertz = 4000000, .latch = SIDE_NMI, .chip = SIDE_3812, .chips = 1, .asks = true,
		.chipHertz = 3000000, .gain = 1.0, .oki = { { "oki1", 1000000, true, 1.0 } } } },
	{ "twinadv", 12000000, twinadv, TWINADV, ROW_HIGH, 0, false, { .hertz = 4000000, .latch = SIDE_NMI, .oki = { { "oki1", 1000000, true, 1.0 } } } },
	{ "snowbro3", 12000000, snowbro3, SNOWBRO3, ROW_HIGH, 0, false, { .oki = { { "oki1", 1000000, true, 1.0 } } } },
	{ "yutnori", 8000000, yutnori, PANDORA, HYPERPAC, 0, false, { .oki = { { "oki1", 1000000, true, 1.0 }, { "oki2", 1000000, true, 1.0 } } } },
};
// Programs that want a word of their guard at 200000 (or 500006)
static const struct { const char* init; uint16_t word; } words[] = { { "cookbib3", 0x2A2A }, { "3in1semi", 0x000A }, { "4in1boot", 0x0202 }, { "toto", 0x0700 } };

static struct {
	struct Arc68k m68;
	struct ArcClock clock, guardClock;
	struct Dog dog;                      // (it sleeps until the program first shows a sign of life)
	uint16_t ram[RAM / 2];
	uint16_t list[LIST / 2];             // the sprites, where it isn't a Pandora
	uint16_t color[COLORS];
	struct Arc8051 guard;
	uint8_t asks;                        // for an interrupt, a bit a level
	uint8_t late;
	uint8_t turned;
	uint8_t guardAt;                     // the word that the 8052 writes
	uint8_t bank;                        // of the MSM6295's ROM
	uint8_t music, plays;                // what its processor plays over and over on snowbro3's board
	uint8_t asked;                       // the last that yutnori's guard was sent
} board;
static struct Pandora pandora;
static struct {
	const struct Machine* machine;
	struct BlankPort port[3];
	uint16_t word;                       // the guard's
	uint32_t ticks, line, lines;         // a second's, a line's, and those of a frame
	uint16_t guardWords;                 // where in the RAM the 8052 writes
	bool upright;                        // nothing turns the picture
	uint8_t crossed;                     // 1 where the list of its words has their bytes the other way round
	struct ArcTiles sprites, backs;
	struct PandoraWiring wiring;
	uint16_t pens[64][16], backPens[4][256];
	uint32_t shown[COLORS];
} hw;
static struct Arc68kBus bus;
static struct Arc8051Bus guardBus;

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arc68kNow());
}

// --- The Z80 ---

static uint8_t soundRead(uint16_t at) {
	switch (at) {
	case 0xE010: return hw.machine->look == HONEYDOL ? sideOkiRead(sideNow(), 0) : 0;
	case 0xF000: case 0xF001: return sideChipRead(sideNow(), 0, at & 1);
	case 0xF002: return sideOkiRead(sideNow(), 0);
	case 0xF008: return sideTake();
	default: return 0;
	}
}

static void soundWrite(uint16_t at, uint8_t data) {
	if (at == 0xF000 || at == 0xF001) {
		sideChipWrite(sideNow(), 0, at & 1, data);
	} else if (at == 0xF002 || at == 0xE010) {
		sideOkiWrite(sideNow(), 0, data);
	}
}

static uint8_t soundIn(uint16_t port) {
	unsigned const at = port & 0xFF;
	if (hw.machine->look == TWINADV) {
		return at == 2 ? sideTake() : at == 6 ? sideOkiRead(sideNow(), 0) : 0;
	}
	return at == 2 || at == 3 ? sideChipRead(sideNow(), 0, at & 1) : at == 4 ? sideTake() : 0;
}

static void soundOut(uint16_t port, uint8_t data) {
	unsigned const at = port & 0xFF;
	if (hw.machine->look != TWINADV) {
		if (at == 2 || at == 3) {
			sideChipWrite(sideNow(), 0, at & 1, data);
		} else if (at == 4) {
			sideAnswer(data);
		}
	} else if (at == 2) {
		sideAnswer(data);
	} else if (at == 4) {
		sideOkiTo(sideNow(), 0);
		board.bank = data >> 1 & 1;
	} else if (at == 6) {
		sideOkiWrite(sideNow(), 0, data);
	}
}

// On twinadv's board all of what the MSM6295 reads is switched, on snowbro3's the upper half
static uint32_t voicePlace(unsigned n, uint32_t at) {
	(void) n;
	return hw.machine->look == TWINADV ? at + board.bank * 0x40000u : at < 0x20000 ? at : at + board.bank * 0x20000u;
}

// --- snowbro3's sound. Its processor isn't dumped: this is what MAME has it do ---

enum { MUSIC_VOICE = 3, HUSH_MUSIC = 0x40, HUSH = 0x78 };

static void voicesTell(uint64_t ticks, uint8_t phrase, uint8_t how) {
	sideOkiWrite(ticks, 0, 0x80 | phrase);
	sideOkiWrite(ticks, 0, how);
}

static void musicStart(uint64_t ticks, uint8_t what) {
	if (what == 0x2E) {
		board.plays = 0;
	} else if (what >= 0x23 && what <= 0x2D) {
		sideOkiTo(ticks, 0);
		board.bank = what == 0x23 || what == 0x26 ? 0 : what == 0x24 ? 1 : 2;
		board.plays = 1;
	}
	board.music = what;
}

static void effectStart(uint64_t ticks, uint8_t what) {
	uint8_t const busy = sideOkiRead(ticks, 0);
	for (unsigned voice = 0; voice < MUSIC_VOICE; voice++) {
		if (!(busy >> voice & 1)) {
			voicesTell(ticks, what, (uint8_t) (0x10 << voice | 2));
			break;
		}
	}
}

static void voicesWrite(uint64_t ticks, uint16_t data) {
	uint8_t const what = (uint8_t) (data >> 8);
	if (data == 0xFE) {
		board.plays = 0;
		sideOkiWrite(ticks, 0, HUSH);
	} else if (what <= 0x21) {
		effectStart(ticks, what);
	} else if (what <= 0x31) {
		musicStart(ticks, what);  // (and 30 and 31 are both)
		if (what >= 0x30) {
			effectStart(ticks, what - 0x30);
		}
	} else if (what <= 0x51) {
		effectStart(ticks, what - 0x30);
	} else if (what <= 0x5F) {
		musicStart(ticks, what - 0x30);
	}
}

// In every line
static void musicLine(uint64_t ticks) {
	bool const busy = sideOkiRead(ticks, 0) >> MUSIC_VOICE & 1;
	if (board.plays && !busy) {
		voicesTell(ticks, board.music, 0x82);
	} else if (!board.plays && busy) {
		sideOkiWrite(ticks, 0, HUSH_MUSIC);
	}
}

// --- The 68000's bus ---

static void put(uint16_t* to, uint16_t data, uint16_t mask) {
	*to = (uint16_t) ((*to & ~mask) | (data & mask));
}

static const struct Place* placeOf(uint32_t address) {
	for (const struct Place* p = hw.machine->places; p->last; p++) {
		if (address >= p->first && address <= p->last) {
			return p;
		}
	}
	return NULL;
}

// yutnori's PIC, whose program can't be read: it is sent three letters and a byte, and gives one for that
static uint16_t yutnoriRead(void) {
	switch (board.asked) {
	case 0x33: return 0xCC;
	case 0x60: return 0xF9;
	case 0xB8: return 0x74;
	default: return 0;
	}
}

// honeydol's and twinadv's have the blank in one, which MAME lets last for 2.5 ms
static uint16_t portRead(unsigned i) {
	uint64_t const blank = arcMameLike ? (uint64_t) hw.ticks * 5 / 2000 : (uint64_t) (hw.lines - HEIGHT) * hw.line;
	return (uint16_t) (hw.port[i].mask ? blankRead(&hw.port[i], nowTicks() < blank) : *hw.port[i].value);
}

static uint16_t readOther(uint32_t address, uint16_t mask) {
	const struct Place* const p = placeOf(address);
	unsigned const at = p ? (address - p->first) >> 1 : 0;
	(void) mask;
	switch (p ? p->kind : PLAIN_RAM) {
	case LATCH: return hw.machine->places == later || hw.machine->places == honeydol ? 0 : sideAnswered(nowTicks());
	case PORTS: return at < 3 ? portRead(at) : hw.word;
	case PALETTE: return board.color[at];
	case SPRITES:
		if (hw.machine->look == PANDORA) {
			return at < PANDORA_LIST ? pandora.list[at] * 0x101 : 0;
		}
		return board.list[at];
	case GUARD: return hw.machine->places == yutnori ? yutnoriRead() : hw.word;
	case VOICES: return 3;
	default: return 0;
	}
}

static void askSet(void) {
	arc68kIrq(&board.m68, board.asks & 0x10 ? 4 : board.asks & 8 ? 3 : board.asks & 4 ? 2 : 0);
}

static void writeOther(uint32_t address, uint16_t data, uint16_t mask) {
	const struct Place* const p = placeOf(address);
	unsigned const at = p ? (address - p->first) >> 1 : 0;
	enum Kind const kind = p ? p->kind : PLAIN_RAM;
	switch (kind) {
	case LATCH:
		if (mask & 0xFF) {
			sideCommand(nowTicks(), (uint8_t) data);
		}
		break;
	case TURN:
		if (mask & 0xFF00 && !hw.upright) {
			board.turned = !(data & 0x8000);
			pandora.turned = board.turned;
		}
		break;
	case PALETTE:
		put(&board.color[at], data, mask);
		break;
	case SPRITES:
		if (hw.machine->look != PANDORA) {
			put(&board.list[at], data, mask);
		} else if (at < PANDORA_LIST) {
			pandora.list[at] = (uint8_t) (mask & 0xFF ? data : data >> 8);
		}
		break;
	case DONE_4: case DONE_3: case DONE_2:
		board.asks &= (uint8_t) ~(kind == DONE_4 ? 0x10 : kind == DONE_3 ? 8 : 4);
		askSet();
		break;
	case DOG: dogHears(&board.dog, nowTicks(), hw.ticks); break;
	case GUARD:
		board.asked = (uint8_t) data;
		break;
	case VOICES:
		voicesWrite(nowTicks(), data);
		break;
	default:
		break;
	}
}

// The 8052 has the RAM's words at its ports 1 and 0, and which one at port 2
static void guardOut(unsigned port, uint8_t data) {
	uint16_t* const word = &board.ram[(hw.guardWords >> 1) + board.guardAt];
	if (port == 0) {
		*word = (uint16_t) ((*word & 0xFF00) | data);
	} else if (port == 1) {
		*word = (uint16_t) ((*word & 0xFF) | data << 8);
	} else if (port == 2) {
		board.guardAt = data;
	}
}

static uint8_t guardNone(uint16_t address) {
	(void) address;
	return 0xFF;
}

static void guardNowhere(uint16_t address, uint8_t data) {
	(void) address, (void) data;
}

static void mainTo(uint64_t ticks) {
	if (hw.machine->guard) {
		// (It writes the RAM once, before the program looks.)
		arc8051Run(&board.guard, &guardBus, arcCycles(&board.guardClock, ticks));
	}
	for (int64_t at = board.dog.bites; at <= (int64_t) ticks; at = board.dog.bites) {
		arc68kRun(&board.m68, &bus, arcCycles(&board.clock, (uint64_t) at));
		if (board.dog.bites == at) {
			sideReset((uint64_t) at);
			pandoraPower(&pandora);
			board.turned = 0;
			arc68kReset(&board.m68, &bus);
			dogPower(&board.dog, false, hw.ticks);
		}
	}
	arc68kRun(&board.m68, &bus, arcCycles(&board.clock, ticks));
}

// --- The picture ---

static int place(int x, bool turned) {
	return turned ? 240 - x : x;
}

static void sprite(struct ArcCanvas* c, const struct ArcTiles* t, uint32_t tile, const uint16_t* pens, uint8_t look, int x, int y) {
	arcDraw(c, t, tile, pens, (look >> 7 & 1) ^ board.turned, (look >> 6 & 1) ^ board.turned, place(x, board.turned), place(y, board.turned) - TOP);
}

static void honeydolDraw(struct ArcCanvas* c) {
	for (const uint16_t* s = board.list; s < board.list + 0x1000; s += 8) {
		if (hw.machine->look == HONEYDOL) {
			sprite(c, &hw.backs, (s[7] >> 8 & 0x3Fu) << 8 | s[6] >> 8, hw.backPens[s[3] >> 8 & 3], (uint8_t) (s[7] >> 8), s[4] >> 8, s[5] >> 8);
			sprite(c, &hw.sprites, (s[7] & 0x3Fu) << 8 | (s[6] & 0xFF), hw.pens[(s[3] >> 4 & 63) ^ 63], (uint8_t) s[7], s[4] & 0xFF, s[5] & 0xFF);
		} else {
			sprite(c, &hw.sprites, (s[7] & 0x3Fu) << 8 | (s[6] & 0xFF), hw.pens[(s[3] >> 4 & 15) ^ 15], (uint8_t) s[7], s[4] & 0xFF, s[5] & 0xFF);
		}
	}
}

static void wintbobDraw(struct ArcCanvas* c) {
	for (const uint16_t* s = board.list; s < board.list + 0x1000; s += 8) {
		int const x = (s[0] & 0xFF) - (s[1] & 8 ? 256 : 0), y = s[4] & 0xFF;
		int const left = place(x, board.turned), top = place(y, board.turned);
		if (!(s[1] & 2) && left > -16 && left < 256 && top > 0 && top < 240) {
			sprite(c, &hw.sprites, (s[2] & 0xFFu) << 8 | (s[3] & 0xFF), hw.pens[s[1] >> 4 & 15], (uint8_t) s[2], x, y);
		}
	}
}

static void snowbro3Draw(struct ArcCanvas* c) {
	int x = 0, y = 0;
	for (const uint16_t* s = board.list; s < board.list + LIST / 2; s += 8) {
		bool const back = s < board.list + 0x800;  // (they are the background)
		int const right = (s[4] & 0xFF) - (s[3] & 1 ? 256 : 0), down = (s[5] & 0xFF) - (s[3] & 2 ? 256 : 0);
		x = right + (s[3] & 4 ? x : 0), y = down + (s[3] & 4 ? y : 0);
		x = x > 511 ? x & 0x1FF : x, y = y > 511 ? y & 0x1FF : y;
		sprite(c, back ? &hw.backs : &hw.sprites, (s[7] & 0xFFu) << 8 | (s[6] & 0xFF), back ? hw.backPens[1] : hw.pens[s[3] >> 4 & 15], (uint8_t) s[7], x, y);
	}
}

static void show(void) {
	static uint16_t dots[WIDTH * HEIGHT];
	static const uint16_t backs[] = { [PANDORA] = 0xF0, [WINTBOB] = COLORS, [HONEYDOL] = 0xF0, [TWINADV] = 0xF0, [SNOWBRO3] = COLORS };
	struct ArcCanvas canvas = { .dots = dots, .width = WIDTH, .height = HEIGHT };
	uint32_t colors[COLORS + 1];
	for (unsigned i = 0; i < COLORS; i++) {
		unsigned const red = board.color[i] & 31, green = board.color[i] >> 5 & 31, blue = board.color[i] >> 10 & 31;
		colors[i] = (red << 3 | red >> 2) << 16 | (green << 3 | green >> 2) << 8 | (blue << 3 | blue >> 2);
	}
	colors[COLORS] = 0;  // black
	arcCanvasStart(&canvas, backs[hw.machine->look]);
	switch (hw.machine->look) {
	case PANDORA: pandoraShow(&pandora, &canvas, 0, TOP, 0); break;
	case WINTBOB: wintbobDraw(&canvas); break;
	case SNOWBRO3: snowbro3Draw(&canvas); break;
	default: honeydolDraw(&canvas); break;
	}
	arcCanvasShow(&canvas, 0, 0, colors);
}

// --- Loading ---

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) hw.machine->hertz * arcCpuPercent / 100, board.guardClock.hertz = 16000000 / ARC_8051_DIVIDER;
	board.clock.base = board.guardClock.base = hw.ticks;
}

static void stateLoaded(void) {
	arc68kLoaded(&board.m68);
	board.clock.rest %= hw.ticks, board.guardClock.rest %= hw.ticks;
	clocksSet();
	dogLoaded(&board.dog, hw.ticks);
	board.asks &= 0x1C, board.late &= 1, board.turned &= 1, board.plays &= 1;
	board.bank = board.bank > 2 ? 0 : board.bank;
	if (hw.machine->guard) {
		arc8051Loaded(&board.guard);
	}
	pandoraLoaded(&pandora);
	sideLoaded();
}

static uint8_t swapped(uint8_t x, unsigned a, unsigned b) {
	uint8_t const differs = (x >> a ^ x >> b) & 1;
	return (uint8_t) (x ^ (differs << a | differs << b));
}

static bool scrambled(uint8_t* data, size_t size, uint32_t (*from)(uint32_t at)) {
	enum { BLOCK = 0x8000 };
	static uint8_t block[BLOCK];
	if (size % BLOCK) {
		return false;
	}
	for (size_t at = 0; at < size; at += BLOCK) {
		memcpy(block, data + at, BLOCK);
		for (uint32_t i = 0; i < BLOCK; i++) {
			data[at + i] = block[from(i)];
		}
	}
	return true;
}

static uint32_t halves(uint32_t at) {
	return at ^ 0x4000;
}

static uint32_t linesCrossed(uint32_t at) {
	return (at & ~0x1Eu) | (at >> 3 & 1) << 4 | (at >> 4 & 1) << 3 | (at >> 1 & 1) << 2 | (at >> 2 & 1) << 1;
}

// Boards with their ROMs' lines crossed, and two sets whose program looks for a RAM's contents that nobody has yet, which get those of a kin
static bool programSet(struct ArcMemory* program, struct ArcMemory* sound) {
	const char* const init = arcGame.set->init;
	if (!strcmp(init, "toto")) {
		struct ArcMemory* const all[3] = { program, sound, arcMemory("gfx1") };
		for (unsigned i = 0; i < 3; i++) {
			for (size_t k = 0; k < all[i]->size; k++) {
				all[i]->data[k] = swapped(all[i]->data[k], 4, 3);
			}
		}
	} else if (!strcmp(init, "4in1boot")) {
		for (size_t k = 0; k < program->size; k += 2) {
			program->data[k] = swapped(program->data[k], 7, 6);
		}
		return scrambled(sound->data, sound->size, halves);
	} else if (!strcmp(init, "snowbro3") || !strcmp(init, "ballboy3p")) {
		return scrambled(program->data, program->size, linesCrossed);
	}
	static const struct { const char* init; uint32_t at[3]; uint16_t words[3]; } keys[] = {
		{ "sutjarod", { 0xB994, 0xB996, 0x54 }, { 0x434B, 0x3345, 0x2508 } }, { "gwasu", { 0xFDA8, 0xFDAA, 0x54 }, { 0x434B, 0x3345, 0x11EF } } };
	for (unsigned i = 0; i < 2; i++) {
		for (unsigned k = 0; k < 3 && !strcmp(init, keys[i].init); k++) {
			program->data[keys[i].at[k]] = (uint8_t) (keys[i].words[k] >> 8), program->data[keys[i].at[k] + 1] = (uint8_t) keys[i].words[k];
		}
	}
	return true;
}

static bool tilesLoad(void) {
	const struct ArcMemory *const sprites = arcMemory("gfx1"), *const backs = arcMemory("gfx2");
	static const struct ArcLayout high = { .width = 16, .height = 16, .planes = 4, .step = 1024, .plane = { 0, 1, 2, 3 },
		.x = { 0, 4, 8, 12, 16, 20, 24, 28, 256, 260, 264, 268, 272, 276, 280, 284 },
		.y = { 0, 32, 64, 96, 128, 160, 192, 224, 512, 544, 576, 608, 640, 672, 704, 736 } };
	static const struct ArcLayout words16 = { .width = 16, .height = 16, .planes = 4, .step = 1024, .plane = { 0, 1, 2, 3 },
		.x = { 12, 8, 4, 0, 28, 24, 20, 16, 44, 40, 36, 32, 60, 56, 52, 48 },
		.y = { 0, 64, 128, 192, 256, 320, 384, 448, 512, 576, 640, 704, 768, 832, 896, 960 } };
	static const struct ArcLayout hyperpac = { .width = 16, .height = 16, .planes = 4, .step = 1024, .plane = { 0, 1, 2, 3 },
		.x = { 4, 0, 260, 256, 20, 16, 276, 272, 12, 8, 268, 264, 28, 24, 284, 280 },
		.y = { 0, 64, 32, 96, 512, 576, 544, 608, 128, 192, 160, 224, 640, 704, 672, 736 } };
	static const struct ArcLayout wide = { .width = 16, .height = 16, .planes = 8, .step = 2048, .plane = { 8, 9, 10, 11, 0, 1, 2, 3 },
		.x = { 0, 4, 16, 20, 32, 36, 48, 52, 512, 516, 528, 532, 544, 548, 560, 564 },
		.y = { 0, 64, 128, 192, 256, 320, 384, 448, 1024, 1088, 1152, 1216, 1280, 1344, 1408, 1472 } };
	struct ArcLayout layout = hw.machine->way == ROW_HIGH ? high : hw.machine->way == ROW_WORDS ? words16 : hyperpac;
	layout.count = sprites ? (uint32_t) (sprites->size / 128) : 0;
	if (!layout.count || !arcTilesLoad(&hw.sprites, sprites, &layout)) {
		return false;
	}
	if (hw.machine->look == SNOWBRO3 && backs) {
		layout = wide, layout.count = (uint32_t) (backs->size / 256);
	} else if (hw.machine->look == HONEYDOL && backs) {
		layout = high, layout.planes = 8, layout.count = (uint32_t) (backs->size / 256);
		for (unsigned i = 0; i < 4; i++) {
			layout.plane[4 + i] = (uint32_t) (backs->size / 2 * 8) + i;
		}
	} else {
		return hw.machine->look != SNOWBRO3 && hw.machine->look != HONEYDOL;
	}
	return arcTilesLoad(&hw.backs, backs, &layout);
}

static void pensSet(void) {
	for (unsigned i = 0; i < 64; i++) {
		for (unsigned dot = 0; dot < 16; dot++) {
			hw.pens[i][dot] = dot ? (uint16_t) (i * 16 + dot) : ARC_CLEAR;
		}
	}
	for (unsigned i = 0; i < 4; i++) {
		for (unsigned dot = 0; dot < 256; dot++) {
			hw.backPens[i][dot] = dot ? (uint16_t) ((i * 256 + dot) % COLORS) : ARC_CLEAR;
		}
	}
	hw.backPens[1][0] = ARC_CLEAR;
}

static void unload(void) {
	arcTilesFree(&hw.sprites);
	arcTilesFree(&hw.backs);
	memset(&hw, 0, sizeof(hw));
}

static uint8_t bytesCrossed(const char* tag) {
	const struct ArcSet* const set = arcGame.set;
	for (unsigned i = 0; i < set->regions; i++) {
		const struct ArcRegion* const r = &arcRegions[set->firstRegion + i];
		if (r->count && !strcmp(arcTags[r->tag], tag)) {
			return arcRoms[r->first].flags & ARC_ROM_SWAP;
		}
	}
	return 0;
}

static bool partsLoad(void) {
	const struct Machine* const m = hw.machine;
	struct ArcMemory *const program = arcMemory("maincpu"), *const sound = arcMemory("soundcpu"), *const guard = arcMemory("protection");
	const struct ArcMemory* const answers = arcMemory("protdata");
	if (!program || program->size < 0x40000 || (m->sound.hertz && (!sound || sound->size < 0x8000)) || (m->guard && (!guard || guard->size < 0x2000)) ||
		(m->answers && (!answers || answers->size < ANSWERS)) || !programSet(program, sound) || !tilesLoad()) {
		return false;
	}
	pensSet();
	hw.crossed = bytesCrossed("protdata");
	hw.wiring = (struct PandoraWiring) { .tiles = &hw.sprites, .back = !strcmp(arcGame.set->init, "pzlbreak") ? 0xC0 : m->places == yutnori ? 0xF0 : 0 };
	for (unsigned i = 0; i < sizeof(words) / sizeof(words[0]); i++) {
		hw.word = !strcmp(arcGame.set->init, words[i].init) ? words[i].word : hw.word;
	}

	hw.upright = !strcmp(arcGame.set->init, "ballboy3p");  // (a third player's controls are where the switch was)

	arcWordsToHost(program->data, program->size);
	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther;
	arc68kMap(&bus, 0x000000, (uint32_t) (program->size < 0x100000 ? program->size : 0x100000) - 1, program->data, NULL);
	arc68kMap(&bus, m->places[0].first, m->places[0].last, board.ram, board.ram);
	arcWork = (struct ArcWork) { (uint8_t*) board.ram, m->places[0].last + 1 - m->places[0].first, m->places[0].first };
	if (m->guard) {
		hw.guardWords = !strcmp(arcGame.set->init, "hyperpac") ? 0xE000 : 0xF000;
		guardBus = (struct Arc8051Bus) { .rom = guard->data, .mask = 0x1FFF, .read = guardNone, .write = guardNowhere, .out = guardOut };
	}

	struct Side with = m->sound;
	with.ticks = hw.ticks, with.place = m->look == TWINADV || m->look == SNOWBRO3 ? voicePlace : NULL;
	if (!sideLoad(&with)) {
		return false;
	}
	if (m->sound.hertz) {
		bool const semicom = with.chip == SIDE_2151;
		sideBus.readOther = soundRead, sideBus.writeOther = soundWrite, sideBus.in = soundIn, sideBus.out = soundOut;
		arcZ80Map(&sideBus, 0x0000, semicom ? 0xCFFF : 0x7FFF, sound->data, NULL);
		arcZ80Map(&sideBus, semicom ? 0xD000 : 0x8000, semicom ? 0xD7FF : 0x87FF, sideRam, sideRam);
	}
	return true;
}

static bool load(char* problem, size_t size) {
	static const char* const tags[3] = { "DSW1", "DSW2", "SYSTEM" };
	memset(&hw, 0, sizeof(hw));
	for (size_t i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		hw.machine = !strcmp(arcGame.set->machine, machines[i].name) ? &machines[i] : hw.machine;
	}
	bool const last = hw.machine && hw.machine->look == SNOWBRO3;
	hw.lines = arcMameLike ? last ? 256 : MAME_LINES : LINES, hw.line = arcMameLike ? MAME_DOTS : DOTS;
	hw.ticks = arcMameLike ? last ? 60 * 256 * MAME_DOTS : 115 * MAME_LINES * MAME_DOTS / 2 : HERTZ;
	if (!hw.machine || !partsLoad()) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	for (unsigned i = 0; i < 3; i++) {
		hw.port[i] = blankPort(tags[i]);
	}
	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) hw.ticks / hw.line / hw.lines;
	arcOutput.aspect = 4.0 / 3.0;
	arcWatched[0] = (struct ArcWork) { (uint8_t*) board.ram, 0x4000, arcWork.address };
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.color, 0x200, 0 };
	arcWatched[2] = (struct ArcWork) { hw.machine->look == PANDORA ? pandora.list : (uint8_t*) board.list, PANDORA_LIST, 0 };
	arcStatePart(&pandora, sizeof(pandora), NULL);
	arcStatePart(&board, sizeof(board), stateLoaded);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	pandoraPower(&pandora);
	sidePower();
	if (hw.machine->guard) {
		arc8051Reset(&board.guard);
	}
	if (hw.machine->answers) {
		// What the 8052 writes into the RAM, read out of a board
		const uint8_t* const answers = arcMemory("protdata")->data;
		for (unsigned i = 0; i < ANSWERS / 2; i++) {
			board.ram[hw.machine->answers / 2 + i] = (uint16_t) (answers[2 * i + hw.crossed] << 8 | answers[2 * i + !hw.crossed]);
		}
	}
	arc68kPower(&board.m68, &bus);
	dogPower(&board.dog, false, hw.ticks);
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

static void ask(unsigned level) {
	board.asks |= (uint8_t) (1u << level);
	askSet();
}

// From one blank's start to the next
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	clocksSet();
	if (!board.late) {
		if (hw.machine->look == PANDORA) {
			pandoraBlank(&pandora, &hw.wiring);
		}
		if (hw.machine->look == TWINADV) {
			sideAsk(0);
		}
		ask(2);
	}
	board.late = 0;
	for (uint32_t i = 0; i < hw.lines; i++) {
		uint32_t const line = (BLANK + i) % hw.lines;
		uint64_t const now = (uint64_t) i * hw.line;
		if (line == 32 || line == 128) {
			mainTo(now);
			ask(line == 32 ? 4 : 3);
		}
		if (hw.machine->look == SNOWBRO3) {
			mainTo(now);
			musicLine(now);
		}
	}
	uint32_t const end = hw.lines * hw.line;
	mainTo(end);
	unsigned const n = sideFrame(end, sums);
	show();
	arcSoundFinish(sums, n);
	if (hw.machine->guard) {
		board.guard.clock -= arcClockFrame(&board.guardClock, end);
	}
	arc68kFrame(&board.m68, arcClockFrame(&board.clock, end));
	dogFrame(&board.dog, end);
}

static void mode(void) {
}

const struct ArcBoard snowbrosBoard = { "Toaplan's MIN16-02, and boards after it", load, unload, power, frame, mode };
