/* Copyright (c) Luca Elia
 * Copyright (c) Angelo Salese, Tomasz Slanina, David Haywood
 * Copyright (c) Phil Stroffolino
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND LGPL-2.1-or-later AND GPL-2.0-or-later
 *
 * After MAME's kaneko/airbustr.cpp and djboy.cpp (BSD-3-Clause) and kaneko/hvyunit.cpp (LGPL-2.1-or-later). */

// Kaneko's boards of 1988 to 1990 with three Z80s: one for the sprites of a Pandora, one for one or two maps of tiles, the colors and what is around the
// board, one for the sound; and between the second and the switches an 80C51 with a program of its own, or on the last a CALC1 beside the first.

#include "trio.h"
#include "calc.h"
#include "dog.h"
#include "pandora.h"
#include "side.h"
#include "../cpu8051.h"

#include <stdio.h>
#include <string.h>

enum {
	WIDTH = 256, HEIGHT = 224, TOP = 16, BLANK = 240, OTHER = 64,       // the lines of the first Z80's two interrupts
	CLOCK = 6000000, DOTS = 384, LINES = 272,                            // a dot's, and those of a line and lines of a frame: 57.44 Hz, as measured
	MAME_DOTS = 1000, MAME_LINES = 256,
	SLICES = 3,                                                          // turns that the processors take in a line
	BANK = 0x4000, SMALL_BANK = 0x2000, COLORS = 0x300, SCROLLED = 512,
};
enum Kind { AIRBUSTR, HVYUNIT, DJBOY };
#define SOUND .hertz = CLOCK, .latch = SIDE_NMI, .chip = SIDE_2203, .chips = 1, .asks = true, .chipHertz = CLOCK / 2
static const struct Machine {
	const char* name;
	enum Kind kind;
	bool calc;
	uint32_t ticks;                                                      // MAME's in a second: 57.4, 58 and 57.5 frames
	struct Side sound;
} machines[] = {
	{ "airbustr", AIRBUSTR, true, 14694400, { SOUND, .gain = 0.5, .psgGain = 0.25, .oki = { { "oki", 3000000, false, 0.8 } } } },
	{ "airbustrb", AIRBUSTR, false, 14694400, { SOUND, .gain = 0.5, .psgGain = 0.25, .oki = { { "oki", 3000000, false, 0.8 } } } },
	{ "hvyunit", HVYUNIT, false, 14848000, { SOUND, .gain = 0.8, .psgGain = 0.8 } },
	{ "djboy", DJBOY, false, 14720000, { SOUND, .gain = 0.4, .psgGain = 0.4, .oki = { { "oki", 1500000, false, 0.5 }, { "oki", 1500000, false, 0.5 } }, .stereo = true } },
};

static struct {
	const struct Machine* machine;
	const uint32_t *inputs[3], *switches[2];
	const uint8_t *mainRom, *subRom, *soundRom;
	uint8_t crossed;                                                     // djboyj's banks are counted the other way
	struct ArcTiles tiles, sprites;
	struct PandoraWiring wiring;
	uint16_t pens[2][32][16];                                            // opaque, and with dot 0 to be seen through
	uint32_t ticks, line, lines;                                         // a second's, a line's, and those of a frame
} hw;
static struct {
	struct ArcZ80 main, sub;
	struct Arc8051 mcu;
	struct ArcClock mainClock, subClock, mcuClock;
	struct Dog dog;                                                      // (only beside the CALC1, which hears for it)
	uint8_t ram[0x2000], shared[0x2000], subRam[0x2000], maps[0x1000], color[2 * COLORS];
	uint8_t right[2], down[2];                                           // each map's scroll
	uint8_t high;                                                        // and its upper bits, with what else is written there
	uint8_t mainBank, subBank, soundBank;
	uint8_t pins[4];                                                     // what the 80C51 has on its ports
	uint8_t toMcu, toMcuWaits, toSub, toSubWaits;                        // the latches between it and the second Z80
	uint8_t answerWaits;                                                 // the sound Z80's
	uint8_t subHeld, subHit;                                             // the second is held in reset, or was since it last ran
	uint8_t late;
} board;
static struct Pandora pandora;
static struct Calc calc;
static struct ArcZ80Bus mainBus, subBus;
static struct Arc8051Bus mcuBus;

static uint64_t mainNow(void) {
	return arcTicks(&board.mainClock, arcZ80Now());
}

static uint64_t subNow(void) {
	return arcTicks(&board.subClock, arcZ80Now());
}

static void subTo(uint64_t ticks) {
	if (board.subHit) {
		arcZ80Reset(&board.sub);
	}
	board.subHit = 0, board.sub.held = board.subHeld;
	arcZ80Run(&board.sub, &subBus, arcCycles(&board.subClock, ticks));
}

static void mcuTo(uint64_t ticks) {
	if (mcuBus.rom) {
		arc8051Run(&board.mcu, &mcuBus, arcCycles(&board.mcuClock, ticks));
	}
}

static void banksSet(void) {
	bool const second = hw.machine->kind == DJBOY && board.subBank >= 8;
	if (hw.machine->kind == DJBOY) {
		arcZ80Map(&mainBus, 0xC000, 0xDFFF, hw.mainRom + board.mainBank * SMALL_BANK, NULL);
	} else {
		arcZ80Map(&mainBus, 0x8000, 0xBFFF, hw.mainRom + board.mainBank * BANK, NULL);
	}
	arcZ80Map(&subBus, 0x8000, 0xBFFF, hw.subRom + (second ? 4 + board.subBank - 8 : board.subBank) * BANK, NULL);
	arcZ80Map(&sideBus, 0x8000, 0xBFFF, hw.soundRom + board.soundBank * BANK, NULL);
}

// --- The first Z80 ---

static uint8_t nothing(uint16_t address) {
	(void) address;
	return 0;
}

static void nowhere(uint16_t address, uint8_t data) {
	(void) address, (void) data;
}

enum { CALC_FIRST = 0xEFE0, CALC_LAST = 0xEFF5 };

static uint8_t mainRead(uint16_t at) {
	uint16_t const list = hw.machine->kind == DJBOY ? 0xB000 : 0xC000;
	if (at >= list && at < list + PANDORA_LIST) {
		return pandora.list[pandoraPlace(at - list)];
	}
	if (hw.machine->kind == AIRBUSTR && at >= 0xEF00) {
		if (at < CALC_FIRST || at > CALC_LAST) {
			return board.ram[at - 0xD000];
		} else if (at < CALC_FIRST + 2) {
			dogHears(&board.dog, mainNow(), hw.ticks);
		}
		return (uint8_t) (calcRead(&calc, CALC1, (at - CALC_FIRST) >> 1) >> (at & 1 ? 8 : 0));
	}
	return 0;
}

static void mainWrite(uint16_t at, uint8_t data) {
	uint16_t const list = hw.machine->kind == DJBOY ? 0xB000 : 0xC000;
	if (at >= list && at < list + PANDORA_LIST) {
		pandora.list[pandoraPlace(at - list)] = data;
	} else if (hw.machine->kind == AIRBUSTR && at >= 0xEF00) {
		uint8_t* const pair = board.ram + ((at & ~1) - 0xD000);
		pair[at & 1] = data;
		if (at >= CALC_FIRST && at <= CALC_LAST) {
			calcWrite(&calc, CALC1, (at - CALC_FIRST) >> 1, (uint16_t) (pair[1] << 8 | pair[0]));
		}
	}
}

static void mainOut(uint16_t port, uint8_t data) {
	unsigned const at = port & 0xFF;
	if (hw.machine->kind == DJBOY) {
		if (at == 0) {
			board.mainBank = (data ^ hw.crossed) & 31;
			banksSet();
		}
	} else if (at == 0 || (at == 1 && hw.machine->kind == HVYUNIT)) {
		board.mainBank = data & 7;
		banksSet();
	} else if (at == 2) {
		subTo(mainNow());
		board.sub.nmi = 1;
	}
}

static void mainTaken(void) {
	board.main.irq = 0;
}

// --- The second ---

static uint8_t subIn(uint16_t port) {
	unsigned const at = port & 0xFF;
	uint64_t const now = subNow();
	if (hw.machine->kind != AIRBUSTR) {
		mcuTo(now);
		switch (at) {
		case 0x04: board.toSubWaits = 0; return board.toSub;
		case 0x0C: return (uint8_t) (!board.toSubWaits << 2 | board.toMcuWaits << 3);
		default: return 0;
		}
	}
	switch (at) {
	case 0x02: {
		uint8_t const answer = sideAnswered(now);
		board.answerWaits = 0;
		return answer;
	}
	case 0x0E: {
		bool const waits = sideWaits(now);
		return (uint8_t) (4 | waits << 1 | !board.answerWaits);
	}
	case 0x20: case 0x22: case 0x24: return (uint8_t) *hw.inputs[(at - 0x20) >> 1];
	default: return 0;
	}
}

static void subBankSet(uint8_t data) {
	enum Kind const kind = hw.machine->kind;
	if (kind == AIRBUSTR) {
		pandora.turned = data >> 4 & 1, pandora.keeps = !(data & 0x20);
		board.subBank = data & 7;
	} else {
		board.high = data;
		if (kind == HVYUNIT) {
			board.subBank = data & 3;
		} else if ((data & 0x0C) != 4) {
			board.subBank = data & 15;
		}
	}
	banksSet();
}

static void subOut(uint16_t port, uint8_t data) {
	unsigned const at = port & 0xFF;
	enum Kind const kind = hw.machine->kind;
	if (at == 0x00) {
		subBankSet(data);
	} else if (at == 0x02) {
		sideCommand(subNow(), data);
	} else if (kind == AIRBUSTR) {
		switch (at) {
		case 0x04: board.down[1] = data; break;
		case 0x06: board.right[1] = data; break;
		case 0x08: board.down[0] = data; break;
		case 0x0A: board.right[0] = data; break;
		case 0x0C: board.high = (uint8_t) ~data; break;
		case 0x28: arcCoinLocks(3, (unsigned) ~data >> 2 & 3); break;
		default: break;
		}
	} else if (at == 0x04) {
		mcuTo(subNow());
		board.toMcu = data, board.toMcuWaits = board.mcu.int0 = 1;
	} else if (at == 0x06) {
		board.down[0] = data;
	} else if (at == 0x08) {
		board.right[0] = data;
	} else if (at == 0x0A && kind == DJBOY) {
		board.main.nmi = 1;
	} else if (at == 0x0E && kind == HVYUNIT) {
		board.sub.irq = 0;
	}
}

static void subTaken(void) {
	if (hw.machine->kind != HVYUNIT) {
		board.sub.irq = 0;
	}
}

// --- The 80C51 ---

enum { TAKE = 1 << 0, GIVE = 1 << 1, LOCKS = 1 << 4 };  // its port 0

static uint8_t mcuIn(unsigned port) {
	bool const djboy = hw.machine->kind == DJBOY;
	uint8_t const how = board.pins[0];
	if (port == 0) {
		return djboy ? 0 : 0xFF;
	}
	if (port == 1) {
		return !djboy ? board.pins[1] : how & TAKE ? 0 : board.toMcu;
	}
	if (port == 2) {
		static const uint8_t which[3] = { 1, 2, 0 };
		unsigned const n = how >> 2 & 3;
		return n < 3 ? (uint8_t) *hw.inputs[which[n]] : 0xFF;
	}
	unsigned const n = how >> 5 & 3;
	uint32_t const first = *hw.switches[0] ^ (djboy ? 0xFF : 0), second = *hw.switches[1] ^ (djboy ? 0xFF : 0);
	uint32_t const switches = (second >> (4 + n) & 1) << 7 | (second >> n & 1) << 6 | (first >> (4 + n) & 1) << 5 | (first >> n & 1) << 4;
	return (uint8_t) (switches | board.toSubWaits << 3 | !board.toMcuWaits << 2);
}

static void mcuOut(unsigned port, uint8_t data) {
	if (port == 0) {
		uint8_t const rises = data & ~board.pins[0];
		if (rises & GIVE) {
			board.toSub = board.pins[1], board.toSubWaits = 1;
		}
		if (!(data & TAKE)) {
			if (hw.machine->kind == HVYUNIT) {
				board.pins[1] = board.toMcu;
			}
			board.toMcuWaits = board.mcu.int0 = 0;
		}
		if ((rises & LOCKS) && hw.machine->kind == HVYUNIT) {
			arcCoinLocks(3, (unsigned) ~board.pins[2] >> 2 & 3);
		}
	} else if (port == 3) {
		board.subHeld = !(data & 2);
		board.subHit |= board.subHeld;
	}
	board.pins[port] = data;
}

// --- The third ---

static uint8_t soundIn(uint16_t port) {
	unsigned const at = port & 0xFF;
	enum Kind const kind = hw.machine->kind;
	if (at == 0x02 || at == 0x03) {
		return sideChipRead(sideNow(), 0, at & 1);
	}
	if (kind == AIRBUSTR) {
		return at == 0x04 ? sideOkiRead(sideNow(), 0) : at == 0x06 ? sideTake() : 0;
	}
	return at == 0x04 ? sideTake() : kind == DJBOY && (at == 0x06 || at == 0x07) ? sideOkiRead(sideNow(), at & 1) : 0;
}

static void soundOut(uint16_t port, uint8_t data) {
	unsigned const at = port & 0xFF;
	enum Kind const kind = hw.machine->kind;
	if (at == 0x00) {
		board.soundBank = data & (kind == HVYUNIT ? 3 : 7);
		banksSet();
	} else if (at == 0x02 || at == 0x03) {
		sideChipWrite(sideNow(), 0, at & 1, data);
	} else if (kind == AIRBUSTR && at == 0x04) {
		sideOkiWrite(sideNow(), 0, data);
	} else if (kind == AIRBUSTR && at == 0x06) {
		sideAnswer(data);
		board.answerWaits = 1;
	} else if (kind == DJBOY && (at == 0x06 || at == 0x07)) {
		sideOkiWrite(sideNow(), at & 1, data);
	}
}

static uint8_t switchesIn(unsigned n, unsigned port) {
	(void) n;
	return (uint8_t) *hw.switches[port];
}

// --- The picture ---

static struct ArcCell backCell(unsigned column, unsigned row) {
	unsigned const at = row * 32 + column;
	uint8_t const how = board.maps[0xC00 + at];
	return (struct ArcCell) { .tile = (how & 15u) << 8 | board.maps[0x800 + at], .pens = hw.pens[0][16 + (how >> 4)] };
}

static struct ArcCell frontCell(unsigned column, unsigned row) {
	unsigned const at = row * 32 + column;
	uint8_t const how = board.maps[0x400 + at];
	return (struct ArcCell) { .tile = (how & 15u) << 8 | board.maps[at], .pens = hw.pens[hw.machine->kind == AIRBUSTR][how >> 4] };
}

static struct ArcCell wideCell(unsigned column, unsigned row) {
	unsigned const at = row * 64 + column;
	uint8_t const how = board.maps[0x800 + at];
	return (struct ArcCell) { .tile = (how & 0x80u) << 5 | (how & 15u) << 8 | board.maps[at], .pens = hw.pens[0][how >> 4] };
}

static void colorsOf(uint32_t* to) {
	for (unsigned i = 0; i < COLORS; i++) {
		if (hw.machine->kind == AIRBUSTR) {
			unsigned const x = board.color[2 * i] | board.color[2 * i + 1] << 8, green = x >> 10 & 31, red = x >> 5 & 31, blue = x & 31;
			to[i] = (red << 3 | red >> 2) << 16 | (green << 3 | green >> 2) << 8 | (blue << 3 | blue >> 2);
		} else if (i < 0x200) {
			unsigned const x = hw.machine->kind == HVYUNIT ? board.color[i] | board.color[0x200 + i] << 8 : board.color[2 * i] << 8 | board.color[2 * i + 1];
			to[i] = (x >> 8 & 15) * 0x110000 | (x >> 4 & 15) * 0x1100 | (x & 15) * 0x11;
		} else {
			to[i] = 0;
		}
	}
}

static void show(void) {
	static uint16_t dots[WIDTH * HEIGHT];
	struct ArcCanvas canvas = { .dots = dots, .width = WIDTH, .height = HEIGHT };
	uint32_t colors[COLORS];
	colorsOf(colors);
	arcCanvasStart(&canvas, 0);
	if (hw.machine->kind == AIRBUSTR) {
		enum { RIGHT = 0x94, DOWN = 0x100, TURNED_RIGHT = 0x6A, TURNED_DOWN = 0x1FF };
		bool const turned = pandora.turned;
		for (unsigned i = 0; i < 2; i++) {
			unsigned const x = board.right[i] + (board.high << (6 + 2 * i) & 0x100u), y = board.down[i] + (board.high << (5 + 2 * i) & 0x100u) + TOP;
			arcMap(&canvas, &hw.tiles, 32, 32, (x - (turned ? TURNED_RIGHT : RIGHT)) % SCROLLED, (y - (turned ? TURNED_DOWN : DOWN)) % SCROLLED, turned, turned,
				i ? frontCell : backCell);
		}
	} else if (hw.machine->kind == HVYUNIT) {
		arcMap(&canvas, &hw.tiles, 32, 32, (board.right[0] + ((board.high & 0x40u) << 2) + 96) % SCROLLED, (board.down[0] + ((board.high & 0x80u) << 1) + TOP) % SCROLLED,
			false, false, frontCell);
	} else {
		arcMap(&canvas, &hw.tiles, 64, 32, (board.right[0] + ((board.high & 0xC0u) << 2) - 0x391) % (2 * SCROLLED),
			(board.down[0] + ((board.high & 0x20u) << 3) + TOP) % SCROLLED, false, false, wideCell);
	}
	pandoraShow(&pandora, &canvas, 0, TOP, hw.machine->kind == AIRBUSTR ? 0x200 : 0x100);
	arcCanvasShow(&canvas, 0, 0, colors);
}

// --- Loading ---

static void clocksSet(void) {
	board.mainClock.hertz = board.subClock.hertz = (uint64_t) CLOCK * arcCpuPercent / 100, board.mcuClock.hertz = CLOCK / ARC_8051_DIVIDER;
	board.mainClock.base = board.subClock.base = board.mcuClock.base = hw.ticks;
}

static void stateLoaded(void) {
	arcZ80Loaded(&board.main);
	arcZ80Loaded(&board.sub);
	board.mainClock.rest %= hw.ticks, board.subClock.rest %= hw.ticks, board.mcuClock.rest %= hw.ticks;
	clocksSet();
	dogLoaded(&board.dog, hw.ticks);
	board.mainBank &= 31, board.subBank &= 15, board.soundBank &= 7;
	if (hw.machine->kind != DJBOY) {
		board.mainBank &= 7, board.subBank &= hw.machine->kind == HVYUNIT ? 3 : 7;
	} else if ((board.subBank & 0x0C) == 4) {
		board.subBank = 0;
	}
	board.soundBank &= hw.machine->kind == HVYUNIT ? 3 : 7;
	board.toMcuWaits &= 1, board.toSubWaits &= 1, board.answerWaits &= 1, board.subHeld &= 1, board.subHit &= 1, board.late &= 1;
	if (mcuBus.rom) {
		arc8051Loaded(&board.mcu);
	}
	pandoraLoaded(&pandora);
	sideLoaded();
	banksSet();
}

static bool tilesLoad(void) {
	for (unsigned i = 0; i < 32; i++) {
		for (unsigned dot = 0; dot < 16; dot++) {
			hw.pens[0][i][dot] = (uint16_t) (i * 16 + dot), hw.pens[1][i][dot] = dot ? (uint16_t) (i * 16 + dot) : ARC_CLEAR;
		}
	}
	hw.wiring = (struct PandoraWiring) { .tiles = &hw.sprites };
	return pandoraTiles(&hw.tiles, hw.machine->kind == DJBOY ? "bgtiles" : "tiles", hw.machine->kind == AIRBUSTR) && pandoraTiles(&hw.sprites, "sprites", false);
}

static void memoriesMap(void) {
	enum Kind const kind = hw.machine->kind;
	memset(&mainBus, 0, sizeof(mainBus));
	mainBus.readOther = mainRead, mainBus.writeOther = mainWrite, mainBus.in = nothing, mainBus.out = mainOut, mainBus.acknowledge = mainTaken;
	arcZ80Map(&mainBus, 0x0000, 0x7FFF, hw.mainRom, NULL);
	if (kind == AIRBUSTR) {
		arcZ80Map(&mainBus, 0xD000, hw.machine->calc ? 0xEEFF : 0xEFFF, board.ram, board.ram);
		arcZ80Map(&mainBus, 0xF000, 0xFFFF, board.shared, board.shared);
	} else {
		if (kind == DJBOY) {
			arcZ80Map(&mainBus, 0x8000, 0xAFFF, hw.mainRom + 0x8000, NULL);
		} else {
			arcZ80Map(&mainBus, 0xD000, 0xDFFF, board.ram, board.ram);
		}
		arcZ80Map(&mainBus, 0xE000, 0xFFFF, board.shared, board.shared);
	}

	memset(&subBus, 0, sizeof(subBus));
	subBus.readOther = nothing, subBus.writeOther = nowhere, subBus.in = subIn, subBus.out = subOut, subBus.acknowledge = subTaken;
	arcZ80Map(&subBus, 0x0000, 0x7FFF, hw.subRom, NULL);
	arcZ80Map(&subBus, 0xC000, kind == HVYUNIT ? 0xC7FF : 0xCFFF, board.maps, board.maps);
	if (kind == AIRBUSTR) {
		arcZ80Map(&subBus, 0xD000, 0xEFFF, board.subRam, board.subRam);
		arcZ80Map(&subBus, 0xD000, 0xD5FF, board.color, board.color);
		arcZ80Map(&subBus, 0xF000, 0xFFFF, board.shared, board.shared);
	} else {
		arcZ80Map(&subBus, 0xD000, kind == DJBOY ? 0xD8FF : 0xDFFF, board.subRam, board.subRam);
		if (kind == DJBOY) {
			arcZ80Map(&subBus, 0xD000, 0xD3FF, board.color, board.color);
		} else {
			arcZ80Map(&subBus, 0xD000, 0xD1FF, board.color + 0x200, board.color + 0x200);
			arcZ80Map(&subBus, 0xD800, 0xD9FF, board.color, board.color);
		}
		arcZ80Map(&subBus, 0xE000, 0xFFFF, board.shared, board.shared);
	}
	arcZ80Map(&sideBus, 0x0000, 0x7FFF, hw.soundRom, NULL);
	arcZ80Map(&sideBus, 0xC000, kind == HVYUNIT ? 0xC7FF : 0xDFFF, sideRam, sideRam);
	sideBus.in = soundIn, sideBus.out = soundOut;
}

static bool partsLoad(void) {
	static const struct { uint32_t main, sub, sound; const char *tag, *mcu; } sizes[] = { [AIRBUSTR] = { 0x20000, 0x20000, 0x20000, "audiocpu", NULL },
		[HVYUNIT] = { 0x20000, 0x10000, 0x10000, "soundcpu", "mermaid" }, [DJBOY] = { 0x40000, 0x30000, 0x20000, "soundcpu", "beast" } };
	enum Kind const kind = hw.machine->kind;
	const struct ArcMemory *const main = arcMemory("maincpu"), *const sub = arcMemory("subcpu"), *const sound = arcMemory(sizes[kind].tag);
	const struct ArcMemory* const mcu = sizes[kind].mcu ? arcMemory(sizes[kind].mcu) : NULL;
	struct Side with = hw.machine->sound;
	with.ticks = hw.ticks, with.pins = kind == AIRBUSTR ? switchesIn : NULL;
	if (!main || main->size < sizes[kind].main || !sub || sub->size < sizes[kind].sub || !sound || sound->size < sizes[kind].sound ||
		(sizes[kind].mcu && (!mcu || mcu->size < 0x1000)) || !tilesLoad() || !sideLoad(&with)) {
		return false;
	}
	hw.mainRom = main->data, hw.subRom = sub->data, hw.soundRom = sound->data;
	hw.crossed = !strcmp(arcGame.set->init, "djboyj") ? 31 : 0;
	mcuBus = (struct Arc8051Bus) { .rom = mcu ? mcu->data : NULL, .mask = 0xFFF, .read = nothing, .write = nowhere, .in = mcuIn, .out = mcuOut };
	memoriesMap();
	return true;
}

static void unload(void) {
	arcTilesFree(&hw.tiles);
	arcTilesFree(&hw.sprites);
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	static const char *const inputs[2][3] = { { "P1", "P2", "SYSTEM" }, { "IN0", "IN1", "IN2" } }, *const switches[2] = { "DSW1", "DSW2" };
	memset(&hw, 0, sizeof(hw));
	for (size_t i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		hw.machine = !strcmp(arcGame.set->machine, machines[i].name) ? &machines[i] : hw.machine;
	}
	hw.lines = arcMameLike ? MAME_LINES : LINES, hw.line = arcMameLike ? MAME_DOTS : DOTS;
	hw.ticks = !hw.machine ? 0 : arcMameLike ? hw.machine->ticks : CLOCK;
	if (!hw.machine || !partsLoad()) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	for (unsigned i = 0; i < 3; i++) {
		hw.inputs[i] = arcPort(inputs[hw.machine->kind != AIRBUSTR][i]);
		if (i < 2) {
			hw.switches[i] = arcPort(switches[i]);
		}
	}
	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) hw.ticks / hw.line / hw.lines;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = (struct ArcWork) { board.shared, hw.machine->kind == AIRBUSTR ? 0x1000 : 0x2000, hw.machine->kind == AIRBUSTR ? 0xF000 : 0xE000 };
	arcWatched[0] = (struct ArcWork) { board.shared, sizeof(board.shared), arcWork.address };
	arcWatched[1] = (struct ArcWork) { board.maps, sizeof(board.maps), 0 };
	arcWatched[2] = (struct ArcWork) { board.color, sizeof(board.color), 0 };
	arcWatched[3] = (struct ArcWork) { pandora.list, sizeof(pandora.list), 0 };
	arcStatePart(&pandora, sizeof(pandora), NULL);
	arcStatePart(&calc, sizeof(calc), NULL);
	arcStatePart(&board, sizeof(board), stateLoaded);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	pandoraPower(&pandora);
	calcPower(&calc);
	sidePower();
	arcZ80Power(&board.main);
	arcZ80Power(&board.sub);
	if (mcuBus.rom) {
		arc8051Reset(&board.mcu);
	}
	memset(board.pins, 0xFF, sizeof(board.pins));   // with its reset: and that has the latch take the last port 1 had
	board.toSub = 0xFF, board.toSubWaits = 1;
	banksSet();
	dogPower(&board.dog, hw.machine->calc, hw.ticks);
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

// What the watchdog resets
static void bitten(uint64_t ticks) {
	sideReset(ticks);
	pandoraPower(&pandora);
	arcZ80Reset(&board.main);
	arcZ80Reset(&board.sub);
	memset(board.right, 0, sizeof(board.right)), memset(board.down, 0, sizeof(board.down));
	board.high = 0;
	dogHears(&board.dog, ticks, hw.ticks);
}

static void interrupt(bool blank) {
	board.main.vector = blank == (hw.machine->kind == AIRBUSTR) ? 0xFF : 0xFD, board.main.irq = 1;
	if (blank) {
		pandoraBlank(&pandora, &hw.wiring);
		board.sub.vector = hw.machine->kind == AIRBUSTR ? 0xFD : 0xFF, board.sub.irq = 1;
	}
}

// From one blank's start to the next
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	clocksSet();
	for (uint32_t i = 0; i < hw.lines; i++) {
		uint32_t const line = (BLANK + i) % hw.lines;
		if (line == OTHER || (line == BLANK && !board.late)) {
			interrupt(line == BLANK);
		}
		for (unsigned k = 1; k <= SLICES; k++) {
			uint64_t const ticks = (uint64_t) i * hw.line + hw.line * k / SLICES;
			arcZ80Run(&board.main, &mainBus, arcCycles(&board.mainClock, ticks));
			subTo(ticks);
			mcuTo(ticks);
		}
		if (board.dog.bites <= (int64_t) (i + 1) * hw.line) {
			bitten((uint64_t) (i + 1) * hw.line);
		}
	}
	board.late = 0;
	uint32_t const end = hw.lines * hw.line;
	unsigned const n = sideFrame(end, sums);
	show();
	arcSoundFinish(sums, n);
	arcZ80Frame(&board.main, arcClockFrame(&board.mainClock, end));
	arcZ80Frame(&board.sub, arcClockFrame(&board.subClock, end));
	dogFrame(&board.dog, end);
	int64_t const mcu = arcClockFrame(&board.mcuClock, end);
	board.mcu.clock -= mcuBus.rom ? mcu : 0;
}

static void mode(void) {
}

const struct ArcBoard trioBoard = { "Kaneko's boards with three Z80s", load, unload, power, frame, mode };
