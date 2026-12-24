/* Copyright (c) Olivier Galibert
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's konami/xexex.cpp (BSD-3-Clause). */

// Konami's board for xexex, of 1991: a 68000, the tiles of the 054156 and 054157, the sprites of the 053246 and 053247, the 053250 for a
// background of lines or columns, and the 054338, which lets what is behind some tiles shine through them.

#include "xexex.h"
#include "k156.h"

enum { BLANK_LEVEL = 4, LIST_LEVEL = 5, TOP_LEVEL = 6, LIST_TIME = 256 };  // microseconds from the blank until the sprites' list is copied
enum Own { CONTROL_AT = K156_BOARD };
enum { CONTROL };                                                          // a register
enum { CONTROL_SAVE = 0x07, CONTROL_TOP = 0x20, CONTROL_LIST = 0x40, CONTROL_ROMS = 0x100, CONTROL_WHOLE = 0x200, CONTROL_BLANK = 0x800 };
enum { WORK = 0x10000, LIST_ENTRY = 0x40, STATUS_COLORS = 0x70, ROAD = 4, SHINES = 1 };

static struct K053251Order order;                                          // made for each picture
static unsigned colors[K056832_LAYERS];

static uint16_t ownRead(unsigned n, unsigned at, uint16_t mask) {
	return n == CONTROL_AT ? k16.registers[CONTROL] : k156Read(n, at, mask);
}

static void ownWrite(unsigned n, unsigned at, uint16_t data, uint16_t mask) {
	if (n != CONTROL_AT) {
		k156Write(n, at, data, mask);
		return;
	}
	k16.registers[CONTROL] = k16Mixed(k16.registers[CONTROL], data, mask);
	k16SaveWrite(k16.registers[CONTROL] & CONTROL_SAVE);
	k16.packed.romRead = (k16.registers[CONTROL] & CONTROL_ROMS) != 0;
}

static uint16_t port(unsigned n, uint16_t value) {
	return n == K16_EEPROM ? (uint16_t) ((value & ~3u) | k16Save()) : value;
}

static void line(unsigned line) {
	uint16_t const control = k16.registers[CONTROL];
	if (line == k16Hw.time.first) {
		k156FrameBegins();
		if (control & CONTROL_TOP) {
			k16Ask(0, TOP_LEVEL);
		}
	} else if (line == k16Hw.time.blank) {
		if (k053246Takes(&k16.packed)) {
			k156List(k156.ram, LIST_ENTRY, 2, 0xFFFF);
			k16EventIn(LIST_TIME);
		}
		if (control & CONTROL_BLANK) {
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

static void tile(unsigned layer, struct K056832Cell* c) {
	c->kind = c->color & 1;
	c->color = (c->color >> 2 & 0x0F) | colors[layer];
}

static void sprite(struct K053247Cell* c) {
	c->is.under = k053251Under(&order, (c->is.color & 0x3E0) >> 4);
	c->is.color = order.sprites | (c->is.color & 0x1F);
}

static void show(struct KonamiPicture* p) {
	static const uint8_t maps[] = { 1, 2, 3, ROAD }, sources[] = { 2, 3, 4, 1 };
	struct K054338Mix const mix = k054338Mix(&k156.mixer, 1);
	bool const mixes = !(k16.registers[CONTROL] & CONTROL_WHOLE);
	order.maps = sizeof(maps), order.sprites = k053251Colors(&k16.order, 0), colors[0] = STATUS_COLORS;
	for (unsigned i = 0; i < sizeof(maps); i++) {
		order.map[i] = maps[i], order.number[i] = k053251Priority(&k16.order, sources[i]);
		if (maps[i] != ROAD) {
			colors[maps[i]] = k053251Colors(&k16.order, sources[i]);
		}
	}
	k053251Sort(&order);
	konamiPictureFill(p, K156_BEHIND);
	for (unsigned i = 0; i < sizeof(maps); i++) {
		uint8_t const mark = (uint8_t) (1 << i);
		if (order.map[i] == ROAD) {
			k053250Draw(&k156.road, &k156Hw.road, p, k053251Colors(&k16.order, 1), mark);
		} else {
			k056832Draw(&k156.tiles, &k156Hw.tiles, p, order.map[i], mixes && order.map[i] == SHINES ? 1 : K056832_ALL, mark);
		}
	}
	k053247Draw(&k16.packed, &k16Hw.packed, p);
	if (mixes && mix.share) {  // the other tiles of that map, which what is behind them shines through
		k056832DrawMixed(&k156.tiles, &k156Hw.tiles, p, SHINES, 2, 0);
	}
	k056832Draw(&k156.tiles, &k156Hw.tiles, p, 0, K056832_ALL, 0);
}

// --- The machine ---

static bool chipsLoad(void) {
	static const int8_t right[K056832_LAYERS] = { -2, 2, 4, 6 };
	bool const good = k156Load("k056832", &k056832Fours, "k053250") && konamiPictureMixes(&k16Hw.picture);
	k156Hw.tiles.cell = tile, k16Hw.packed.three = true;
	k156Hw.road.right = -5, k156Hw.road.down = -16;
	for (unsigned i = 0; i < K056832_LAYERS; i++) {
		k156Hw.tiles.right[i] = right[i], k156Hw.tiles.down[i] = 16;
	}
	return good;
}

static const struct K16Time xexexTime = { 8000000, 512, 289, 256, 0, 256 };
static const struct K16Spot spots[] = {
	{ 0x000000, 0x07FFFF, .what = K16_ROM },
	{ 0x080000, 0x08FFFF, .what = K16_WORK },
	{ 0x090000, 0x097FFF, .what = K16_MEMORY, .n = 0 },
	{ 0x098000, 0x09FFFF, .what = K16_MEMORY, .n = 0 },
	{ 0x0C0000, 0x0C003F, .what = K16_OWN, .n = K156_SET },
	{ 0x0C2000, 0x0C2007, .what = K16_PACKED_SET, .half = K16_EACH },
	{ 0x0C4000, 0x0C4001, .what = K16_PACKED_ROM, .half = K16_EACH },
	{ 0x0C6000, 0x0C7FFF, .what = K16_OWN, .n = K156_ROAD },
	{ 0x0C8000, 0x0C800F, .what = K16_OWN, .n = K156_ROAD_SET },
	{ 0x0CA000, 0x0CA01F, .what = K16_OWN, .n = K156_MIXER },
	{ 0x0CC000, 0x0CC01F, .what = K16_ORDER, .half = K16_LOW },
	{ 0x0D0000, 0x0D001F, .what = K16_OWN, .n = K156_BEAM },
	{ 0x0D4000, 0x0D4001, .what = K16_ASK },
	{ 0x0D6000, 0x0D601F, .what = K16_BOTH, .half = K16_LOW },
	{ 0x0D8000, 0x0D8007, .what = K16_OWN, .n = K156_MORE },
	{ 0x0DA000, 0x0DA001, .what = K16_PORT, .n = K16_P1 },
	{ 0x0DA002, 0x0DA003, .what = K16_PORT, .n = K16_P2 },
	{ 0x0DC000, 0x0DC001, .what = K16_PORT, .n = K16_SYSTEM },
	{ 0x0DC002, 0x0DC003, .what = K16_PORT, .n = K16_EEPROM },
	{ 0x0DE000, 0x0DE001, .what = K16_OWN, .n = CONTROL_AT },
	{ 0x100000, 0x17FFFF, .what = K16_ROM, .from = 0x100000 },
	{ 0x180000, 0x183FFF, .what = K16_OWN, .n = K156_TILES },
	{ 0x190000, 0x191FFF, .what = K16_OWN, .n = K156_ROM },
	{ 0x1A0000, 0x1A1FFF, .what = K16_OWN, .n = K156_ROAD_ROM },
	{ 0x1B0000, 0x1B1FFF, .what = K16_SCREEN },
	{ .what = K16_END },
};
static const struct K16Machine machines[] = {
	{ .name = "xexex", .hertz = 16000000, .time = &xexexTime, .left = 40, .width = 384, .colors = 2048, .rgb = true, .wide = true, .ownList = true, .saves = true,
		.packedRom = "k053246", .packed = sprite, .spritesRight = -48, .spritesUp = 32, .spots = spots, .load = chipsLoad, .power = k156Power, .port = port,
		.read = ownRead, .write = ownWrite, .line = line, .event = event, .show = show, .mix = k156Mix, .sound = &konamiSoundXexex,
		.roms = { .program = "audiocpu", .adpcm = { "k054539" } }, .workAt = 0x080000, .workSize = WORK },
};

static bool load(char* problem, size_t size) {
	if (!k16Load(machines, sizeof(machines) / sizeof(machines[0]), problem, size)) {
		return false;
	}
	arcWatched[0] = (struct ArcWork) { (uint8_t*) k16.ram, WORK, 0x080000 };
	arcWatched[1] = (struct ArcWork) { (uint8_t*) k16.colors, 0x2000, 0 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) k156.tiles.ram, 2 * K056832_PAGES * K056832_PAGE, 0 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) k16.shown, sizeof(k16.shown), 0 };
	arcWatched[4] = (struct ArcWork) { (uint8_t*) k156.road.ram, 0x2000, 0 };
	return true;
}

const struct ArcBoard xexexBoard = { "Konami's xexex", load, k156Unload, k16Power, k16Frame, k16Mode };
