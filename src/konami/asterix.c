/* Copyright (c) Olivier Galibert
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's konami/asterix.cpp (BSD-3-Clause). */

// Konami's board for asterix, of 1992: a 68000, the tiles of the 054156 and 054157, whose attributes the program leaves alone, as the board puts the
// tiles' colors into the upper bits of their numbers, and the sprites of the 053244 and 053245.

#include "asterix.h"
#include "k156.h"

#include <string.h>

enum { BLANK_LEVEL = 5, WORK = 0x8000 };
enum Own { EXTRA = K156_BOARD, CONTROL, SPRITE_BANK_AT, GUARD };  // SPRITE_BANK_AT is a register, too
enum { SPRITE_BANK };
enum { CONTROL_SAVE = 0x07, CONTROL_TILES = 0x20, CONTROL_LOCKS = 6, CONTROL_NOTHING = 0xFF };
enum { STATUS = 2, TILES_RIGHT = 177, SPRITES_RIGHT = 6, TURNED_X = 0x10 };  // (the chips lie elsewhere on a turned picture)

static uint16_t watched[K053245_RAM / 2];  // the sprites' memory, for the comparison
static struct K053251Order order;       // made for each picture
static unsigned colors[K056832_LAYERS];

static void loaded(void) {
	k16Hw.zoomed.bank = k16.registers[SPRITE_BANK] & 7;
}

// The protection chip copies words for the processor. It is told where the block is that says from where to where.
static uint32_t guardLong(uint32_t address) {
	return (uint32_t) k16Read(address) << 16 | k16Read(address + 2);
}

static void guardWrite(unsigned at, uint16_t data, uint16_t mask) {
	enum { LOOK = 0x64, COPY = 0x22 };
	k156.words[at] = k16Mixed(k156.words[at], data, mask);
	uint32_t const block = (k156.words[0] & 0xFFu) << 16 | k156.words[1];
	if (at == 1 && k156.words[0] >> 8 == LOOK) {
		uint32_t const from = guardLong(block), to = guardLong(block + 4);
		for (uint32_t i = 0; from >> 24 == COPY && i <= to >> 24; i++) {
			k16Write((to + 2 * i) & 0xFFFFFF, k16Read((from + 2 * i) & 0xFFFFFF));
		}
	}
}

static uint16_t ownRead(unsigned n, unsigned at, uint16_t mask) {
	return n == EXTRA ? k156.ram[at] : k156Read(n, at, mask);
}

static void ownWrite(unsigned n, unsigned at, uint16_t data, uint16_t mask) {
	switch (n) {
	case EXTRA: k156.ram[at] = k16Mixed(k156.ram[at], data, mask); break;
	case CONTROL:
		if (mask & 0xFF) {
			k16SaveWrite(data & CONTROL_SAVE);
			k156.tiles.bank = (data & CONTROL_TILES) != 0;
			if ((data & 0xFF) != CONTROL_NOTHING) {
				arcCoinLocks(3, data >> CONTROL_LOCKS & 3);
			}
		}
		break;
	case SPRITE_BANK_AT:
		k16.registers[SPRITE_BANK] = k16Mixed(k16.registers[SPRITE_BANK], data, mask);
		loaded();
		break;
	case GUARD: guardWrite(at, data, mask); break;
	default: k156Write(n, at, data, mask); break;
	}
}

static uint16_t port(unsigned n, uint16_t value) {
	return n == K16_IN1 ? (uint16_t) ((value & ~0x300u) | k16Save() << 8) : value;
}

static void line(unsigned line) {
	if (line == k16Hw.time.blank && k056832Asks(&k156.tiles, 0)) {
		k16Ask(0, BLANK_LEVEL);
	}
}

static void reset(void) {
	memset(k156.words, 0, sizeof(k156.words));
	loaded();
}

// --- The picture ---

static void tile(unsigned layer, struct K056832Cell* c) {
	c->color = (colors[layer] + (c->code >> 13)) & 0x7F;
	c->turns = c->code >> 12 & 1;
	c->code = (c->code & 0x3FF) | k056832Bank(&k156.tiles, &k156Hw.tiles, c->code >> 10 & 3) << 10;
}

static void sprite(struct K05324Cell* c) {
	c->under = k053251Under(&order, (c->color & 0xE0) >> 2);
	c->color = order.sprites | (c->color & 0x1F);
	c->code = (c->code & 0xFFF) | (k16.registers[SPRITE_BANK] >> (3 * (c->code >> 12 & 3)) & 7u) << 12;
}

static void show(struct KonamiPicture* p) {
	static const uint8_t maps[K053251_MAPS] = { 0, 1, 3 }, sources[K056832_LAYERS] = { 0, 2, 3, 4 };
	static const int8_t right[K056832_LAYERS] = { -7, -5, -3, -1 };
	bool const turned = k156.tiles.registers[0] & TURNED_X;
	for (unsigned i = 0; i < K056832_LAYERS; i++) {
		colors[i] = k053251Colors(&k16.order, sources[i]);
		k156Hw.tiles.right[i] = right[i] - (turned ? TILES_RIGHT : 0);
	}
	k16Hw.zoomed.right = k16Hw.machine->spritesRight + (turned ? SPRITES_RIGHT : 0);
	order.maps = K053251_MAPS, order.sprites = k053251Colors(&k16.order, 1);
	for (unsigned i = 0; i < K053251_MAPS; i++) {
		order.map[i] = maps[i], order.number[i] = k053251Priority(&k16.order, sources[maps[i]]);
	}
	k053251Sort(&order);
	konamiPictureFill(p, 0);
	for (unsigned i = 0; i < K053251_MAPS; i++) {
		k056832Draw(&k156.tiles, &k156Hw.tiles, p, order.map[i], K056832_ALL, (uint8_t) (1 << i));
	}
	k053245Draw(&k16.zoomed, &k16Hw.zoomed, p);
	k056832Draw(&k156.tiles, &k156Hw.tiles, p, STATUS, K056832_ALL, 0);
}

// --- The machine ---

static bool chipsLoad(void) {
	bool const good = k156Load("k056832", &k056832Fours, NULL);
	k156Hw.tiles.cell = tile, k156Hw.tiles.banks = k156Hw.tiles.firstKeeps = k156Hw.tiles.mirrored = true;
	return good;
}

static const struct K16Time asterixTime = { K16_DOT_HERTZ, K16_LINE, 262, K16_BLANK, K16_FIRST, K16_SEEN };
static const struct K16Spot spots[] = {
	{ 0x000000, 0x0FFFFF, .what = K16_ROM },
	{ 0x100000, 0x107FFF, .what = K16_WORK },
	{ 0x180000, 0x1807FF, .what = K16_ZOOMED_LIST },
	{ 0x180800, 0x180FFF, .what = K16_OWN, .n = EXTRA },
	{ 0x200000, 0x20000F, .what = K16_ZOOMED_SET, .half = K16_EACH },
	{ 0x280000, 0x280FFF, .what = K16_SCREEN },
	{ 0x300000, 0x30001F, .what = K16_ZOOMED_SET, .half = K16_LOW },
	{ 0x380000, 0x380001, .what = K16_PORT, .n = K16_IN0 },
	{ 0x380002, 0x380003, .what = K16_PORT, .n = K16_IN1 },
	{ 0x380100, 0x380101, .what = K16_OWN, .n = CONTROL },
	{ 0x380200, 0x380203, .what = K16_KDSC, .half = K16_LOW },
	{ 0x380300, 0x380301, .what = K16_ASK },
	{ 0x380400, 0x380401, .what = K16_OWN, .n = SPRITE_BANK_AT },
	{ 0x380500, 0x38051F, .what = K16_ORDER, .half = K16_LOW },
	{ 0x380700, 0x380707, .what = K16_OWN, .n = K156_MORE },
	{ 0x380800, 0x380803, .what = K16_OWN, .n = GUARD },
	{ 0x400000, 0x400FFF, .what = K16_OWN, .n = K156_TILES_SECOND },
	{ 0x420000, 0x421FFF, .what = K16_OWN, .n = K156_ROM },
	{ 0x440000, 0x44003F, .what = K16_OWN, .n = K156_SET },
	{ .what = K16_END },
};
static const struct K16Machine machines[] = {
	{ .name = "asterix", .hertz = 12000000, .time = &asterixTime, .left = 16, .width = 288, .colors = 2048, .saves = true, .zoomedRom = "k053244",
		.zoomed = sprite, .spritesRight = -3, .spritesUp = -1, .spots = spots, .load = chipsLoad, .power = k156Power, .reset = reset, .port = port, .read = ownRead,
		.write = ownWrite, .line = line, .show = show, .loaded = loaded, .sound = &konamiSoundAsterix, .roms = { .program = "audiocpu", .kdsc = "k053260" },
		.workAt = 0x100000, .workSize = WORK },
};

static bool load(char* problem, size_t size) {
	if (!k16Load(machines, sizeof(machines) / sizeof(machines[0]), problem, size)) {
		return false;
	}
	arcWatched[0] = (struct ArcWork) { (uint8_t*) k16.ram, WORK, 0x100000 };
	arcWatched[1] = (struct ArcWork) { (uint8_t*) k16.colors, 0x1000, 0 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) k156.tiles.ram, 2 * K056832_PAGES * K056832_PAGE, 0 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) watched, sizeof(watched), 0 };
	return true;
}

static void frame(void) {
	k16Frame();
	if (arcMameLike) {
		k053245Words(&k16.zoomed, watched);
	}
}

const struct ArcBoard asterixBoard = { "Konami's asterix", load, k156Unload, k16Power, frame, k16Mode };
