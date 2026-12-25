/* Copyright (c) Bryan McPhail
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's dataeast/actfancr.cpp, dataeast/stadhero.cpp and dataeast/madmotor.cpp (BSD-3-Clause). */

// Data East's smaller boards of 1988 and 1989 with the same chips as dec0's: one, two or three BAC 06s and an MXC 06, and nothing that chooses
// what is over what. Two have a HuC6280 as their main processor, two a 68000.

#include "actfancr.h"
#include "bac06.h"
#include "decosound.h"
#include "../slices.h"

#include <stdio.h>
#include <string.h>

enum {
	BASE_HERTZ = 12000000, TICKS_LINE = 2 * 384, LINES = 272, TICKS_FRAME = TICKS_LINE * LINES, MICRO = 1000000,
	WIDTH = BAC06_WIDTH, TOP = 8, HEIGHT = 240, TICKS_BLANK = TICKS_LINE * (LINES - HEIGHT),
	RAM_SIZE = 0x4000, SPRITE_WORDS = 0x400, COLORS = 0x400, MAPS = 3, SPRITES = MAPS, NO_MAP = 0xFF,
};
enum Part { SPRITE_RAM = BAC06_MAP + 1, COLOR_RAM, SPARE_RAM };  // after enum Bac06Part
struct Where {
	uint32_t from, to;
	uint8_t map, part;
};
enum Port { ONE, TWO, SYSTEM, SWITCHES, SWITCHES_2, PORTS };

struct Tiles {
	const char* tag;
	uint8_t kind;                        // of its layout, below
	uint8_t wide;                        // struct Bac06Look's
};
enum Kind { NONE, SMALL_4, LARGE_4, SMALL_3, LARGE_3, LARGE_4_BACK, SMALL_PAIRS, LARGE_PAIRS };
struct Machine {
	const char* name;
	bool huc;                            // the main processor is a HuC6280
	uint32_t hertz;                      // its clock
	uint32_t romSize;
	uint32_t ram;                        // where its RAM is
	const struct Where* places;
	const char* ports[PORTS];
	uint8_t level;                       // of the blank's interrupt to a 68000
	uint8_t refresh;                     // what MAME takes for the picture's rate, and for its blank in microseconds
	uint16_t blank;
	struct Tiles tiles[MAPS + 1];        // of each map, and the sprites'
	uint16_t bases[MAPS + 1];            // where their colors begin
	uint8_t rear, middle, front;         // which map is behind, which over that, and which is over the sprites too
	uint8_t turns;                       // whose register turns the picture over
};
enum { TEXT_MAP = 1 };                   // stadhero: its text's RAM, which no chip draws from, but as one would

static const struct Where actfancrPlaces[] = {
	{ 0x060000, 0x060007, 0, BAC06_CONTROL }, { 0x060010, 0x06001F, 0, BAC06_SCROLL }, { 0x062000, 0x063FFF, 0, BAC06_MAP },
	{ 0x070000, 0x070007, 1, BAC06_CONTROL }, { 0x070010, 0x07001F, 1, BAC06_SCROLL }, { 0x072000, 0x0727FF, 1, BAC06_MAP },
	{ 0x100000, 0x1007FF, 0, SPRITE_RAM }, { 0x120000, 0x1205FF, 0, COLOR_RAM }, { 0 } };
static const struct Where triothepPlaces[] = {
	{ 0x040000, 0x040007, 1, BAC06_CONTROL }, { 0x040010, 0x04001F, 1, BAC06_SCROLL }, { 0x044000, 0x045FFF, 1, BAC06_MAP },
	{ 0x046400, 0x0467FF, 1, BAC06_ROWS },
	{ 0x060000, 0x060007, 0, BAC06_CONTROL }, { 0x060010, 0x06001F, 0, BAC06_SCROLL }, { 0x064000, 0x0647FF, 0, BAC06_MAP },
	{ 0x066400, 0x0667FF, 0, BAC06_ROWS },
	{ 0x120000, 0x1207FF, 0, SPRITE_RAM }, { 0x130000, 0x1305FF, 0, COLOR_RAM }, { 0 } };
static const struct Where stadheroPlaces[] = {
	{ 0x200000, 0x2007FF, TEXT_MAP, BAC06_MAP },
	{ 0x240000, 0x240007, 0, BAC06_CONTROL }, { 0x240010, 0x240017, 0, BAC06_SCROLL }, { 0x260000, 0x261FFF, 0, BAC06_MAP },
	{ 0x310000, 0x3107FF, 0, COLOR_RAM }, { 0xFFC000, 0xFFC7FF, 0, SPRITE_RAM }, { 0xFFC800, 0xFFCFFF, 0, SPRITE_RAM }, { 0 } };
static const struct Where madmotorPlaces[] = {
	{ 0x180000, 0x180007, 0, BAC06_CONTROL }, { 0x180010, 0x180017, 0, BAC06_SCROLL }, { 0x184000, 0x18407F, 0, BAC06_COLUMNS },
	{ 0x184080, 0x1843FF, 0, SPARE_RAM }, { 0x184400, 0x1847FF, 0, BAC06_ROWS }, { 0x188000, 0x189FFF, 0, BAC06_MAP },
	{ 0x190000, 0x190007, 1, BAC06_CONTROL }, { 0x190010, 0x190017, 1, BAC06_SCROLL }, { 0x198000, 0x1987FF, 1, BAC06_MAP },
	{ 0x1A0000, 0x1A0007, 2, BAC06_CONTROL }, { 0x1A0010, 0x1A0017, 2, BAC06_SCROLL }, { 0x1A4000, 0x1A4FFF, 2, BAC06_MAP },
	{ 0x3E8000, 0x3E87FF, 0, SPRITE_RAM }, { 0x3F0000, 0x3F07FF, 0, COLOR_RAM }, { 0 } };

static const struct Machine machines[] = {
	{ "actfancr", true, 21477272, 0x30000, 0x1F0000, actfancrPlaces, { "P1", "P2", "SYSTEM", "DSW1", "DSW2" }, 0, 60, 529,
		{ { "tiles", LARGE_4, 2 }, { "chars", SMALL_4, 0 }, { "", NONE, 0 }, { "sprites", LARGE_4, 0 } }, { 256, 0, 0, 512 }, 0, NO_MAP, 1, 1 },
	{ "triothep", true, 21477272, 0x40000, 0x1F0000, triothepPlaces, { "P1", "P2", "SYSTEM", "DSW1", "DSW2" }, 0, 60, 529,
		{ { "tiles", LARGE_4, 0 }, { "chars", SMALL_4, 0 }, { "", NONE, 0 }, { "sprites", LARGE_4, 0 } }, { 512, 0, 0, 256 }, 0, NO_MAP, 1, 1 },
	{ "stadhero", false, 10000000, 0x20000, 0xFF8000, stadheroPlaces, { "INPUTS", "", "COIN", "DSW", "" }, 5, 58, 529,
		{ { "tiles", LARGE_3, 2 }, { "chars", SMALL_3, 0 }, { "", NONE, 0 }, { "sprites", LARGE_4_BACK, 0 } }, { 512, 0, 0, 256 }, 0, NO_MAP, TEXT_MAP, 0 },
	{ "madmotor", false, 12000000, 0x80000, 0x3E0000, madmotorPlaces, { "P1_P2", "", "SYSTEM", "DSW", "" }, 6, 58, 2500,
		{ { "char", SMALL_PAIRS, 0 }, { "tiles1", LARGE_PAIRS, 0 }, { "tiles2", LARGE_PAIRS, 1 }, { "sprites", LARGE_PAIRS, 0 } }, { 0, 512, 768, 256 }, 2, 1, 0, 0 },
};

static struct {
	struct Arc68k cpu;
	struct Arc6280 huc;
	struct ArcClock clock;
	struct Bac06 map[MAPS];
	uint16_t ram[RAM_SIZE / 2];
	uint16_t sprites[SPRITE_WORDS], shown[SPRITE_WORDS];  // the list, and the copy that is drawn on the boards that make one
	uint16_t colors[COLORS];
	uint16_t spares[0x1C0];
	uint32_t over, began;                // by what part of a tick MAME's next frame begins later than this one ends, and by what this one began later
	uint8_t asks, late;
	uint8_t selected;                    // triothep: which of its inputs the processor's port has
	uint8_t frames;                      // counted, for the sprites that flicker
} board;
static struct {
	const uint32_t* port[PORTS];
	const struct Machine* machine;
	struct ArcTiles tiles[MAPS + 1];
	struct Bac06Look look[MAPS];
	uint32_t blank;                      // how long it is, in ticks
	uint32_t ticks;                      // of this frame
} hw;
static struct Arc68kBus bus;
static struct Arc6280Bus hucBus;

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, hw.machine->huc ? board.huc.cpu.clock : arc68kNow());
}

static void ask(bool on) {
	board.asks = on;
	if (hw.machine->huc) {
		arc6280Line(&board.huc, HUC6280_IRQ1, on);
	} else {
		arc68kIrq(&board.cpu, on ? hw.machine->level : 0);
	}
}

static void acknowledge(int level) {
	if (level == 6) {
		ask(false);
	}
}

static void acknowledgeHuc(unsigned line) {
	if (line == HUC6280_IRQ1) {
		ask(false);
	}
}

static bool isBlank(void) {
	uint32_t const refresh = hw.machine->refresh;
	return hw.machine->huc ? nowTicks() < hw.blank || nowTicks() >= hw.ticks : !isOverPart(&board.clock, readCycle68k(), hw.blank, board.began, refresh, refresh)
		|| isTherePart(&board.clock, readCycle68k(), hw.ticks, board.over, refresh, refresh);  // (an instruction may end after the frame)
}

static uint8_t systemRead(void) {
	uint8_t const bit = hw.machine->romSize == 0x80000 ? 0x08 : 0x80;
	bool const blank = isBlank();
	return (uint8_t) ((*hw.port[SYSTEM] & ~(uint32_t) bit) | (blank ? bit : 0));
}

// --- The memories ---

static const struct Where* whereIs(uint32_t address) {
	for (const struct Where* w = hw.machine->places; w->to; w++) {
		if (address >= w->from && address <= w->to) {
			return w;
		}
	}
	return NULL;
}

static uint16_t* wordOf(const struct Where* w, uint32_t address) {
	uint32_t const at = (address - w->from) >> 1;
	return w->part == SPRITE_RAM ? &board.sprites[at] : w->part == COLOR_RAM ? &board.colors[at] : &board.spares[at];
}

static uint16_t placeRead(const struct Where* w, uint32_t address) {
	if (w->part <= BAC06_MAP) {
		// (The registers can only be written.)
		return w->part == BAC06_CONTROL || w->part == BAC06_SCROLL ? 0 : bac06Read(&board.map[w->map], (enum Bac06Part) w->part, (address - w->from) >> 1);
	}
	return *wordOf(w, address);
}

static void placeWrite(const struct Where* w, uint32_t address, uint16_t data, uint16_t mask) {
	if (w->part <= BAC06_MAP) {
		bac06Write(&board.map[w->map], (enum Bac06Part) w->part, (address - w->from) >> 1, data, mask);
	} else {
		uint16_t* const word = wordOf(w, address);
		*word = (uint16_t) ((*word & ~mask) | (data & mask));
	}
}

// --- The 68000's boards ---

// stadhero: what the games' dice are, a counter of the dots in a line
static uint8_t dice(void) {
	enum { DOTS = 0x10000 };
	if (!arcMameLike) {
		return (uint8_t) (nowTicks() % TICKS_LINE / 2 / 2);
	}
	// (The same of MAME's screen of 256 lines of 256 dots, where the read starts)
	int64_t const hertz = (int64_t) board.clock.hertz, rest = (int64_t) board.clock.rest;
	int64_t const since = (readCycle68k() * BASE_HERTZ - rest) * (int64_t) hw.machine->refresh - board.began * hertz;
	return (uint8_t) (since < 0 ? 0 : since * DOTS / (hertz * BASE_HERTZ) % 256 / 2);
}

static uint16_t wordRead(uint32_t address, uint16_t mask) {
	(void) mask;
	uint32_t const at = address & 0xFFFFFE;
	const struct Where* const w = whereIs(at);
	if (w) {
		return placeRead(w, at);
	}
	switch (at) {
	case 0x30C000: case 0x3F8002: return (uint16_t) *hw.port[ONE];
	case 0x30C002: return (uint16_t) (systemRead() << 8 | dice());
	case 0x30C004: case 0x3F8004: return (uint16_t) *hw.port[SWITCHES];
	case 0x3F8006: return (uint16_t) ((*hw.port[SYSTEM] & 0xFF00) | systemRead());
	default: return 0;
	}
}

static void wordWrite(uint32_t address, uint16_t data, uint16_t mask) {
	uint32_t const at = address & 0xFFFFFE;
	const struct Where* const w = whereIs(at);
	if (w) {
		placeWrite(w, at, data, mask);
	} else if (at == 0x30C004) {
		ask(false);
	} else if ((at == 0x30C006 || at == 0x3FC004) && mask & 0xFF) {
		decoSoundLatch(nowTicks(), (uint8_t) data);
	}
}

// --- The HuC6280's ---

static uint8_t byteRead(uint32_t address) {
	const struct Where* const w = whereIs(address);
	if (w) {
		return (uint8_t) (placeRead(w, address) >> (address & 1 ? 8 : 0));
	}
	switch (address) {
	case 0x130000: return (uint8_t) *hw.port[ONE];
	case 0x130001: return (uint8_t) *hw.port[TWO];
	case 0x130002: return (uint8_t) *hw.port[SWITCHES];
	case 0x130003: return (uint8_t) *hw.port[SWITCHES_2];
	case 0x140000: case 0x140001: return hw.machine->romSize == 0x30000 ? systemRead() : 0;
	default: return 0;
	}
}

static void byteWrite(uint32_t address, uint8_t data) {
	const struct Where* const w = whereIs(address);
	if (w) {
		// (A register's upper half has only the two scrolls' as an address.)
		bool const low = w->part == BAC06_CONTROL || (w->part == BAC06_SCROLL && address - w->from >= 4) || !(address & 1);
		placeWrite(w, address, (uint16_t) (data << 8 | data), low ? 0x00FF : 0xFF00);
	} else if (address >> 1 == 0x110000 >> 1) {
		memcpy(board.shown, board.sprites, sizeof(board.shown));
	} else if (address == (hw.machine->romSize == 0x30000 ? 0x150000u : 0x100000u)) {
		decoSoundLatch(nowTicks(), data);
	}
}

static uint8_t portIn(void) {
	switch (board.selected) {
	case 0: return (uint8_t) *hw.port[ONE];
	case 1: return (uint8_t) *hw.port[TWO];
	case 2: return (uint8_t) *hw.port[SWITCHES];
	case 3: return (uint8_t) *hw.port[SWITCHES_2];
	case 4: return systemRead();
	default: return 0xFF;
	}
}

static void portOut(uint8_t data) {
	board.selected = data;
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
	static uint32_t hues[MAPS + 1][256];  // of each map and the sprites, by a dot as the chips give it
	const struct Machine* const m = hw.machine;
	bool const flipped = bac06Flipped(&board.map[m->turns]);
	for (unsigned l = 0; l <= MAPS; l++) {
		unsigned const planes = hw.machine->tiles[l].kind == SMALL_3 || hw.machine->tiles[l].kind == LARGE_3 ? 3 : 4;
		for (unsigned i = 0; i < 256; i++) {
			unsigned const c = board.colors[(m->bases[l] + ((i >> 4) << planes) + (i & 15)) % COLORS];
			hues[l][i] = four(c) << 16 | four(c >> 4) << 8 | four(c >> 8);
		}
	}
	mxc06Draw(m->huc ? board.shown : board.sprites, SPRITE_WORDS, &hw.tiles[SPRITES], flipped, board.frames & 1, TOP, TOP + HEIGHT, sprites);
	for (int y = 0; y < HEIGHT; y++) {
		uint32_t* const out = arcPicture + y * WIDTH;
		uint8_t rear[WIDTH], middle[WIDTH], front[WIDTH];
		bac06Line(&board.map[m->rear], &hw.look[m->rear], flipped, y + TOP, rear);
		bac06Line(&board.map[m->front], &hw.look[m->front], flipped, y + TOP, front);
		if (m->middle != NO_MAP) {
			bac06Line(&board.map[m->middle], &hw.look[m->middle], flipped, y + TOP, middle);
		}
		for (unsigned x = 0; x < WIDTH; x++) {
			uint32_t c = hues[m->rear][rear[x]];
			if (m->middle != NO_MAP && middle[x] & 15) {
				c = hues[m->middle][middle[x]];
			}
			if (sprites[y][x]) {
				c = hues[SPRITES][sprites[y][x]];
			}
			out[x] = front[x] & 15 ? hues[m->front][front[x]] : c;
		}
	}
}

// --- Loading ---

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) hw.machine->hertz * (hw.machine->huc ? 1 : arcCpuPercent) / (hw.machine->huc ? 1 : 100);
	board.clock.base = BASE_HERTZ;
}

static void stateLoaded(void) {
	if (hw.machine->huc) {
		arc6280Loaded(&board.huc);
	} else {
		arc68kLoaded(&board.cpu);
	}
	clocksSet();
	board.clock.rest %= board.clock.base;
	board.asks &= 1, board.late &= 1, board.over %= hw.machine->refresh, board.began %= hw.machine->refresh;
}

static void unload(void) {
	for (unsigned i = 0; i <= MAPS; i++) {
		arcTilesFree(&hw.tiles[i]);
	}
	memset(&hw, 0, sizeof(hw));
}

static bool tilesLoad(struct ArcTiles* t, const struct Tiles* how) {
	if (how->kind == NONE) {
		return true;
	}
	const struct ArcMemory* const from = arcMemory(how->tag);
	if (!from || !from->size) {
		return false;
	}
	bool const small = how->kind == SMALL_4 || how->kind == SMALL_3 || how->kind == SMALL_PAIRS;
	bool const pairs = how->kind == SMALL_PAIRS || how->kind == LARGE_PAIRS;
	unsigned const planes = how->kind == SMALL_3 || how->kind == LARGE_3 ? 3 : 4;
	uint32_t const part = (uint32_t) from->size / (pairs ? 2 : planes), bytes = (small ? 8 : 32) * (pairs ? 2 : 1);
	struct ArcLayout l = { .width = small ? 8 : 16, .height = small ? 8 : 16, .planes = (uint8_t) planes, .count = part / bytes, .step = bytes * 8 };
	// Which part of the ROMs each plane is, the highest first
	static const uint8_t parts[][4] = {
		[SMALL_4] = { 1, 3, 0, 2 }, [LARGE_4] = { 0, 1, 2, 3 }, [SMALL_3] = { 0, 1, 2 }, [LARGE_3] = { 2, 1, 0 }, [LARGE_4_BACK] = { 3, 2, 1, 0 },
		[SMALL_PAIRS] = { 1, 1, 0, 0 }, [LARGE_PAIRS] = { 1, 1, 0, 0 } };
	for (unsigned i = 0; i < planes; i++) {
		l.plane[i] = part * 8 * parts[how->kind][i] + (pairs && !(i & 1) ? 8 : 0);
	}
	for (unsigned i = 0; i < l.width; i++) {
		l.x[i] = small ? i : i < 8 ? bytes * 4 + i : i - 8;
		l.y[i] = i * (pairs ? 16 : 8);
	}
	return arcTilesLoad(t, from, &l);
}

static const struct DecoPlace plainSound[] = {
	{ 0x0800, 0x0801, DECO_OPN }, { 0x1000, 0x1001, DECO_OPL }, { 0x3000, 0x3000, DECO_LATCH }, { 0x3800, 0x3800, DECO_OKI } };
static const struct DecoPlace madmotorSound[] = {
	{ 0x100000, 0x100001, DECO_OPN }, { 0x110000, 0x110001, DECO_OPM }, { 0x120000, 0x120001, DECO_OKI }, { 0x130000, 0x130001, DECO_OKI_2 },
	{ 0x140000, 0x140001, DECO_LATCH } };

static void soundLoad(const uint8_t* program) {
	const struct Machine* const m = hw.machine;
	if (m->romSize == 0x80000) {
		// (MAME has the two sample chips' clocks as they were heard: near 21.477272 MHz by 21, and twice that.)
		decoSoundLoad(&(struct DecoSound) {
			.cpu = DECO_6280, .hertz = 8053000 / 2, .program = program, .ramFrom = 0x1F0000, .ramSize = 0x2000, .places = madmotorSound, .count = 5,
			.opn = 21477272 / 6, .opm = 21477272 / 6, .oki = { 1023924, 2047848 }, .samples = { arcMemory("oki1"), arcMemory("oki2") },
			.fmGain = 0.40, .psgGain = 0.40, .opmGain = 0.45, .okiGain = { 0.50, 0.25 }, .opmAsks = true, .latchIrq = true }, BASE_HERTZ);
		return;
	}
	bool const stadhero = !m->huc, triothep = m->romSize == 0x40000;
	decoSoundLoad(&(struct DecoSound) {
		.cpu = DECO_6502, .kind = stadhero && !arcMameLike ? ARC_65C02 : ARC_6502, .hertz = 1500000, .program = program,
		.programFrom = stadhero ? 0x8000 : 0x4000, .ramFrom = 0, .ramSize = stadhero ? 0x600 : 0x800, .places = plainSound, .count = 4,
		.opn = 1500000, .opl = 3000000, .opl2 = true, .oki = { stadhero || triothep ? 1056000 : 1024188 }, .samples = { arcMemory("oki") },
		.fmGain = stadhero ? 0.40 : 0.50, .psgGain = stadhero ? 0.95 : 0.90, .oplGain = stadhero ? 0.80 : 0.90, .okiGain = { stadhero ? 0.80 : 0.85 },
		.oplAsks = true, .latchNmi = true }, BASE_HERTZ);
}

static bool load(char* problem, size_t size) {
	memset(&hw, 0, sizeof(hw));
	for (unsigned i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		hw.machine = !strcmp(arcGame.set->machine, machines[i].name) ? &machines[i] : hw.machine;
	}
	const struct Machine* const m = hw.machine;
	struct ArcMemory *const program = arcMemory("maincpu"), *const sound = arcMemory("audiocpu");
	bool const two = m && m->romSize == 0x80000;
	bool good = m && program && program->size >= m->romSize && sound && sound->size >= 0x10000 && arcMemory(two ? "oki1" : "oki") && (!two || arcMemory("oki2"));
	for (unsigned i = 0; good && i <= MAPS; i++) {
		good = tilesLoad(&hw.tiles[i], &m->tiles[i]);
	}
	if (!good) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(m->ports[i]);
	}
	for (unsigned i = 0; i < MAPS; i++) {
		bool const small = hw.tiles[i].width == 8;
		hw.look[i] = (struct Bac06Look) { .small = small ? &hw.tiles[i] : NULL, .large = small ? NULL : &hw.tiles[i], .wide = m->tiles[i].wide };
	}
	hw.blank = arcMameLike ? (uint32_t) ((uint64_t) m->blank * BASE_HERTZ / MICRO) : TICKS_BLANK;

	if (m->huc) {
		memset(&hucBus, 0, sizeof(hucBus));
		hucBus.readOther = byteRead, hucBus.writeOther = byteWrite, hucBus.acknowledge = acknowledgeHuc;
		if (m->romSize == 0x40000) {
			hucBus.in = portIn, hucBus.out = portOut;
		}
		arc6280Map(&hucBus, 0, m->romSize - 1, program->data, NULL);
		arc6280Map(&hucBus, m->ram, m->ram + RAM_SIZE - 1, (const uint8_t*) board.ram, (uint8_t*) board.ram);
	} else {
		for (size_t i = 0; two && i < program->size; i++) {  // (two pairs of its data lines are crossed)
			uint8_t const d = program->data[i];
			program->data[i] = (uint8_t) ((d & 0x5A) | (d & 0x04) << 3 | (d & 0x20) >> 3 | (d & 0x01) << 7 | d >> 7);
		}
		arcWordsToHost(program->data, program->size);
		memset(&bus, 0, sizeof(bus));
		bus.readOther = wordRead, bus.writeOther = wordWrite, bus.acknowledge = acknowledge;
		arc68kMap(&bus, 0, m->romSize - 1, program->data, NULL);
		arc68kMap(&bus, m->ram, m->ram + RAM_SIZE - 1, board.ram, board.ram);
	}

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = arcMameLike ? m->refresh : (double) BASE_HERTZ / TICKS_FRAME;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { ARC_BIG(board.ram), sizeof(board.ram), m->ram };
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.sprites, sizeof(board.sprites), 0 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) board.map[0].map[0], 0x2000, 0 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) board.map[1].map[0], 0x2000, 0 };
	arcWatched[4] = (struct ArcWork) { (uint8_t*) board.map[2].map[0], 0x2000, 0 };
	arcWatched[5] = (struct ArcWork) { (uint8_t*) board.colors, sizeof(board.colors), 0 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	soundLoad(sound->data);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	if (hw.machine->huc) {
		arc6280Power(&board.huc, &hucBus);
	} else {
		arc68kPower(&board.cpu, &bus);
	}
	if (hw.machine->places == stadheroPlaces) {
		board.map[TEXT_MAP].control[0] = 3, board.map[TEXT_MAP].control[3] = 2;  // small tiles, line by line, 32 of them across
	}
	decoSoundPower();
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

// From one blank's start to the next
static void frame(void) {
	uint32_t const due = BASE_HERTZ + board.over;
	uint32_t const ticks = arcMameLike ? due / hw.machine->refresh : TICKS_FRAME;
	board.began = board.over, board.over = arcMameLike ? due % hw.machine->refresh : 0, hw.ticks = ticks;
	clocksSet();
	if (!board.late) {
		ask(true);
	}
	board.late = 0;
	if (hw.machine->huc) {
		arc6280Run(&board.huc, &hucBus, arcCycles(&board.clock, ticks));
	} else {
		arc68kRun(&board.cpu, &bus, cyclesBeforePart(&board.clock, ticks, board.over, hw.machine->refresh, hw.machine->refresh));
	}
	show();
	board.frames++;

	static int32_t sums[2 * ARC_SOUND_MAX];
	arcSoundFinish(sums, decoSoundFrame(ticks, sums));
	int64_t const passed = arcClockFrame(&board.clock, ticks);
	if (hw.machine->huc) {
		arc6280Frame(&board.huc, passed);
	} else {
		arc68kFrame(&board.cpu, passed);
	}
}

static void mode(void) {
}

const struct ArcBoard actfancrBoard = { "Data East's smaller boards of 1988 and 1989", load, unload, power, frame, mode };
