/* Copyright (c) David Haywood, R. Belmont, Pierpaolo Prazzoli
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's konami/dbz.cpp (BSD-3-Clause). */

// Konami's board for dbz and dbz2, of 1993: a 68000, two maps of the 054156 and 054157, two larger ones that 053936s turn, and the sprites of
// the 053246 and 053247. The five go through a 053251.

#include "dbz.h"
#include "k156.h"

#include <string.h>

enum { LIST_LEVEL = 4, BLANK_LEVEL = 2, LIST_TIME = 256 };  // microseconds from the blank until the sprites' list is copied (xexex' number)
enum Own { CONTROL_AT = K156_BOARD, BEAM_AT, ROM_AT, SWITCH_AT, GROUND_ROM_0, GROUND_ROM_1, TURN_SET_0, TURN_SET_1, TURN_LINES_0, TURN_LINES_1 };
enum { CONTROL };                                          // a register
enum { CONTROL_ROMS = 0x400 };
enum { WORK = 0x10000, COLUMNS = 64, ROWS = 32, TILE_BYTES = 128, TURNED_TILE = 0x80, MAPS = 5 };
enum { LISTS_AT = 0x0000, MAP_1_AT = 0x4000, MAP_0_AT = 0x6000, LINES_0_AT = 0x9000, LINES_1_AT = 0xD000 };  // in k156.ram, in bytes
enum { WINDOW = 0x1000, BLOCK = 0x2000, BLOCKS = 0x100 };  // the tiles' ROMs, as the program reads them: words, bytes, and what the bank counts
enum { SWITCH_SECOND = 0x40, SWITCH_BANK = 0x1F, GROUND_ROM = 0x200000 };
enum { GROUND = 4 };                                       // of the maps' numbers: 0 to 3 are the 054156's

static struct {
	struct K053936 turned[2];                              // for map 1 and map 0
	uint8_t romSwitch;                                     // which part of the turned maps' ROMs the program reads
	uint8_t spare[7];
} own;
static struct {
	struct ArcTiles tiles[2];
	const uint8_t* rom[2];
	uint32_t size[2];
} ground;
static struct K053251Order order;                          // made for each picture
static unsigned colors[K056832_LAYERS], groundColors[2];

// --- The 68000's side ---

// The tiles' ROMs in words whose first byte is the lower one, in a window of four blocks: its upper address lines are above the bank's.
// (dbz2 adds up all of it that way, and what dbz adds up, in a loop that ends at the first 0 that it finds, comes out right with it, too. MAME
// has another order, with which both programs' tests fail.)
static uint16_t romRead(unsigned at) {
	const struct K056832Wiring* const w = &k156Hw.tiles;
	uint32_t const bank = k056832RomBank(&k156.tiles, w), last = w->size - 1;
	if (arcMameLike) {
		uint32_t const from = 4 * BLOCK * bank + 2 * at;
		return (uint16_t) (w->rom[from & last] << 8 | w->rom[(from + 2) & last]);
	}
	uint32_t const from = BLOCK * (bank % BLOCKS + BLOCKS * (at / WINDOW)) + 2 * (at % WINDOW);
	return (uint16_t) (w->rom[(from + 1) & last] << 8 | w->rom[from & last]);
}

// Those of the turned maps, a byte in each word. (MAME has nothing there.)
static uint16_t groundRead(unsigned n, unsigned at) {
	uint32_t const from = (own.romSwitch & SWITCH_SECOND ? GROUND_ROM : 0u) | (own.romSwitch & SWITCH_BANK) * 0x10000u | (at & 0xFFFF);
	return arcMameLike ? 0 : ground.rom[n][from & (ground.size[n] - 1)];
}

static uint16_t ownRead(unsigned n, unsigned at, uint16_t mask) {
	switch (n) {
	case BEAM_AT: return (uint16_t) (k053252Read(&k156.beam, at, k16Line()) << 8);
	case ROM_AT: return romRead(at);
	case GROUND_ROM_0: case GROUND_ROM_1: return groundRead(n - GROUND_ROM_0, at);
	case TURN_LINES_0: case TURN_LINES_1: return own.turned[n - TURN_LINES_0].lines[at];
	default: return k156Read(n, at, mask);
	}
}

static void ownWrite(unsigned n, unsigned at, uint16_t data, uint16_t mask) {
	switch (n) {
	case CONTROL_AT:
		k16.registers[CONTROL] = k16Mixed(k16.registers[CONTROL], data, mask);
		k16.packed.romRead = (k16.registers[CONTROL] & CONTROL_ROMS) != 0;
		break;
	case BEAM_AT:
		if (mask & 0xFF00) {
			k053252Write(&k156.beam, at, (uint8_t) (data >> 8));
			if (at == K053252_DONE_1) {
				k16Hold(0, BLANK_LEVEL, false);
			}
			if (k053252Complete(&k156.beam)) {
				k16Timed();
			}
		}
		break;
	case SWITCH_AT: own.romSwitch = mask & 0xFF00 ? (uint8_t) (data >> 8) : own.romSwitch; break;
	case TURN_SET_0: case TURN_SET_1: k156Change(&own.turned[n - TURN_SET_0].registers[at], data, mask); break;
	case TURN_LINES_0: case TURN_LINES_1: k156Change(&own.turned[n - TURN_LINES_0].lines[at], data, mask); break;
	default: k156Write(n, at, data, mask); break;
	}
}

static uint16_t port(unsigned n, uint16_t value) {
	return n == K16_DSW2 ? (uint16_t) ((value & 0xFF) * 0x101) : value;
}

// The program writes the scroll registers in the list's interrupt, all at once: it comes in the blank. (MAME has it in the picture's first line.)
static void line(unsigned line) {
	bool const takes = k053246Takes(&k16.packed);
	if (line == k16Hw.time.blank) {
		k16Hold(0, BLANK_LEVEL, true);
		if (takes && !arcMameLike) {
			k16EventIn(LIST_TIME);
		}
	} else if (line == k16Hw.time.first && takes && arcMameLike) {
		k16Ask(0, LIST_LEVEL);
	}
}

static void event(void) {
	k16Ask(0, LIST_LEVEL);
}

// --- The picture ---

static void tile(unsigned layer, struct K056832Cell* c) {
	c->color = 2 * colors[layer] + (c->color >> 2 & 0x0F);
}

static void groundCell(unsigned n, unsigned column, unsigned row, struct K053936Cell* c) {
	const uint16_t* const words = &k156.ram[(n ? MAP_1_AT : MAP_0_AT) / 2 + 2 * (row * COLUMNS + column)];
	const struct ArcTiles* const tiles = &ground.tiles[n];
	c->dots = tiles->dots + (size_t) ((words[1] & 0x7FFF) % tiles->count) * 256;
	c->color = 16 * (2 * groundColors[n] + (words[0] & 15));
	c->turnX = words[0] & TURNED_TILE ? 15 : 0;
}

static void ground0(unsigned column, unsigned row, struct K053936Cell* c) {
	groundCell(0, column, row, c);
}

static void ground1(unsigned column, unsigned row, struct K053936Cell* c) {
	groundCell(1, column, row, c);
}

static uint32_t under(unsigned number) {
	static const uint32_t marks[MAPS] = { 0, KONAMI_UNDER_1, KONAMI_UNDER_2, KONAMI_UNDER_4, KONAMI_UNDER_8 };
	uint32_t hidden = arcMameLike ? KONAMI_UNDER_8 : 0;    // (MAME never lets a sprite be before the frontmost map)
	for (unsigned i = 0; i < MAPS; i++) {
		hidden |= number > order.number[i] ? marks[i] : 0;
	}
	return hidden;
}

static void sprite(struct K053247Cell* c) {
	c->is.under = under((c->is.color & 0x3C0) >> 5);
	c->is.color = 2 * order.sprites + (c->is.color & 0x1F);
}

static void show(struct KonamiPicture* p) {
	static const struct K053936Wiring wirings[2] = {
		{ .columns = COLUMNS, .rows = ROWS, .right = -46, .down = -16, .endless = true, .cell = ground0 },
		{ .columns = COLUMNS, .rows = ROWS, .right = -46, .down = -16, .endless = true, .cell = ground1 },
	};
	static const uint8_t maps[MAPS] = { 0, 1, 3, GROUND, GROUND + 1 }, sources[MAPS] = { 3, 4, 0, 2, 1 };
	order.maps = MAPS, order.sprites = k053251Colors(&k16.order, 0);
	for (unsigned i = 0; i < MAPS; i++) {
		order.map[i] = maps[i], order.number[i] = k053251Priority(&k16.order, sources[i]);
	}
	colors[0] = k053251Colors(&k16.order, 3), colors[1] = colors[2] = colors[3] = k053251Colors(&k16.order, 4);
	groundColors[0] = k053251Colors(&k16.order, 2), groundColors[1] = k053251Colors(&k16.order, 1);
	k053251Sort(&order);
	konamiPictureFill(p, 0);
	for (unsigned i = 0; i < MAPS; i++) {
		uint8_t const mark = (uint8_t) (i ? 1 << (i - 1) : 0);
		unsigned const map = order.map[i];
		if (map >= GROUND) {
			k053936Draw(&own.turned[1 - (map - GROUND)], &wirings[map - GROUND], p, i == 0, mark);
		} else {
			k056832Draw(&k156.tiles, &k156Hw.tiles, p, map, K056832_ALL | (i ? 0 : K056832_SOLID), mark);
		}
	}
	k053247Draw(&k16.packed, &k16Hw.packed, p);
}

// --- The machine ---

// MAME can't answer what the programs ask of the ROMs, so it leaves their tests out. For a comparison with it ours have to be the same.
static void testsOmit(void) {
	enum { NOTHING = 0x4E71, HALF = 0x7F };
	static const struct {
		char init[8];
		uint16_t half;                                     // where the number of the banks is, for those that get through half of them only
		struct { uint16_t at, words; } out[8];
	} programs[] = {
		{ "dbz", 0x76C, { { 0x7B0, 4 }, { 0x7C0, 4 }, { 0x9A8, 4 }, { 0x9EA, 4 }, { 0x80C, 3 } } },
		{ "dbza", 0, { { 0x78C, 4 }, { 0x982, 8 } } },
		{ "dbz2", 0xA48, { { 0xA88, 4 }, { 0xA98, 4 }, { 0xC66, 3 }, { 0xC7C, 3 }, { 0xC9E, 3 }, { 0xCB4, 3 }, { 0xAE4, 3 } } },
	};
	uint16_t* const words = (uint16_t*) (void*) arcMemory("maincpu")->data;
	for (unsigned i = 0; i < sizeof(programs) / sizeof(programs[0]); i++) {
		if (strcmp(arcGame.set->init, programs[i].init)) {
			continue;
		}
		if (programs[i].half) {
			words[programs[i].half / 2] = HALF;
		}
		for (unsigned k = 0; k < 8; k++) {
			for (unsigned n = 0; n < programs[i].out[k].words; n++) {
				words[programs[i].out[k].at / 2 + n] = NOTHING;
			}
		}
	}
}

static bool chipsLoad(void) {
	static const struct ArcLayout layout = { .width = 16, .height = 16, .planes = 4, .step = 8 * TILE_BYTES, .plane = { 0, 1, 2, 3 },
		.x = { 0, 4, 8, 12, 16, 20, 24, 28, 32, 36, 40, 44, 48, 52, 56, 60 },
		.y = { 0, 64, 128, 192, 256, 320, 384, 448, 512, 576, 640, 704, 768, 832, 896, 960 } };
	static const char* const tags[2] = { "roztiles0", "roztiles1" };
	bool good = k156Load("k056832", &k056832Fours, NULL);
	struct K056832Wiring* const w = &k156Hw.tiles;
	w->cell = tile, w->firstKeeps = true;
	w->down[0] = w->down[1] = w->down[2] = w->down[3] = -16;
	// (The programs of dbz and dbza move both maps a dot further left than that of dbz2 does. MAME puts the first one of dbz back.)
	w->right[0] = arcMameLike && !strcmp(arcGame.wiredAs->name, "dbz") ? -34 : -35, w->right[1] = w->right[2] = w->right[3] = -31;
	for (unsigned i = 0; i < 2 && good; i++) {
		const struct ArcMemory* const rom = arcMemory(tags[i]);
		struct ArcLayout its = layout;
		its.count = rom ? (uint32_t) (rom->size / TILE_BYTES) : 0;
		good = its.count && !(rom->size & (rom->size - 1)) && arcTilesLoad(&ground.tiles[i], rom, &its);
		ground.rom[i] = good ? rom->data : NULL, ground.size[i] = good ? (uint32_t) rom->size : 0;
	}
	if (arcMameLike) {
		testsOmit();
	}
	arcStatePart(&own, sizeof(own), NULL);
	return good;
}

static void unload(void) {
	arcTilesFree(&ground.tiles[0]);
	arcTilesFree(&ground.tiles[1]);
	k156Unload();
}

static void power(void) {
	k156Power();
	memset(&own, 0, sizeof(own));
}

// The numbers that both programs give the 053252. (Until they do, MAME has 55 Hz and 320 lines.)
static const struct K16Time dbzTime = { 8000000, 512, 289, 256, 0, 256 }, mameTime = { 88000000, 5000, 320, 256, 0, 256 };
static const struct K16Spot spots[] = {
	{ 0x000000, 0x0FFFFF, .what = K16_ROM },
	{ 0x480000, 0x48FFFF, .what = K16_WORK },
	{ 0x490000, 0x491FFF, .what = K16_OWN, .n = K156_TILES },
	{ 0x492000, 0x493FFF, .what = K16_OWN, .n = K156_TILES },
	{ 0x498000, 0x49FFFF, .what = K16_OWN, .n = ROM_AT },
	{ 0x4A0000, 0x4A0FFF, .what = K16_PACKED },
	{ 0x4A1000, 0x4A3FFF, .what = K16_MEMORY, .n = 0, .from = LISTS_AT },
	{ 0x4A8000, 0x4ABFFF, .what = K16_SCREEN },
	{ 0x4C0000, 0x4C0001, .what = K16_PACKED_ROM, .half = K16_EACH },
	{ 0x4C0000, 0x4C0007, .what = K16_PACKED_SET, .half = K16_EACH },
	{ 0x4C4000, 0x4C4007, .what = K16_PACKED_SET, .half = K16_EACH },
	{ 0x4C8000, 0x4C8007, .what = K16_OWN, .n = K156_MORE },
	{ 0x4CC000, 0x4CC03F, .what = K16_OWN, .n = K156_SET },
	{ 0x4D0000, 0x4D001F, .what = K16_OWN, .n = TURN_SET_0 },
	{ 0x4D4000, 0x4D401F, .what = K16_OWN, .n = TURN_SET_1 },
	{ 0x4D8000, 0x4D8001, .what = K16_OWN, .n = SWITCH_AT },
	{ 0x4E0000, 0x4E0001, .what = K16_PORT, .n = K16_P1_P2 },
	{ 0x4E0002, 0x4E0003, .what = K16_PORT, .n = K16_SYSTEM_DSW1 },
	{ 0x4E4000, 0x4E4001, .what = K16_PORT, .n = K16_DSW2 },
	{ 0x4EC000, 0x4EC001, .what = K16_OWN, .n = CONTROL_AT },
	{ 0x4F0000, 0x4F0001, .what = K16_LATCH, .half = K16_HIGH },
	{ 0x4F4000, 0x4F4001, .what = K16_SOUND_NMI, .half = K16_HIGH },
	{ 0x4F8000, 0x4F801F, .what = K16_OWN, .n = BEAM_AT },
	{ 0x4FC000, 0x4FC01F, .what = K16_ORDER, .half = K16_LOW },
	{ 0x500000, 0x501FFF, .what = K16_MEMORY, .n = 0, .from = MAP_1_AT },
	{ 0x508000, 0x509FFF, .what = K16_MEMORY, .n = 0, .from = MAP_0_AT },
	{ 0x510000, 0x510FFF, .what = K16_OWN, .n = TURN_LINES_0 },
	{ 0x511000, 0x513FFF, .what = K16_MEMORY, .n = 0, .from = LINES_0_AT },
	{ 0x518000, 0x518FFF, .what = K16_OWN, .n = TURN_LINES_1 },
	{ 0x519000, 0x51BFFF, .what = K16_MEMORY, .n = 0, .from = LINES_1_AT },
	{ 0x600000, 0x6FFFFF, .what = K16_OWN, .n = GROUND_ROM_1 },
	{ 0x700000, 0x7FFFFF, .what = K16_OWN, .n = GROUND_ROM_0 },
	{ .what = K16_END },
};
static const struct K16Machine machines[] = {
	{ .name = "dbz", .hertz = 16000000, .time = &dbzTime, .mameTime = &mameTime, .width = 384, .colors = 8192, .rgb = true, .packedRom = "k053246",
		.packed = sprite, .spritesRight = -87, .spritesUp = 32, .spots = spots, .load = chipsLoad, .power = power, .port = port, .read = ownRead,
		.write = ownWrite, .line = line, .event = event, .show = show, .sound = &konamiSoundDbz, .roms = { .program = "audiocpu", .oki = "oki" }, .workAt = 0x480000,
		.workSize = WORK },
};

static bool load(char* problem, size_t size) {
	if (!k16Load(machines, sizeof(machines) / sizeof(machines[0]), problem, size)) {
		return false;
	}
	arcWatched[0] = (struct ArcWork) { (uint8_t*) k16.ram, WORK, 0x480000 };
	arcWatched[1] = (struct ArcWork) { (uint8_t*) k16.colors, 0x4000, 0 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) k156.tiles.ram, 2 * K056832_PAGES * K056832_PAGE, 0 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) k16.packed.ram, sizeof(k16.packed.ram), 0 };
	arcWatched[4] = (struct ArcWork) { (uint8_t*) k156.ram + MAP_1_AT, 0x2000, 0 };
	arcWatched[5] = (struct ArcWork) { (uint8_t*) k156.ram + MAP_0_AT, 0x2000, 0 };
	arcWatched[6] = (struct ArcWork) { (uint8_t*) own.turned[0].lines, sizeof(own.turned[0].lines), 0 };
	arcWatched[7] = (struct ArcWork) { (uint8_t*) own.turned[1].lines, sizeof(own.turned[1].lines), 0 };
	return true;
}

const struct ArcBoard dbzBoard = { "Konami's dbz and dbz2", load, unload, k16Power, k16Frame, k16Mode };
