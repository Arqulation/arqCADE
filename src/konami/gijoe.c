/* Copyright (c) Olivier Galibert
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's konami/gijoe.cpp (BSD-3-Clause). */

// Konami's board for gijoe, of 1992: a 68000, the tiles of the 054156 and 054157, of which some maps are lines of 512 dots, and the sprites of
// the 053246 and 053247.

#include "gijoe.h"
#include "k156.h"

enum { BLANK_LEVEL = 5, LIST_LEVEL = 6, LIST_TIME = 384 };  // microseconds from the blank until the sprites' list is copied
enum Own { CONTROL_AT = K156_BOARD };
enum { CONTROL };                                           // a register
enum { CONTROL_SAVE = 0x07, CONTROL_LIST = 0x20, CONTROL_ROMS = 0x40, CONTROL_BLANK = 0x80 };
enum { WORK = 0x10000, BANKED = 0xF000, BANKED_LAST = 0xF4FF };

static struct K053251Order order;                           // made for each picture

static uint16_t ownRead(unsigned n, unsigned at, uint16_t mask) {
	return n == CONTROL_AT ? k16.registers[CONTROL] : k156Read(n, at, mask);
}

static void ownWrite(unsigned n, unsigned at, uint16_t data, uint16_t mask) {
	if (n != CONTROL_AT) {
		k156Write(n, at, data, mask);
	} else if (mask & 0xFF) {
		k16SaveWrite(data & CONTROL_SAVE);
		k16.registers[CONTROL] = data;
		k16.packed.romRead = (data & CONTROL_ROMS) != 0;
	}
}

static uint16_t port(unsigned n, uint16_t value) {
	return n == K16_START ? (uint16_t) ((value & ~0x300u) | k16Save() << 8) : value;
}

static void line(unsigned line) {
	if (line == k16Hw.time.blank && k056832Asks(&k156.tiles, 0)) {
		if (k053246Takes(&k16.packed)) {
			k156List(k16.packed.ram, K053247_WORDS, 1, 0xFFFF);
			k16EventIn(LIST_TIME);
		}
		if (k16.registers[CONTROL] & CONTROL_BLANK) {
			k16Ask(0, BLANK_LEVEL);
		}
	}
}

static void event(void) {
	if (k16.registers[CONTROL] & CONTROL_LIST) {
		k16Ask(0, LIST_LEVEL);
	}
}

// --- The picture ---

// The chip puts another number before those of some tiles, one of the four in a register. The three parts of them that say which one are what
// MAME's authors found by looking at the picture; what the chip goes by isn't known.
static void tile(unsigned layer, struct K056832Cell* c) {
	unsigned const bits = k156.tiles.registers[0x1C];
	if (c->code >= BANKED && c->code <= BANKED_LAST) {
		unsigned const code = c->code & 0xFFF, bank = code < 0x310 ? bits << 4 : code < 0x470 ? bits : bits << 8;
		c->code = code | (k156.tiles.registers[2] & 7 ? bank & 0xF000 : 0xF000);
	}
	c->color = (c->color >> 2 & 0x0F) | order.colors[layer];
}

static void sprite(struct K053247Cell* c) {
	c->is.under = k053251Under(&order, (c->is.color & 0x3E0) >> 4);
	c->is.color = order.sprites | (c->is.color & 0x1F);
}

static void show(struct KonamiPicture* p) {
	// (The first map shows what doesn't scroll. Where the maps lie depends on what its scroll is.)
	static const int8_t right[2][K056832_LAYERS] = { { 0, 8, 14, 16 }, { 2, 4, 6, 8 } };
	order.maps = K056832_LAYERS, order.sprites = k053251Colors(&k16.order, 0);
	for (unsigned i = 0; i < K056832_LAYERS; i++) {
		order.map[i] = (uint8_t) i, order.colors[i] = k053251Colors(&k16.order, i + 1);
		order.number[i] = i ? k053251Priority(&k16.order, i + 1) : 0;
		k156Hw.tiles.right[i] = right[k156.tiles.registers[0x14] == 2][i];
	}
	k053251Sort(&order);
	konamiPictureFill(p, KONAMI_COLORS - 1);
	for (unsigned i = 0; i < K056832_LAYERS; i++) {
		k056832Draw(&k156.tiles, &k156Hw.tiles, p, order.map[i], K056832_ALL, (uint8_t) (1 << i));
	}
	k053247Draw(&k16.packed, &k16Hw.packed, p);
}

// --- The machine ---

static bool chipsLoad(void) {
	bool const good = k156Load("k056832", &k056832Fours, NULL);
	k156Hw.tiles.cell = tile, k156Hw.tiles.lines = true;
	return good;
}

static const struct K16Time gijoeTime = { K16_DOT_HERTZ, K16_LINE, 262, K16_BLANK, K16_FIRST, K16_SEEN };
static const struct K16Spot spots[] = {
	{ 0x000000, 0x0FFFFF, .what = K16_ROM },
	{ 0x100000, 0x100FFF, .what = K16_PACKED },
	{ 0x110000, 0x110007, .what = K16_PACKED_SET, .half = K16_EACH },
	{ 0x120000, 0x123FFF, .what = K16_OWN, .n = K156_TILES },
	{ 0x130000, 0x131FFF, .what = K16_OWN, .n = K156_ROM },
	{ 0x160000, 0x160007, .what = K16_OWN, .n = K156_MORE },
	{ 0x180000, 0x18FFFF, .what = K16_WORK },
	{ 0x190000, 0x190FFF, .what = K16_SCREEN },
	{ 0x1A0000, 0x1A001F, .what = K16_ORDER, .half = K16_LOW },
	{ 0x1B0000, 0x1B003F, .what = K16_OWN, .n = K156_SET },
	{ 0x1C0000, 0x1C001F, .what = K16_BOTH, .half = K16_LOW },
	{ 0x1D0000, 0x1D0001, .what = K16_ASK },
	{ 0x1E0000, 0x1E0001, .what = K16_PORT, .n = K16_P1_P2 },
	{ 0x1E0002, 0x1E0003, .what = K16_PORT, .n = K16_P3_P4 },
	{ 0x1E4000, 0x1E4001, .what = K16_PORT, .n = K16_SYSTEM },
	{ 0x1E4002, 0x1E4003, .what = K16_PORT, .n = K16_START },
	{ 0x1E8000, 0x1E8001, .what = K16_OWN, .n = CONTROL_AT },
	{ 0x1F0000, 0x1F0001, .what = K16_PACKED_ROM, .half = K16_EACH },
	{ .what = K16_END },
};
static const struct K16Machine machines[] = {
	{ .name = "gijoe", .hertz = 16000000, .time = &gijoeTime, .left = 24, .width = 288, .colors = 2048, .ownList = true, .saves = true, .packedRom = "k053246",
		.packed = sprite, .spritesRight = -37, .spritesUp = 20, .spots = spots, .load = chipsLoad, .power = k156Power, .port = port, .read = ownRead,
		.write = ownWrite, .line = line, .event = event, .show = show, .sound = &konamiSoundGijoe, .roms = { .program = "audiocpu", .adpcm = { "k054539" } },
		.workAt = 0x180000, .workSize = WORK },
};

static bool load(char* problem, size_t size) {
	if (!k16Load(machines, sizeof(machines) / sizeof(machines[0]), problem, size)) {
		return false;
	}
	arcWatched[0] = (struct ArcWork) { (uint8_t*) k16.ram, WORK, 0x180000 };
	arcWatched[1] = (struct ArcWork) { (uint8_t*) k16.colors, 0x1000, 0 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) k156.tiles.ram, 2 * K056832_PAGES * K056832_PAGE, 0 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) k16.shown, sizeof(k16.shown), 0 };
	return true;
}

const struct ArcBoard gijoeBoard = { "Konami's gijoe", load, k156Unload, k16Power, k16Frame, k16Mode };
