/* Copyright (c) R. Belmont
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's konami/bishi.cpp (BSD-3-Clause). */

// Konami's board for bishi and sbishi, of 1996: a 68000, the four maps of a 056832 with 8 bits a dot, no sprites, and a YMZ280B.

#include "bishi.h"
#include "k156.h"

enum { BLANK_LEVEL = 3, TOP_LEVEL = 4, SOUND_LEVEL = 1 };
enum Own { CONTROL_AT = K156_BOARD, HALF_AT, ROM_AT, COLORS_AT };
enum { CONTROL, HALF };                    // registers
enum { CONTROL_ASKS = 0x800, HALF_SECOND = 0x1000 };
enum { WORK = 0x8000, ROM_BANK = 0x4000, MAP_COLORS = 0x40 };

static struct K053251Order order;          // made for each picture

static uint16_t ownRead(unsigned n, unsigned at, uint16_t mask) {
	const struct K056832Wiring* const w = &k156Hw.tiles;
	switch (n) {
	case CONTROL_AT: return k16.registers[CONTROL];
	case ROM_AT: {                         // two of the eight bytes of a tile's line
		uint32_t const from = ROM_BANK * k056832RomBank(&k156.tiles, w) + at / 2 * 8 + at % 2 + (k16.registers[HALF] & HALF_SECOND ? 4 : 0);
		return (uint16_t) (w->rom[from % w->size] << 8 | w->rom[(from + 2) % w->size]);
	}
	case COLORS_AT: return k16.colors[at];
	default: return k156Read(n, at, mask);
	}
}

static void ownWrite(unsigned n, unsigned at, uint16_t data, uint16_t mask) {
	switch (n) {
	case CONTROL_AT: k16.registers[CONTROL] = k16Mixed(k16.registers[CONTROL], data, mask); break;
	case HALF_AT: k16.registers[HALF] = k16Mixed(k16.registers[HALF], data, mask); break;
	default: k156Write(n, at, data, mask); break;
	}
}

static void line(unsigned line) {
	if (k16.registers[CONTROL] & CONTROL_ASKS) {
		if (line == k16Hw.time.blank) {
			k16Ask(0, BLANK_LEVEL);
		} else if (line == 0) {
			k16Ask(0, TOP_LEVEL);
		}
	}
}

// --- The picture ---

static void tile(unsigned layer, struct K056832Cell* c) {
	c->color = MAP_COLORS * layer + (c->color & 0x30);
}

static void show(struct KonamiPicture* p) {
	static const uint8_t numbers[K056832_LAYERS] = { K055555_NUMBER_A, K055555_NUMBER_B, K055555_NUMBER_C, K055555_NUMBER_D };
	order.maps = K056832_LAYERS;
	for (unsigned i = 0; i < K056832_LAYERS; i++) {
		order.map[i] = (uint8_t) i, order.number[i] = k156.chooser.registers[numbers[i]];
	}
	k053251Sort(&order);                   // (of two maps with the same number, MAME takes them in this order, too)
	konamiPictureFill(p, K156_BEHIND);
	for (unsigned i = 0; i < K056832_LAYERS; i++) {
		if (k156.chooser.registers[K055555_SOURCES] & K055555_MAP_A << order.map[i]) {
			k056832Draw(&k156.tiles, &k156Hw.tiles, p, order.map[i], K056832_ALL, (uint8_t) (1 << i));
		}
	}
}

// --- The machines ---

static bool chipsLoad(void) {
	static const struct ArcLayout layout = { .width = 8, .height = 8, .planes = 8, .step = 512, .plane = { 56, 24, 40, 8, 48, 16, 32, 0 },
		.x = { 0, 1, 2, 3, 4, 5, 6, 7 }, .y = { 0, 64, 128, 192, 256, 320, 384, 448 } };
	static const int8_t right[K056832_LAYERS] = { -2, 2, 4, 6 };
	bool const good = k156Load("k056832", &layout, NULL);
	k156Hw.tiles.cell = tile, k156Hw.tiles.shares = true;
	for (unsigned i = 0; i < K056832_LAYERS; i++) {
		k156Hw.tiles.right[i] = right[i];
	}
	return good;
}

static const struct K16Time mameTime = { 512 * 256 * 60, 512, 256, K16_BLANK, K16_FIRST, K16_SEEN };
static const struct K16Spot spots[] = {
	{ 0x000000, 0x0FFFFF, .what = K16_ROM },
	{ 0x400000, 0x407FFF, .what = K16_WORK },
	{ 0x800000, 0x800001, .what = K16_OWN, .n = CONTROL_AT },
	{ 0x800004, 0x800005, .what = K16_PORT, .n = K16_DSW },
	{ 0x800006, 0x800007, .what = K16_PORT, .n = K16_SYSTEM },
	{ 0x800008, 0x800009, .what = K16_PORT, .n = K16_INPUTS },
	{ 0x810000, 0x810003, .what = K16_OWN, .n = HALF_AT },
	{ 0x830000, 0x83003F, .what = K16_OWN, .n = K156_SET },
	{ 0x840000, 0x840007, .what = K16_OWN, .n = K156_MORE },
	{ 0x850000, 0x85001F, .what = K16_OWN, .n = K156_MIXER },
	{ 0x870000, 0x8700FF, .what = K16_OWN, .n = K156_CHOOSER },
	{ 0x880000, 0x880003, .what = K16_YMZ, .half = K16_HIGH },
	{ 0xA00000, 0xA01FFF, .what = K16_OWN, .n = K156_TILES },
	{ 0xB00000, 0xB03FFF, .what = K16_SCREEN },
	{ 0xB04000, 0xB047FF, .what = K16_OWN, .n = COLORS_AT },
	{ 0xC00000, 0xC01FFF, .what = K16_OWN, .n = ROM_AT },
	{ .what = K16_END },
};
#define ALL .hertz = 12000000, .mameTime = &mameTime, .mameShows = 1200, .left = 29, .width = 288, .colors = 4096, .wide = true, .soundLevel = SOUND_LEVEL, \
	.spots = spots, .load = chipsLoad, .power = k156Power, .read = ownRead, .write = ownWrite, .line = line, .show = show, .mix = k156Mix, \
	.sound = &konamiSoundBishi, .roms = { .ymz = "ymz" }, .workAt = 0x400000, .workSize = WORK
static const struct K16Machine machines[] = { { .name = "bishi", ALL }, { .name = "bishi2p", ALL } };  // (which differ by their lamps)

static bool load(char* problem, size_t size) {
	if (!k16Load(machines, sizeof(machines) / sizeof(machines[0]), problem, size)) {
		return false;
	}
	arcWatched[0] = (struct ArcWork) { (uint8_t*) k16.ram, WORK, 0x400000 };
	arcWatched[1] = (struct ArcWork) { (uint8_t*) k16.colors, 0x4000, 0 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) k156.tiles.ram, 2 * K056832_PAGES * K056832_PAGE, 0 };
	return true;
}

const struct ArcBoard bishiBoard = { "Konami's bishi and sbishi", load, k156Unload, k16Power, k16Frame, k16Mode };
