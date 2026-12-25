/* Copyright (c) Nicola Salmoria
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's kaneko/galpanic.cpp and expro02.cpp (BSD-3-Clause). */

// Kaneko's PAMERA-04 and EXPRO-02 of 1990, and the boards that Comad and others built after the second: a 68000 that draws two pictures of 256 x 256 dots
// itself, one of 32,768 colors behind and one of the palette's in front, a Kaneko chip's sprites and on some a VIEW2's maps over them, and an MSM6295.

#include "panic.h"
#include "calc.h"
#include "dog.h"
#include "kanspr.h"
#include "pandora.h"
#include "side.h"
#include "view2.h"

#include <stdio.h>
#include <string.h>

enum {
	SIDE = 256, HEIGHT = 224, DOTS = SIDE * SIDE,
	HERTZ = 12000000, LINE = 768, LINES = 262,           // 15.625 kHz
	EXPRO_HERTZ = 16000000, EXPRO_LINE = 1023,           // and what MAME has for the second kind, where the first has 60 Hz and 256 lines
	RAM = 0x8000, MORE = 0xF800, COLORS = 0x800, LIST = 0x800,
};
enum Kind { PLAIN_RAM, MORE_RAM, FRONT, BACK, PALETTE, LIST_RAM, MAPS, MAP_CHIP, MAP_BANK, MAP_BANK_2, SPRITE_CHIP, PORTS, LINE_READ, VOICE, VOICE_HIGH, VOICE_GUESSED,
	BANK, LOCKS, CALC };
struct Place {
	uint32_t first, last;
	enum Kind kind;
};
static const struct Place galpanic[] = { { 0x400000, 0x400001, VOICE }, { 0x500000, 0x51FFFF, FRONT }, { 0x520000, 0x53FFFF, BACK }, { 0x600000, 0x6007FF, PALETTE },
	{ 0x700000, 0x701FFF, LIST_RAM }, { 0x702000, 0x704FFF, MORE_RAM }, { 0x800000, 0x800005, PORTS }, { 0x900000, 0x900001, BANK }, { 0xA00000, 0xA00001, LOCKS },
	{ 0xE00000, 0xE00015, CALC }, { 0, 0, PLAIN_RAM } };
#define PICTURE { 0x500000, 0x51FFFF, FRONT }, { 0x520000, 0x53FFFF, BACK }, { 0x600000, 0x600FFF, PALETTE }, { 0x700000, 0x700FFF, LIST_RAM }, \
	{ 0x800000, 0x800005, PORTS }, { 0x900000, 0x900001, BANK }
#define VIEW { 0x580000, 0x583FFF, MAPS }, { 0x680000, 0x68001F, MAP_CHIP }, { 0xD80000, 0xD80001, MAP_BANK_2 }, { 0xE80000, 0xE80001, MAP_BANK }
static const struct Place expro02[] = { PICTURE, VIEW, { 0x780000, 0x78001F, SPRITE_CHIP }, { 0x400000, 0x400001, VOICE }, { 0xC80000, 0xC8FFFF, PLAIN_RAM },
	{ 0xE00000, 0xE00015, CALC }, { 0, 0, PLAIN_RAM } };
static const struct Place fantasia[] = { PICTURE, VIEW, { 0x780000, 0x78001F, SPRITE_CHIP }, { 0xC80000, 0xC8FFFF, PLAIN_RAM }, { 0xF00000, 0xF00001, VOICE_HIGH },
	{ 0, 0, PLAIN_RAM } };
static const struct Place newfant[] = { PICTURE, { 0x780000, 0x78001F, SPRITE_CHIP }, { 0x80000A, 0x80000D, LINE_READ }, { 0xC00000, 0xC0FFFF, MORE_RAM },
	{ 0xC80000, 0xC8FFFF, PLAIN_RAM }, { 0xF00000, 0xF00001, VOICE_GUESSED }, { 0xF80000, 0xF80001, VOICE_GUESSED }, { 0, 0, PLAIN_RAM } };
static const struct Place fantsia2[] = { PICTURE, { 0x780000, 0x78001F, SPRITE_CHIP }, { 0x800008, 0x800009, LINE_READ }, { 0xC80000, 0xC80001, VOICE_GUESSED },
	{ 0xF80000, 0xF8FFFF, PLAIN_RAM }, { 0, 0, PLAIN_RAM } };
static const struct Place supmodl2[] = { PICTURE, { 0x780000, 0x78001F, SPRITE_CHIP }, { 0x800006, 0x80000B, LINE_READ }, { 0xC80000, 0xC80001, VOICE_GUESSED },
	{ 0xF80000, 0xF8FFFF, PLAIN_RAM }, { 0, 0, PLAIN_RAM } };
static const struct Place galhustl[] = { PICTURE, { 0xD00000, 0xD00001, VOICE_HIGH }, { 0xE80000, 0xE8FFFF, PLAIN_RAM }, { 0, 0, PLAIN_RAM } };
static const struct Place zipzap[] = { PICTURE, { 0x701000, 0x71FFFF, MORE_RAM }, { 0xC00000, 0xC00001, VOICE_GUESSED }, { 0xC80000, 0xC8FFFF, PLAIN_RAM },
	{ 0, 0, PLAIN_RAM } };
static const struct Place supmodel[] = { PICTURE, { 0x780000, 0x78001F, SPRITE_CHIP }, { 0x800006, 0x800009, LINE_READ }, { 0xC80000, 0xC8FFFF, PLAIN_RAM },
	{ 0xF80000, 0xF80001, VOICE_GUESSED }, { 0, 0, PLAIN_RAM } };
static const struct Place smissw[] = { PICTURE, { 0x780000, 0x78001F, SPRITE_CHIP }, { 0x800006, 0x800007, LINE_READ }, { 0x80000E, 0x80000F, LINE_READ },
	{ 0xC00000, 0xC0FFFF, PLAIN_RAM }, { 0xF00000, 0xF00001, VOICE_GUESSED }, { 0, 0, PLAIN_RAM } };

enum Look { PANDORA, KANEKO, COPIED };                    // the sprites' chip: Kaneko's first, its second, or one that others made after it
enum View { NO_VIEW, VIEW2, VIEW2_TURNED };
static const struct Machine {
	const char* name;
	uint32_t hertz;                                       // the 68000's
	const struct Place* places;
	enum Look look;
	enum View view;
	bool calc;                                            // it has a CALC1
	uint32_t voiceHertz;
	bool voiceFast;
} machines[] = {
	{ "galpanic", 12000000, galpanic, PANDORA, NO_VIEW, false, 2000000, false },
	{ "galpanica", 12000000, galpanic, PANDORA, NO_VIEW, true, 2000000, false },
	{ "expro02", 12000000, expro02, KANEKO, VIEW2, true, 2000000, false },
	{ "comad", 12000000, fantasia, KANEKO, VIEW2_TURNED, false, 2000000, false },
	{ "fantasia", 10000000, newfant, KANEKO, NO_VIEW, false, 2000000, false },
	{ "supmodel", 12000000, supmodel, KANEKO, NO_VIEW, false, 1584000, true },
	{ "smissw", 12000000, smissw, KANEKO, NO_VIEW, false, 2000000, false },
	{ "fantsia2", 12000000, fantsia2, KANEKO, NO_VIEW, false, 2000000, false },
	{ "supmodl2", 12000000, supmodl2, KANEKO, NO_VIEW, false, 2000000, false },
	{ "galhustl", 12000000, galhustl, COPIED, NO_VIEW, false, 1056000, true },
	{ "zipzap", 12000000, zipzap, COPIED, NO_VIEW, false, 1056000, true },
};

static struct {
	const struct Machine* machine;
	const uint32_t* ports[3];
	struct View2Wiring maps;
	struct KanSpritesWiring sprites;                      // (its tiles are the other chips' too)
	struct PandoraWiring pandora;
	uint16_t pens[16][16];
	uint8_t levels[VIEW2_DEPTHS];
	uint32_t ticks, line, lines;                          // a second's, a line's, and those of a frame
} hw;
static struct {
	struct Arc68k m68;
	struct ArcClock clock;
	struct Dog dog;
	uint16_t ram[RAM], more[MORE], front[DOTS], back[DOTS], color[COLORS], list[LIST];
	uint16_t mapBank[2];
	uint8_t asks[6];                                      // each level of interrupt
	uint8_t bank;                                         // of the MSM6295's ROM
	uint8_t late;
	uint8_t spare[4];
} board;
static struct View2 maps;
static struct KanSprites sprites;
static struct Pandora pandora;
static struct Calc calc;
static struct Arc68kBus bus;

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arc68kNow());
}

static uint32_t voicePlace(unsigned n, uint32_t at) {
	enum { FIXED = 0x30000, BANKED = 0x10000 };
	(void) n;
	return at < FIXED ? at : board.bank * (uint32_t) BANKED + at % BANKED;
}

static uint32_t tilePlace(unsigned map, uint32_t tile) {
	return tile + board.mapBank[map];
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

static uint16_t readOther(uint32_t address, uint16_t mask) {
	const struct Place* const p = placeOf(address);
	unsigned const at = p ? (address - p->first) >> 1 : 0;
	bool const high = mask & 0xFF00;
	switch (p ? p->kind : PLAIN_RAM) {
	case PALETTE: return board.color[at];
	case LIST_RAM: return at < PANDORA_LIST ? pandora.list[at] * 0x101 : 0;
	case MAP_CHIP: return maps.registers[at];
	case SPRITE_CHIP: return sprites.registers[at];
	case PORTS: return (uint16_t) *hw.ports[at];
	case LINE_READ: return (uint16_t) (((HEIGHT + nowTicks() / hw.line) % hw.lines & 7) << 8);
	case VOICE: return sideOkiRead(nowTicks(), 0);
	case VOICE_HIGH: return (uint16_t) (sideOkiRead(nowTicks(), 0) << 8);
	// (A program waits here for a voice to be playing that it has just started. Some of its phrases are a single byte, which MAME's MSM6295 doesn't
	// play, and so MAME gives random numbers.)
	case VOICE_GUESSED: return !high ? 0 : (uint16_t) ((arcMameLike ? calcRandom(&calc) : sideOkiRead(nowTicks(), 0)) << 8);
	case CALC:
		if (!hw.machine->calc) {
			return 0;
		} else if (!at) {
			dogHears(&board.dog, nowTicks(), hw.ticks);
		}
		return calcRead(&calc, CALC1, at);
	default: return 0;
	}
}

static void bankSet(uint8_t data) {
	sideOkiTo(nowTicks(), 0);
	board.bank = data & 15;
	if (hw.machine->look == PANDORA) {
		pandora.keeps = !(data & 0x80);
	}
}

static void writeOther(uint32_t address, uint16_t data, uint16_t mask) {
	const struct Place* const p = placeOf(address);
	unsigned const at = p ? (address - p->first) >> 1 : 0;
	bool const low = mask & 0x00FF, high = mask & 0xFF00;
	enum Kind const kind = p ? p->kind : PLAIN_RAM;
	switch (kind) {
	case PALETTE: put(&board.color[at], data, mask); break;
	case LIST_RAM:
		if (at < PANDORA_LIST) {
			pandora.list[at] = (uint8_t) (low ? data : data >> 8);
		}
		break;
	case MAP_CHIP: put(&maps.registers[at], data, mask); break;
	case MAP_BANK: case MAP_BANK_2:
		if (low) {
			board.mapBank[kind == MAP_BANK_2] = (uint16_t) (data << 8);
		}
		break;
	case SPRITE_CHIP: put(&sprites.registers[at], data, mask); break;
	case VOICE:
		if (low) {
			sideOkiWrite(nowTicks(), 0, (uint8_t) data);
		}
		break;
	case VOICE_HIGH: case VOICE_GUESSED:
		if (high) {
			sideOkiWrite(nowTicks(), 0, (uint8_t) (data >> 8));
		}
		break;
	case BANK:
		if (high) {
			bankSet((uint8_t) (data >> 8));
		}
		break;
	case LOCKS:
		if (high) {
			arcCoinLocks(3, (unsigned) ~data >> 10 & 3);
		}
		break;
	case CALC:
		if (hw.machine->calc) {
			calcWrite(&calc, CALC1, at, data);
		}
		break;
	default: break;
	}
}

static void askSet(void) {
	int level = 5;
	while (level && !board.asks[level]) {
		level--;
	}
	arc68kIrq(&board.m68, level);
}

static void acknowledge(int level) {
	board.asks[level < 6 ? level : 0] = 0;
	askSet();
}

// --- The picture ---

enum { NOTHING = 0xFFFF };

static uint32_t colorOf(uint16_t x) {
	unsigned const green = x >> 11, red = x >> 6 & 31, blue = x >> 1 & 31;
	return (red << 3 | red >> 2) << 16 | (green << 3 | green >> 2) << 8 | (blue << 3 | blue >> 2);
}

// The two that the 68000 draws. In front, bit 0 of a color says that it can be seen through; on the first board it is color 0.
static void picturesLine(int y, uint32_t* out) {
	const uint16_t *const back = board.back + y * SIDE, *const front = board.front + y * SIDE;
	for (int x = 0; x < SIDE; x++) {
		if (hw.machine->look == PANDORA) {
			uint16_t const dot = front[x];
			out[x] = colorOf(!dot ? back[x] : dot < 1024 ? board.color[dot] : (uint16_t) ((dot - 1024) << 1));
		} else {
			uint16_t const color = board.color[front[x] & (COLORS - 1)];
			out[x] = colorOf(color & 1 ? back[x] : color);
		}
	}
}

static void copiedDraw(struct ArcCanvas* c) {
	enum { LINKED = 0x6000 };
	int x = 0, y = 0;
	for (const uint16_t* s = board.list; s < board.list + LIST; s += 4) {
		bool const linked = (s[0] & LINKED) == LINKED;
		x = (s[2] >> 6) + (linked ? x : 0), y = (s[3] >> 6) + (linked ? y : 0);
		x = (x & 0x1FF) - (x & 0x200), y = (y & 0x1FF) - (y & 0x200);
		arcDraw(c, &hw.sprites.tiles, s[1] & 0x1FFF, hw.pens[s[0] >> 2 & 15], s[0] >> 1 & 1, s[0] & 1, x, y);
	}
}

static void show(void) {
	static uint16_t copied[SIDE * HEIGHT];
	struct ArcCanvas canvas = { .dots = copied, .width = SIDE, .height = HEIGHT };
	enum Look const look = hw.machine->look;
	if (look == KANEKO) {
		kanSpritesDraw(&sprites, &hw.sprites, board.list, LIST);
	}
	if (arcPictureSkipped) {  // (what the sprites' chip has drawn stays for the next picture)
		return;
	}
	if (look == COPIED) {
		arcCanvasStart(&canvas, NOTHING);
		copiedDraw(&canvas);
	}
	for (int y = 0; y < HEIGHT; y++) {
		uint16_t dots[SIDE];
		uint8_t front[SIDE] = { 0 };
		uint32_t* const out = arcPicture + y * SIDE;
		const uint8_t* const sprite = pandora.dots[pandora.seen] + y * PANDORA_SIDE;
		for (int x = 0; x < SIDE; x++) {
			dots[x] = look == COPIED ? copied[y * SIDE + x] : look == PANDORA && sprite[x] ? SIDE + sprite[x] : NOTHING;
		}
		if (hw.machine->view) {
			view2Line(&maps, &hw.maps, y, SIDE, dots, front);
		}
		if (look == KANEKO) {
			kanSpritesLine(&sprites, &hw.sprites, y, dots, front, hw.levels);
		}
		picturesLine(y, out);
		for (int x = 0; x < SIDE; x++) {
			out[x] = dots[x] == NOTHING ? out[x] : colorOf(board.color[dots[x] % COLORS]);
		}
	}
}

// --- Loading ---

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) hw.machine->hertz * arcCpuPercent / 100, board.clock.base = hw.ticks;
}

static void stateLoaded(void) {
	arc68kLoaded(&board.m68);
	board.clock.rest %= hw.ticks;
	clocksSet();
	dogLoaded(&board.dog, hw.ticks);
	board.late &= 1, board.bank &= 15;
	kanSpritesLoaded(&sprites);
	pandoraLoaded(&pandora);
	sideLoaded();
}

static uint32_t linesCrossed(uint32_t x, const uint8_t from[24]) {
	uint32_t out = 0;
	for (unsigned i = 0; i < 24; i++) {
		out = out << 1 | (x >> from[i] & 1);
	}
	return out;
}

// The first boards have the maps' tiles scrambled in their ROMs.
static bool tilesUnscrambled(void) {
	static const uint8_t before[24] = { 23, 22, 21, 20, 19, 18, 15, 9, 10, 8, 7, 12, 13, 16, 17, 6, 5, 4, 3, 14, 11, 2, 1, 0 };
	static const uint8_t after[24] = { 23, 22, 21, 20, 19, 18, 9, 10, 17, 4, 11, 12, 3, 15, 16, 14, 13, 8, 7, 6, 5, 2, 1, 0 };
	enum { TURNED = 0x528F, ADDED = 0x43, LOW = 0x1FF, TAKEN = 0x9600, UPPER = 0x1FE00, LONGS = 0x80000 };
	const struct ArcMemory* const from = arcMemory("gfx3");
	struct ArcMemory* const to = arcMemory("view2");
	if (strcmp(arcGame.set->init, "expro02") || !from) {
		return true;
	}
	if (!to || from->size < LONGS * 4 || to->size < LONGS * 4) {
		return false;
	}
	for (uint32_t i = 0; i < LONGS; i++) {
		uint32_t at = linesCrossed(i, before) ^ TURNED;
		at = (at & ~(uint32_t) LOW) | ((at + ADDED) & LOW);
		at = (at & ~(uint32_t) UPPER) | ((at - TAKEN) & UPPER);
		memcpy(to->data + 4 * i, from->data + 4 * (linesCrossed(at, after) % LONGS), 4);
	}
	return true;
}

static bool picturesLoad(void) {
	const struct Machine* const m = hw.machine;
	if (m->view) {
		bool const turned = m->view == VIEW2_TURNED;
		hw.maps = (struct View2Wiring) { .tile = tilePlace, .colors = 0x400, .right = turned ? -256 : 0x5B, .down = turned ? -216 : 8, .turns = turned, .chips = 1 };
		if (!tilesUnscrambled() || !view2Load(&hw.maps, "view2")) {
			return false;
		}
	}
	view2Levels(hw.levels, 1, false);
	hw.sprites = (struct KanSpritesWiring) { .down = -64, .width = SIDE, .height = HEIGHT, .across = 512, .colors = 0x100, .over = { 8, 8, 8, 8 } };
	hw.pandora = (struct PandoraWiring) { .tiles = &hw.sprites.tiles, .down = -16 };
	for (unsigned i = 0; i < 16; i++) {
		for (unsigned dot = 0; dot < 16; dot++) {
			hw.pens[i][dot] = dot ? (uint16_t) (hw.sprites.colors + i * 16 + dot) : ARC_CLEAR;
		}
	}
	return kanSpritesLoad(&hw.sprites, m->look == PANDORA ? "sprites" : "kan_spr");
}

static void* memoryOf(enum Kind kind) {
	switch (kind) {
	case PLAIN_RAM: return board.ram;
	case MORE_RAM: return board.more;
	case FRONT: return board.front;
	case BACK: return board.back;
	case PALETTE: return board.color;
	case LIST_RAM: return hw.machine->look == PANDORA ? NULL : board.list;
	case MAPS: return maps.memory;
	default: return NULL;
	}
}

static bool partsLoad(void) {
	static const struct { const char* tag; uint32_t first, most; } roms[] = {
		{ "maincpu", 0, 0x500000 }, { "user2", 0x080000, 0x080000 }, { "user1", 0x100000, 0x300000 }, { "maincpudata", 0x200000, 0x100000 } };
	const struct Machine* const m = hw.machine;
	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.acknowledge = acknowledge;
	for (unsigned i = 0; i < sizeof(roms) / sizeof(roms[0]); i++) {
		struct ArcMemory* const rom = arcMemory(roms[i].tag);
		if (rom) {
			arcWordsToHost(rom->data, rom->size);
			arc68kMap(&bus, roms[i].first, roms[i].first + (uint32_t) (rom->size < roms[i].most ? rom->size : roms[i].most) - 1, rom->data, NULL);
		} else if (!i) {
			return false;
		}
	}
	for (const struct Place* p = m->places; p->last; p++) {
		void* const memory = memoryOf(p->kind);
		if (memory && (p->last + 1 - p->first) % 0x1000 == 0) {
			arc68kMap(&bus, p->first, p->last, memory, memory);
		}
		if (p->kind == (m->look == PANDORA ? BACK : PLAIN_RAM)) {
			arcWork = (struct ArcWork) { memory, p->last + 1 - p->first, p->first };
		}
	}
	struct Side const with = { .ticks = hw.ticks, .oki = { { "oki", m->voiceHertz, m->voiceFast, 1.0 } }, .place = voicePlace };
	return picturesLoad() && sideLoad(&with);
}

static void unload(void) {
	arcTilesFree(&hw.maps.tiles);
	arcTilesFree(&hw.sprites.tiles);
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	static const char* const tags[3] = { "DSW1", "DSW2", "SYSTEM" };
	memset(&hw, 0, sizeof(hw));
	for (size_t i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		hw.machine = !strcmp(arcGame.set->machine, machines[i].name) ? &machines[i] : hw.machine;
	}
	bool const first = hw.machine && hw.machine->look == PANDORA;
	hw.lines = arcMameLike && first ? 256 : LINES, hw.line = arcMameLike && !first ? EXPRO_LINE : LINE;
	hw.ticks = !arcMameLike ? HERTZ : first ? 60 * 256 * LINE : EXPRO_HERTZ;
	if (!hw.machine || !partsLoad()) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	for (unsigned i = 0; i < 3; i++) {
		hw.ports[i] = arcPort(tags[i]);
	}
	arcOutput.width = SIDE, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) hw.ticks / hw.line / hw.lines;
	arcOutput.aspect = 4.0 / 3.0;
	arcWatched[0] = first ? (struct ArcWork) { (uint8_t*) (board.back + DOTS / 2), DOTS, 0x530000 } : (struct ArcWork) { (uint8_t*) board.ram, sizeof(board.ram), arcWork.address };
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.color, sizeof(board.color), 0 };
	arcWatched[2] = (struct ArcWork) { first ? pandora.list : (uint8_t*) board.list, PANDORA_LIST, 0 };
	arcStatePart(&maps, sizeof(maps), NULL);
	arcStatePart(&sprites, sizeof(sprites), NULL);
	arcStatePart(&pandora, sizeof(pandora), NULL);
	arcStatePart(&calc, sizeof(calc), NULL);
	arcStatePart(&board, sizeof(board), stateLoaded);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	memset(&maps, 0, sizeof(maps));
	clocksSet();
	kanSpritesPower(&sprites);
	pandoraPower(&pandora);
	calcPower(&calc);
	sidePower();
	arc68kPower(&board.m68, &bus);
	dogPower(&board.dog, hw.machine->calc, hw.ticks);
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

// (The programs of the boards with a CALC1 begin with a mark in their RAM and wait for the watchdog. Only what they find that mark in is a start.)
static void runTo(uint32_t ticks) {
	for (int64_t at = board.dog.bites; at <= ticks; at = board.dog.bites) {
		arc68kRun(&board.m68, &bus, arcCycles(&board.clock, (uint64_t) at));
		if (board.dog.bites == at) {  // the program hasn't been heard on the way
			sideReset((uint64_t) at);
			pandoraPower(&pandora);
			arc68kReset(&board.m68, &bus);
			dogHears(&board.dog, (uint64_t) at, hw.ticks);
		}
	}
	arc68kRun(&board.m68, &bus, arcCycles(&board.clock, ticks));
}

static void ask(uint32_t line, int level) {
	runTo((line + hw.lines - HEIGHT) % hw.lines * hw.line);
	board.asks[level] = 1;
	askSet();
}

// From one blank's start to the next
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	bool const first = hw.machine->look == PANDORA;
	clocksSet();
	if (!board.late) {
		if (first) {
			pandoraBlank(&pandora, &hw.pandora);
		}
		ask(HEIGHT, 3);
	}
	board.late = 0;
	if (first) {
		ask(32, 5);
	} else {
		ask(0, 5);
		ask(112, 4);
	}
	uint32_t const end = hw.lines * hw.line;
	runTo(end);
	unsigned const n = sideFrame(end, sums);
	show();
	arcSoundFinish(sums, n);
	arc68kFrame(&board.m68, arcClockFrame(&board.clock, end));
	dogFrame(&board.dog, end);
}

static void mode(void) {
}

const struct ArcBoard panicBoard = { "Kaneko's PAMERA-04 and EXPRO-02, and boards after them", load, unload, power, frame, mode };
