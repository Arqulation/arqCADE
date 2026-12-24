/* Copyright (c) K.Wilkins, Stephane Humbert
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's toaplan/slapfght.cpp, slapfght_m.cpp and slapfght_v.cpp (BSD-3-Clause). */

// Toaplan's boards of 1985 and 1986: two Z80s that share 2 KB of RAM, two AY-3-8910s that also bring the second one the controls and the switches,
// a map of tiles and a list of sprites. perfrman's is the first of them. The others have a second map, of characters, over it all, and a 68705
// that guards them against copies; from slapfigh on it also scrolls the map and turns the picture round. Copies do without it, or with something
// that answers in its place.

#include "slapfght.h"
#include "../psg.h"
#include "../taitoguard.h"
#include "../tiles.h"

#include <stdio.h>
#include <string.h>

enum {
	RAM = 0x800, SOUND_RAM = 0x3000, SPRITE_BYTES = 4,
	MOST_WIDTH = 296, HEIGHT = 240, LINES = 270, TOP = 16,
	COLUMNS = 64, ROWS = 32, COLORS = 256, SPRITE_COLORS = 128,  // (the last: of perfrman's sprites, the first)
	BANKS = 0x10000, BANK = 0x4000,
	GUARD_CLOCKS = 4,
};
enum Port { IN0, IN1, DSW1, DSW2, PORTS };
enum Guard {
	NOTHING,                                              // that asks or answers
	CHIP, CHIP_INVERTED,                                  // the 68705, and one that sees the latches' flags the other way round
	CHIP_ALONE,                                           // it only answers the test at the start, and has no hand in the picture
	ONE_ANSWER,                                           // what a copy has for that test
	COUNTER, COUNTER_LAX,                                 // a PAL whose two bits of the status go round; and a copy that hardly looks at them
};
static const struct Machine {
	const char* name;
	uint32_t hertz;                                       // ticks a second: the crystal's, or three to each of it
	uint16_t line, width;                                 // ticks to a line; dots seen of it
	uint32_t main, sound, psg;                            // the clocks
	uint32_t beat;                                        // ticks between two of the sound Z80's interrupts
	uint8_t steps;                                        // of the AYs to a sample
	bool first;                                           // perfrman's board
	bool banked;
	bool turns;                                           // the latch turns the picture round, or else the 68705
	bool crossed;                                         // a copy with the map's scroll registers in other places, and a piece of ROM behind them
	enum Guard guard;
} machines[] = {
	{ "perfrman", 48000000, 344 * 9, 256, 4000000, 2000000, 2000000, 200000, 5, true, false, true, false, NOTHING },
	{ "tigerh", 36000000, 388 * 6, 296, 6000000, 3000000, 1500000, 100000, 4, false, false, true, false, CHIP_INVERTED },
	{ "tigerhb1", 36000000, 388 * 6, 296, 6000000, 3000000, 1500000, 100000, 4, false, false, true, false, ONE_ANSWER },
	{ "tigerhb2", 36000000, 388 * 6, 296, 6000000, 3000000, 1500000, 100000, 4, false, false, true, false, NOTHING },
	{ "tigerhb4", 36000000, 388 * 6, 296, 6000000, 3000000, 1500000, 100000, 4, false, false, true, false, CHIP_ALONE },
	{ "slapfigh", 36000000, 388 * 6, 296, 6000000, 3000000, 1500000, 200000, 4, false, true, false, false, CHIP },
	{ "slapfigha", 36000000, 388 * 6, 296, 6000000, 3000000, 1500000, 200000, 4, false, true, true, false, CHIP },
	{ "slapfighb1", 36000000, 388 * 6, 296, 6000000, 3000000, 1500000, 200000, 4, false, true, false, false, NOTHING },
	{ "slapfighb2", 36000000, 388 * 6, 296, 6000000, 3000000, 1500000, 200000, 4, false, true, false, true, NOTHING },
	{ "getstarb1", 36000000, 388 * 6, 296, 6000000, 3000000, 1500000, 200000, 4, false, true, false, false, COUNTER },
	{ "getstarb2", 36000000, 388 * 6, 296, 6000000, 3000000, 1500000, 200000, 4, false, true, false, false, COUNTER_LAX },
};

static struct {
	struct ArcZ80 cpu, sound;
	struct ArcClock clock, soundClock, guardClock, psgClock;  // (the last: the AYs' steps)
	struct TaitoGuard guard;
	struct Psg psg[2];
	uint8_t ram[RAM], shared[RAM], soundRam[SOUND_RAM];
	uint8_t tile[RAM], tileColor[RAM], sprite[RAM], character[RAM], characterColor[RAM];
	uint8_t taken[RAM];                                   // the sprites as they were at the blank's end
	uint32_t beatAt;                                      // the sound's next interrupt, in ticks from the frame's start
	uint8_t scrollX[2], scrollY;
	uint8_t turned, palette, bank;
	uint8_t asks, soundAsks;                              // the Z80s' interrupts are let through
	uint8_t late;
	uint8_t command;                                      // to what answers in the 68705's place
	uint8_t asked;                                        // how often the PAL was, modulo 12
	uint8_t spare[2];
} board;
static struct {
	const struct Machine* machine;
	const uint32_t* port[PORTS];
	const uint8_t* banks;
	uint32_t blank, frame;                                // ticks
	uint16_t base;                                        // where its RAM is
	struct ArcTiles tiles, sprites, characters;
	uint16_t tilePens[16][16], clearPens[16][16], characterPens[64][4], spritePens[16][16];
	uint32_t colors[COLORS];
} hw;
static struct ArcZ80Bus bus, soundBus;
static struct TaitoGuardWiring wiring;
static struct PsgWiring chips[2];
static struct ArcStream notes[2];

static inline bool guarded(void) {
	return hw.machine->guard >= CHIP && hw.machine->guard <= CHIP_ALONE;
}

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arcZ80Now());
}

static void guardTo(uint64_t ticks) {
	if (guarded()) {
		taitoGuardRun(arcCycles(&board.guardClock, ticks));
	}
}

static void soundTo(uint64_t ticks) {
	arcZ80Run(&board.sound, &soundBus, arcCycles(&board.soundClock, ticks));
}

// --- The 68705, and what copies have for it ---

static void guardOut(uint8_t data, uint8_t was, uint8_t a) {
	uint8_t const falls = was & ~data;
	if (hw.machine->guard != CHIP) {
		return;
	}
	board.scrollX[0] = falls & 0x08 ? a : board.scrollX[0], board.scrollX[1] = falls & 0x10 ? a : board.scrollX[1];
	if (!hw.machine->turns && (data ^ was) & 0x80) {
		board.turned = !(data & 0x80);
	}
}

// The PAL of a copy. Its program looks for these in turn, four rounds of them, before it starts, and later waits for one bit to be set or the other to
// be clear. When the PAL goes on to the next isn't known; that it does with each reading here suits the program.
static uint8_t counterRead(uint8_t blank) {
	static const uint8_t round[4] = { 0, 6, 2, 4 }, lax[3] = { 0xC7, 0x55, 0x00 };
	uint8_t const at = board.asked;
	board.asked = (uint8_t) ((at + 1) % 12);
	if (!arcMameLike) {
		return blank | round[at % 4];
	} else if (hw.machine->guard == COUNTER_LAX) {
		return lax[at % 3];
	}
	switch (arcZ80Pc()) {
	case 0x6D24: return 6;
	case 0x6D2C: case 0x6AD6: case 0x6AE4: return 2;
	case 0x6D34: return 4;
	default: return 0;
	}
}

// What that copy reads where the 68705's answer was: as MAME has it, after what the program compares it with
static uint8_t laxRead(void) {
	static const uint8_t lives[4] = { 0, 3, 4, 5 };
	switch (arcZ80Pc()) {
	case 0x0570: return 1;
	case 0x0577: return 5 ^ 0x56;
	case 0x6B04: return lives[board.shared[0x0A] & 3];
	default: return 0;
	}
}

static uint8_t answerRead(void) {
	switch (hw.machine->guard) {
	case CHIP: case CHIP_INVERTED: case CHIP_ALONE:
		guardTo(nowTicks());
		return taitoGuardRead();
	case ONE_ANSWER: return board.command == 0x73 ? 0x83 : 0;
	case COUNTER_LAX: return laxRead();
	default: return 0;
	}
}

static void commandWrite(uint8_t data) {
	if (guarded()) {
		guardTo(nowTicks());
		taitoGuardWrite(data);
	}
	board.command = data;
}

// --- The main Z80's bus ---

static uint8_t mainRead(uint16_t at) {
	if ((uint16_t) (at - hw.base - RAM) < RAM) {
		soundTo(nowTicks());
		return board.shared[at & (RAM - 1)];
	}
	return at == 0xE803 && !hw.machine->first && !hw.machine->crossed ? answerRead() : 0;
}

static void mainWrite(uint16_t at, uint8_t data) {
	if ((uint16_t) (at - hw.base - RAM) < RAM) {
		soundTo(nowTicks());
		board.shared[at & (RAM - 1)] = data;
	} else if (hw.machine->first) {
		return;
	} else if (at == 0xE800) {
		board.scrollX[hw.machine->crossed] = data;
	} else if (at == 0xE801 && !hw.machine->crossed) {
		board.scrollX[1] = data;
	} else if (at == 0xE802) {
		board.scrollY = data;
	} else if (at == 0xE803 && hw.machine->crossed) {
		board.scrollX[0] = data;
	} else if (at == 0xE803) {
		commandWrite(data);
	}
}

static uint8_t portIn(uint16_t port) {
	uint64_t const now = nowTicks();
	uint8_t const blank = now < hw.blank;
	if (port & 0xFF) {
		return 0;
	} else if (guarded()) {
		guardTo(now);
		return (uint8_t) (blank | (board.guard.toFull ? 0 : 2) | (board.guard.fromFull ? 0 : 4));
	}
	return hw.machine->guard >= COUNTER ? counterRead(blank) : blank;
}

static void bankSet(void) {
	if (hw.machine->banked) {
		arcZ80Map(&bus, 0x8000, 0xBFFF, hw.banks + board.bank * BANK, NULL);
	}
}

// A latch of eight bits: the address says which, and what it becomes
static void portOut(uint16_t port, uint8_t data) {
	(void) data;
	uint8_t const value = port & 1;
	switch (port & 0xFE) {
	case 0x0:
		soundTo(nowTicks());
		if (board.sound.held && value) {
			arcZ80Reset(&board.sound);
		}
		board.sound.held = !value, board.soundAsks &= value;
		break;
	case 0x2:
		board.turned = hw.machine->turns ? !value : board.turned;
		break;
	case 0x6:
		board.asks = value, board.cpu.irq &= value;
		break;
	case 0x8:
		board.bank = value;
		bankSet();
		break;
	case 0xC:
		board.palette = value;
		break;
	default:
		break;
	}
}

// --- The sound Z80's bus ---

static void chipTo(unsigned n) {
	psgTo(&board.psg[n], &chips[n], arcCycles(&board.psgClock, arcTicks(&board.soundClock, arcZ80Now())), &notes[n]);
}

static uint8_t soundRead(uint16_t at) {
	if (at == 0xA081 || at == 0xA091) {
		unsigned const n = at >> 4 & 1;
		chipTo(n);
		return psgRead(&board.psg[n], &chips[n]);
	}
	return 0;
}

static void soundWrite(uint16_t at, uint8_t data) {
	unsigned const n = at >> 4 & 1;
	switch (at) {
	case 0xA080: case 0xA090:
		psgAddress(&board.psg[n], data);
		break;
	case 0xA082: case 0xA092:
		chipTo(n);
		psgWrite(&board.psg[n], &chips[n], data);
		break;
	case 0xA0E0: case 0xA0F0:
		board.soundAsks = !n;
		break;
	default:
		break;
	}
}

static uint8_t controls(unsigned port) {
	return (uint8_t) *hw.port[port ? IN1 : IN0];
}

static uint8_t switches(unsigned port) {
	return (uint8_t) *hw.port[port ? DSW2 : DSW1];
}

static void beat(int64_t now) {
	(void) now;
	board.sound.nmi |= board.soundAsks && !board.sound.held;
	board.beatAt += hw.machine->beat;
	board.sound.event = arcCycles(&board.soundClock, board.beatAt);
}

// --- The picture ---

static struct ArcCell tileCell(unsigned column, unsigned row) {
	unsigned const at = row * COLUMNS + column, look = board.tileColor[at];
	return hw.machine->first ? (struct ArcCell) { board.tile[at] | (look & 3) << 8, hw.tilePens[look >> 3 & 15], false, false }
		: (struct ArcCell) { board.tile[at] | (look & 15) << 8, hw.tilePens[look >> 4], false, false };
}

static struct ArcCell clearCell(unsigned column, unsigned row) {
	unsigned const at = row * COLUMNS + column, look = board.tileColor[at];
	return (struct ArcCell) { board.tile[at] | (look & 3) << 8, hw.clearPens[look >> 3 & 15], false, false };
}

static struct ArcCell characterCell(unsigned column, unsigned row) {
	unsigned const at = row * COLUMNS + column, look = board.characterColor[at];
	return (struct ArcCell) { board.character[at] | (look & 3) << 8, hw.characterPens[look >> 2], false, false };
}

// The sprites of the list, or on perfrman's board those of one of four places in the order. They come a line early and two dots late, turned
// round or not. (On perfrman's MAME turns them round the middle of a wider picture.)
static void spritesDraw(struct ArcCanvas* c, int place) {
	int const mirror = hw.machine->first && !arcMameLike ? 244 : 284;
	for (const uint8_t* s = board.taken; s < board.taken + RAM; s += SPRITE_BYTES) {
		uint8_t const look = s[2];
		int x = s[1] - 13, y = s[3] - 17;
		if (place >= 0 && look >> 6 != place) {
			continue;
		}
		x += place >= 0 ? 0 : (look & 1) << 8;
		if (board.turned) {
			x = mirror - x, y = (206 - y) & 0xFF;
			y -= y > 248 && !(place >= 0 && arcMameLike) ? 256 : 0;
		}
		unsigned const color = place >= 0 ? (look >> 1 & 3u) | (look << 2 & 4u) | (unsigned) board.palette << 3 : look >> 1 & 15u;
		arcDraw(c, &hw.sprites, s[0] | (place >= 0 ? 0 : (look & 0xC0u) << 2), hw.spritePens[color], board.turned, board.turned, x, y);
	}
}

static void show(void) {
	static uint16_t dots[MOST_WIDTH * HEIGHT];
	int const width = hw.machine->width;
	bool const turned = board.turned;
	unsigned const top = turned ? 0 : TOP;
	struct ArcCanvas canvas = { .dots = dots, .width = width, .height = HEIGHT, .right = width, .bottom = HEIGHT };
	if (hw.machine->first) {
		arcMap(&canvas, &hw.tiles, COLUMNS, ROWS, 0, top, turned, turned, tileCell);
		spritesDraw(&canvas, 0);
		spritesDraw(&canvas, 1);
		arcMap(&canvas, &hw.tiles, COLUMNS, ROWS, 0, top, turned, turned, clearCell);
		spritesDraw(&canvas, 2);
		spritesDraw(&canvas, 3);
	} else {
		arcMap(&canvas, &hw.tiles, COLUMNS, ROWS, (board.scrollX[1] & 1u) << 8 | board.scrollX[0], top + 1 + board.scrollY, turned, turned, tileCell);
		spritesDraw(&canvas, -1);
		arcMap(&canvas, &hw.characters, COLUMNS, ROWS, 0, top, turned, turned, characterCell);
	}
	arcCanvasShow(&canvas, 0, 0, hw.colors);
}

// --- Loading ---

static void clocksSet(void) {
	const struct Machine* const m = hw.machine;
	board.clock.hertz = (uint64_t) m->main * arcCpuPercent / 100, board.soundClock.hertz = m->sound;
	board.guardClock.hertz = m->sound / GUARD_CLOCKS, board.psgClock.hertz = m->psg / PSG_CLOCKS;
	board.clock.base = board.soundClock.base = board.guardClock.base = board.psgClock.base = m->hertz;
}

static void stateLoaded(void) {
	const struct Machine* const m = hw.machine;
	arcZ80Loaded(&board.cpu);
	arcZ80Loaded(&board.sound);
	board.clock.rest %= m->hertz, board.soundClock.rest %= m->hertz, board.guardClock.rest %= m->hertz, board.psgClock.rest %= m->hertz;
	clocksSet();
	if (guarded()) {
		taitoGuardLoaded();
	}
	for (unsigned n = 0; n < 2; n++) {
		psgLoaded(&board.psg[n]);
		arcStreamLoaded(&notes[n]);
	}
	board.turned &= 1, board.palette &= 1, board.bank &= 1, board.asks &= 1, board.soundAsks &= 1, board.late &= 1, board.asked %= 12;
	board.beatAt = board.beatAt > m->beat ? m->beat : board.beatAt;
	board.sound.event = arcCycles(&board.soundClock, board.beatAt);
	bankSet();
}

static bool tilesLoad(struct ArcTiles* to, const char* tag, unsigned planes, unsigned side) {
	const struct ArcMemory* const from = arcMemory(tag);
	uint32_t const bytes = side * side / 8;
	if (!from || from->size < planes * bytes) {
		return false;
	}
	struct ArcLayout layout = { .width = (uint8_t) side, .height = (uint8_t) side, .planes = (uint8_t) planes,
		.count = (uint32_t) (from->size / planes / bytes), .step = bytes * 8 };
	for (unsigned i = 0; i < planes; i++) {
		layout.plane[i] = (uint32_t) (from->size / planes * 8 * i);
	}
	for (unsigned i = 0; i < side; i++) {
		layout.x[i] = i, layout.y[i] = side * i;
	}
	return arcTilesLoad(to, from, &layout);
}

// What a color PROM's four bits come to through 2200, 1000, 470 and 220 ohms
static uint32_t levelOf(uint8_t prom) {
	return (prom & 1u) * 0x0E + (prom >> 1 & 1u) * 0x1F + (prom >> 2 & 1u) * 0x43 + (prom >> 3 & 1u) * 0x8F;
}

static void pensSet(const uint8_t* proms) {
	unsigned const dots = hw.machine->first ? 8 : 16, sprites = hw.machine->first ? SPRITE_COLORS : 0;
	for (unsigned i = 0; i < COLORS; i++) {
		hw.colors[i] = levelOf(proms[i]) << 16 | levelOf(proms[COLORS + i]) << 8 | levelOf(proms[2 * COLORS + i]);
	}
	for (unsigned color = 0; color < 16; color++) {
		for (unsigned dot = 0; dot < dots; dot++) {
			hw.tilePens[color][dot] = (uint16_t) (color * dots + dot);
			hw.clearPens[color][dot] = dot ? hw.tilePens[color][dot] : ARC_CLEAR;
			hw.spritePens[color][dot] = dot ? (uint16_t) (sprites + color * dots + dot) : ARC_CLEAR;
		}
	}
	for (unsigned color = 0; color < 64; color++) {
		for (unsigned dot = 0; dot < 4; dot++) {
			hw.characterPens[color][dot] = dot ? (uint16_t) (color * 4 + dot) : ARC_CLEAR;
		}
	}
}

static void unload(void) {
	arcTilesFree(&hw.tiles);
	arcTilesFree(&hw.sprites);
	arcTilesFree(&hw.characters);
	memset(&hw, 0, sizeof(hw));
}

static bool partsLoad(void) {
	const struct Machine* const m = hw.machine;
	struct ArcMemory* const program = arcMemory("maincpu");
	const struct ArcMemory *const sound = arcMemory("audiocpu"), *const proms = arcMemory("proms");
	const struct ArcMemory* const guard = guarded() ? arcMemory(m->guard == CHIP_ALONE ? "mcu" : "bmcu:mcu") : NULL;
	bool good = program && program->size >= BANKS + (m->banked ? 2 * BANK : 0) && sound && sound->size >= 0x2000 && proms && proms->size >= 3 * COLORS
		&& (!guarded() || (guard && guard->size >= 0x800));
	if (m->first) {
		good = good && tilesLoad(&hw.tiles, "gfx1", 3, 8) && tilesLoad(&hw.sprites, "gfx2", 3, 16);
	} else {
		good = good && tilesLoad(&hw.characters, "gfx1", 2, 8) && tilesLoad(&hw.tiles, "gfx2", 4, 8) && tilesLoad(&hw.sprites, "gfx3", 4, 16);
	}
	if (!good) {
		return false;
	}
	pensSet(proms->data);
	hw.banks = program->data + BANKS;
	if (m->guard == COUNTER) {
		// It looks for what the sound Z80 says of its ROM so soon after its own test that nothing can be there yet. How it is held up on the board isn't
		// known, unless the PAL's bits take their time. As on MAME, it doesn't look.
		program->data[0x6D56] = 0xC3;
	}

	memset(&bus, 0, sizeof(bus));
	bus.readOther = mainRead, bus.writeOther = mainWrite, bus.in = portIn, bus.out = portOut;
	arcZ80Map(&bus, 0x0000, m->first || m->banked ? 0x7FFF : 0xBFFF, program->data, NULL);
	hw.base = m->first ? 0x8000 : 0xC000;
	arcZ80Map(&bus, hw.base, hw.base + 0x7FF, board.ram, board.ram);
	arcZ80Map(&bus, hw.base + 0x1000, hw.base + 0x17FF, board.tile, board.tile);
	arcZ80Map(&bus, hw.base + 0x1800, hw.base + 0x1FFF, board.tileColor, board.tileColor);
	arcZ80Map(&bus, hw.base + 0x2000, hw.base + 0x27FF, board.sprite, board.sprite);
	if (!m->first) {
		arcZ80Map(&bus, 0xF000, 0xF7FF, board.character, board.character);
		arcZ80Map(&bus, 0xF800, 0xFFFF, board.characterColor, board.characterColor);
	}
	if (m->crossed) {
		arcZ80Map(&bus, 0xEC00, 0xEFFF, program->data + 0xEC00, NULL);
	}
	memset(&soundBus, 0, sizeof(soundBus));
	soundBus.readOther = soundRead, soundBus.writeOther = soundWrite, soundBus.event = beat;
	arcZ80Map(&soundBus, 0x0000, 0x1FFF, sound->data, NULL);
	arcZ80Map(&soundBus, hw.base + RAM, hw.base + 2 * RAM - 1, board.shared, board.shared);
	if (!m->first) {
		arcZ80Map(&soundBus, 0xD000, 0xFFFF, board.soundRam, board.soundRam);
	}
	chips[0] = (struct PsgWiring) { .steps = m->steps, .in = controls }, chips[1] = (struct PsgWiring) { .steps = m->steps, .in = switches };
	if (guarded()) {
		wiring = (struct TaitoGuardWiring) { .program = guard->data, .inverted = m->guard == CHIP_INVERTED, .out = guardOut };
		taitoGuardWire(&board.guard, &wiring);
	}
	return true;
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "IN0", "IN1", "DSW1", "DSW2" };
	memset(&hw, 0, sizeof(hw));
	for (size_t i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		hw.machine = !strcmp(arcGame.set->machine, machines[i].name) ? &machines[i] : hw.machine;
	}
	if (!hw.machine || !partsLoad()) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	const struct Machine* const m = hw.machine;
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	hw.blank = (uint32_t) (LINES - HEIGHT) * m->line, hw.frame = (uint32_t) LINES * m->line;

	arcOutput.width = m->width, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) m->hertz / hw.frame;
	arcOutput.soundRate = (double) m->psg / PSG_CLOCKS / m->steps;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = (struct ArcWork) { board.ram, RAM, hw.base };
	uint8_t* const watched[] = { board.ram, board.shared, board.tile, board.tileColor, board.sprite, board.character, board.characterColor };
	for (unsigned i = 0; i < sizeof(watched) / sizeof(watched[0]); i++) {
		arcWatched[i] = (struct ArcWork) { watched[i], RAM, i < 5 ? hw.base + i * RAM : 0xF000 + (i - 5) * RAM };
	}
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&notes[0]);
	arcStreamPart(&notes[1]);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	arcZ80Power(&board.cpu);
	arcZ80Power(&board.sound);
	if (guarded()) {
		taitoGuardPower();
	}
	for (unsigned n = 0; n < 2; n++) {
		psgPower(&board.psg[n]);
		arcStreamSet(&notes[n], arcOutput.soundRate, arcOutput.soundRate, 0.25 * 0.5);
	}
	// The latch starts with zeros
	board.sound.held = 1, board.turned = hw.machine->turns;
	board.beatAt = hw.machine->beat;
	board.sound.event = arcCycles(&board.soundClock, board.beatAt);
	bankSet();
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

// From one blank's start to the next. The sprites are taken at the blank's end.
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	clocksSet();
	board.cpu.irq |= board.asks && !board.late;
	board.late = 0;
	arcZ80Run(&board.cpu, &bus, arcCycles(&board.clock, hw.blank));
	memcpy(board.taken, board.sprite, sizeof(board.taken));
	arcZ80Run(&board.cpu, &bus, arcCycles(&board.clock, hw.frame));
	soundTo(hw.frame);
	guardTo(hw.frame);
	show();

	int64_t const steps = arcClockFrame(&board.psgClock, hw.frame);
	psgTo(&board.psg[0], &chips[0], steps, &notes[0]);
	psgTo(&board.psg[1], &chips[1], steps, &notes[1]);
	unsigned const n = notes[0].count - 1;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&notes[0], sums, n);
	arcStreamMix(&notes[1], sums, n);
	arcSoundFinish(sums, n);
	arcZ80Frame(&board.cpu, arcClockFrame(&board.clock, hw.frame));
	arcZ80Frame(&board.sound, arcClockFrame(&board.soundClock, hw.frame));
	board.beatAt -= hw.frame;
	psgFrame(&board.psg[0], steps);
	psgFrame(&board.psg[1], steps);
	if (guarded()) {
		board.guard.cpu.clock -= arcClockFrame(&board.guardClock, hw.frame);
	}
}

static void mode(void) {
}

const struct ArcBoard slapfghtBoard = { "Toaplan's boards of 1985 and 1986", load, unload, power, frame, mode };
